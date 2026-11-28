/*
 * Frontlight service (L3): on/off and brightness 1..100 %, stored in the
 * settings, applied through a backend plugged in at boot (LED driver from
 * wave 1, tint in the simulator). Without a backend the values are kept anyway.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *ctx;
    /** Light output 0 (off) .. 100 %. */
    void (*apply)(void *ctx, int level);
} mc_frontlight_backend_t;

/** Loads the stored state and applies it. @p backend may be NULL. */
mc_err_t mc_frontlight_init(const mc_frontlight_backend_t *backend);

/** Switches the light; @p level 1..100 (other values are clamped). Stored. */
mc_err_t mc_frontlight_set(bool on, int level);
void mc_frontlight_get(bool *on, int *level);

/** Switches the light off while the device sleeps, without changing the stored state. */
void mc_frontlight_suspend(bool suspend);

#ifdef __cplusplus
}
#endif
