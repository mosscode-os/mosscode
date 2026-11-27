#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const mc_app_manifest_t app_hello_manifest;

/** Counts its starts in its own store and posts a greeting. */
mc_err_t app_hello_main(mc_app_t *app);

#ifdef __cplusplus
}
#endif
