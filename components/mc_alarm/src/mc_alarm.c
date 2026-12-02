#include <stdio.h>
#include <string.h>
#include <time.h>

#include "mc_alarm.h"
#include "alarm_texts.h"
#include "mc_lang.h"
#include "mc_clock.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_notify.h"
#include "mc_settings.h"
#include "mc_tasks.h"

static const char *TAG = "mc_alarm";
static const char *OWNER = "os.alarm";

#define POLL_MS 500

static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_alarm_t s_alarms[MC_ALARM_MAX];
static int64_t s_fired_at[MC_ALARM_MAX]; /* uptime of the last ring, so a minute rings once */
static int64_t s_timer_end;              /* uptime ms, 0 = no timer */
static int64_t s_snooze_end;             /* uptime ms, 0 = nothing snoozed */
static char s_ring_text[48];             /* what rings (again after snoozing) */
static bool s_ringing;
static bool s_ring_pending; /* due event claimed, callbacks not yet run */
static int64_t s_ring_until;
static mc_alarm_backend_t s_backend;
static mc_alarm_listener_t s_listener;
static void *s_listener_ctx;
static char s_owner[MC_APP_ID_MAX] = "os.alarm";
static bool s_ready;

/* Days an alarm rings on; once (no day) means the next occurrence, any day. */
static uint8_t days_of(const mc_alarm_t *a)
{
    return (a->days & MC_ALARM_DAILY) ? (a->days & MC_ALARM_DAILY) : MC_ALARM_DAILY;
}

uint32_t mc_alarm_ms_until(const mc_datetime_t *now, const mc_alarm_t *a)
{
    if (!now || !a || !a->used || !a->on) {
        return UINT32_MAX;
    }
    uint8_t days = days_of(a);
    int now_min = now->hour * 60 + now->minute;
    int at_min = a->hour * 60 + a->minute;
    for (int d = 0; d <= 7; d++) {
        int day = (now->weekday + d) % 7;
        int minutes = d * 1440 + at_min - now_min;
        if (!(days & (1 << day)) || minutes < 0 || (minutes == 0 && d == 0 && now->second > 0)) {
            continue;
        }
        int64_t ms = (int64_t)minutes * 60000 - (int64_t)now->second * 1000;
        return ms < 0 ? 0 : (uint32_t)ms;
    }
    return UINT32_MAX;
}

uint32_t mc_alarm_ms_until_epoch(uint32_t epoch, const mc_alarm_t *a)
{
    if (!a || !a->used || !a->on) {
        return UINT32_MAX;
    }
    uint8_t days = days_of(a);
    time_t now = (time_t)epoch;
    struct tm today;
    if (!localtime_r(&now, &today)) {
        return UINT32_MAX;
    }
    uint32_t best = UINT32_MAX;
    for (int d = 0; d <= 7; d++) {
        /* Noon exists even on a DST transition day. Normalize the date first. */
        struct tm day = today;
        day.tm_mday += d;
        day.tm_hour = 12;
        day.tm_min = day.tm_sec = 0;
        day.tm_isdst = -1;
        if (mktime(&day) == (time_t)-1 || !(days & (1 << ((day.tm_wday + 6) % 7)))) {
            continue;
        }
        /* Check both occurrences of a repeated autumn hour. Reject normalized
         * times in the nonexistent spring hour instead of ringing at 03:xx. */
        for (int dst = 0; dst <= 1; dst++) {
            struct tm candidate = day;
            candidate.tm_hour = a->hour;
            candidate.tm_min = a->minute;
            candidate.tm_sec = 0;
            candidate.tm_isdst = dst;
            time_t at = mktime(&candidate);
            if (at == (time_t)-1 || candidate.tm_year != day.tm_year || candidate.tm_mon != day.tm_mon ||
                candidate.tm_mday != day.tm_mday || candidate.tm_hour != a->hour || candidate.tm_min != a->minute ||
                at < now) {
                continue;
            }
            uint64_t ms = (uint64_t)(at - now) * 1000u;
            if (ms < best) {
                best = (uint32_t)ms;
            }
        }
    }
    return best;
}

static void save_locked(mc_alarm_t copy[MC_ALARM_MAX])
{
    memcpy(copy, s_alarms, sizeof(s_alarms));
}

