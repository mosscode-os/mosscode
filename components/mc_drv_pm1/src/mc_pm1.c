#include "mc_log.h"
#include "mc_pm1.h"

#include "esp_rom_sys.h"

/* The M5 chips answer with stale values when accessed back to back
 * (FreeInk measured it on the PaperMono): a pause after every access. */
#define I2C_PAUSE_US 500

#define REG_SW_REV     0x03
#define REG_PWR_SRC    0x04 /* [2:0] 0 = 5VIN (USB), 1 = 5VINOUT, 2 = battery */
#define REG_PWR_CFG    0x06 /* [2] LDO 3.3 V, [1] DCDC 5 V, [0] charging; cleared on reset events */
#define REG_HOLD_CFG   0x07 /* [5] keep the LDO (3.3 V) on; cleared on reset and shutdown */
#define REG_I2C_CFG    0x09 /* [3:0] sleep timeout, 0 = never sleep */
#define REG_WDT_CNT    0x0A /* watchdog in seconds, 0 = off */
#define REG_SYS_CMD    0x0C /* 0xA0 | command: 1 shutdown, 2 reboot */
#define REG_GPIO_MODE  0x10 /* 1 = output */
#define REG_GPIO_OUT   0x11
#define REG_GPIO_DRV   0x13 /* 1 = open drain */
#define REG_GPIO_FUNC0 0x16 /* 2 bits per GPIO0..3: 00 GPIO, 11 special */
#define REG_GPIO_FUNC1 0x17 /* GPIO4 */
#define REG_WAKE_EN    0x18 /* [4:0] wake on GPIOn */
#define REG_IRQ_GPIO   0x40 /* IRQ status, write 0 to clear: GPIO, system (0x41), button (0x42) */
#define REG_VBAT_L     0x22
#define REG_PWM0_L     0x30
#define REG_PWM_FREQ_L 0x34
#define PWM_EN         0x10 /* in PWMx_HC */
#define TIMEOUT_MS     50

static const char *TAG = "mc_pm1";

static mc_err_t rd(mc_pm1_t *pm, uint8_t reg, uint8_t *v, size_t n)
{
    bool ok = i2c_master_transmit_receive(pm->dev, &reg, 1, v, n, TIMEOUT_MS) == ESP_OK;
    esp_rom_delay_us(I2C_PAUSE_US);
    return ok ? MC_OK : MC_ERR_IO;
}

static mc_err_t wr(mc_pm1_t *pm, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = {reg, v};
    bool ok = i2c_master_transmit(pm->dev, b, 2, TIMEOUT_MS) == ESP_OK;
    esp_rom_delay_us(I2C_PAUSE_US);
    return ok ? MC_OK : MC_ERR_IO;
}

static mc_err_t update(mc_pm1_t *pm, uint8_t reg, uint8_t mask, uint8_t value)
{
    uint8_t v;
    mc_err_t err = rd(pm, reg, &v, 1);
    return err == MC_OK ? wr(pm, reg, (uint8_t)((v & ~mask) | (value & mask))) : err;
}

/* Function of a GPIO: 0 = GPIO, 3 = special (PWM on GPIO3/4). */
static mc_err_t set_func(mc_pm1_t *pm, uint8_t gpio, uint8_t func)
{
    if (gpio < 4) {
        uint8_t shift = (uint8_t)(gpio * 2);
        return update(pm, REG_GPIO_FUNC0, (uint8_t)(3u << shift), (uint8_t)(func << shift));
    }
    return update(pm, REG_GPIO_FUNC1, 0x03, func);
}

