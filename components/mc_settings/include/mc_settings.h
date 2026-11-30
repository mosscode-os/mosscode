/*
 * Settings service (L3): small key/value blobs per owner (app id or OS part),
 * stored in NVS on the device and in memory on the host.
 *
 * Shipped legacy owners retain their namespace to preserve their NVS data.
 * New owners use a separate 56-bit namespace, with a stored full owner ID
 * checked on every access so hash collisions fail closed. NVS names are
 * limited to 15 characters. Untagged third-party legacy data cannot be
 * safely attributed from its 32-bit hash and is not migrated automatically.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_SETTINGS_KEY_MAX 15 /* NVS limit, without NUL */
#define MC_SETTINGS_NS_LEN 16  /* buffer size for a namespace incl. NUL */

mc_err_t mc_settings_init(void);

/**
 * Reads a value. With @p buf NULL, only the length is stored in @p len.
 * If @p buf is too small, @p len receives the needed size and
 * MC_ERR_BUF_TOO_SMALL is returned.
 */
mc_err_t mc_settings_get(const char *owner, const char *key, void *buf, size_t *len);
mc_err_t mc_settings_set(const char *owner, const char *key, const void *buf, size_t len);
mc_err_t mc_settings_erase(const char *owner, const char *key);

/** Erases every value of @p owner (e.g. when an app is uninstalled). MC_OK if there was none. */
mc_err_t mc_settings_erase_owner(const char *owner);

/** NVS namespace used for @p owner. */
void mc_settings_namespace(const char *owner, char out[MC_SETTINGS_NS_LEN]);

#ifdef __cplusplus
}
#endif
