#include "mc_power.h"

#include "mc_alarm.h"
#include "mc_clock.h"
#include "mc_frontlight.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_settings.h"
#include "mc_tasks.h"

static const char *TAG = "mc_power";
static const char *OWNER = "os.power";

#define POLL_MS 200
#define KEY_POLL_MS 50 /* with keys: a short press must not fall between two looks */

static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_power_backend_t s_backend;
static mc_power_listener_t s_listener;
static void *s_listener_ctx;
static mc_power_off_listener_t s_off_listener;
static void *s_off_ctx;
static int64_t s_last_activity;
static uint32_t s_idle_s = MC_POWER_DEFAULT_IDLE_S;
static bool s_sleep_req;
static bool s_sleeping;
static bool s_ready;

int mc_power_percent_from_mv(int mv)
{
    /* Resting voltage of a Li-ion cell against its charge (typical curve). */
    static const struct {
        int mv, pct;
    } curve[] = {{3300, 0}, {3600, 5}, {3700, 15}, {3750, 25}, {3800, 40},
                 {3850, 50}, {3900, 60}, {3950, 70}, {4000, 78}, {4100, 90}, {4200, 100}};
    const int n = sizeof(curve) / sizeof(curve[0]);
    if (mv <= curve[0].mv) {
        return 0;
    }
    for (int i = 1; i < n; i++) {
        if (mv <= curve[i].mv) {
            int span = curve[i].mv - curve[i - 1].mv;
            return curve[i - 1].pct + (mv - curve[i - 1].mv) * (curve[i].pct - curve[i - 1].pct) / span;
        }
    }
    return 100;
}

void mc_power_activity(void)
{
    int64_t now = mc_clock_uptime_ms();
    mc_lock(&s_lock);
    s_last_activity = now;
    mc_unlock(&s_lock);
}

void mc_power_set_listener(mc_power_listener_t listener, void *ctx)
{
    mc_lock(&s_lock);
    s_listener = listener;
    s_listener_ctx = ctx;
    mc_unlock(&s_lock);
}

void mc_power_set_off_listener(mc_power_off_listener_t listener, void *ctx)
{
    mc_lock(&s_lock);
    s_off_listener = listener;
    s_off_ctx = ctx;
    mc_unlock(&s_lock);
}

mc_err_t mc_power_off(void)
{
    mc_lock(&s_lock);
    mc_power_backend_t b = s_backend;
    mc_power_off_listener_t l = s_off_listener;
    void *ctx = s_off_ctx;
    mc_unlock(&s_lock);
    if (!b.power_off) {
        return MC_ERR_NOT_SUPPORTED;
    }
    MC_LOGI(TAG, "switching off");
    if (l) {
        l(ctx, true);
    }
    mc_frontlight_suspend(true); /* the stored state stays for the next start */
    b.power_off(b.ctx);
    mc_tasks_sleep_ms(3000); /* the power goes in this time, unless USB keeps it */
    MC_LOGW(TAG, "still on (USB power?)");
    mc_frontlight_suspend(false);
    if (l) {
        l(ctx, false);
    }
    return MC_ERR_INVALID_STATE;
}

uint32_t mc_power_idle_timeout_s(void)
{
    mc_lock(&s_lock);
    uint32_t s = s_idle_s;
    mc_unlock(&s_lock);
    return s;
}

mc_err_t mc_power_set_idle_timeout_s(uint32_t seconds)
{
    if (seconds > 24 * 3600) {
        return MC_ERR_INVALID_ARG;
    }
    mc_lock(&s_lock);
    s_idle_s = seconds;
    mc_unlock(&s_lock);
    mc_power_activity(); /* count from now */
    mc_err_t err = mc_settings_set(OWNER, "idle_s", &seconds, sizeof(seconds));
    return err == MC_ERR_INVALID_STATE ? MC_OK : err;
}

mc_err_t mc_power_sleep_now(void)
{
    mc_lock(&s_lock);
    bool can = s_ready && s_backend.sleep;
    s_sleep_req = can;
    mc_unlock(&s_lock);
    return can ? MC_OK : MC_ERR_NOT_SUPPORTED;
}

bool mc_power_sleeping(void)
{
    mc_lock(&s_lock);
    bool s = s_sleeping;
    mc_unlock(&s_lock);
    return s;
}

