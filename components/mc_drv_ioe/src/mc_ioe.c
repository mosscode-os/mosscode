#include "mc_ioe.h"
#include "mc_log.h"

#include "esp_rom_sys.h"

/* The M5 chips answer with stale values when accessed back to back
 * (FreeInk measured it on the PaperMono): a pause after every access. */
#define I2C_PAUSE_US 500

#define REG_REV       0x02
#define REG_GPIO_MODE 0x03 /* 1 = output */
#define REG_GPIO_OUT  0x05
#define REG_GPIO_IN   0x07
#define REG_GPIO_PU   0x09
#define REG_GPIO_PD   0x0B
#define REG_GPIO_DRV  0x13 /* 1 = open drain */
#define REG_I2C_CFG   0x23 /* [3:0] sleep timeout in seconds, 0 = never sleep */
#define PINS          14
#define TIMEOUT_MS    50

static const char *TAG = "mc_ioe";

static mc_err_t read16(mc_ioe_t *ioe, uint8_t reg, uint16_t *out)
{
    uint8_t b[2];
    bool ok = i2c_master_transmit_receive(ioe->dev, &reg, 1, b, 2, TIMEOUT_MS) == ESP_OK;
    esp_rom_delay_us(I2C_PAUSE_US);
    if (!ok) {
        return MC_ERR_IO;
    }
    *out = (uint16_t)(b[0] | (b[1] << 8));
    return MC_OK;
}

static mc_err_t write16(mc_ioe_t *ioe, uint8_t reg, uint16_t v)
{
    uint8_t b[3] = {reg, (uint8_t)v, (uint8_t)(v >> 8)};
    bool ok = i2c_master_transmit(ioe->dev, b, sizeof(b), TIMEOUT_MS) == ESP_OK;
    esp_rom_delay_us(I2C_PAUSE_US);
    return ok ? MC_OK : MC_ERR_IO;
}

/* Sets or clears one bit of a 16-bit register; caller holds the lock. */
static mc_err_t update_bit(mc_ioe_t *ioe, uint8_t reg, uint8_t pin, bool set)
{
    uint16_t v;
    mc_err_t err = read16(ioe, reg, &v);
    if (err == MC_OK) {
        v = set ? (uint16_t)(v | (1u << pin)) : (uint16_t)(v & ~(1u << pin));
        err = write16(ioe, reg, v);
    }
    return err;
}

mc_err_t mc_ioe_init(mc_ioe_t *ioe, i2c_master_bus_handle_t bus, uint8_t addr)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(bus, &cfg, &ioe->dev) != ESP_OK) {
        return MC_ERR_IO;
    }
    mc_mutex_init(&ioe->lock);
    uint8_t reg = REG_REV, rev = 0;
    if (i2c_master_transmit_receive(ioe->dev, &reg, 1, &rev, 1, TIMEOUT_MS) != ESP_OK) {
        MC_LOGE(TAG, "no answer at 0x%02x", addr);
        i2c_master_bus_rm_device(ioe->dev); /* the board may try again */
        return MC_ERR_IO;
    }
    MC_LOGI(TAG, "M5IOE1 firmware %u", rev);
    /* Like the PM1, the IO expander may sleep after I2C idle time and then
     * misses writes (the Launcher firmware switches it off for both). */
    uint8_t sleep[2] = {REG_I2C_CFG, 0};
    if (i2c_master_transmit_receive(ioe->dev, sleep, 1, &sleep[1], 1, TIMEOUT_MS) != ESP_OK) {
        return MC_ERR_IO;
    }
    sleep[1] &= 0xF0;
    return i2c_master_transmit(ioe->dev, sleep, 2, TIMEOUT_MS) == ESP_OK ? MC_OK : MC_ERR_IO;
}

mc_err_t mc_ioe_output(mc_ioe_t *ioe, uint8_t pin, bool level)
{
    if (pin >= PINS) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&ioe->lock);
    /* level first, so the pin does not glitch when it becomes an output */
    mc_err_t err = update_bit(ioe, REG_GPIO_OUT, pin, level);
    if (err == MC_OK) err = update_bit(ioe, REG_GPIO_DRV, pin, false);
    if (err == MC_OK) err = update_bit(ioe, REG_GPIO_PU, pin, false);
    if (err == MC_OK) err = update_bit(ioe, REG_GPIO_PD, pin, false);
    if (err == MC_OK) err = update_bit(ioe, REG_GPIO_MODE, pin, true);
    mc_mutex_unlock(&ioe->lock);
    return err;
}

mc_err_t mc_ioe_input(mc_ioe_t *ioe, uint8_t pin, bool pull_up, bool *level)
{
    if (pin >= PINS || !level) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&ioe->lock);
    mc_err_t err = update_bit(ioe, REG_GPIO_MODE, pin, false);
    if (err == MC_OK) err = update_bit(ioe, REG_GPIO_PU, pin, pull_up);
    if (err == MC_OK) err = update_bit(ioe, REG_GPIO_PD, pin, false);
    uint16_t in = 0;
    if (err == MC_OK) err = read16(ioe, REG_GPIO_IN, &in);
    mc_mutex_unlock(&ioe->lock);
    if (err == MC_OK) {
        *level = (in >> pin) & 1u;
    }
    return err;
}
