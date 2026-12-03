#pragma once

#include "mc_display.h"
#include "mc_mem.h"

/* LVGL draw buffer: 80 rows of 8-bit gray (partial rendering). */
#define MC_DISPLAY_LVGL_BUF_ROWS 80
#define MC_DISPLAY_LVGL_BUF_BYTES (MC_DISPLAY_W * MC_DISPLAY_LVGL_BUF_ROWS)

/* LVGL heap quota (PSRAM; internal RAM only as fallback). The second
 * MiB holds the fonts of a language pack. */
#define MC_DISPLAY_LVGL_HEAP_PSRAM (1536u * 1024u)
#define MC_DISPLAY_LVGL_HEAP_INTERNAL (64u * 1024u)

/* Starts LVGL; the draw buffer is charged to @p quota. */
mc_err_t mc_display_lvgl_init(mc_mem_quota_t *quota);

/* Marks the whole screen for drawing again (the next UI step renders it). */
void mc_display_lvgl_invalidate(void);
