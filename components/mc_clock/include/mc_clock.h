/*
 * Clock service (L3): time since boot and local wall time. On the device the
 * wall time comes from the RTC at boot, or is set by hand or the network;
 * the host follows the PC clock plus the offset of the last mc_clock_set().
 * Time zone: Europe/Berlin.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Before this year the clock counts as not set (fresh device); after the last one it is refused. */
#define MC_CLOCK_MIN_YEAR 2025
#define MC_CLOCK_MAX_YEAR 2099

void mc_clock_init(void);

/** Keeps a set time across power off (the board's RTC); gets the local time. */
typedef mc_err_t (*mc_clock_writer_t)(const mc_datetime_t *dt);
void mc_clock_set_writer(mc_clock_writer_t writer);

/** Milliseconds since boot. */
int64_t mc_clock_uptime_ms(void);

/** Local time; MC_ERR_NOT_FOUND while the clock has not been set. */
mc_err_t mc_clock_now(mc_datetime_t *out);

/** Seconds since 1970 (UTC); MC_ERR_NOT_FOUND while the clock has not been set. */
mc_err_t mc_clock_epoch(uint32_t *out);

/** Local time of @p epoch (seconds since 1970, UTC). */
mc_err_t mc_clock_local(uint32_t epoch, mc_datetime_t *out);

/** Sets the local time (the weekday is computed) and tells the writer. */
mc_err_t mc_clock_set(const mc_datetime_t *dt);

/** Sets the time from seconds since 1970 (UTC, e.g. NTP) and tells the writer. */
mc_err_t mc_clock_set_epoch(uint32_t epoch);

/** Sets the local time read from the RTC at boot, without writing it back. */
mc_err_t mc_clock_restore(const mc_datetime_t *dt);

/** Weekday name (active language) for 0 = Monday .. 6 = Sunday. */
const char *mc_clock_weekday_name(int weekday);

/** Month name (active language) for 1 .. 12. */
const char *mc_clock_month_name(int month);

/** Long date in the active language: "Montag, 30. November", "Monday, November 30". */
size_t mc_clock_format_date(const mc_datetime_t *dt, char *buf, size_t size);

#ifdef __cplusplus
}
#endif