mc_err_t mc_alarm_get(int index, mc_alarm_t *out)
{
    if (index < 0 || index >= MC_ALARM_MAX || !out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_lock(&s_lock);
    *out = s_alarms[index];
    mc_unlock(&s_lock);
    return MC_OK;
}

mc_err_t mc_alarm_set(int index, const mc_alarm_t *a)
{
    if (index < 0 || index >= MC_ALARM_MAX || !a || (a->used && (a->hour > 23 || a->minute > 59))) {
        return MC_ERR_INVALID_ARG;
    }
    mc_alarm_t copy[MC_ALARM_MAX];
    mc_lock(&s_lock);
    s_alarms[index] = *a;
    if (!a->used) {
        memset(&s_alarms[index], 0, sizeof(s_alarms[index]));
    }
    s_fired_at[index] = 0;
    save_locked(copy);
    mc_unlock(&s_lock);
    mc_err_t err = mc_settings_set(OWNER, "list", copy, sizeof(copy));
    return err == MC_ERR_INVALID_STATE ? MC_OK : err;
}

mc_err_t mc_alarm_timer_start(uint32_t seconds)
{
    if (seconds == 0 || seconds > 24 * 3600) {
        return MC_ERR_INVALID_ARG;
    }
    int64_t end = mc_clock_uptime_ms() + (int64_t)seconds * 1000;
    mc_lock(&s_lock);
    s_timer_end = end;
    mc_unlock(&s_lock);
    return MC_OK;
}

void mc_alarm_timer_stop(void)
{
    mc_lock(&s_lock);
    s_timer_end = 0;
    mc_unlock(&s_lock);
}

uint32_t mc_alarm_timer_left_s(void)
{
    int64_t now = mc_clock_uptime_ms();
    mc_lock(&s_lock);
    int64_t end = s_timer_end;
    mc_unlock(&s_lock);
    return end && end > now ? (uint32_t)((end - now + 999) / 1000) : 0;
}

uint32_t mc_alarm_ms_until_next(void)
{
    uint32_t epoch;
    bool have_time = mc_clock_epoch(&epoch) == MC_OK;
    int64_t up = mc_clock_uptime_ms();
    uint32_t best = UINT32_MAX;
    mc_lock(&s_lock);
    if (s_ringing || s_ring_pending) {
        best = 0;
    }
    for (int i = 0; have_time && i < MC_ALARM_MAX; i++) {
        uint32_t ms = mc_alarm_ms_until_epoch(epoch, &s_alarms[i]);
        if (ms < best) {
            best = ms;
        }
    }
    int64_t ends[2] = {s_timer_end, s_snooze_end};
    for (int i = 0; i < 2; i++) {
        if (!ends[i]) {
            continue;
        }
        int64_t left = ends[i] - up;
        uint32_t ms = left <= 0 ? 0 : left > UINT32_MAX - 1 ? UINT32_MAX - 1 : (uint32_t)left;
        if (ms < best) {
            best = ms;
        }
    }
    mc_unlock(&s_lock);
    return best;
}

void mc_alarm_set_listener(mc_alarm_listener_t listener, void *ctx)
{
    mc_lock(&s_lock);
    s_listener = listener;
    s_listener_ctx = ctx;
    mc_unlock(&s_lock);
}

static void ring(const char *text, int64_t up)
{
    mc_lock(&s_lock);
    bool was = s_ringing;
    s_ringing = true;
    s_ring_pending = false;
    s_ring_until = up + MC_ALARM_RING_S * 1000;
    mc_text_copy(s_ring_text, sizeof(s_ring_text), text);
    mc_alarm_backend_t b = s_backend;
    mc_alarm_listener_t l = s_listener;
    void *ctx = s_listener_ctx;
    char owner[MC_APP_ID_MAX];
    memcpy(owner, s_owner, sizeof(owner));
    mc_unlock(&s_lock);
    MC_LOGI(TAG, "%s", text);
    mc_notify_post(owner, text);
    if (!was && b.ring) {
        b.ring(b.ctx, true);
    }
    if (l) {
        l(ctx, text);
    }
}

void mc_alarm_dismiss(void)
{
    mc_lock(&s_lock);
    bool was = s_ringing;
    s_ringing = false;
    mc_alarm_backend_t b = s_backend;
    mc_alarm_listener_t l = s_listener;
    void *ctx = s_listener_ctx;
    mc_unlock(&s_lock);
    if (!was) {
        return;
    }
    if (b.ring) {
        b.ring(b.ctx, false);
    }
    if (l) {
        l(ctx, NULL);
    }
}

bool mc_alarm_snooze(void)
{
    int64_t up = mc_clock_uptime_ms();
    mc_lock(&s_lock);
    bool ringing = s_ringing;
    if (ringing) {
        s_snooze_end = up + MC_ALARM_SNOOZE_MIN * 60000LL;
    }
    mc_unlock(&s_lock);
    if (ringing) {
        mc_alarm_dismiss();
    }
    return ringing;
}

uint32_t mc_alarm_snooze_left_s(void)
{
    int64_t now = mc_clock_uptime_ms();
    mc_lock(&s_lock);
    int64_t end = s_snooze_end;
    mc_unlock(&s_lock);
    return end && end > now ? (uint32_t)((end - now + 999) / 1000) : 0;
}

bool mc_alarm_ringing(void)
{
    mc_lock(&s_lock);
    bool r = s_ringing || s_ring_pending;
    mc_unlock(&s_lock);
    return r;
}

bool mc_alarm_poll_at(const mc_datetime_t *now, int64_t up)
{
    char text[48] = "";
    bool save = false;
    mc_alarm_t copy[MC_ALARM_MAX];
    mc_lock(&s_lock);
    bool stop = s_ringing && up >= s_ring_until;
    if (s_timer_end && up >= s_timer_end) {
        s_timer_end = 0;
        mc_text_copy(text, sizeof(text), mc_lang_text(&alarm_texts, T_TIMER_DONE));
    }
    if (!text[0] && s_snooze_end && up >= s_snooze_end) {
        s_snooze_end = 0;
        mc_text_copy(text, sizeof(text), s_ring_text);
    }
    for (int i = 0; now && !text[0] && i < MC_ALARM_MAX; i++) {
        mc_alarm_t *a = &s_alarms[i];
        bool due = a->used && a->on && (days_of(a) & (1 << (now->weekday % 7))) && a->hour == now->hour &&
                   a->minute == now->minute;
        if (due && (!s_fired_at[i] || up - s_fired_at[i] > 61000)) {
            s_fired_at[i] = up;
            char at[8];
            snprintf(at, sizeof(at), "%02d:%02d", a->hour % 24, a->minute % 60);
            mc_text_fmt(text, sizeof(text), mc_lang_text(&alarm_texts, T_ALARM), at);
            if (!(a->days & MC_ALARM_DAILY)) {
                a->on = false; /* once: done */
                save = true;
                save_locked(copy);
            }
        }
    }
    if (text[0]) {
        s_ring_pending = true;
    }
    mc_unlock(&s_lock);
    if (save) {
        mc_settings_set(OWNER, "list", copy, sizeof(copy));
    }
    if (text[0]) {
        ring(text, up);
        return true;
    }
    if (stop) {
        mc_alarm_dismiss(); /* rang long enough */
    }
    return false;
}

bool mc_alarm_poll(void)
{
    mc_datetime_t now;
    bool have_time = mc_clock_now(&now) == MC_OK;
    return mc_alarm_poll_at(have_time ? &now : NULL, mc_clock_uptime_ms());
}

static void alarm_task(void *arg)
{
    (void)arg;
    for (;;) {
        mc_tasks_sleep_ms(POLL_MS);
        mc_alarm_poll();
    }
}

mc_err_t mc_alarm_init(const mc_alarm_backend_t *backend, const char *owner_app)
{
    if (s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_alarm_t stored[MC_ALARM_MAX];
    size_t len = sizeof(stored);
    bool loaded = mc_settings_get(OWNER, "list", stored, &len) == MC_OK && len == sizeof(stored);
    mc_lock(&s_lock);
    if (backend) {
        s_backend = *backend;
    }
    if (owner_app && mc_app_id_valid(owner_app)) {
        snprintf(s_owner, sizeof(s_owner), "%s", owner_app);
    }
    for (int i = 0; loaded && i < MC_ALARM_MAX; i++) {
        if (stored[i].used && stored[i].hour <= 23 && stored[i].minute <= 59) {
            s_alarms[i] = stored[i];
        }
    }
    s_ready = true;
    mc_unlock(&s_lock);
    mc_task_params_t p = {.owner = "os", .name = "alarm", .fn = alarm_task, .stack_bytes = 4096, .priority = 3};
    return mc_tasks_start(&p);
}
