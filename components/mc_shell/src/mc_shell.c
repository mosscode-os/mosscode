#include <string.h>

#include "mc_gate_os.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_shell_internal.h"
#include "mc_tasks.h"

static const char *TAG = "mc_shell";
static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_shell_entry_t s_apps[MC_SHELL_MAX_APPS];

/* Caller holds s_lock. */
static mc_shell_entry_t *find(const char *id)
{
    for (size_t i = 0; i < MC_SHELL_MAX_APPS; i++) {
        if (s_apps[i].used && strcmp(s_apps[i].app.manifest->id, id) == 0) {
            return &s_apps[i];
        }
    }
    return NULL;
}

mc_err_t mc_shell_register(const mc_shell_app_t *app)
{
    if (!app || !app->main || !app->manifest || !mc_app_id_valid(app->manifest->id)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = MC_ERR_FULL;
    mc_lock(&s_lock);
    if (find(app->manifest->id)) {
        err = MC_ERR_INVALID_STATE;
    } else {
        for (size_t i = 0; i < MC_SHELL_MAX_APPS; i++) {
            if (!s_apps[i].used) {
                s_apps[i] = (mc_shell_entry_t){.used = true, .app = *app};
                err = MC_OK;
                break;
            }
        }
    }
    mc_unlock(&s_lock);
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

const mc_shell_entry_t *mc_shell_entry(size_t i)
{
    size_t seen = 0;
    for (size_t k = 0; k < MC_SHELL_MAX_APPS; k++) {
        if (s_apps[k].used && seen++ == i) {
            return &s_apps[k];
        }
    }
    return NULL;
}

const char *mc_shell_app_name(const char *app_id)
{
    mc_lock(&s_lock);
    mc_shell_entry_t *e = find(app_id);
    const char *name = e && e->app.manifest->name ? e->app.manifest->name : app_id;
    mc_unlock(&s_lock);
    return name;
}

static void app_task(void *arg)
{
    mc_shell_entry_t *e = arg;
    mc_err_t err = e->app.main(e->ctx);
    if (err != MC_OK) {
        MC_LOGW(TAG, "%s ended with %s", e->app.manifest->id, mc_err_name(err));
    }
    mc_gate_app_close(e->ctx);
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
    mc_shell_entry_t *e = find(app_id);
    mc_err_t err = !e ? MC_ERR_NOT_FOUND : e->running ? MC_ERR_INVALID_STATE : MC_OK;
    if (err == MC_OK) {
        e->running = true;
    }
    mc_unlock(&s_lock);
    if (err != MC_OK) {
        return err;
    }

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
            mc_gate_app_close(ctx);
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

bool mc_shell_running(const char *app_id)
{
    mc_lock(&s_lock);
    mc_shell_entry_t *e = app_id ? find(app_id) : NULL;
    bool running = e && e->running;
    mc_unlock(&s_lock);
    return running;
}
