#include "mc_frontlight.h"
#include "mc_lock.h"
#include "mc_settings.h"

#define OWNER "os.frontlight"

typedef struct {
    uint8_t on;
    uint8_t level;
} stored_t;

static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_frontlight_backend_t s_backend;
static stored_t s_state = {.on = 0, .level = 50};
static bool s_suspended;

static void apply(void)
{
    mc_lock(&s_lock);
    stored_t st = s_state;
    bool off = s_suspended;
    mc_frontlight_backend_t b = s_backend;
    mc_unlock(&s_lock);
    if (b.apply) {
        b.apply(b.ctx, st.on && !off ? st.level : 0);
    }
}

void mc_frontlight_suspend(bool suspend)
{
    mc_lock(&s_lock);
    s_suspended = suspend;
    mc_unlock(&s_lock);
    apply();
}

mc_err_t mc_frontlight_init(const mc_frontlight_backend_t *backend)
{
    stored_t st;
    size_t len = sizeof(st);
    bool loaded = mc_settings_get(OWNER, "state", &st, &len) == MC_OK && len == sizeof(st) && st.level >= 1 &&
                  st.level <= 100;
    mc_lock(&s_lock);
    if (backend) {
        s_backend = *backend;
    }
    if (loaded) {
        s_state = st;
    }
    mc_unlock(&s_lock);
    apply();
    return MC_OK;
}

mc_err_t mc_frontlight_set(bool on, int level)
{
    level = level < 1 ? 1 : level > 100 ? 100 : level;
    mc_lock(&s_lock);
    s_state.on = on;
    s_state.level = (uint8_t)level;
    stored_t st = s_state;
    mc_unlock(&s_lock);
    apply();
    mc_err_t err = mc_settings_set(OWNER, "state", &st, sizeof(st));
    return err == MC_ERR_INVALID_STATE ? MC_OK : err; /* no settings store: keep it in RAM */
}

void mc_frontlight_get(bool *on, int *level)
{
    mc_lock(&s_lock);
    if (on) {
        *on = s_state.on;
    }
    if (level) {
        *level = s_state.level;
    }
    mc_unlock(&s_lock);
}
