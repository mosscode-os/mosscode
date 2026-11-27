/*
 * Gate app API (L4). Apps include only this header (plus mc_caps.h and
 * mc_base.h). Every call names the calling app and is checked against its
 * capabilities; a missing capability returns MC_ERR_DENIED and logs a line.
 */
#pragma once

#include "mc_base.h"
#include "mc_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Gate ABI version. os_min in a manifest refers to it. */
#define MC_GATE_ABI_MAJOR 0
#define MC_GATE_ABI_MINOR 1

typedef struct {
    const char *id;       /**< reverse DNS, e.g. "de.example.weather" */
    const char *name;     /**< display name */
    const char *version;  /**< semver */
    mc_caps_t caps;
    uint32_t psram_kib;   /**< PSRAM quota */
    uint32_t internal_kib;/**< internal SRAM quota, keep small */
    uint32_t stack_kib;   /**< stack of the app task */
} mc_app_manifest_t;

/** Opaque app context, created by the OS when it starts the app. */
typedef struct mc_app mc_app_t;

typedef enum {
    MC_GATE_MEM_INTERNAL = 0,
    MC_GATE_MEM_PSRAM = 1,
} mc_gate_mem_t;

/* Own key/value store of the app (no capability needed). Keys: 1..15 chars. */
mc_err_t mc_gate_kv_get(mc_app_t *app, const char *key, void *buf, size_t *len);
mc_err_t mc_gate_kv_set(mc_app_t *app, const char *key, const void *buf, size_t len);

/* Milliseconds since boot. */
mc_err_t mc_gate_time_now_ms(mc_app_t *app, int64_t *out);

/* Notification in the status bar. Needs NOTIFY. */
mc_err_t mc_gate_notify_post(mc_app_t *app, const char *text);

/* Full E-paper refresh (with flashing) to clear ghosting. Needs EPD_REFRESH;
 * normal refreshes are chosen by the OS. */
mc_err_t mc_gate_display_full_refresh(mc_app_t *app);

/* Memory within the quota from the manifest. NULL if the quota is used up. */
void *mc_gate_mem_alloc(mc_app_t *app, mc_gate_mem_t kind, size_t size);
void mc_gate_mem_free(mc_app_t *app, void *ptr);

#ifdef __cplusplus
}
#endif
