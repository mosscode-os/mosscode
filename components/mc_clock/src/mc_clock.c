#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

#include "mc_clock.h"
#include "clock_texts.h"
#include "mc_lang.h"

#ifdef ESP_PLATFORM
#include "esp_timer.h"
#endif

/* Before this year the clock counts as not set (fresh device). */
#define MC_CLOCK_MIN_YEAR 2025

static int64_t s_boot_ms; /* monotonic time at mc_clock_init() */

static int64_t monotonic_ms(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time() / 1000;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

void mc_clock_init(void)
{
    static bool done;
    if (done) {
        return; /* the board may need the time zone before the boot */
    }
    done = true;
    s_boot_ms = monotonic_ms();
#ifdef ESP_PLATFORM
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
#endif
}

int64_t mc_clock_uptime_ms(void)
{
    /* The device timer starts at boot anyway; the host's counts since the PC started. */
    return monotonic_ms() - s_boot_ms;
}

mc_err_t mc_clock_epoch(uint32_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    time_t now = time(NULL);
    struct tm tm;
    if (!gmtime_r(&now, &tm) || tm.tm_year + 1900 < MC_CLOCK_MIN_YEAR) {
        return MC_ERR_NOT_FOUND;
    }
    *out = (uint32_t)now;
    return MC_OK;
}

static void from_tm(const struct tm *t, mc_datetime_t *out)
{
    out->year = (int16_t)(t->tm_year + 1900);
    out->month = (int8_t)(t->tm_mon + 1);
    out->day = (int8_t)t->tm_mday;
    out->hour = (int8_t)t->tm_hour;
    out->minute = (int8_t)t->tm_min;
    out->second = (int8_t)t->tm_sec;
    out->weekday = (int8_t)((t->tm_wday + 6) % 7);
}

mc_err_t mc_clock_now(mc_datetime_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    time_t now = time(NULL);
    struct tm tm;
    if (!localtime_r(&now, &tm) || tm.tm_year + 1900 < MC_CLOCK_MIN_YEAR) {
        return MC_ERR_NOT_FOUND;
    }
    from_tm(&tm, out);
    return MC_OK;
}

mc_err_t mc_clock_local(uint32_t epoch, mc_datetime_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    time_t t = (time_t)epoch;
    struct tm tm;
    if (!localtime_r(&t, &tm)) {
        return MC_ERR_INVALID_ARG;
    }
    from_tm(&tm, out);
    return MC_OK;
}

mc_err_t mc_clock_set(const mc_datetime_t *dt)
{
    if (!dt || dt->month < 1 || dt->month > 12 || dt->day < 1 || dt->day > 31 || dt->hour < 0 || dt->hour > 23 ||
        dt->minute < 0 || dt->minute > 59 || dt->second < 0 || dt->second > 59 || dt->year < MC_CLOCK_MIN_YEAR) {
        return MC_ERR_INVALID_ARG;
    }
#ifdef ESP_PLATFORM
    struct tm tm = {
        .tm_year = dt->year - 1900, .tm_mon = dt->month - 1, .tm_mday = dt->day,
        .tm_hour = dt->hour, .tm_min = dt->minute, .tm_sec = dt->second, .tm_isdst = -1,
    };
    struct timeval tv = {.tv_sec = mktime(&tm), .tv_usec = 0};
    return settimeofday(&tv, NULL) == 0 ? MC_OK : MC_ERR_IO;
#else
    return MC_ERR_NOT_SUPPORTED; /* the host follows the PC clock */
#endif
}

const char *mc_clock_weekday_name(int weekday)
{
    return weekday >= 0 && weekday < 7 ? mc_lang_text(&clock_texts, T_WEEKDAY_MON + (unsigned)weekday) : "?";
}

const char *mc_clock_month_name(int month)
{
    return month >= 1 && month <= 12 ? mc_lang_text(&clock_texts, T_MONTH_JAN + (unsigned)month - 1) : "?";
}

size_t mc_clock_format_date(const mc_datetime_t *dt, char *buf, size_t size)
{
    char day[12];
    snprintf(day, sizeof(day), "%d", dt->day);
    return mc_text_fmt(buf, size, mc_lang_text(&clock_texts, T_DATE_LONG), mc_clock_weekday_name(dt->weekday), day,
                       mc_clock_month_name(dt->month));
}
