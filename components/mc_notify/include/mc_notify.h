/*
 * Notify service (L3): keeps the newest MC_NOTIFY_MAX notifications and the
 * number of unread ones. Background apps report through it instead of drawing.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_NOTIFY_MAX 16
#define MC_NOTIFY_TEXT_MAX 96 /* incl. NUL; longer texts are cut */

typedef struct {
    uint32_t id; /* increasing, starts at 1 */
    char app_id[MC_APP_ID_MAX];
    char text[MC_NOTIFY_TEXT_MAX];
    uint32_t time; /* seconds since 1970 when posted, 0 if the clock was not set */
    bool read;
} mc_notification_t;

/**
 * Called after every change (post, mark read, clear), from the task that made
 * it. Keep it short and do not take the UI lock in it; set a flag instead.
 */
typedef void (*mc_notify_listener_t)(void *ctx);

mc_err_t mc_notify_post(const char *app_id, const char *text);

/** Copies up to @p max notifications, newest first; returns how many. */
size_t mc_notify_list(mc_notification_t *out, size_t max);

size_t mc_notify_count(void);
size_t mc_notify_unread(void);
void mc_notify_mark_all_read(void);
void mc_notify_clear(void);

/** One listener (the shell); NULL removes it. */
void mc_notify_set_listener(mc_notify_listener_t fn, void *ctx);

#ifdef __cplusplus
}
#endif
