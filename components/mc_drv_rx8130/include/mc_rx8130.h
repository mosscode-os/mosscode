/*
 * RX8130CE real-time clock (I2C, 0x32). Keeps local time across power off.
 * Not yet checked on hardware.
 */
#pragma once

#include "driver/i2c_master.h"
#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    i2c_master_dev_handle_t dev;
} mc_rx8130_t;

mc_err_t mc_rx8130_init(mc_rx8130_t *r, i2c_master_bus_handle_t bus, uint8_t addr);

/** Time from the RTC; MC_ERR_NOT_FOUND if it lost power (time invalid). */
mc_err_t mc_rx8130_get(mc_rx8130_t *r, mc_datetime_t *out);
mc_err_t mc_rx8130_set(mc_rx8130_t *r, const mc_datetime_t *dt);

#ifdef __cplusplus
}
#endif
