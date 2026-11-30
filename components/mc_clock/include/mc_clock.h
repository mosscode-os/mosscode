/*
 * Clock service (L3): time since boot and local wall time. On the device the
 * wall time is unknown until the RTC driver or the network sets it (wave 1/2);
 * the host uses the PC clock. Time zone: Europe/Berlin.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

void mc_clock_init(void);

/** Milliseconds since boot. */
int64_t mc_clock_uptime_ms(void);

/** Local time; MC_ERR_NOT_FOUND while the clock has not been set. */
mc_err_t mc_clock_now(mc_datetime_t *out);

/** Seconds since 1970 (UTC); MC_ERR_NOT_FOUND while the clock has not been set. */
mc_err_t mc_clock_epoch(uint32_t *out);

/** Local time of @p epoch (seconds since 1970, UTC). */
mc_err_t mc_clock_local(uint32_t epoch, mc_datetime_t *out);

/** Sets the local time. */
mc_err_t mc_clock_set(const mc_datetime_t *dt);

/** Weekday name (active language) for 0 = Monday .. 6 = Sunday. */
const char *mc_clock_weekday_name(int weekday);

/** Month name (active language) for 1 .. 12. */
const char *mc_clock_month_name(int month);

/** Long date in the active language: "Montag, 30. November", "Monday, November 30". */
size_t mc_clock_format_date(const mc_datetime_t *dt, char *buf, size_t size);

#ifdef __cplusplus
}
#endif
