#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const mc_app_manifest_t app_store_manifest;
mc_err_t app_store_main(mc_app_t *app);

#ifdef __cplusplus
}
#endif
