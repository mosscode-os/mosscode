#include <stdatomic.h>

#include "mc_alarm.h"
#include "mc_clock.h"
#include "mc_power.h"
#include "mc_sem.h"
#include "mc_tasks.h"
#include "mc_test.h"

static mc_sem_t s_wake;
static atomic_int s_sleeps, s_events_sleep, s_events_wake;
static atomic_bool s_claim_alarm;

static bool fake_sleep(void *ctx, uint32_t max_ms)
{
    (void)ctx;
    atomic_fetch_add(&s_sleeps, 1);
    if (atomic_exchange(&s_claim_alarm, false)) {
        /* Simulate the alarm task claiming the timer before power polls it. */
        mc_alarm_poll_at(NULL, mc_clock_uptime_ms() + 61000);
        return false;
    }
    return mc_sem_take(&s_wake, max_ms); /* true: the test "tapped"; false: time is up */
}

static int fake_mv(void *ctx)
{
    (void)ctx;
    return 3850;
}

static atomic_int s_offs, s_off_shown, s_off_gone;
static atomic_bool s_key;

static bool fake_key(void *ctx)
{
    (void)ctx;
    return atomic_load(&s_key);
}

/* Like a device on USB power: the command goes out, the power stays. */
static void fake_off(void *ctx)
{
    (void)ctx;
    atomic_fetch_add(&s_offs, 1);
}

static void off_listener(void *ctx, bool off)
{
    (void)ctx;
    atomic_fetch_add(off ? &s_off_shown : &s_off_gone, 1);
}

static void listener(void *ctx, bool sleeping)
{
    (void)ctx;
    atomic_fetch_add(sleeping ? &s_events_sleep : &s_events_wake, 1);
}

static bool wait_for(atomic_int *v, int want, int ms)
{
    for (int t = 0; t < ms; t += 10) {
        if (atomic_load(v) >= want) {
            return true;
        }
        mc_tasks_sleep_ms(10);
    }
    return atomic_load(v) >= want;
}

/* Runs last: starts the power task. */
void test_power(void)
{
    CHECK_EQ(mc_power_percent_from_mv(3000), 0);
    CHECK_EQ(mc_power_percent_from_mv(4300), 100);
    CHECK_EQ(mc_power_percent_from_mv(3850), 50);
    CHECK_EQ(mc_power_percent_from_mv(3875), 55);
    for (int mv = 3200; mv < 4300; mv += 10) {
        CHECK(mc_power_percent_from_mv(mv) <= mc_power_percent_from_mv(mv + 10));
    }

    CHECK_EQ(mc_power_sleep_now(), MC_ERR_NOT_SUPPORTED); /* not started */
    mc_sem_init(&s_wake);
    mc_power_backend_t b = {.sleep = fake_sleep, .battery_mv = fake_mv, .power_off = fake_off, .key_down = fake_key};
    CHECK_EQ(mc_power_init(&b), MC_OK);
    CHECK_EQ(mc_power_init(&b), MC_ERR_INVALID_STATE);
    mc_power_set_listener(listener, NULL);
    mc_power_battery_t bat;
    CHECK_EQ(mc_power_battery(&bat), MC_OK);
    CHECK_EQ(bat.mv, 3850);
    CHECK_EQ(bat.percent, 50);
    CHECK_EQ(bat.charging, -1);

    /* never: no standby however long it is idle */
    CHECK_EQ(mc_power_set_idle_timeout_s(0), MC_OK);
    mc_tasks_sleep_ms(500);
    CHECK_EQ(atomic_load(&s_sleeps), 0);
    CHECK_EQ(mc_power_set_idle_timeout_s(100000), MC_ERR_INVALID_ARG);

    /* after the timeout: listener, then sleep until woken */
    CHECK_EQ(mc_power_set_idle_timeout_s(1), MC_OK);
    CHECK_EQ(mc_power_idle_timeout_s(), 1);
    for (int i = 0; i < 4; i++) { /* activity keeps it awake */
        mc_tasks_sleep_ms(400);
        mc_power_activity();
    }
    CHECK_EQ(atomic_load(&s_sleeps), 0);
    CHECK(wait_for(&s_sleeps, 1, 3000));
    CHECK_EQ(atomic_load(&s_events_sleep), 1);
    CHECK(mc_power_sleeping());
    mc_sem_give(&s_wake);
    CHECK(wait_for(&s_events_wake, 1, 2000));
    mc_tasks_sleep_ms(50);
    CHECK(!mc_power_sleeping());

    /* on request, right away */
    CHECK_EQ(mc_power_set_idle_timeout_s(0), MC_OK);
    CHECK_EQ(mc_power_sleep_now(), MC_OK);
    CHECK(wait_for(&s_sleeps, 2, 2000));
    mc_sem_give(&s_wake);
    CHECK(wait_for(&s_events_wake, 2, 2000));

    /* a timer wakes the device when it is due, and it rings */
    CHECK_EQ(mc_alarm_timer_start(1), MC_OK);
    CHECK_EQ(mc_power_sleep_now(), MC_OK);
    CHECK(wait_for(&s_events_wake, 3, 4000));
    CHECK(mc_alarm_ringing());
    mc_alarm_dismiss();

    /* The timer was already consumed by the other task before our poll. */
    CHECK_EQ(mc_alarm_timer_start(60), MC_OK);
    atomic_store(&s_claim_alarm, true);
    CHECK_EQ(mc_power_sleep_now(), MC_OK);
    CHECK(wait_for(&s_events_wake, 4, 3000));
    CHECK(mc_alarm_ringing());
    mc_alarm_dismiss();

    /* switching off: the screen first, then the command; if the device is
     * still on afterwards (USB), the screen goes again */
    mc_power_set_off_listener(off_listener, NULL);
    CHECK_EQ(mc_power_off(), MC_ERR_INVALID_STATE);
    CHECK_EQ(atomic_load(&s_offs), 1);
    CHECK_EQ(atomic_load(&s_off_shown), 1);
    CHECK_EQ(atomic_load(&s_off_gone), 1);

    /* the device's key: a short press sends it to standby */
    int sleeps = atomic_load(&s_sleeps);
    atomic_store(&s_key, true);
    mc_tasks_sleep_ms(150);
    atomic_store(&s_key, false);
    CHECK(wait_for(&s_sleeps, sleeps + 1, 2000));
    /* the press that wakes it does nothing more, however long */
    atomic_store(&s_key, true);
    mc_sem_give(&s_wake);
    CHECK(wait_for(&s_events_wake, 5, 2000));
    mc_tasks_sleep_ms(MC_POWER_KEY_OFF_MS + 300);
    atomic_store(&s_key, false);
    mc_tasks_sleep_ms(300);
    CHECK_EQ(atomic_load(&s_offs), 1);
    CHECK_EQ(atomic_load(&s_sleeps), sleeps + 1);
    /* held for two seconds: switched off, the release does not send it to standby */
    atomic_store(&s_key, true);
    CHECK(wait_for(&s_offs, 2, MC_POWER_KEY_OFF_MS + 1000));
    CHECK_EQ(atomic_load(&s_off_shown), 2);
    atomic_store(&s_key, false);
    CHECK(wait_for(&s_off_gone, 2, 5000)); /* still on (USB): the screen goes again */
    mc_tasks_sleep_ms(300);
    CHECK_EQ(atomic_load(&s_sleeps), sleeps + 1);
    mc_power_set_off_listener(NULL, NULL);
}
