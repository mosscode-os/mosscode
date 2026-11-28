/*
 * M5PM1 power management IC (I2C): GPIO0..4, PWM0 on GPIO3, PWM1 on GPIO4,
 * battery voltage. Registers from m5stack/M5PM1 (MIT).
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
    mc_mutex_t lock;
} mc_pm1_t;

mc_err_t mc_pm1_init(mc_pm1_t *pm, i2c_master_bus_handle_t bus, uint8_t addr);

/** GPIO 0..4 as push-pull output. */
mc_err_t mc_pm1_output(mc_pm1_t *pm, uint8_t gpio, bool level);

/** PWM on channel 0 (GPIO3) or 1 (GPIO4); duty 0..4095, 0 switches it off. */
mc_err_t mc_pm1_pwm(mc_pm1_t *pm, uint8_t channel, uint16_t freq_hz, uint16_t duty);

/** Battery voltage in millivolts. */
mc_err_t mc_pm1_battery_mv(mc_pm1_t *pm, uint16_t *mv);

#ifdef __cplusplus
}
#endif
