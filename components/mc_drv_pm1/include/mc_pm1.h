/*
 * M5PM1 power management IC (I2C): GPIO0..4, PWM0 on GPIO3, PWM1 on GPIO4,
 * battery voltage, power source, switching off. Registers from m5stack/M5PM1
 * (MIT); the setup follows the Launcher firmware on the PaperMono
 * (bmorcelli/Launcher, MIT).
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

/** Also keeps the PM1 awake, its watchdog off, charging and the supplies on
 *  and the 3.3 V LDO held. */
mc_err_t mc_pm1_init(mc_pm1_t *pm, i2c_master_bus_handle_t bus, uint8_t addr);

/** GPIO 0..4 as push-pull output. */
mc_err_t mc_pm1_output(mc_pm1_t *pm, uint8_t gpio, bool level);

/** PWM on channel 0 (GPIO3) or 1 (GPIO4); duty 0..4095, 0 switches it off. */
mc_err_t mc_pm1_pwm(mc_pm1_t *pm, uint8_t channel, uint16_t freq_hz, uint16_t duty);

/** Battery voltage in millivolts. */
mc_err_t mc_pm1_battery_mv(mc_pm1_t *pm, uint16_t *mv);

/** True if the device runs on USB (5VIN) power; the PM1 has no flag for
 *  charging itself, USB with charging enabled is the closest. */
mc_err_t mc_pm1_on_usb(mc_pm1_t *pm, bool *usb);

/** Lets go of the 3.3 V hold and switches the device off. */
mc_err_t mc_pm1_power_off(mc_pm1_t *pm);

#ifdef __cplusplus
}
#endif
