// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * SSD1677 driver of the PaperMono. Refresh sequences after M5Stack's
 * M5PaperMono-OTP-Demo (MIT, Copyright 2026 M5Stack Technology CO LTD).
 * Partial refresh of a window, and keeping the controller's "previous" RAM
 * equal to the shown picture, after GxEPD2 by Jean-Marc Zingg
 * (GPL-3.0-or-later, https://github.com/ZinggJM/GxEPD2) in the version for
 * the SSD1677 800 x 480 panel that the Launcher firmware uses on the
 * PaperMono (bmorcelli/DisplayDrivers, GxEPD2_426_SEEED_GDEQ0426T82).
 */
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mc_log.h"
#include "mc_ssd1677.h"

/* Controller frame: 800 x 480, rows of 100 bytes, RAM X = OS y, RAM Y = OS x. */
#define CTRL_W 800
#define CTRL_H 480
#define ROW_BYTES (CTRL_W / 8)

#define CMD_DEEP_SLEEP     0x10
#define CMD_DATA_ENTRY     0x11
#define CMD_SOFT_RESET     0x12
#define CMD_MASTER_ACT     0x20
#define CMD_DISPLAY_UPDATE 0x21
#define CMD_UPDATE_CTRL    0x22
#define CMD_WRITE_RAM_1    0x24
#define CMD_WRITE_RAM_2    0x26
#define CMD_RAM_X_RANGE    0x44
#define CMD_RAM_Y_RANGE    0x45
#define CMD_RAM_X_COUNTER  0x4E
#define CMD_RAM_Y_COUNTER  0x4F

#define BUSY_TIMEOUT_MS 15000

static const char *TAG = "mc_ssd1677";

/* ---- transport ----------------------------------------------------------- */

static mc_err_t send(mc_ssd1677_t *d, const uint8_t *bytes, size_t len, bool data)
{
    gpio_set_level(d->cfg.pin_dc, data);
    while (len) {
        size_t n = len < MC_SSD1677_DMA_BYTES ? len : MC_SSD1677_DMA_BYTES;
        memcpy(d->cfg.dma, bytes, n);
        spi_transaction_t t = {.length = n * 8, .tx_buffer = d->cfg.dma};
        if (spi_device_polling_transmit((spi_device_handle_t)d->spi, &t) != ESP_OK) {
            return MC_ERR_IO;
        }
        bytes += n;
        len -= n;
    }
    return MC_OK;
}

static mc_err_t cmd(mc_ssd1677_t *d, uint8_t c)
{
    return send(d, &c, 1, false);
}

static mc_err_t reg(mc_ssd1677_t *d, uint8_t c, const uint8_t *data, size_t n)
{
    mc_err_t err = cmd(d, c);
    return err == MC_OK && n ? send(d, data, n, true) : err;
}

#define REG(d, c, ...)                                         \
    do {                                                       \
        const uint8_t v_[] = {__VA_ARGS__};                    \
        if ((err = reg((d), (c), v_, sizeof(v_))) != MC_OK)    \
            goto out;                                          \
    } while (0)

static mc_err_t begin(mc_ssd1677_t *d)
{
    if (spi_device_acquire_bus((spi_device_handle_t)d->spi, portMAX_DELAY) != ESP_OK) {
        return MC_ERR_IO;
    }
    gpio_set_level(d->cfg.pin_cs, 0);
    return MC_OK;
}

static void end(mc_ssd1677_t *d)
{
    gpio_set_level(d->cfg.pin_cs, 1);
    spi_device_release_bus((spi_device_handle_t)d->spi);
}

static mc_err_t wait_ready(mc_ssd1677_t *d)
{
    vTaskDelay(pdMS_TO_TICKS(1));
    int64_t start = esp_timer_get_time();
    while (gpio_get_level(d->cfg.pin_busy)) {
        if (esp_timer_get_time() - start > (int64_t)BUSY_TIMEOUT_MS * 1000) {
            MC_LOGE(TAG, "BUSY timeout");
            return MC_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return MC_OK;
}

static void hardware_reset(mc_ssd1677_t *d)
{
    d->cfg.set_reset(d->cfg.ctx, false);
    vTaskDelay(pdMS_TO_TICKS(10));
    d->cfg.set_reset(d->cfg.ctx, true);
    vTaskDelay(pdMS_TO_TICKS(10));
}

/* ---- frame conversion ---------------------------------------------------- */

static inline unsigned gray_at(const uint8_t *fb, int x, int y)
{
    size_t i = (size_t)y * MC_SSD1677_W + (size_t)x;
    return (fb[i >> 2] >> ((3u - (i & 3u)) * 2u)) & 3u;
}

/* Byte and bit of OS pixel (x, y) in a controller plane. */
static inline void locate(const mc_ssd1677_t *d, int x, int y, bool gray, size_t *byte, uint8_t *mask)
{
    int ram_y = d->cfg.flip_x ? CTRL_H - 1 - x : x;
    int ram_x = d->cfg.flip_y ? CTRL_W - 1 - y : y;
    if (gray && d->cfg.gray_flip_y) {
        ram_x = CTRL_W - 1 - ram_x;
    }
    *byte = (size_t)ram_y * ROW_BYTES + (size_t)(ram_x >> 3);
    *mask = (uint8_t)(0x80u >> (ram_x & 7));
}

/* Black and white with a 2x2 dot pattern for gray (1 = white). */
static void make_mono(mc_ssd1677_t *d, const uint8_t *fb)
{
    uint8_t *mono = d->cfg.work;
    memset(mono, 0, MC_SSD1677_PLANE_BYTES);
    for (int y = 0; y < MC_SSD1677_H; y++) {
        for (int x = 0; x < MC_SSD1677_W; x++) {
            unsigned g = gray_at(fb, x, y);
            bool corner = (x & 1) == 0 && (y & 1) == 0;
            bool white = g == 3 || (g == 2 && !corner) || (g == 1 && corner);
            if (white) {
                size_t b;
                uint8_t m;
                locate(d, x, y, false, &b, &m);
                mono[b] |= m;
            }
        }
    }
}

/* Two planes for the 4-gray waveform: white 00, light 10, dark 01, black 11. */
static void make_gray(mc_ssd1677_t *d, const uint8_t *fb)
{
    uint8_t *p1 = d->cfg.work + MC_SSD1677_PLANE_BYTES;
    uint8_t *p2 = p1 + MC_SSD1677_PLANE_BYTES;
    memset(p1, 0, 2 * MC_SSD1677_PLANE_BYTES);
    for (int y = 0; y < MC_SSD1677_H; y++) {
        for (int x = 0; x < MC_SSD1677_W; x++) {
            unsigned g = gray_at(fb, x, y);
            size_t b;
            uint8_t m;
            locate(d, x, y, true, &b, &m);
            if (g == 0 || g == 2) p1[b] |= m; /* black, light */
            if (g == 0 || g == 1) p2[b] |= m; /* black, dark */
        }
    }
}

/* Sends rows @p ry0..ry1, bytes @p bx0..bx1 of a controller plane as one data
 * stream (the window's rows are not contiguous in the plane). */
static mc_err_t send_window(mc_ssd1677_t *d, const uint8_t *plane, int bx0, int bx1, int ry0, int ry1)
{
    gpio_set_level(d->cfg.pin_dc, 1);
    size_t row = (size_t)(bx1 - bx0 + 1), fill = 0;
    for (int y = ry0; y <= ry1; y++) {
        const uint8_t *src = plane + (size_t)y * ROW_BYTES + (size_t)bx0;
        for (size_t done = 0; done < row;) {
            size_t n = row - done < MC_SSD1677_DMA_BYTES - fill ? row - done : MC_SSD1677_DMA_BYTES - fill;
            memcpy(d->cfg.dma + fill, src + done, n);
            fill += n;
            done += n;
            if (fill == MC_SSD1677_DMA_BYTES) {
                spi_transaction_t t = {.length = fill * 8, .tx_buffer = d->cfg.dma};
                if (spi_device_polling_transmit((spi_device_handle_t)d->spi, &t) != ESP_OK) {
                    return MC_ERR_IO;
                }
                fill = 0;
            }
        }
    }
    if (fill) {
        spi_transaction_t t = {.length = fill * 8, .tx_buffer = d->cfg.dma};
        if (spi_device_polling_transmit((spi_device_handle_t)d->spi, &t) != ESP_OK) {
            return MC_ERR_IO;
        }
    }
    return MC_OK;
}

/* ---- controller sequences (after the M5Stack example) -------------------- */

static mc_err_t set_window_full(mc_ssd1677_t *d)
{
    mc_err_t err = MC_OK;
    REG(d, CMD_DATA_ENTRY, 0x03); /* X and Y increase */
    REG(d, CMD_RAM_X_RANGE, 0x00, 0x00, (CTRL_W - 1) & 0xFF, (CTRL_W - 1) >> 8);
    REG(d, CMD_RAM_Y_RANGE, 0x00, 0x00, (CTRL_H - 1) & 0xFF, (CTRL_H - 1) >> 8);
    REG(d, CMD_RAM_X_COUNTER, 0x00, 0x00);
    REG(d, CMD_RAM_Y_COUNTER, 0x00, 0x00);
out:
    return err;
}

static mc_err_t soft_reset(mc_ssd1677_t *d)
{
    mc_err_t err = wait_ready(d);
    if (err == MC_OK && (err = begin(d)) == MC_OK) {
        err = cmd(d, CMD_SOFT_RESET);
        end(d);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
    return err == MC_OK ? wait_ready(d) : err;
}

static mc_err_t deep_sleep(mc_ssd1677_t *d)
{
    /* Mode 1 keeps the RAM for the next partial refresh. */
    mc_err_t err = begin(d);
    if (err == MC_OK) {
        const uint8_t v = 0x01;
        err = reg(d, CMD_DEEP_SLEEP, &v, 1);
        end(d);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    return err;
}

/* Wakes the controller from deep sleep and sets the registers a reset
 * clears: the soft reset keeps the RAM, so partial refreshes still compare
 * with RAM 2 (FreeInk re-initializes after every reset the same way; without
 * 0x18 the update would read the missing external temperature sensor and
 * pick the wrong waveform). Leaves the bus taken (begin). */
static mc_err_t wake(mc_ssd1677_t *d)
{
    hardware_reset(d);
    mc_err_t err = soft_reset(d);
    if (err != MC_OK || (err = begin(d)) != MC_OK) {
        return err;
    }
    REG(d, 0x18, 0x80);                         /* internal temperature sensor */
    REG(d, 0x0C, 0xAE, 0xC7, 0xC3, 0xC0, 0x80); /* booster soft start */
    REG(d, 0x01, 0xDF, 0x01, 0x02);             /* 480 gate lines */
    return MC_OK;
out:
    end(d);
    return err;
}

static mc_err_t init_mono(mc_ssd1677_t *d)
{
    mc_err_t err = wake(d);
    if (err != MC_OK) {
        return err;
    }
    REG(d, 0x3C, 0x01);                         /* border waveform */
    REG(d, CMD_DISPLAY_UPDATE, 0x00);
    err = set_window_full(d);
out:
    end(d);
    return err;
}

/* Loads the black-and-white image into both RAMs without refreshing. */
static mc_err_t load_baseline(mc_ssd1677_t *d)
{
    mc_err_t err = init_mono(d);
    if (err != MC_OK || (err = begin(d)) != MC_OK) {
        return err;
    }
    if ((err = reg(d, CMD_WRITE_RAM_2, d->cfg.work, MC_SSD1677_PLANE_BYTES)) == MC_OK) {
        err = set_window_full(d);
    }
    if (err == MC_OK) {
        err = reg(d, CMD_WRITE_RAM_1, d->cfg.work, MC_SSD1677_PLANE_BYTES);
    }
    end(d);
    d->baseline = err == MC_OK;
    return err == MC_OK ? deep_sleep(d) : err;
}

mc_err_t mc_ssd1677_full(mc_ssd1677_t *d, const uint8_t *fb)
{
    make_gray(d, fb);
    hardware_reset(d);
    mc_err_t err = soft_reset(d);
    if (err != MC_OK || (err = begin(d)) != MC_OK) {
        return err;
    }
    REG(d, 0x0C, 0xAE, 0xC7, 0xC3, 0xC0, 0x80);
    REG(d, 0x01, 0xDF, 0x01, 0x02);
    REG(d, CMD_DATA_ENTRY, 0x02); /* X decreases, Y increases (gray mode) */
    REG(d, CMD_RAM_X_RANGE, (CTRL_W - 1) & 0xFF, (CTRL_W - 1) >> 8, 0x00, 0x00);
    REG(d, CMD_RAM_Y_RANGE, 0x00, 0x00, (CTRL_H - 1) & 0xFF, (CTRL_H - 1) >> 8);
    REG(d, CMD_RAM_X_COUNTER, (CTRL_W - 1) & 0xFF, (CTRL_W - 1) >> 8);
    REG(d, CMD_RAM_Y_COUNTER, 0x00, 0x00);
    REG(d, 0x3C, 0x01);
    REG(d, 0x18, 0x80);
    REG(d, 0x1A, 0x5A); /* gray mode temperature value */
    if ((err = reg(d, CMD_WRITE_RAM_1, d->cfg.work + MC_SSD1677_PLANE_BYTES, MC_SSD1677_PLANE_BYTES)) != MC_OK ||
        (err = reg(d, CMD_WRITE_RAM_2, d->cfg.work + 2 * MC_SSD1677_PLANE_BYTES, MC_SSD1677_PLANE_BYTES)) != MC_OK) {
        goto out;
    }
    REG(d, CMD_UPDATE_CTRL, 0xD7); /* built-in 4-gray waveform */
    err = cmd(d, CMD_MASTER_ACT);
out:
    end(d);
    if (err == MC_OK) {
        err = wait_ready(d);
    }
    d->baseline = false; /* gray RAM content is no base for partials */
    if (err == MC_OK) {
        make_mono(d, fb);
        err = load_baseline(d);
    }
    return err;
}

/* The controller window of an OS rectangle: RAM X (bytes) from OS y, RAM Y
 * from OS x, both mirrored as configured. False if it is empty. */
static bool ram_window(const mc_ssd1677_t *d, int x, int y, int w, int h, int *bx0, int *bx1, int *ry0, int *ry1)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > MC_SSD1677_W ? MC_SSD1677_W - 1 : x + w - 1;
    int y1 = y + h > MC_SSD1677_H ? MC_SSD1677_H - 1 : y + h - 1;
    if (x0 > x1 || y0 > y1) {
        return false;
    }
    *ry0 = d->cfg.flip_x ? CTRL_H - 1 - x1 : x0;
    *ry1 = d->cfg.flip_x ? CTRL_H - 1 - x0 : x1;
    int rx0 = d->cfg.flip_y ? CTRL_W - 1 - y1 : y0;
    int rx1 = d->cfg.flip_y ? CTRL_W - 1 - y0 : y1;
    *bx0 = rx0 / 8; /* whole bytes, as GxEPD2 does */
    *bx1 = rx1 / 8;
    return true;
}

static mc_err_t set_window(mc_ssd1677_t *d, int bx0, int bx1, int ry0, int ry1)
{
    mc_err_t err = MC_OK;
    int rx0 = bx0 * 8, rx1 = bx1 * 8 + 7;
    REG(d, CMD_DATA_ENTRY, 0x03); /* X and Y increase */
    REG(d, CMD_RAM_X_RANGE, rx0 & 0xFF, rx0 >> 8, rx1 & 0xFF, rx1 >> 8);
    REG(d, CMD_RAM_Y_RANGE, ry0 & 0xFF, ry0 >> 8, ry1 & 0xFF, ry1 >> 8);
    REG(d, CMD_RAM_X_COUNTER, rx0 & 0xFF, rx0 >> 8);
    REG(d, CMD_RAM_Y_COUNTER, ry0 & 0xFF, ry0 >> 8);
out:
    return err;
}

/* Writes the window of a plane into RAM 1 (current) or RAM 2 (previous). */
static mc_err_t write_window(mc_ssd1677_t *d, uint8_t ram, int bx0, int bx1, int ry0, int ry1)
{
    mc_err_t err = set_window(d, bx0, bx1, ry0, ry1);
    if (err == MC_OK) err = cmd(d, ram);
    if (err == MC_OK) err = send_window(d, d->cfg.work, bx0, bx1, ry0, ry1);
    return err;
}

mc_err_t mc_ssd1677_partial(mc_ssd1677_t *d, const uint8_t *fb, int x, int y, int w, int h)
{
    if (!d->baseline) {
        return mc_ssd1677_full(d, fb);
    }
    if (!d->cfg.partial_window) {
        x = 0, y = 0, w = MC_SSD1677_W, h = MC_SSD1677_H;
    }
    int bx0, bx1, ry0, ry1;
    if (!ram_window(d, x, y, w, h, &bx0, &bx1, &ry0, &ry1)) {
        return MC_OK;
    }
    make_mono(d, fb);
    mc_err_t err = wake(d); /* leaves deep sleep; the RAM stays */
    if (err != MC_OK) {
        d->baseline = false;
        return err;
    }
    REG(d, 0x3C, 0x80); /* border floats during partial refresh */
    if ((err = write_window(d, CMD_WRITE_RAM_1, bx0, bx1, ry0, ry1)) != MC_OK) {
        goto out;
    }
    REG(d, CMD_DISPLAY_UPDATE, 0x00);
    REG(d, CMD_UPDATE_CTRL, 0xFF); /* built-in partial waveform, the window set above */
    err = cmd(d, CMD_MASTER_ACT);
out:
    end(d);
    if (err == MC_OK) {
        err = wait_ready(d);
    }
    /* The controller compares RAM 1 with RAM 2 and does not copy one into the
     * other: the window goes into RAM 2 too, or a pixel that changed now is
     * not driven back the next time (GxEPD2 "writeImageAgain"). */
    if (err == MC_OK && (err = begin(d)) == MC_OK) {
        err = write_window(d, CMD_WRITE_RAM_2, bx0, bx1, ry0, ry1);
        end(d);
    }
    if (err != MC_OK) {
        d->baseline = false; /* RAM 2 is unknown: the next refresh is a full one */
        return err;
    }
    return deep_sleep(d);
}

mc_err_t mc_ssd1677_init(mc_ssd1677_t *d, const mc_ssd1677_config_t *cfg)
{
    if (!cfg || !cfg->work || !cfg->dma || !cfg->set_power || !cfg->set_reset) {
        return MC_ERR_INVALID_ARG;
    }
    memset(d, 0, sizeof(*d));
    d->cfg = *cfg;

    gpio_config_t out = {
        .pin_bit_mask = (1ULL << cfg->pin_cs) | (1ULL << cfg->pin_dc),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config_t busy = {
        .pin_bit_mask = 1ULL << cfg->pin_busy,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    if (gpio_config(&out) != ESP_OK || gpio_config(&busy) != ESP_OK) {
        return MC_ERR_IO;
    }
    gpio_set_level(cfg->pin_cs, 1);
    gpio_set_level(cfg->pin_dc, 0);

    spi_bus_config_t bus = {
        .mosi_io_num = cfg->pin_mosi,
        .miso_io_num = -1,
        .sclk_io_num = cfg->pin_sck,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = MC_SSD1677_DMA_BYTES,
    };
    if (spi_bus_initialize((spi_host_device_t)cfg->spi_host, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
        return MC_ERR_IO;
    }
    spi_device_interface_config_t dev = {
        .mode = 0,
        .clock_speed_hz = 20 * 1000 * 1000,
        .spics_io_num = -1, /* CS by hand: one frame spans many transactions */
        .flags = SPI_DEVICE_HALFDUPLEX,
        .queue_size = 1,
    };
    spi_device_handle_t h;
    if (spi_bus_add_device((spi_host_device_t)cfg->spi_host, &dev, &h) != ESP_OK) {
        return MC_ERR_IO;
    }
    d->spi = h;

    cfg->set_power(cfg->ctx, true);
    vTaskDelay(pdMS_TO_TICKS(100)); /* FreeInk and CrossPoint wait 100 ms or more */
    hardware_reset(d);
    mc_err_t err = wait_ready(d);
    if (err == MC_OK) {
        /* White base without a visible refresh: the first update can be partial. */
        memset(d->cfg.work, 0xFF, MC_SSD1677_PLANE_BYTES);
        err = load_baseline(d);
    }
    MC_LOGI(TAG, "panel %s", err == MC_OK ? "ready" : mc_err_name(err));
    return err;
}
