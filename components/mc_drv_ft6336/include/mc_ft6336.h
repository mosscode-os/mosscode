/*
 * FT6336G capacitive touch controller (I2C, 0x38). Reports the first touch
 * point in panel coordinates (480 x 800 on the PaperMono).
 */
#pragma once

#include "driver/i2c_master.h"
#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    i2c_master_dev_handle_t dev;
} mc_ft6336_t;

mc_err_t mc_ft6336_init(mc_ft6336_t *t, i2c_master_bus_handle_t bus, uint8_t addr);

/** First touch point; @p pressed is false when nothing touches the panel. */
mc_err_t mc_ft6336_read(mc_ft6336_t *t, int *x, int *y, bool *pressed);

#ifdef __cplusplus
}
#endif
