#include <string.h>

#include "mc_display.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_shell_internal.h"
#include "mc_tasks.h"

static const char *TAG = "mc_shell";
static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_shell_entry_t s_apps[MC_SHELL_MAX_APPS];

/* Caller holds s_lock. */
static mc_shell_entry_t *find_locked(const char *id)
{
    for (size_t i = 0; id && i < MC_SHELL_MAX_APPS; i++) {
        if (s_apps[i].used && strcmp(s_apps[i].app.manifest->id, id) == 0) {
            return &s_apps[i];
        }
    }
    return NULL;
}

mc_shell_entry_t *mc_shell_find(const char *app_id)
{
    mc_lock(&s_lock);
    mc_shell_entry_t *e = find_locked(app_id);
    mc_unlock(&s_lock);
    return e;
}

mc_err_t mc_shell_register(const mc_shell_app_t *app)
{
    if (!app || !app->main || !app->manifest || !mc_app_id_valid(app->manifest->id)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = MC_ERR_FULL;
    mc_shell_entry_t *e = NULL;
    mc_lock(&s_lock);
    if (find_locked(app->manifest->id)) {
        err = MC_ERR_INVALID_STATE;
    } else {
        for (size_t i = 0; i < MC_SHELL_MAX_APPS; i++) {
            if (!s_apps[i].used) {
                e = &s_apps[i];
                memset(e, 0, sizeof(*e));
                e->app = *app;
                break;
            }
        }
    }
    mc_unlock(&s_lock);
    if (e) {
        mc_sem_init(&e->ev_sem);
        mc_lock(&s_lock);
        e->used = true; /* visible only once the semaphore is ready */
        mc_unlock(&s_lock);
        err = MC_OK;
    }
    return err;
}

size_t mc_shell_app_count(void)
{
    size_t n = 0;
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_SHELL_MAX_APPS; i++) {
        n += s_apps[i].used;
    }
    mc_unlock(&s_lock);
    return n;
}

mc_shell_entry_t *mc_shell_entry(size_t i)
{
    size_t seen = 0;
    mc_shell_entry_t *found = NULL;
    mc_lock(&s_lock);
    for (size_t k = 0; k < MC_SHELL_MAX_APPS; k++) {
        if (s_apps[k].used && seen++ == i) {
            found = &s_apps[k];
            break;
        }
    }
    mc_unlock(&s_lock);
    return found;
}

const char *mc_shell_app_name(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    return e && e->app.manifest->name ? e->app.manifest->name : app_id;
}

/* ---- events ------------------------------------------------------------ */

void mc_shell_push_event(mc_shell_entry_t *e, mc_ui_event_kind_t kind, mc_ui_id_t id, int32_t value)
{
    bool pushed = false;
    mc_lock(&s_lock);
    if (e->running && e->ev_count < MC_SHELL_EVENTS) {
        e->ev[(e->ev_head + e->ev_count) % MC_SHELL_EVENTS] = (mc_ui_event_t){kind, id, value};
        e->ev_count++;
        pushed = true;
    }
    mc_unlock(&s_lock);
    if (pushed) {
        mc_sem_give(&e->ev_sem);
    }
}

mc_err_t mc_shell_pop_event(mc_shell_entry_t *e, mc_ui_event_t *ev, uint32_t timeout_ms)
{
    if (!mc_sem_take(&e->ev_sem, timeout_ms)) {
        return MC_ERR_TIMEOUT;
    }
    mc_err_t err = MC_ERR_TIMEOUT;
    mc_lock(&s_lock);
    if (e->ev_count) {
        *ev = e->ev[e->ev_head];
        e->ev_head = (e->ev_head + 1) % MC_SHELL_EVENTS;
        e->ev_count--;
        err = MC_OK;
    }
    mc_unlock(&s_lock);
    return err;
}

static void reset_events(mc_shell_entry_t *e)
{
    mc_lock(&s_lock);
    e->ev_head = 0;
    e->ev_count = 0;
    mc_unlock(&s_lock);
    mc_sem_reset(&e->ev_sem);
}

