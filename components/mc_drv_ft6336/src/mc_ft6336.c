#include "mc_ft6336.h"
#include "mc_log.h"

#define REG_TD_STATUS 0x02 /* number of touch points in [3:0], then P1_XH, P1_XL, P1_YH, P1_YL */
#define REG_CHIP_ID   0xA3
#define TIMEOUT_MS    20

static const char *TAG = "mc_ft6336";

mc_err_t mc_ft6336_init(mc_ft6336_t *t, i2c_master_bus_handle_t bus, uint8_t addr)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(bus, &cfg, &t->dev) != ESP_OK) {
        return MC_ERR_IO;
    }
    uint8_t reg = REG_CHIP_ID, id = 0;
    if (i2c_master_transmit_receive(t->dev, &reg, 1, &id, 1, TIMEOUT_MS) != ESP_OK) {
        MC_LOGE(TAG, "no answer at 0x%02x", addr);
        return MC_ERR_IO;
    }
    MC_LOGI(TAG, "touch chip id 0x%02x", id);
    /* Working mode, and INT stays low while touched (polling mode, as M5GFX
     * and FreeInk set it): waking from light sleep relies on the level. */
    const uint8_t mode[2] = {0x00, 0x00}, irq[2] = {0xA4, 0x00};
    if (i2c_master_transmit(t->dev, mode, 2, TIMEOUT_MS) != ESP_OK ||
        i2c_master_transmit(t->dev, irq, 2, TIMEOUT_MS) != ESP_OK) {
        MC_LOGW(TAG, "touch mode not set");
    }
    return MC_OK;
}

mc_err_t mc_ft6336_read(mc_ft6336_t *t, int *x, int *y, bool *pressed)
{
    uint8_t reg = REG_TD_STATUS, b[5];
    if (i2c_master_transmit_receive(t->dev, &reg, 1, b, sizeof(b), TIMEOUT_MS) != ESP_OK) {
        return MC_ERR_IO;
    }
    uint8_t points = b[0] & 0x0F;
    *pressed = points >= 1 && points <= 2;
    if (*pressed) {
        *x = ((b[1] & 0x0F) << 8) | b[2];
        *y = ((b[3] & 0x0F) << 8) | b[4];
    }
    return MC_OK;
}
