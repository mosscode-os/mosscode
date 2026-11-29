#include <string.h>

#include "mc_clock.h"
#include "mc_lock.h"
#include "mc_notify.h"

static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_notification_t s_ring[MC_NOTIFY_MAX];
static size_t s_head;  /* next write position */
static size_t s_count;
static uint32_t s_next_id = 1;
static mc_notify_listener_t s_listener;
static void *s_listener_ctx;

static void notify_listener(void)
{
    mc_lock(&s_lock);
    mc_notify_listener_t fn = s_listener;
    void *ctx = s_listener_ctx;
    mc_unlock(&s_lock);
    if (fn) {
        fn(ctx);
    }
}

mc_err_t mc_notify_post(const char *app_id, const char *text)
{
    if (!mc_app_id_valid(app_id) || !text || !*text) {
        return MC_ERR_INVALID_ARG;
    }
    uint32_t now = 0;
    mc_clock_epoch(&now); /* stays 0 while the clock is not set */
    mc_lock(&s_lock);
    mc_notification_t *n = &s_ring[s_head];
    memset(n, 0, sizeof(*n));
    n->id = s_next_id++;
    n->time = now;
    strncpy(n->app_id, app_id, sizeof(n->app_id) - 1);
    strncpy(n->text, text, sizeof(n->text) - 1);
    s_head = (s_head + 1) % MC_NOTIFY_MAX;
    if (s_count < MC_NOTIFY_MAX) {
        s_count++;
    }
    mc_unlock(&s_lock);
    notify_listener();
    return MC_OK;
}

size_t mc_notify_list(mc_notification_t *out, size_t max)
{
    if (!out) {
        return 0;
    }
    mc_lock(&s_lock);
    size_t n = s_count < max ? s_count : max;
    for (size_t i = 0; i < n; i++) {
        out[i] = s_ring[(s_head + MC_NOTIFY_MAX - 1 - i) % MC_NOTIFY_MAX];
    }
    mc_unlock(&s_lock);
    return n;
}

size_t mc_notify_count(void)
{
    mc_lock(&s_lock);
    size_t n = s_count;
    mc_unlock(&s_lock);
    return n;
}

size_t mc_notify_unread(void)
{
    size_t unread = 0;
    mc_lock(&s_lock);
    for (size_t i = 0; i < s_count; i++) {
        unread += !s_ring[(s_head + MC_NOTIFY_MAX - 1 - i) % MC_NOTIFY_MAX].read;
    }
    mc_unlock(&s_lock);
    return unread;
}

void mc_notify_mark_all_read(void)
{
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_NOTIFY_MAX; i++) {
        s_ring[i].read = true;
    }
    mc_unlock(&s_lock);
    notify_listener();
}

void mc_notify_clear(void)
{
    mc_lock(&s_lock);
    memset(s_ring, 0, sizeof(s_ring));
    s_head = 0;
    s_count = 0;
    mc_unlock(&s_lock);
    notify_listener();
}

void mc_notify_set_listener(mc_notify_listener_t fn, void *ctx)
{
    mc_lock(&s_lock);
    s_listener = fn;
    s_listener_ctx = ctx;
    mc_unlock(&s_lock);
}
