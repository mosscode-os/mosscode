#include <stdio.h>
#include <string.h>

#include "mc_settings.h"
#include "mc_settings_port.h"

static bool s_ready;

static bool key_valid(const char *key)
{
    if (!key) {
        return false;
    }
    size_t n = strlen(key);
    return n > 0 && n <= MC_SETTINGS_KEY_MAX;
}

void mc_settings_namespace(const char *owner, char out[MC_SETTINGS_NS_LEN])
{
    snprintf(out, MC_SETTINGS_NS_LEN, "m%08x", (unsigned)mc_hash_fnv1a(owner));
}

mc_err_t mc_settings_init(void)
{
    if (s_ready) {
        return MC_OK;
    }
    mc_err_t err = mc_settings_port_init();
    s_ready = err == MC_OK;
    return err;
}

mc_err_t mc_settings_get(const char *owner, const char *key, void *buf, size_t *len)
{
    if (!mc_app_id_valid(owner) || !key_valid(key) || !len) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace(owner, ns);
    return mc_settings_port_get(ns, key, buf, len);
}

mc_err_t mc_settings_set(const char *owner, const char *key, const void *buf, size_t len)
{
    if (!mc_app_id_valid(owner) || !key_valid(key) || !buf || len == 0) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace(owner, ns);
    return mc_settings_port_set(ns, key, buf, len);
}

mc_err_t mc_settings_erase(const char *owner, const char *key)
{
    if (!mc_app_id_valid(owner) || !key_valid(key)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace(owner, ns);
    return mc_settings_port_erase(ns, key);
}

mc_err_t mc_settings_erase_owner(const char *owner)
{
    if (!mc_app_id_valid(owner)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace(owner, ns);
    return mc_settings_port_erase_all(ns);
}
