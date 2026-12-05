#include <string.h>

#include "mc_crash.h"
#include "mc_display.h"
#include "mc_notify.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_lang.h"
#include "mc_shell_internal.h"
#include "shell_texts.h"

#define T(id) mc_lang_text(&shell_texts, T_##id)
#include "mc_tasks.h"

static const char *TAG = "mc_shell";
static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_shell_entry_t s_apps[MC_SHELL_MAX_APPS];
static uint32_t s_quit_timeout_ms = MC_SHELL_QUIT_TIMEOUT_MS;
static uint32_t s_paused_max = MC_SHELL_PAUSED_MAX;
static uint32_t s_pause_seq;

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
    bool taken = find_locked(app->manifest->id) != NULL;
    for (size_t i = 0; i < MC_SHELL_MAX_APPS && !taken; i++) {
        mc_shell_entry_t *r = &s_apps[i];
        taken = r->reserved && strcmp(r->app.manifest->id, app->manifest->id) == 0;
    }
    if (taken) {
        err = MC_ERR_INVALID_STATE;
    } else {
        for (size_t i = 0; i < MC_SHELL_MAX_APPS; i++) {
            if (!s_apps[i].used && !s_apps[i].reserved) {
                e = &s_apps[i];
                e->reserved = true;
                e->app = *app;
                e->running = false;
                e->ctx = NULL;
                e->stop_run = e->run;
                e->killed = false;
                e->ui = NULL;
                e->ev_head = 0;
                e->ev_count = 0;
                break;
            }
        }
    }
    mc_unlock(&s_lock);
    if (e) {
        /* The semaphore of a reused slot stays; it is only emptied. */
        if (!e->sem_ready) {
            mc_sem_init(&e->ev_sem);
            e->sem_ready = true;
        } else {
            mc_sem_reset(&e->ev_sem);
        }
        mc_lock(&s_lock);
        e->reserved = false;
        e->used = true; /* visible only once the semaphore is ready */
        mc_unlock(&s_lock);
        mc_shell_ui_apps_changed();
        err = MC_OK;
    }
    return err;
}

