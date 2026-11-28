#include <string.h>

#include "mc_lock.h"
#include "mc_log.h"
#include "mc_tasks.h"
#include "mc_tasks_port.h"

typedef struct {
    bool used;
    bool running;
    void *handle;
    char owner[MC_APP_ID_MAX];
    char name[MC_TASK_NAME_MAX];
    mc_task_fn_t fn;
    void *arg;
} entry_t;

static const char *TAG = "mc_tasks";
static mc_lock_t s_lock = MC_LOCK_INIT;
static entry_t s_book[MC_TASKS_MAX];

static void trampoline(void *p)
{
    entry_t *e = p;

    mc_lock(&s_lock);
    e->handle = mc_tasks_port_self();
    e->running = true;
    mc_task_fn_t fn = e->fn;
    void *arg = e->arg;
    mc_unlock(&s_lock);

    fn(arg);

    mc_lock(&s_lock);
    memset(e, 0, sizeof(*e));
    mc_unlock(&s_lock);
    mc_tasks_port_exit();
}

mc_err_t mc_tasks_start(const mc_task_params_t *p)
{
    if (!p || !p->fn || !p->name || !mc_app_id_valid(p->owner) || p->stack_bytes == 0) {
        return MC_ERR_INVALID_ARG;
    }

    entry_t *e = NULL;
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_TASKS_MAX; i++) {
        if (!s_book[i].used) {
            e = &s_book[i];
            memset(e, 0, sizeof(*e));
            e->used = true;
            strncpy(e->owner, p->owner, sizeof(e->owner) - 1);
            strncpy(e->name, p->name, sizeof(e->name) - 1);
            e->fn = p->fn;
            e->arg = p->arg;
            break;
        }
    }
    mc_unlock(&s_lock);

    if (!e) {
        MC_LOGE(TAG, "task book full, cannot start %s for %s", p->name, p->owner);
        return MC_ERR_FULL;
    }

    mc_err_t err = mc_tasks_port_spawn(e->name, trampoline, e, p->stack_bytes, p->priority);
    if (err != MC_OK) {
        mc_lock(&s_lock);
        memset(e, 0, sizeof(*e));
        mc_unlock(&s_lock);
        MC_LOGE(TAG, "cannot start %s for %s: %s", p->name, p->owner, mc_err_name(err));
    }
    return err;
}

size_t mc_tasks_count(const char *owner)
{
    size_t n = 0;
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_TASKS_MAX; i++) {
        if (s_book[i].used && (!owner || strcmp(s_book[i].owner, owner) == 0)) {
            n++;
        }
    }
    mc_unlock(&s_lock);
    return n;
}

bool mc_tasks_current_owner(char *out, size_t len)
{
    if (!out || len == 0) {
        return false;
    }
    void *self = mc_tasks_port_self();
    bool found = false;
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_TASKS_MAX; i++) {
        if (s_book[i].running && s_book[i].handle == self) {
            strncpy(out, s_book[i].owner, len - 1);
            out[len - 1] = '\0';
            found = true;
            break;
        }
    }
    mc_unlock(&s_lock);
    return found;
}

bool mc_tasks_wait_idle(uint32_t timeout_ms)
{
    for (uint32_t waited = 0; mc_tasks_count(NULL) > 0; waited += 10) {
        if (waited >= timeout_ms) {
            return false;
        }
        mc_tasks_port_sleep_ms(10);
    }
    return true;
}

void mc_tasks_sleep_ms(uint32_t ms)
{
    mc_tasks_port_sleep_ms(ms);
}
