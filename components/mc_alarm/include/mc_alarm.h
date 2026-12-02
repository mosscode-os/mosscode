/*
 * Alarm service (L3): alarms by local time (on chosen weekdays or once) and
 * one countdown timer. When one is due it rings: the listener (the shell)
 * shows it, the backend (buzzer) sounds, a notification stays. Ringing stops
 * when dismissed or after MC_ALARM_RING_S seconds; snoozing rings again after
 * MC_ALARM_SNOOZE_MIN minutes. The power service asks how long it may sleep
 * and wakes the device for a due alarm.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_ALARM_MAX 4
#define MC_ALARM_RING_S 60
#define MC_ALARM_DAILY 0x7F /* days: bit 0 = Monday .. bit 6 = Sunday */
#define MC_ALARM_ONCE 0     /* no day: rings at the next occurrence, then switches itself off */
#define MC_ALARM_SNOOZE_MIN 10

typedef struct {
    bool used;
    bool on;
    uint8_t hour;
    uint8_t minute;
    uint8_t days;
} mc_alarm_t;

typedef struct {
    void *ctx;
    /** Starts (true) or stops (false) the ringing sound. */
    void (*ring)(void *ctx, bool on);
} mc_alarm_backend_t;

/** Ringing starts (@p text, e.g. "Wecker 07:30") or stops (NULL). */
typedef void (*mc_alarm_listener_t)(void *ctx, const char *text);

/**
 * Loads the alarms and starts the alarm task. Notifications appear in the
 * name of @p owner_app (the clock app). @p backend may be NULL.
 */
mc_err_t mc_alarm_init(const mc_alarm_backend_t *backend, const char *owner_app);

void mc_alarm_set_listener(mc_alarm_listener_t listener, void *ctx);

mc_err_t mc_alarm_get(int index, mc_alarm_t *out);
/** Stores alarm @p index (0..MC_ALARM_MAX-1); used = false deletes it. */
mc_err_t mc_alarm_set(int index, const mc_alarm_t *alarm);

/** Starts the countdown (replaces a running one); 1 s .. 24 h. */
mc_err_t mc_alarm_timer_start(uint32_t seconds);
void mc_alarm_timer_stop(void);
/** Seconds left, 0 if no timer runs. */
uint32_t mc_alarm_timer_left_s(void);

/** Milliseconds until the next alarm or the timer is due; UINT32_MAX if none. */
uint32_t mc_alarm_ms_until_next(void);

/** Fires what is due (also called by the power service after a timer wake-up). True if it rings. */
bool mc_alarm_poll(void);

/* The same with a given local time (NULL: not set) and uptime, for tests. */
bool mc_alarm_poll_at(const mc_datetime_t *now, int64_t uptime_ms);
/** Milliseconds from @p now to the next ring of @p alarm; UINT32_MAX if never. */
uint32_t mc_alarm_ms_until(const mc_datetime_t *now, const mc_alarm_t *alarm);
/** Next occurrence after UTC epoch, accounting for local daylight saving time.
 * Nonexistent local times on spring transition days are skipped. */
uint32_t mc_alarm_ms_until_epoch(uint32_t epoch, const mc_alarm_t *alarm);

bool mc_alarm_ringing(void);
void mc_alarm_dismiss(void);
/** Stops the ringing; it rings again with the same text in MC_ALARM_SNOOZE_MIN
 * minutes. False if nothing rings. */
bool mc_alarm_snooze(void);
/** Seconds until a snoozed ring comes back, 0 if none. */
uint32_t mc_alarm_snooze_left_s(void);

#ifdef __cplusplus
}
#endif
