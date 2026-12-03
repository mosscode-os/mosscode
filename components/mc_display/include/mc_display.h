/*
 * Display service (L3): framebuffer of the 480 x 800 E-paper panel with
 * 4 gray levels, and the refresh planner.
 *
 * The planner picks the refresh for each flush:
 *   - FULL  on the first flush, when asked for, after MC_DISPLAY_PARTIAL_LIMIT
 *           partial refreshes, or when the changed area covers at least
 *           MC_DISPLAY_FULL_AREA_PCT of the screen (not in page mode: a
 *           reader turns pages with partial refreshes)
 *   - GRAY  partial refresh if the changed area contains gray pixels and the
 *           panel can refresh gray partially (panel->partial_gray)
 *   - FAST  partial 1-bit refresh otherwise; on panels without gray partials
 *           gray pixels show as black or white until the next full refresh
 *
 * The refresh mode (a setting, for the bring-up and as a fallback on panels
 * that ghost) narrows this down: partial refreshes of the whole frame
 * instead of the changed rectangle, or full refreshes only.
 *
 * The service also owns LVGL: it initializes it, renders into the framebuffer
 * (8-bit gray reduced to 4 levels) and runs its timers. Code that calls lv_*
 * functions must hold the UI lock (mc_display_ui_lock/unlock). The pixel
 * functions below are not thread-safe either; call them under the UI lock.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_DISPLAY_W 480
#define MC_DISPLAY_H 800
#define MC_DISPLAY_FB_BYTES (MC_DISPLAY_W * MC_DISPLAY_H / 4) /* 2 bit per pixel */
#define MC_DISPLAY_PARTIAL_LIMIT 10
#define MC_DISPLAY_FULL_AREA_PCT 60

/* Colors of the Mosscode look, one per panel level (0xRRGGBB). */
#define MC_COLOR_INK    0x000000
#define MC_COLOR_DARK   0x555555
#define MC_COLOR_LIGHT  0xAAAAAA
#define MC_COLOR_PAPER  0xFFFFFF

typedef enum {
    MC_GRAY_BLACK = 0,
    MC_GRAY_DARK = 1,
    MC_GRAY_LIGHT = 2,
    MC_GRAY_WHITE = 3,
} mc_gray_t;

typedef enum {
    MC_REFRESH_NONE = 0,
    MC_REFRESH_FAST, /**< partial, black and white only */
    MC_REFRESH_GRAY, /**< partial with gray levels */
    MC_REFRESH_FULL, /**< whole screen with flashing, clears ghosting */
} mc_refresh_t;

typedef struct {
    int x, y, w, h;
} mc_rect_t;

/**
 * The panel behind the service: the E-paper driver on the device, the SDL
 * window in the simulator. @p fb is packed 2 bit per pixel, 4 pixels per
 * byte, leftmost pixel in the high bits, rows of MC_DISPLAY_W pixels.
 */
typedef struct {
    void *ctx;
    mc_err_t (*refresh)(void *ctx, mc_refresh_t mode, mc_rect_t area, const uint8_t *fb);
    /** Partial refreshes can show gray levels. False for the PaperMono
     *  (SSD1677: 4 grays only with a full refresh). */
    bool partial_gray;
} mc_display_panel_t;

typedef struct {
    uint32_t fast;
    uint32_t gray;
    uint32_t full;
    uint32_t partial_since_full;
} mc_display_stats_t;

typedef enum {
    MC_DISPLAY_MODE_WINDOW = 0, /**< partial refreshes of the changed rectangle (default) */
    MC_DISPLAY_MODE_FRAME,      /**< partial refreshes of the whole frame */
    MC_DISPLAY_MODE_FULL,       /**< full refreshes only (flashes on every change) */
    MC_DISPLAY_MODE_COUNT,
} mc_display_mode_t;

/** Text fonts a language pack can extend with more characters. */
typedef enum {
    MC_FONT_TEXT_16 = 0,
    MC_FONT_TEXT_20,
    MC_FONT_TEXT_28,
    MC_FONT_MONO_20,
    MC_FONT_MONO_48,
    MC_FONT_SLOTS,
} mc_font_slot_t;

