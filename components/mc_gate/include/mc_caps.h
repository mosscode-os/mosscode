/*
 * Capabilities: what an app may do. Declared in the manifest, checked by the
 * gate on every call. For built-in C apps this is an audit and error guard,
 * not a security boundary; only WASM apps are really isolated.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t mc_caps_t;

#define MC_CAP_LORA_TX     (1u << 0)
#define MC_CAP_LORA_RX     (1u << 1)
#define MC_CAP_NFC         (1u << 2)
#define MC_CAP_NET         (1u << 3)
#define MC_CAP_BT          (1u << 4)
#define MC_CAP_SD          (1u << 5)
#define MC_CAP_SECRETS     (1u << 6)
#define MC_CAP_NOTIFY      (1u << 7)
#define MC_CAP_BACKGROUND  (1u << 8)
#define MC_CAP_SENSORS     (1u << 9)  /**< IMU, RTC */
#define MC_CAP_AUDIO       (1u << 10) /**< microphone, buzzer */
#define MC_CAP_FRONTLIGHT  (1u << 11)
#define MC_CAP_EPD_REFRESH (1u << 12) /**< may trigger a full refresh */
#define MC_CAP_CANVAS      (1u << 13) /**< own pixel buffer instead of widget tree */
#define MC_CAP_SYSTEM      (1u << 14)
#define MC_CAP_INSTALL     (1u << 15) /**< install, update and remove apps (store) */
#define MC_CAP_COUNT       16
#define MC_CAP_ALL         ((1u << MC_CAP_COUNT) - 1u)

/** Name of a single capability bit, e.g. "NOTIFY". NULL if not exactly one known bit. */
const char *mc_cap_name(mc_caps_t cap);

/** Looks up a capability by name. MC_ERR_NOT_FOUND for unknown names. */
mc_err_t mc_cap_from_name(const char *name, mc_caps_t *out);

/**
 * Parses a manifest "caps" list. "PSRAM=<KiB>" sets @p psram_kib (may be NULL
 * if the list must not contain it). Fails on unknown or malformed entries.
 */
mc_err_t mc_caps_parse(const char *const *names, size_t count, mc_caps_t *caps, uint32_t *psram_kib);

/** Writes "NET,NOTIFY" style text; returns the length snprintf would need. */
size_t mc_caps_format(mc_caps_t caps, char *buf, size_t len);

#ifdef __cplusplus
}
#endif
