#include "mc_log.h"
#include "mc_rx8130.h"

#define REG_SEC   0x10 /* SEC MIN HOUR WEEK DAY MONTH YEAR, BCD; WEEK one-hot, bit 0 = Sunday */
#define REG_FLAG  0x1D /* bit 1 VLF: voltage was too low, time invalid */
#define REG_CTRL0 0x1E /* bit 6 STOP */
#define REG_OFFSET 0x30 /* digital offset (clock trim) */
#define REG_CTRL1 0x1F /* bit 5 INIEN (switch to the backup supply), bit 4 CHGEN (charge it) */
#define CTRL1_BACKUP 0x30
#define FLAG_VLF  0x02
#define CTRL_STOP 0x40
#define TIMEOUT_MS 50

static const char *TAG = "mc_rx8130";

static uint8_t bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static int dec(uint8_t b)
{
    return (b >> 4) * 10 + (b & 0x0F);
}

static mc_err_t rd(mc_rx8130_t *r, uint8_t reg, uint8_t *v, size_t n)
{
    return i2c_master_transmit_receive(r->dev, &reg, 1, v, n, TIMEOUT_MS) == ESP_OK ? MC_OK : MC_ERR_IO;
}

static mc_err_t wr(mc_rx8130_t *r, const uint8_t *b, size_t n)
{
    return i2c_master_transmit(r->dev, b, n, TIMEOUT_MS) == ESP_OK ? MC_OK : MC_ERR_IO;
}

mc_err_t mc_rx8130_init(mc_rx8130_t *r, i2c_master_bus_handle_t bus, uint8_t addr)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(bus, &cfg, &r->dev) != ESP_OK) {
        return MC_ERR_IO;
    }
    uint8_t flag;
    if (rd(r, REG_FLAG, &flag, 1) != MC_OK) {
        MC_LOGE(TAG, "no answer at 0x%02x", addr);
        return MC_ERR_IO;
    }
    /* Keep the time while the device is off: charge the backup supply and
     * switch to it (as FreeInk and M5Unified do on this wiring). */
    uint8_t ctrl1;
    if (rd(r, REG_CTRL1, &ctrl1, 1) == MC_OK && (ctrl1 & CTRL1_BACKUP) != CTRL1_BACKUP) {
        const uint8_t b[2] = {REG_CTRL1, (uint8_t)(ctrl1 | CTRL1_BACKUP)};
        if (wr(r, b, sizeof(b)) != MC_OK) {
            MC_LOGW(TAG, "backup supply not switched on");
        }
    }
    /* A previous firmware may have stopped the clock or trimmed it; M5Unified
     * clears both at every start. No alarms or timers of the RTC are used. */
    const uint8_t offset[2] = {REG_OFFSET, 0};
    const uint8_t ctrl0[2] = {REG_CTRL0, 0};
    if (wr(r, offset, sizeof(offset)) != MC_OK || wr(r, ctrl0, sizeof(ctrl0)) != MC_OK) {
        MC_LOGW(TAG, "offset or control not cleared");
    }
    return MC_OK;
}

mc_err_t mc_rx8130_get(mc_rx8130_t *r, mc_datetime_t *out)
{
    uint8_t flag, t[7];
    mc_err_t err = rd(r, REG_FLAG, &flag, 1);
    if (err != MC_OK) {
        return err;
    }
    if (flag & FLAG_VLF) {
        return MC_ERR_NOT_FOUND;
    }
    if ((err = rd(r, REG_SEC, t, sizeof(t))) != MC_OK) {
        return err;
    }
    out->second = (int8_t)dec(t[0] & 0x7F);
    out->minute = (int8_t)dec(t[1] & 0x7F);
    out->hour = (int8_t)dec(t[2] & 0x3F);
    int wd = 0;
    while (wd < 7 && !(t[3] & (1u << wd))) {
        wd++;
    }
    out->weekday = (int8_t)((wd + 6) % 7); /* RTC: 0 = Sunday; OS: 0 = Monday */
    out->day = (int8_t)dec(t[4] & 0x3F);
    out->month = (int8_t)dec(t[5] & 0x1F);
    out->year = (int16_t)(2000 + dec(t[6]));
    return MC_OK;
}

mc_err_t mc_rx8130_set(mc_rx8130_t *r, const mc_datetime_t *dt)
{
    if (!dt || dt->year < 2000 || dt->year > 2099) {
        return MC_ERR_INVALID_ARG;
    }
    uint8_t ctrl;
    mc_err_t err = rd(r, REG_CTRL0, &ctrl, 1);
    if (err != MC_OK) {
        return err;
    }
    const uint8_t stop[] = {REG_CTRL0, (uint8_t)(ctrl | CTRL_STOP)};
    const uint8_t t[] = {
        REG_SEC, bcd(dt->second), bcd(dt->minute), bcd(dt->hour), (uint8_t)(1u << ((dt->weekday + 1) % 7)),
        bcd(dt->day), bcd(dt->month), bcd(dt->year - 2000),
    };
    const uint8_t clear[] = {REG_FLAG, 0x00};
    const uint8_t run[] = {REG_CTRL0, (uint8_t)(ctrl & ~CTRL_STOP)};
    if ((err = wr(r, stop, sizeof(stop))) == MC_OK && (err = wr(r, t, sizeof(t))) == MC_OK &&
        (err = wr(r, clear, sizeof(clear))) == MC_OK) {
        err = wr(r, run, sizeof(run));
    }
    return err;
}