/** File name of a slot in a language pack: "font-16.bin" ... "font-mono-48.bin". */
const char *mc_display_font_file(mc_font_slot_t slot);

/** Who extends the fonts: the active language pack, the current keyboard pack. */
typedef enum {
    MC_FONT_SRC_LANG = 0,
    MC_FONT_SRC_KEYBOARD,
    MC_FONT_SRCS,
} mc_font_src_t;

/**
 * Hangs a font in LVGL's binary format (lv_font_conv --format bin) on text
 * font @p slot as fallback: characters missing in the built-in font come
 * from it (language pack first, then keyboard pack). @p data is copied. NULL
 * removes the extension of @p src. Takes the UI lock.
 */
mc_err_t mc_display_font_extend(mc_font_src_t src, mc_font_slot_t slot, const void *data, size_t len);

/** Allocates the framebuffer (white), plugs in the panel and starts LVGL. Only once. */
mc_err_t mc_display_init(const mc_display_panel_t *panel);
bool mc_display_ready(void);

/** UI lock: hold it around every use of lv_* functions. */
void mc_display_ui_lock(void);
void mc_display_ui_unlock(void);

/**
 * Runs LVGL timers and rendering once (takes the UI lock itself).
 * Returns the milliseconds until it wants to run again.
 */
uint32_t mc_display_ui_step(void);

/**
 * Starts the UI task that runs mc_display_ui_step() in a loop (device; the
 * simulator calls the step from its main loop instead).
 */
mc_err_t mc_display_ui_start_task(void);

/** Renders all pending LVGL changes right away (takes the UI lock itself). */
void mc_display_ui_render_now(void);

/** Pointer input (touch, or the mouse in the simulator), in screen pixels.
 *  A press counts as user activity (power service). */
void mc_display_pointer(int x, int y, bool pressed);

/** After a wake-up: ignores the touch that is down now or starts within
 *  300 ms (it woke the device), until the finger lifts. */
void mc_display_pointer_suppress(void);

void mc_display_clear(mc_gray_t gray);
void mc_display_set_pixel(int x, int y, mc_gray_t gray);
mc_gray_t mc_display_get_pixel(int x, int y);
/** Fills a rectangle; parts outside the screen are clipped. */
void mc_display_fill_rect(mc_rect_t r, mc_gray_t gray);

/**
 * Sends the changes to the panel. @p force_full asks for a full refresh.
 * @p done (may be NULL) receives the refresh that was used. With the refresh
 * task running, it only queues the picture and returns (done = NONE).
 * Call under the UI lock.
 */
mc_err_t mc_display_flush(bool force_full, mc_refresh_t *done);

/**
 * Starts the refresh task: from now on the panel refreshes in its own task
 * and the UI keeps running meanwhile (an E-paper refresh takes 0.3 to 2 s).
 * Changes made during a refresh are collected into the next one.
 */
mc_err_t mc_display_refresh_start_task(void);

/** Waits until no refresh is queued or running. False on timeout. */
bool mc_display_refresh_idle(uint32_t timeout_ms);

void mc_display_get_stats(mc_display_stats_t *out);

/** Refresh mode, stored in the settings (owner "os.display"). Changing it
 *  makes the next refresh a full one. */
mc_err_t mc_display_set_mode(mc_display_mode_t mode);
mc_display_mode_t mc_display_get_mode(void);

/** Page mode: large changes refresh partially too (turning pages of a book);
 *  the partial limit and the refresh mode still apply. Set by the shell
 *  while a canvas in page mode is shown. */
void mc_display_set_page_mode(bool on);

/** Nearest of the 4 panel levels for an 8-bit gray value (0 = black). */
mc_gray_t mc_display_gray_from_l8(uint8_t v);

/**
 * Crisp text (a test for the real panel, stored, off by default): values
 * between the four levels (the smoothed edges of text and lines) become
 * black or white, so partial refreshes show no dot pattern there; surfaces
 * in the levels themselves keep their gray. Applies to what is drawn next.
 */
mc_err_t mc_display_set_crisp_text(bool on);
bool mc_display_crisp_text(void);
mc_gray_t mc_display_gray_from_l8_crisp(uint8_t v);
const char *mc_refresh_name(mc_refresh_t mode);

#ifdef __cplusplus
}
#endif