mc_err_t mc_shell_unregister(const char *app_id)
{
    bool ui = mc_display_ready();
    if (ui) {
        mc_display_ui_lock(); /* nobody may hold a tile of this entry */
    }
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_lock(&s_lock);
    mc_shell_entry_t *e = find_locked(app_id);
    if (e) {
        err = e->running ? MC_ERR_INVALID_STATE : MC_OK;
        if (err == MC_OK) {
            e->used = false;
        }
    }
    mc_unlock(&s_lock);
    if (err == MC_OK && ui) {
        mc_shell_canvas_destroy_locked(e);
        mc_shell_appui_destroy_locked(e);
        mc_shell_ui_apps_changed_locked();
    }
    if (ui) {
        mc_display_ui_unlock();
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

const char *mc_shell_display_name(const mc_app_manifest_t *m)
{
    if (m->texts && m->name_text < m->texts->count) {
        return mc_lang_text(m->texts, m->name_text);
    }
    return m->name ? m->name : m->id;
}

const char *mc_shell_app_name(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    return e ? mc_shell_display_name(e->app.manifest) : app_id;
}

const char *mc_shell_task_name(const mc_app_manifest_t *m)
{
    const char *dot = strrchr(m->id, '.');
    return dot ? dot + 1 : m->id;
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
    mc_lock(&s_lock);
    e->waiting = true;
    /* Paused: no timeouts, the app sleeps until it is back or has to quit. */
    bool paused = e->paused && e->ev_count == 0;
    mc_unlock(&s_lock);
    bool got = mc_sem_take(&e->ev_sem, paused ? MC_UI_WAIT_FOREVER : timeout_ms);
    mc_lock(&s_lock);
    e->waiting = false;
    mc_unlock(&s_lock);
    if (!got) {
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

static void book_crash(mc_shell_entry_t *e, const char *text)
{
    const char *id = e->app.manifest->id;
    mc_crash_record(id);
    if (text) {
        mc_notify_post(id, text);
    }
    if (mc_crash_safe_mode(id) && (e->app.manifest->caps & MC_CAP_BACKGROUND)) {
        mc_notify_post(id, T(APP_SAFE_MODE));
    }
}

static void app_task(void *arg)
{
    mc_shell_entry_t *e = arg;
    mc_err_t err = e->app.main(e->ctx);
    if (err != MC_OK) {
        MC_LOGW(TAG, "%s ended with %s", e->app.manifest->id, mc_err_name(err));
    }
    mc_lock(&s_lock);
    bool killed = e->killed;
    mc_unlock(&s_lock);
    if (err == MC_ERR_CRASHED) {
        book_crash(e, killed ? NULL : T(APP_CRASHED));
    }
    mc_gate_app_close(e->ctx); /* calls back app_closed: page goes away */
    mc_lock(&s_lock);
    e->ctx = NULL;
    e->running = false;
    e->paused = false;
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
        e->run++;
        e->killed = false;
        e->paused = false;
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
            .name = mc_shell_task_name(m),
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
        mc_shell_resume(e);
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

/* Waits for the quit timeout; then the app is stopped by force or reported. */
static void reaper_task(void *arg)
{
    mc_shell_entry_t *e = arg;
    mc_lock(&s_lock);
    uint32_t run = e->stop_run;
    uint32_t timeout = s_quit_timeout_ms;
    mc_unlock(&s_lock);

    /* Ends early once the app is gone, so it does not hold a task slot. */
    for (uint32_t waited = 0; waited < timeout; waited += 20) {
        mc_lock(&s_lock);
        bool gone = !e->running || e->run != run;
        mc_unlock(&s_lock);
        if (gone) {
            return;
        }
        mc_tasks_sleep_ms(20);
    }

    mc_lock(&s_lock);
    bool stuck = e->running && e->run == run && !e->killed;
    if (stuck && e->app.kill) {
        e->killed = true;
    }
    mc_unlock(&s_lock);
    if (!stuck) {
        return;
    }
    const char *id = e->app.manifest->id;
    if (e->app.kill && e->app.kill(id) == MC_OK) {
        MC_LOGW(TAG, "%s ignored QUIT for %u ms, stopped by force", id, (unsigned)timeout);
        mc_shell_push_event(e, MC_UI_EV_QUIT, MC_UI_ROOT, 0); /* wakes it if it waits */
        mc_notify_post(id, T(APP_STOPPED));
    } else {
        MC_LOGE(TAG, "%s ignores QUIT and cannot be stopped", id);
        mc_notify_post(id, T(APP_STUCK));
    }
}

void mc_shell_request_stop(mc_shell_entry_t *e)
{
    mc_lock(&s_lock);
    bool running = e->running;
    e->stop_run = e->run;
    mc_unlock(&s_lock);
    if (!running) {
        return;
    }
    mc_shell_push_event(e, MC_UI_EV_QUIT, MC_UI_ROOT, 0);
    mc_task_params_t p = {.owner = "os", .name = "reaper", .fn = reaper_task, .arg = e, .stack_bytes = 4096,
                          .priority = 3};
    if (mc_tasks_start(&p) != MC_OK) {
        MC_LOGW(TAG, "no task for the quit timeout of %s", e->app.manifest->id);
    }
}

void mc_shell_restart_apps_locked(void)
{
    mc_shell_entry_t *fg = mc_shell_foreground_locked();
    for (size_t i = 0;; i++) {
        mc_shell_entry_t *e = mc_shell_entry(i);
        if (!e) {
            break;
        }
        mc_lock(&s_lock);
        bool running = e->running;
        if (running) {
            e->relaunch = true;
            e->relaunch_front = e == fg;
        }
        mc_unlock(&s_lock);
        if (running) {
            mc_shell_request_stop(e);
        }
    }
}

void mc_shell_relaunch_locked(void)
{
    for (size_t i = 0;; i++) {
        mc_shell_entry_t *e = mc_shell_entry(i);
        if (!e) {
            break;
        }
        mc_lock(&s_lock);
        bool due = e->relaunch && !e->running;
        bool front = e->relaunch_front;
        if (due) {
            e->relaunch = false;
        }
        mc_unlock(&s_lock);
        if (!due) {
            continue;
        }
        const char *id = e->app.manifest->id;
        mc_err_t err = front ? mc_shell_open_locked(e) : mc_shell_may_background(id) ? mc_shell_launch(id) : MC_OK;
        if (err != MC_OK) {
            MC_LOGW(TAG, "%s not started again: %s", id, mc_err_name(err));
        }
    }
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
    mc_shell_request_stop(e);
    return MC_OK;
}

void mc_shell_pause(mc_shell_entry_t *e)
{
    mc_lock(&s_lock);
    bool ok = e->running && !e->paused;
    if (ok) {
        e->paused = true;
        e->paused_seq = ++s_pause_seq;
    }
    uint32_t max = s_paused_max;
    mc_unlock(&s_lock);
    if (!ok) {
        return;
    }
    mc_shell_push_event(e, MC_UI_EV_BACKGROUND, MC_UI_ROOT, 0); /* may store its state */
    for (;;) { /* too many paused: the one paused longest ends */
        mc_shell_entry_t *oldest = NULL;
        uint32_t paused = 0;
        mc_lock(&s_lock);
        for (size_t k = 0; k < MC_SHELL_MAX_APPS; k++) {
            mc_shell_entry_t *x = &s_apps[k];
            if (x->used && x->running && x->paused) {
                paused++;
                if (!oldest || x->paused_seq < oldest->paused_seq) {
                    oldest = x;
                }
            }
        }
        bool over = paused > max && oldest;
        if (over) {
            oldest->paused = false; /* it wakes for its QUIT */
        }
        mc_unlock(&s_lock);
        if (!over) {
            break;
        }
        MC_LOGI(TAG, "%s paused longest, ends", oldest->app.manifest->id);
        mc_shell_request_stop(oldest);
    }
}

void mc_shell_resume(mc_shell_entry_t *e)
{
    mc_lock(&s_lock);
    e->paused = false;
    mc_unlock(&s_lock);
    mc_shell_push_event(e, MC_UI_EV_FOREGROUND, MC_UI_ROOT, 0);
}

mc_err_t mc_shell_end_paused(const char *app_id, uint32_t timeout_ms)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    if (!e) {
        return MC_ERR_NOT_FOUND;
    }
    mc_lock(&s_lock);
    bool paused = e->running && e->paused;
    if (paused) {
        e->paused = false;
    }
    mc_unlock(&s_lock);
    if (!paused) {
        return MC_OK;
    }
    mc_shell_request_stop(e);
    for (uint32_t t = 0; t < timeout_ms; t += 20) {
        if (!mc_shell_running(app_id)) {
            return MC_OK;
        }
        mc_tasks_sleep_ms(20);
    }
    return mc_shell_running(app_id) ? MC_ERR_TIMEOUT : MC_OK;
}

void mc_shell_set_paused_max(uint32_t n)
{
    mc_lock(&s_lock);
    s_paused_max = n;
    mc_unlock(&s_lock);
}

size_t mc_shell_paused_count(void)
{
    size_t n = 0;
    mc_lock(&s_lock);
    for (size_t k = 0; k < MC_SHELL_MAX_APPS; k++) {
        n += s_apps[k].used && s_apps[k].running && s_apps[k].paused;
    }
    mc_unlock(&s_lock);
    return n;
}

void mc_shell_set_quit_timeout(uint32_t ms)
{
    mc_lock(&s_lock);
    s_quit_timeout_ms = ms;
    mc_unlock(&s_lock);
}

bool mc_shell_may_background(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    return e && (e->app.manifest->caps & MC_CAP_BACKGROUND) && !mc_crash_safe_mode(app_id);
}

mc_err_t mc_shell_record_crash_by_task(const char *task_name)
{
    if (!task_name || !*task_name) {
        return MC_ERR_INVALID_ARG;
    }
    for (size_t i = 0;; i++) {
        mc_shell_entry_t *e = mc_shell_entry(i);
        if (!e) {
            return MC_ERR_NOT_FOUND;
        }
        const char *name = mc_shell_task_name(e->app.manifest); /* cut like mc_tasks does */
        if (strncmp(name, task_name, MC_TASK_NAME_MAX - 1) == 0) {
            book_crash(e, T(APP_CRASHED_LAST));
            return MC_OK;
        }
    }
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

bool mc_shell_apps_idle(void)
{
    bool idle = true;
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_SHELL_MAX_APPS && idle; i++) {
        const mc_shell_entry_t *e = &s_apps[i];
        idle = !(e->used && e->running) || (e->waiting && e->ev_count == 0);
    }
    mc_unlock(&s_lock);
    return idle && !mc_shell_ui_pending();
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
    mc_shell_canvas_fill_ops(ops);
}
