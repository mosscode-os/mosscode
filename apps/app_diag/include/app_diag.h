#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const mc_app_manifest_t app_diag_manifest;

/** Device test: checks display, touch, clock, battery, microSD, radio,
 *  frontlight and buzzer; optional battery log to the card. */
mc_err_t app_diag_main(mc_app_t *app);

#ifdef __cplusplus
}
#endif
