/* Clock and frontlight services. */
#include "mc_clock.h"
#include "mc_frontlight.h"
#include "mc_test.h"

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
    CHECK_EQ(mc_clock_set(&now), MC_ERR_NOT_SUPPORTED);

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
