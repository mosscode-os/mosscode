#include "mc_alarm.h"
#include "mc_clock.h"
#include "mc_test.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int s_rings, s_stops;
static char s_text[48];
static int s_sound; /* backend: 1 while it rings */

static void listener(void *ctx, const char *text)
{
    (void)ctx;
    if (text) {
        s_rings++;
        snprintf(s_text, sizeof(s_text), "%s", text);
    } else {
        s_stops++;
    }
}

/* Runs without mc_alarm_init (no task): the test polls itself. */
void test_alarm(void)
{
    mc_datetime_t mon_0700 = {.year = 2026, .month = 11, .day = 30, .hour = 7, .minute = 0, .second = 0, .weekday = 0};
    mc_alarm_t a = {.used = true, .on = true, .hour = 7, .minute = 30, .days = MC_ALARM_DAILY};
    CHECK_EQ(mc_alarm_ms_until(&mon_0700, &a), 30 * 60000);
    a.hour = 6;
    CHECK_EQ(mc_alarm_ms_until(&mon_0700, &a), (23 * 60 + 30) * 60000u); /* tomorrow */
    a.days = 1 << 4; /* Friday */
    CHECK_EQ(mc_alarm_ms_until(&mon_0700, &a), (4 * 1440 - 30) * 60000u);
    a.on = false;
    CHECK_EQ(mc_alarm_ms_until(&mon_0700, &a), UINT32_MAX);
    a = (mc_alarm_t){.used = true, .on = true, .hour = 7, .minute = 0, .days = MC_ALARM_DAILY};
    CHECK_EQ(mc_alarm_ms_until(&mon_0700, &a), 0);
    mon_0700.second = 1;
    CHECK_EQ(mc_alarm_ms_until(&mon_0700, &a), 1440u * 60000u - 1000u); /* this minute has begun */
    mon_0700.second = 0;

    /* Berlin: the spring hour is skipped, the autumn hour occurs twice. */
    const char *old_tz = getenv("TZ");
    char *saved_tz = old_tz ? strdup(old_tz) : NULL;
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    mc_alarm_t dst = {.used = true, .on = true, .hour = 3, .minute = 0, .days = MC_ALARM_DAILY};
    CHECK_EQ(mc_alarm_ms_until_epoch(1774744200u, &dst), 30u * 60000u); /* 01:30 -> 03:00 */
    dst.hour = 2;
    dst.minute = 30;
    CHECK_EQ(mc_alarm_ms_until_epoch(1774744200u, &dst), 24u * 3600000u); /* missing 02:30 */
    CHECK_EQ(mc_alarm_ms_until_epoch(1792888200u, &dst), 0); /* first 02:30 */
    CHECK_EQ(mc_alarm_ms_until_epoch(1792890000u, &dst), 30u * 60000u); /* second 02:30 */
    if (saved_tz) {
        setenv("TZ", saved_tz, 1);
        free(saved_tz);
    } else {
        unsetenv("TZ");
    }
    tzset();

    /* setting */
    mc_alarm_t bad = {.used = true, .hour = 24};
    CHECK_EQ(mc_alarm_set(0, &bad), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_alarm_set(MC_ALARM_MAX, &a), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_alarm_set(1, &a), MC_OK);
    mc_alarm_t got;
    CHECK_EQ(mc_alarm_get(1, &got), MC_OK);
    CHECK(got.used && got.on && got.hour == 7 && got.minute == 0);

    /* rings once in its minute, on its days */
    mc_alarm_set_listener(listener, NULL);
    int64_t up = 1000000;
    CHECK(mc_alarm_poll_at(&mon_0700, up));
    CHECK_EQ(s_rings, 1);
    CHECK_STR(s_text, "Wecker 07:00");
    CHECK(mc_alarm_ringing());
    mon_0700.second = 30;
    CHECK(!mc_alarm_poll_at(&mon_0700, up + 30000)); /* same minute: not again */
    CHECK_EQ(s_rings, 1);
    mc_alarm_dismiss();
    CHECK(!mc_alarm_ringing());
    CHECK_EQ(s_stops, 1);
    mc_alarm_dismiss(); /* nothing rings: no second stop */
    CHECK_EQ(s_stops, 1);
    mc_datetime_t sun = mon_0700;
    sun.weekday = 6;
    a.days = 1; /* Mondays only */
    CHECK_EQ(mc_alarm_set(1, &a), MC_OK);
    CHECK(!mc_alarm_poll_at(&sun, up + 7 * 86400000LL));

    /* stops by itself after MC_ALARM_RING_S */
    mon_0700.second = 0;
    CHECK(mc_alarm_poll_at(&mon_0700, up + 7 * 86400000LL));
    CHECK(mc_alarm_ringing());
    CHECK(!mc_alarm_poll_at(NULL, up + 7 * 86400000LL + MC_ALARM_RING_S * 1000 + 1));
    CHECK(!mc_alarm_ringing());
    a.used = false;
    CHECK_EQ(mc_alarm_set(1, &a), MC_OK);
    CHECK_EQ(mc_alarm_get(1, &got), MC_OK);
    CHECK(!got.used);

    /* timer: rings when it is due, also without a wall clock */
    CHECK_EQ(mc_alarm_timer_start(0), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_alarm_timer_start(60), MC_OK);
    CHECK(mc_alarm_timer_left_s() >= 59 && mc_alarm_timer_left_s() <= 60);
    CHECK(mc_alarm_ms_until_next() <= 60000);
    int64_t now = mc_clock_uptime_ms();
    CHECK(!mc_alarm_poll_at(NULL, now + 1000));
    CHECK(mc_alarm_poll_at(NULL, now + 61000));
    CHECK_STR(s_text, "Timer abgelaufen");
    CHECK_EQ(mc_alarm_timer_left_s(), 0);
    mc_alarm_dismiss();
    CHECK_EQ(mc_alarm_timer_start(60), MC_OK);
    mc_alarm_timer_stop();
    CHECK_EQ(mc_alarm_timer_left_s(), 0);
    CHECK_EQ(mc_alarm_ms_until_next(), UINT32_MAX); /* no alarm on, no timer */

    /* once: rings at the next occurrence on any day, then switches itself off */
    mc_alarm_t once = {.used = true, .on = true, .hour = 7, .minute = 30, .days = MC_ALARM_ONCE};
    mon_0700.second = 0;
    CHECK_EQ(mc_alarm_ms_until(&mon_0700, &once), 30 * 60000);
    sun.hour = 7;
    sun.minute = 30;
    sun.second = 0;
    CHECK_EQ(mc_alarm_set(2, &once), MC_OK);
    up += 30 * 86400000LL;
    CHECK(mc_alarm_poll_at(&sun, up));
    CHECK_STR(s_text, "Wecker 07:30");
    CHECK_EQ(mc_alarm_get(2, &got), MC_OK);
    CHECK(got.used && !got.on);
    mc_alarm_dismiss();
    CHECK(!mc_alarm_poll_at(&sun, up + 7 * 86400000LL)); /* a week later: off */

    /* snooze: rings again with the same text after MC_ALARM_SNOOZE_MIN */
    CHECK(!mc_alarm_snooze()); /* nothing rings */
    CHECK_EQ(mc_alarm_snooze_left_s(), 0);
    once.on = true;
    CHECK_EQ(mc_alarm_set(2, &once), MC_OK);
    now = mc_clock_uptime_ms();
    CHECK(mc_alarm_poll_at(&sun, now));
    int stops = s_stops;
    CHECK(mc_alarm_snooze());
    CHECK(!mc_alarm_ringing());
    CHECK_EQ(s_stops, stops + 1);
    uint32_t left = mc_alarm_snooze_left_s();
    CHECK(left > MC_ALARM_SNOOZE_MIN * 60 - 5 && left <= MC_ALARM_SNOOZE_MIN * 60);
    CHECK(mc_alarm_ms_until_next() <= MC_ALARM_SNOOZE_MIN * 60000u);
    s_text[0] = '\0';
    CHECK(!mc_alarm_poll_at(NULL, now + 60000));
    CHECK(mc_alarm_poll_at(NULL, now + MC_ALARM_SNOOZE_MIN * 60000LL + 5000));
    CHECK_STR(s_text, "Wecker 07:30");
    CHECK_EQ(mc_alarm_snooze_left_s(), 0);
    mc_alarm_dismiss();
    once.used = false;
    CHECK_EQ(mc_alarm_set(2, &once), MC_OK);
    mc_alarm_set_listener(NULL, NULL);
    (void)s_sound;
}
