#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Counter: WebAssembly app from the SDK example (examples/counter). */
extern const mc_app_manifest_t app_counter_manifest;
extern const uint8_t app_counter_wasm[];
extern const size_t app_counter_wasm_size;

#ifdef __cplusplus
}
#endif
