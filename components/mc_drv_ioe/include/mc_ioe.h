/*
 * M5IOE1 IO expander (I2C). Registers from m5stack/M5IOE1 (MIT): 16-bit
 * registers, low byte first, bit n = pin index n (0..13).
 */
#pragma once

#include "driver/i2c_master.h"
#include "mc_base.h"
#include "mc_mutex.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    i2c_master_dev_handle_t dev;
    mc_mutex_t lock; /* read-modify-write of the registers */
} mc_ioe_t;

mc_err_t mc_ioe_init(mc_ioe_t *ioe, i2c_master_bus_handle_t bus, uint8_t addr);

/** Makes @p pin a push-pull output and drives it. */
mc_err_t mc_ioe_output(mc_ioe_t *ioe, uint8_t pin, bool level);

/** Makes @p pin an input (optionally with pull-up) and reads it. */
mc_err_t mc_ioe_input(mc_ioe_t *ioe, uint8_t pin, bool pull_up, bool *level);

#ifdef __cplusplus
}
#endif