/* ---- lifecycle --------------------------------------------------------- */

static void app_task(void *arg)
{
    mc_shell_entry_t *e = arg;
    mc_err_t err = e->app.main(e->ctx);
    if (err != MC_OK) {
        MC_LOGW(TAG, "%s ended with %s", e->app.manifest->id, mc_err_name(err));
    }
    mc_gate_app_close(e->ctx); /* calls back app_closed: page goes away */
    mc_lock(&s_lock);
    e->ctx = NULL;
    e->running = false;
    mc_unlock(&s_lock);
}

mc_err_t mc_shell_launch(const char *app_id)
{
    if (!app_id) {
        return MC_ERR_INVALID_ARG;
    }
    mc_lock(&s_lock);
    mc_shell_entry_t *e = find_locked(app_id);
    mc_err_t err = !e ? MC_ERR_NOT_FOUND : e->running ? MC_ERR_INVALID_STATE : MC_OK;
    if (err == MC_OK) {
        e->running = true;
    }
    mc_unlock(&s_lock);
    if (err != MC_OK) {
        return err;
    }
    reset_events(e);

    const mc_app_manifest_t *m = e->app.manifest;
    mc_app_t *ctx = NULL;
    err = mc_gate_app_open(m, &ctx);
    if (err == MC_OK) {
        e->ctx = ctx;
        uint32_t stack_kib = m->stack_kib < 4 ? 4 : m->stack_kib;
        mc_task_params_t p = {
            .owner = m->id,
            .name = m->name ? m->name : m->id,
            .fn = app_task,
            .arg = e,
            .stack_bytes = stack_kib * 1024u,
            .priority = 5,
        };
        err = mc_tasks_start(&p);
        if (err != MC_OK) {
            mc_gate_app_close(ctx); /* no page yet, so this does not take the UI lock */
        }
    }
    if (err != MC_OK) {
        MC_LOGE(TAG, "cannot start %s: %s", app_id, mc_err_name(err));
        mc_lock(&s_lock);
        e->ctx = NULL;
        e->running = false;
        mc_unlock(&s_lock);
    }
    return err;
}

mc_err_t mc_shell_open_locked(mc_shell_entry_t *e)
{
    if (mc_shell_running(e->app.manifest->id)) {
        mc_shell_show_locked(e);
        mc_shell_push_event(e, MC_UI_EV_FOREGROUND, MC_UI_ROOT, 0);
        return MC_OK;
    }
    mc_err_t err = mc_shell_launch(e->app.manifest->id);
    if (err == MC_OK) {
        mc_shell_show_locked(e);
    }
    return err;
}

mc_err_t mc_shell_open(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    if (!e) {
        return MC_ERR_NOT_FOUND;
    }
    if (!mc_display_ready()) {
        return mc_shell_launch(app_id);
    }
    mc_display_ui_lock();
    mc_err_t err = mc_shell_open_locked(e);
    mc_display_ui_unlock();
    return err;
}

mc_err_t mc_shell_stop(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    if (!e) {
        return MC_ERR_NOT_FOUND;
    }
    if (!mc_shell_running(app_id)) {
        return MC_ERR_INVALID_STATE;
    }
    mc_shell_push_event(e, MC_UI_EV_QUIT, MC_UI_ROOT, 0);
    return MC_OK;
}

size_t mc_shell_running_count(void)
{
    size_t n = 0;
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_SHELL_MAX_APPS; i++) {
        n += s_apps[i].used && s_apps[i].running;
    }
    mc_unlock(&s_lock);
    return n;
}

bool mc_shell_running(const char *app_id)
{
    mc_lock(&s_lock);
    mc_shell_entry_t *e = find_locked(app_id);
    bool running = e && e->running;
    mc_unlock(&s_lock);
    return running;
}

void mc_shell_fill_gate_ops(mc_gate_ops_t *ops)
{
    mc_shell_appui_fill_ops(ops);
}
