/*
 * WebAssembly app host (L5). A WASM app is a module that exports
 * "int32_t app_main(void)" and imports the functions of the SDK header
 * mosscode.h from the module "env". The host maps them to the gate, so the
 * capabilities of the app's manifest apply, and checks every pointer the app
 * passes against the app's linear memory.
 */
#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_WASM_MAX_APPS 32

/**
 * Fills @p buf with the @p size module bytes of app @p app_id (e.g. from the
 * SD card) and checks them; anything but MC_OK refuses the start.
 */
typedef mc_err_t (*mc_wasm_load_t)(const char *app_id, void *buf, size_t size);

typedef struct {
    const mc_app_manifest_t *manifest; /* psram_kib must cover module and linear memory */
    const uint8_t *module;             /* .wasm bytes that stay valid, or NULL to use load */
    size_t module_size;
    mc_wasm_load_t load;               /* used when module is NULL */
} mc_wasm_app_t;

/** Starts the runtime. Call once before registering apps. */
mc_err_t mc_wasm_init(void);

/** Makes a module known under the id of its manifest. */
mc_err_t mc_wasm_register(const mc_wasm_app_t *app);

/** Forgets a module. MC_ERR_INVALID_STATE while it runs. */
mc_err_t mc_wasm_unregister(const char *app_id);

/**
 * Main function for the shell: loads the module of the app's id, runs its
 * app_main in the calling task and cleans up. Returns MC_ERR_CRASHED if the
 * app trapped (e.g. bad memory access) or was terminated.
 */
mc_err_t mc_wasm_app_main(mc_app_t *app);

/**
 * Stops a running app by force. It ends at its next call into the OS (an app
 * waiting for events must be woken up). A loop without OS calls is not
 * interrupted yet.
 */
mc_err_t mc_wasm_terminate(const char *app_id);

#ifdef __cplusplus
}
#endif
