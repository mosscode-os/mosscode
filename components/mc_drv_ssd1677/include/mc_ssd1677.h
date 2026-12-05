// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * SSD1677 E-paper controller of the PaperMono, with the waveforms stored in
 * the panel (OTP). Refresh sequences follow M5Stack's ESP-IDF example
 * m5stack/M5PaperMono-OTP-Demo (MIT, Copyright 2026 M5Stack Technology CO LTD);
 * the partial refresh of a window after GxEPD2 (Jean-Marc Zingg, GPL-3.0) as
 * the Launcher firmware uses it on the PaperMono.
 *
 *   - partial: black and white only, fast, no flashing; gray pixels are
 *     drawn as a 2x2 dot pattern; only the changed rectangle is sent
 *   - full:    4 gray levels, flashing; afterwards a black-and-white copy is
 *     loaded as the base for the next partial refreshes
 *
 * Input is the frame of the display service: 480 x 800 portrait, 2 bits per
 * pixel, 4 pixels per byte, left pixel in the high bits, 0 = black.
 *
 * Not yet checked on hardware: orientation (see the flags in the config).
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_SSD1677_W 480 /* portrait as the OS sees it */
#define MC_SSD1677_H 800
#define MC_SSD1677_PLANE_BYTES (MC_SSD1677_W * MC_SSD1677_H / 8)
/* mono, 2 gray planes, the black-and-white picture in RAM 2, the gray mask; PSRAM is fine */
#define MC_SSD1677_WORK_BYTES (5 * MC_SSD1677_PLANE_BYTES)
#define MC_SSD1677_DMA_BYTES 4092 /* SPI staging, internal RAM */

/* Waveform of the full (4-gray) refresh. */
typedef enum {
    MC_SSD1677_WAVE_OTP = 0,  /* the panel's own (OTP), as M5's OTP example */
    MC_SSD1677_WAVE_QUALITY,  /* M5GFX look-up table "quality" (erases the old picture) */
    MC_SSD1677_WAVE_TEXT,     /* M5GFX look-up table "text" (faster) */
} mc_ssd1677_wave_t;

typedef struct {
    int spi_host; /* spi_host_device_t, e.g. SPI2_HOST */
    int pin_mosi, pin_sck, pin_cs, pin_dc, pin_busy;
    /* Panel power and reset sit behind the IO expander on the PaperMono. */
    void *ctx;
    void (*set_power)(void *ctx, bool on);
    void (*set_reset)(void *ctx, bool level);
    /* Buffers from the caller (the driver does not allocate). */
    uint8_t *work; /* MC_SSD1677_WORK_BYTES */
    uint8_t *dma;  /* MC_SSD1677_DMA_BYTES, DMA capable */
    /* Orientation fixes, to be set after the first test on hardware. */
    bool flip_x;      /* mirror left/right */
    bool flip_y;      /* mirror top/bottom */
    bool gray_flip_y; /* gray mode streams RAM X downwards (see example) */
    bool partial_window; /* partial refresh sends only the changed rectangle; false: the whole frame */
    /* Bring-up variants (see docs/bringup.md); the defaults are the zero values. */
    mc_ssd1677_wave_t wave; /* full refresh: OTP or an M5GFX look-up table */
    bool gray_mono_addr;    /* full refresh with the black-and-white addressing (always with a look-up table) */
    bool booster_m5;        /* booster soft start ends with 0x40 (M5GFX) instead of 0x80 (FreeInk/CrossPoint) */
    bool gray_mask;         /* partial refreshes also drive pixels a full refresh left gray */
    int spi_mhz;            /* 0 = 20 MHz; M5GFX uses 40 */
} mc_ssd1677_config_t;

typedef struct {
    mc_ssd1677_config_t cfg;
    void *spi; /* spi_device_handle_t */
    bool baseline; /* RAM holds a black-and-white base for partial refreshes */
} mc_ssd1677_t;

mc_err_t mc_ssd1677_init(mc_ssd1677_t *d, const mc_ssd1677_config_t *cfg);

/** Full refresh with 4 gray levels (flashes, about 2 s). */
mc_err_t mc_ssd1677_full(mc_ssd1677_t *d, const uint8_t *fb);

/** Partial black-and-white refresh (no flashing) of the rectangle x/y/w/h
 *  in OS pixels (the whole frame unless cfg.partial_window). */
mc_err_t mc_ssd1677_partial(mc_ssd1677_t *d, const uint8_t *fb, int x, int y, int w, int h);

#ifdef __cplusplus
}
#endif
