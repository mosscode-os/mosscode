#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const mc_app_manifest_t app_settings_manifest;
mc_err_t app_settings_main(mc_app_t *app);

#ifdef __cplusplus
}
#endif
