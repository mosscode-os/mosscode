#include <stdio.h>
#include <string.h>

#include "mc_mutex.h"
#include "mc_settings.h"
#include "mc_settings_port.h"

#define OWNER_KEY "_mc_owner"

static bool s_ready;
static mc_mutex_t s_mutex;

/* Untagged legacy namespaces do not identify their owner. Only these shipped
 * owners have an unambiguous, preassigned legacy namespace. Never infer the
 * owner of an arbitrary app's legacy namespace from its hash. */
static bool legacy_owner(const char *owner)
{
    static const char *const owners[] = {
        "os.mesh", "os.boot", "os.alarm", "os.pkg", "os.radio", "os.frontlight", "os.power", "os.crash",
        "os.mosscode.store", "os.mosscode.settings", "os.mosscode.notes", "os.mosscode.clock", "os.mosscode.hello",
        "os.mosscode.meshcore", "org.mosscode.counter", "org.mosscode.reader", "org.mosscode.radiolog",
        "org.mosscode.namebadge",
    };
    for (size_t i = 0; i < sizeof(owners) / sizeof(owners[0]); i++) {
        if (strcmp(owner, owners[i]) == 0) return true;
    }
    return false;
}

static bool key_valid(const char *key)
{
    if (!key) return false;
    size_t n = strlen(key);
    return n > 0 && n <= MC_SETTINGS_KEY_MAX && strcmp(key, OWNER_KEY) != 0;
}

void mc_settings_namespace(const char *owner, char out[MC_SETTINGS_NS_LEN])
{
    if (legacy_owner(owner)) {
        snprintf(out, MC_SETTINGS_NS_LEN, "m%08x", (unsigned)mc_hash_fnv1a(owner));
    } else {
        uint64_t h = UINT64_C(14695981039346656037);
        for (const unsigned char *p = (const unsigned char *)owner; *p; p++) {
            h = (h ^ *p) * UINT64_C(1099511628211);
        }
        /* 56 bits fit NVS's 15-character limit with the new-format prefix. */
        snprintf(out, MC_SETTINGS_NS_LEN, "n%014llx", (unsigned long long)(h & UINT64_C(0x00ffffffffffffff)));
    }
}

mc_err_t mc_settings_init(void)
{
    if (s_ready) return MC_OK;
    mc_err_t err = mc_settings_port_init();
    if (err == MC_OK) {
        mc_mutex_init(&s_mutex);
        s_ready = true;
    }
    return err;
}

/* Caller holds s_mutex. The stored full ID, not the truncated hash, decides
 * ownership. Never adopt an untagged namespace of the new format on read. */
static mc_err_t owner_check(const char *owner, const char *ns, bool create)
{
    char stored[MC_APP_ID_MAX];
    size_t len = sizeof(stored);
    mc_err_t err = mc_settings_port_get(ns, OWNER_KEY, stored, &len);
    if (err == MC_ERR_NOT_FOUND) {
        if (!create && !legacy_owner(owner)) return MC_ERR_NOT_FOUND;
        return mc_settings_port_set(ns, OWNER_KEY, owner, strlen(owner) + 1);
    }
    if (err != MC_OK) return err;
    size_t need = strlen(owner) + 1;
    return len == need && memcmp(stored, owner, need) == 0 ? MC_OK : MC_ERR_DENIED;
}

mc_err_t mc_settings_get(const char *owner, const char *key, void *buf, size_t *len)
{
    if (!mc_app_id_valid(owner) || !key_valid(key) || !len) return MC_ERR_INVALID_ARG;
    if (!s_ready) return MC_ERR_INVALID_STATE;
    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace(owner, ns);
    mc_mutex_lock(&s_mutex);
    mc_err_t err = owner_check(owner, ns, false);
    if (err == MC_OK) err = mc_settings_port_get(ns, key, buf, len);
    mc_mutex_unlock(&s_mutex);
    return err;
}

mc_err_t mc_settings_set(const char *owner, const char *key, const void *buf, size_t len)
{
    if (!mc_app_id_valid(owner) || !key_valid(key) || !buf || !len) return MC_ERR_INVALID_ARG;
    if (!s_ready) return MC_ERR_INVALID_STATE;
    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace(owner, ns);
    mc_mutex_lock(&s_mutex);
    mc_err_t err = owner_check(owner, ns, true);
    if (err == MC_OK) err = mc_settings_port_set(ns, key, buf, len);
    mc_mutex_unlock(&s_mutex);
    return err;
}

mc_err_t mc_settings_erase(const char *owner, const char *key)
{
    if (!mc_app_id_valid(owner) || !key_valid(key)) return MC_ERR_INVALID_ARG;
    if (!s_ready) return MC_ERR_INVALID_STATE;
    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace(owner, ns);
    mc_mutex_lock(&s_mutex);
    mc_err_t err = owner_check(owner, ns, false);
    if (err == MC_OK) err = mc_settings_port_erase(ns, key);
    mc_mutex_unlock(&s_mutex);
    return err;
}

mc_err_t mc_settings_erase_owner(const char *owner)
{
    if (!mc_app_id_valid(owner)) return MC_ERR_INVALID_ARG;
    if (!s_ready) return MC_ERR_INVALID_STATE;
    char ns[MC_SETTINGS_NS_LEN];
    mc_settings_namespace(owner, ns);
    mc_mutex_lock(&s_mutex);
    mc_err_t err = owner_check(owner, ns, false);
    if (err == MC_ERR_NOT_FOUND) err = MC_OK;
    else if (err == MC_OK) err = mc_settings_port_erase_all(ns);
    mc_mutex_unlock(&s_mutex);
    return err;
}