mc_err_t mc_power_battery(mc_power_battery_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_lock(&s_lock);
    mc_power_backend_t b = s_backend;
    mc_unlock(&s_lock);
    out->mv = b.battery_mv ? b.battery_mv(b.ctx) : -1;
    out->percent = out->mv > 0 ? mc_power_percent_from_mv(out->mv) : -1;
    out->charging = b.charging ? b.charging(b.ctx) : -1;
    if (out->charging > 1) {
        out->charging = 1;
    }
    return MC_OK;
}

static void notify(bool sleeping)
{
    mc_lock(&s_lock);
    mc_power_listener_t l = s_listener;
    void *ctx = s_listener_ctx;
    mc_unlock(&s_lock);
    if (l) {
        l(ctx, sleeping);
    }
}

/* Keys while awake: a short press asks for standby (or snoozes a ringing
 * alarm), a long one switches off.
 * A key held when the device wakes (it woke it) counts only once released. */
static bool s_key_held, s_key_ignore;
static int64_t s_key_since;

static void poll_key(const mc_power_backend_t *b, int64_t now)
{
    bool down = b->key_down && b->key_down(b->ctx);
    if (down && !s_key_held) {
        s_key_held = true;
        s_key_since = now;
        mc_power_activity();
    } else if (!down && s_key_held) {
        s_key_held = false;
        /* A short press snoozes a ringing alarm, otherwise it asks for standby. */
        if (!s_key_ignore && now - s_key_since < MC_POWER_KEY_OFF_MS && !mc_alarm_snooze()) {
            mc_lock(&s_lock);
            s_sleep_req = true;
            mc_unlock(&s_lock);
        }
        s_key_ignore = false;
    } else if (down && !s_key_ignore && now - s_key_since >= MC_POWER_KEY_OFF_MS) {
        s_key_ignore = true; /* once: the release does nothing more */
        if (b->power_off) {
            mc_power_off(); /* returns while USB keeps the device on */
        }
    }
}

static void power_task(void *arg)
{
    (void)arg;
    for (;;) {
        mc_lock(&s_lock);
        bool keys = s_backend.key_down != NULL;
        mc_unlock(&s_lock);
        mc_tasks_sleep_ms(keys ? KEY_POLL_MS : POLL_MS);
        int64_t now = mc_clock_uptime_ms();
        mc_lock(&s_lock);
        mc_power_backend_t b = s_backend;
        mc_unlock(&s_lock);
        poll_key(&b, now);
        mc_lock(&s_lock);
        bool due = s_sleep_req ||
                   (s_idle_s && now - s_last_activity >= (int64_t)s_idle_s * 1000 && !mc_alarm_ringing());
        s_sleep_req = false;
        if (due) {
            s_sleeping = true;
        }
        mc_unlock(&s_lock);
        if (!due) {
            continue;
        }

        MC_LOGI(TAG, "standby");
        notify(true); /* standby screen, waits for its refresh */
        mc_frontlight_suspend(true);
        for (;;) {
            /* Wake up in time for the next alarm or timer. */
            if (mc_alarm_ringing()) {
                break;
            }
            uint32_t max = mc_alarm_ms_until_next();
            if (b.sleep(b.ctx, max < 500 ? 500 : max)) {
                break; /* the user */
            }
            if (mc_alarm_poll() || mc_alarm_ringing()) {
                break; /* it rings: show it */
            }
        }
        mc_frontlight_suspend(false);
        mc_lock(&s_lock);
        s_sleeping = false;
        mc_unlock(&s_lock);
        if (b.key_down && b.key_down(b.ctx)) {
            s_key_held = s_key_ignore = true; /* the key that woke it */
            s_key_since = mc_clock_uptime_ms();
        }
        mc_power_activity();
        MC_LOGI(TAG, "awake");
        notify(false);
    }
}

mc_err_t mc_power_init(const mc_power_backend_t *backend)
{
    if (s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    uint32_t idle = MC_POWER_DEFAULT_IDLE_S;
    size_t len = sizeof(idle);
    if (mc_settings_get(OWNER, "idle_s", &idle, &len) != MC_OK || len != sizeof(idle) || idle > 24 * 3600) {
        idle = MC_POWER_DEFAULT_IDLE_S;
    }
    mc_lock(&s_lock);
    if (backend) {
        s_backend = *backend;
    }
    s_idle_s = idle;
    s_ready = true;
    mc_unlock(&s_lock);
    mc_power_activity();
    if (!backend || !backend->sleep) {
        return MC_OK; /* battery only, never sleeps */
    }
    mc_task_params_t p = {.owner = "os", .name = "power", .fn = power_task, .stack_bytes = 4096, .priority = 3};
    return mc_tasks_start(&p);
}
