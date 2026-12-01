/*
 * Power service (L3): standby after inactivity, and the battery.
 *
 * Every touch counts as activity (the display service reports it). After
 * the idle timeout (stored, default 2 minutes, 0 = never) the power task
 * tells the listener (the shell shows the standby screen), switches the
 * frontlight off and lets the board sleep until the user wakes the device
 * (touch or key). The E-paper keeps its picture without power. While the
 * device sleeps, every task stands still, background apps too.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_POWER_DEFAULT_IDLE_S 120

typedef struct {
    void *ctx;
    /** Sleeps until the user wakes the device or @p max_ms passed (UINT32_MAX:
     *  no limit). Returns true if the user woke it. NULL: the device never sleeps. */
    bool (*sleep)(void *ctx, uint32_t max_ms);
    /** Battery voltage in millivolts, < 0 if unknown. */
    int (*battery_mv)(void *ctx);
    /** 1 charging, 0 not, < 0 unknown. */
    int (*charging)(void *ctx);
    /** Switches the device off. Returns only if that failed, or while USB
     *  keeps it powered. NULL: the device cannot switch itself off. */
    void (*power_off)(void *ctx);
    /** True while one of the device's keys is held. NULL: no keys. A short
     *  press sends the device to standby, holding one for MC_POWER_KEY_OFF_MS
     *  switches it off (a picture on the E-paper, e.g. a badge, stays). */
    bool (*key_down)(void *ctx);
} mc_power_backend_t;

#define MC_POWER_KEY_OFF_MS 2000

typedef struct {
    int percent; /* 0..100, -1 if unknown */
    int mv;      /* -1 if unknown */
    int charging; /* 1, 0, or -1 if unknown */
} mc_power_battery_t;

/** Called by the power task before the device sleeps (true) and after it woke (false). */
typedef void (*mc_power_listener_t)(void *ctx, bool sleeping);

/** Called before the device switches off (true; the picture stays on the
 *  E-paper) and, if it stayed on, afterwards (false). */
typedef void (*mc_power_off_listener_t)(void *ctx, bool off);

/** Plugs in the backend (may be NULL), loads the timeout and starts the power task. */
mc_err_t mc_power_init(const mc_power_backend_t *backend);

void mc_power_set_listener(mc_power_listener_t listener, void *ctx);
void mc_power_set_off_listener(mc_power_off_listener_t listener, void *ctx);

/** The user did something (touch, key): restarts the idle time. Any thread. */
void mc_power_activity(void);

uint32_t mc_power_idle_timeout_s(void);
/** 0 = never sleep. Stored. */
mc_err_t mc_power_set_idle_timeout_s(uint32_t seconds);

/** Asks the power task to sleep now (power key, settings). */
mc_err_t mc_power_sleep_now(void);

bool mc_power_sleeping(void);

/** Switches the device off (settings). The off listener shows it on the
 *  screen first. MC_ERR_NOT_SUPPORTED without a way to switch off;
 *  MC_ERR_INVALID_STATE if the device is still on a few seconds later (USB
 *  power keeps it running). */
mc_err_t mc_power_off(void);

mc_err_t mc_power_battery(mc_power_battery_t *out);

/** Charge of a Li-ion cell from its resting voltage, 0..100. */
int mc_power_percent_from_mv(int mv);

#ifdef __cplusplus
}
#endif
