/* Clock and frontlight services. */
#include "mc_clock.h"
#include "mc_frontlight.h"
#include "mc_test.h"

#include <time.h>

static int s_rtc_writes;
static mc_datetime_t s_rtc;

static mc_err_t test_rtc_writer(const mc_datetime_t *dt)
{
    s_rtc = *dt;
    s_rtc_writes++;
    return MC_OK;
}

void test_clock(void)
{
    mc_clock_init();
    int64_t up = mc_clock_uptime_ms();
    CHECK(up >= 0 && up < 1000); /* counts from init, not from the PC start */

    mc_datetime_t now;
    CHECK_EQ(mc_clock_now(&now), MC_OK); /* the host follows the PC clock */
    CHECK(now.year >= 2025);
    CHECK(now.month >= 1 && now.month <= 12);
    CHECK(now.weekday >= 0 && now.weekday <= 6);
    CHECK_EQ(mc_clock_now(NULL), MC_ERR_INVALID_ARG);

    /* a timestamp as local time: noon UTC is the same day in every zone within ±11 h */
    mc_datetime_t t;
    CHECK_EQ(mc_clock_local(1795953600u, &t), MC_OK); /* 2026-11-29 12:00 UTC, a Sunday */
    CHECK(t.year == 2026 && t.month == 11 && t.day == 29 && t.weekday == 6);
    CHECK_EQ(mc_clock_local(0, NULL), MC_ERR_INVALID_ARG);

    mc_datetime_t bad = now;
    bad.month = 13;
    CHECK_EQ(mc_clock_set(&bad), MC_ERR_INVALID_ARG);
    bad = (mc_datetime_t){.year = 2027, .month = 2, .day = 29, .hour = 12};
    CHECK_EQ(mc_clock_set(&bad), MC_ERR_INVALID_ARG); /* no leap year */
    bad.year = 2024; /* a leap year, but before the clock counts as set */
    CHECK_EQ(mc_clock_set(&bad), MC_ERR_INVALID_ARG);

    /* Setting the time: the host keeps an offset, the writer (RTC) gets the
     * local time with the right weekday; a restore does not write back. */
    mc_clock_set_writer(test_rtc_writer);
    mc_datetime_t set = {.year = 2028, .month = 2, .day = 29, .hour = 23, .minute = 0, .second = 0, .weekday = 0};
    CHECK_EQ(mc_clock_set(&set), MC_OK);
    CHECK_EQ(s_rtc_writes, 1);
    CHECK(s_rtc.year == 2028 && s_rtc.month == 2 && s_rtc.day == 29 && s_rtc.hour == 23 && s_rtc.weekday == 1);
    mc_datetime_t got;
    CHECK_EQ(mc_clock_now(&got), MC_OK);
    CHECK(got.year == 2028 && got.month == 2 && got.day == 29 && got.weekday == 1); /* a Tuesday */
    CHECK_EQ(got.hour, 23);
    set.year = 2030;
    set.day = 28;
    CHECK_EQ(mc_clock_restore(&set), MC_OK);
    CHECK_EQ(s_rtc_writes, 1);
    CHECK_EQ(mc_clock_now(&got), MC_OK);
    CHECK_EQ(got.year, 2030);
    CHECK_EQ(mc_clock_set_epoch(1000), MC_ERR_INVALID_ARG); /* 1970 */
    CHECK_EQ(mc_clock_set_epoch((uint32_t)time(NULL)), MC_OK); /* back to the PC clock */
    CHECK_EQ(s_rtc_writes, 2);
    mc_clock_set_writer(NULL);
    uint32_t epoch = 0;
    CHECK_EQ(mc_clock_epoch(&epoch), MC_OK);
    CHECK((int64_t)epoch - (int64_t)time(NULL) < 3 && (int64_t)time(NULL) - (int64_t)epoch < 3);

    CHECK_STR(mc_clock_weekday_name(0), "Montag");
    CHECK_STR(mc_clock_weekday_name(6), "Sonntag");
    CHECK_STR(mc_clock_weekday_name(7), "?");
}

static int s_applied = -1;

static void backend(void *ctx, int level)
{
    (void)ctx;
    s_applied = level;
}

/* Runs after test_settings (the store is ready). */
void test_frontlight(void)
{
    const mc_frontlight_backend_t b = {.apply = backend};
    CHECK_EQ(mc_frontlight_init(&b), MC_OK);
    CHECK_EQ(s_applied, 0); /* off by default */

    CHECK_EQ(mc_frontlight_set(true, 150), MC_OK);
    CHECK_EQ(s_applied, 100);
    CHECK_EQ(mc_frontlight_set(true, 0), MC_OK);
    CHECK_EQ(s_applied, 1);
    CHECK_EQ(mc_frontlight_set(false, 30), MC_OK);
    CHECK_EQ(s_applied, 0);

    bool on = true;
    int level = 0;
    mc_frontlight_get(&on, &level);
    CHECK(!on);
    CHECK_EQ(level, 30);

    /* stored: a new init loads it */
    CHECK_EQ(mc_frontlight_set(true, 42), MC_OK);
    s_applied = -1;
    CHECK_EQ(mc_frontlight_init(&b), MC_OK);
    CHECK_EQ(s_applied, 42);
    CHECK_EQ(mc_frontlight_set(false, 50), MC_OK);
}
