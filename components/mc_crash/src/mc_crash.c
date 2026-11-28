#include <stdio.h>

#include "mc_crash.h"
#include "mc_lock.h"
#include "mc_settings.h"

#define OWNER "os.crash"

typedef struct {
    uint32_t boot[2]; /* boots of the last two crashes, newest first, 0 = none */
} history_t;

static mc_lock_t s_lock = MC_LOCK_INIT;
static uint32_t s_boot;

/* Settings keys are at most 15 characters: "a" + hash of the app id. */
static void key_for(const char *app_id, char key[16])
{
    snprintf(key, 16, "a%08x", (unsigned)mc_hash_fnv1a(app_id));
}

static history_t load(const char *app_id)
{
    history_t h = {{0, 0}};
    char key[16];
    key_for(app_id, key);
    size_t len = sizeof(h);
    if (mc_settings_get(OWNER, key, &h, &len) != MC_OK || len != sizeof(h)) {
        h = (history_t){{0, 0}};
    }
    return h;
}

mc_err_t mc_crash_boot(void)
{
    uint32_t n = 0;
    size_t len = sizeof(n);
    if (mc_settings_get(OWNER, "boots", &n, &len) != MC_OK || len != sizeof(n)) {
        n = 0;
    }
    n++;
    mc_lock(&s_lock);
    s_boot = n;
    mc_unlock(&s_lock);
    return mc_settings_set(OWNER, "boots", &n, sizeof(n));
}

uint32_t mc_crash_boot_number(void)
{
    mc_lock(&s_lock);
    uint32_t b = s_boot;
    mc_unlock(&s_lock);
    return b;
}

mc_err_t mc_crash_record(const char *app_id)
{
    if (!mc_app_id_valid(app_id)) {
        return MC_ERR_INVALID_ARG;
    }
    history_t h = load(app_id);
    h.boot[1] = h.boot[0];
    h.boot[0] = mc_crash_boot_number();
    char key[16];
    key_for(app_id, key);
    return mc_settings_set(OWNER, key, &h, sizeof(h));
}

bool mc_crash_safe_mode(const char *app_id)
{
    if (!mc_app_id_valid(app_id)) {
        return false;
    }
    history_t h = load(app_id);
    uint32_t boot = mc_crash_boot_number();
    uint32_t oldest = h.boot[MC_CRASH_SAFE_CRASHES - 1];
    return oldest != 0 && boot >= oldest && boot - oldest < MC_CRASH_SAFE_BOOTS;
}

mc_err_t mc_crash_clear(const char *app_id)
{
    if (!mc_app_id_valid(app_id)) {
        return MC_ERR_INVALID_ARG;
    }
    char key[16];
    key_for(app_id, key);
    mc_err_t err = mc_settings_erase(OWNER, key);
    return err == MC_ERR_NOT_FOUND ? MC_OK : err;
}