mc_err_t mc_pm1_init(mc_pm1_t *pm, i2c_master_bus_handle_t bus, uint8_t addr)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(bus, &cfg, &pm->dev) != ESP_OK) {
        return MC_ERR_IO;
    }
    mc_mutex_init(&pm->lock);
    uint8_t rev = 0;
    if (rd(pm, REG_SW_REV, &rev, 1) != MC_OK) {
        MC_LOGE(TAG, "no answer at 0x%02x", addr);
        i2c_master_bus_rm_device(pm->dev); /* the board may try again */
        return MC_ERR_IO;
    }
    MC_LOGI(TAG, "M5PM1 firmware %u", rev);
    /* As M5Stack's own setup and the Launcher firmware (bmorcelli/Launcher,
     * MIT) do it on the PaperMono: the PM1 stays awake on I2C, its watchdog
     * is off (nobody feeds it), charging and both supplies are on (the bits
     * clear on reset events), and the 3.3 V LDO is held, so the device stays
     * on after the power key is let go. */
    mc_err_t err = update(pm, REG_I2C_CFG, 0x0F, 0x00);
    if (err == MC_OK) err = wr(pm, REG_WDT_CNT, 0);
    if (err == MC_OK) err = update(pm, REG_PWR_CFG, 0x07, 0x07);
    if (err == MC_OK) err = update(pm, REG_HOLD_CFG, 0x20, 0x20);
    /* The PM1 keeps its registers on the battery: a previous firmware may
     * have left waking on GPIO0/GPIO4 (motion) and pending IRQs. M5Stack's
     * M5PaperMono-UserDemo clears both at every start. */
    if (err == MC_OK) err = update(pm, REG_WAKE_EN, 0x11, 0x00);
    for (uint8_t r = REG_IRQ_GPIO; err == MC_OK && r <= REG_IRQ_GPIO + 2; r++) {
        err = wr(pm, r, 0);
    }
    return err;
}

mc_err_t mc_pm1_output(mc_pm1_t *pm, uint8_t gpio, bool level)
{
    if (gpio > 4) {
        return MC_ERR_INVALID_ARG;
    }
    uint8_t bit = (uint8_t)(1u << gpio);
    mc_mutex_lock(&pm->lock);
    mc_err_t err = set_func(pm, gpio, 0);
    if (err == MC_OK) err = update(pm, REG_GPIO_OUT, bit, level ? bit : 0);
    if (err == MC_OK) err = update(pm, REG_GPIO_DRV, bit, 0);
    if (err == MC_OK) err = update(pm, REG_GPIO_MODE, bit, bit);
    mc_mutex_unlock(&pm->lock);
    return err;
}

mc_err_t mc_pm1_pwm(mc_pm1_t *pm, uint8_t channel, uint16_t freq_hz, uint16_t duty)
{
    if (channel > 1 || duty > 4095 || freq_hz == 0) {
        return MC_ERR_INVALID_ARG;
    }
    uint8_t gpio = channel == 0 ? 3 : 4;
    uint8_t reg = (uint8_t)(REG_PWM0_L + channel * 2);
    mc_mutex_lock(&pm->lock);
    mc_err_t err = set_func(pm, gpio, 3);
    if (err == MC_OK) err = update(pm, REG_GPIO_DRV, (uint8_t)(1u << gpio), 0); /* push-pull */
    if (err == MC_OK) err = wr(pm, REG_PWM_FREQ_L, (uint8_t)freq_hz);
    if (err == MC_OK) err = wr(pm, REG_PWM_FREQ_L + 1, (uint8_t)(freq_hz >> 8));
    if (err == MC_OK) err = wr(pm, reg, (uint8_t)duty);
    if (err == MC_OK) err = wr(pm, (uint8_t)(reg + 1), (uint8_t)((duty ? PWM_EN : 0) | ((duty >> 8) & 0x0F)));
    mc_mutex_unlock(&pm->lock);
    return err;
}

mc_err_t mc_pm1_battery_mv(mc_pm1_t *pm, uint16_t *mv)
{
    uint8_t b[2];
    mc_mutex_lock(&pm->lock);
    mc_err_t err = rd(pm, REG_VBAT_L, b, 2);
    mc_mutex_unlock(&pm->lock);
    if (err == MC_OK) {
        *mv = (uint16_t)(b[0] | ((b[1] & 0x0F) << 8));
    }
    return err;
}

mc_err_t mc_pm1_on_usb(mc_pm1_t *pm, bool *usb)
{
    uint8_t v = 0;
    mc_mutex_lock(&pm->lock);
    mc_err_t err = rd(pm, REG_PWR_SRC, &v, 1);
    mc_mutex_unlock(&pm->lock);
    if (err == MC_OK) {
        *usb = (v & 0x07) == 0;
    }
    return err;
}

mc_err_t mc_pm1_power_off(mc_pm1_t *pm)
{
    mc_mutex_lock(&pm->lock);
    mc_err_t err = update(pm, REG_HOLD_CFG, 0x20, 0x00);
    if (err == MC_OK) {
        err = wr(pm, REG_SYS_CMD, 0xA1);
    }
    mc_mutex_unlock(&pm->lock);
    return err;
}
