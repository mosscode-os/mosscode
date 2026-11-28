#include <string.h>

#include "mc_display.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_display_lvgl.h"

static const char *TAG = "mc_display";

static mc_display_panel_t s_panel;
static mc_mem_quota_t s_quota;
static uint8_t *s_fb;
static bool s_first;
static mc_display_stats_t s_stats;

/* Dirty area as inclusive bounds; empty if s_dirty is false. */
static bool s_dirty;
static int s_x0, s_y0, s_x1, s_y1;

bool mc_display_ready(void)
{
    return s_fb != NULL;
}

static void mark_dirty(int x0, int y0, int x1, int y1)
{
    if (!s_dirty) {
        s_x0 = x0, s_y0 = y0, s_x1 = x1, s_y1 = y1;
        s_dirty = true;
        return;
    }
    if (x0 < s_x0) s_x0 = x0;
    if (y0 < s_y0) s_y0 = y0;
    if (x1 > s_x1) s_x1 = x1;
    if (y1 > s_y1) s_y1 = y1;
}

mc_err_t mc_display_init(const mc_display_panel_t *panel)
{
    if (!panel || !panel->refresh) {
        return MC_ERR_INVALID_ARG;
    }
    if (s_fb) {
        return MC_ERR_INVALID_STATE;
    }
    mc_mem_quota_init(&s_quota, "os.display", MC_DISPLAY_FB_BYTES + MC_DISPLAY_LVGL_BUF_BYTES,
                      MC_DISPLAY_FB_BYTES + MC_DISPLAY_LVGL_BUF_BYTES);
    s_fb = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, MC_DISPLAY_FB_BYTES);
    if (!s_fb) {
        MC_LOGW(TAG, "no PSRAM for the framebuffer, using internal RAM");
        s_fb = mc_mem_alloc(&s_quota, MC_MEM_INTERNAL, MC_DISPLAY_FB_BYTES);
    }
    if (!s_fb) {
        return MC_ERR_NO_MEM;
    }
    s_panel = *panel;
    memset(s_fb, 0xFF, MC_DISPLAY_FB_BYTES); /* white */
    memset(&s_stats, 0, sizeof(s_stats));
    s_first = true;
    mark_dirty(0, 0, MC_DISPLAY_W - 1, MC_DISPLAY_H - 1);
    mc_err_t err = mc_display_lvgl_init(&s_quota);
    if (err != MC_OK) {
        MC_LOGE(TAG, "LVGL init failed: %s", mc_err_name(err));
    }
    return err;
}

static inline void locate(int x, int y, size_t *byte, unsigned *shift)
{
    size_t i = (size_t)y * MC_DISPLAY_W + (size_t)x;
    *byte = i >> 2;
    *shift = (3u - (unsigned)(i & 3u)) * 2u;
}

mc_gray_t mc_display_get_pixel(int x, int y)
{
    if (!s_fb || x < 0 || y < 0 || x >= MC_DISPLAY_W || y >= MC_DISPLAY_H) {
        return MC_GRAY_WHITE;
    }
    size_t byte;
    unsigned shift;
    locate(x, y, &byte, &shift);
    return (mc_gray_t)((s_fb[byte] >> shift) & 3u);
}

void mc_display_set_pixel(int x, int y, mc_gray_t gray)
{
    if (!s_fb || x < 0 || y < 0 || x >= MC_DISPLAY_W || y >= MC_DISPLAY_H) {
        return;
    }
    size_t byte;
    unsigned shift;
    locate(x, y, &byte, &shift);
    uint8_t old = s_fb[byte];
    uint8_t val = (uint8_t)((old & ~(3u << shift)) | (((unsigned)gray & 3u) << shift));
    if (val != old) {
        s_fb[byte] = val;
        mark_dirty(x, y, x, y);
    }
}

void mc_display_fill_rect(mc_rect_t r, mc_gray_t gray)
{
    int x0 = r.x < 0 ? 0 : r.x;
    int y0 = r.y < 0 ? 0 : r.y;
    int x1 = r.x + r.w > MC_DISPLAY_W ? MC_DISPLAY_W : r.x + r.w;
    int y1 = r.y + r.h > MC_DISPLAY_H ? MC_DISPLAY_H : r.y + r.h;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            mc_display_set_pixel(x, y, gray);
        }
    }
}

void mc_display_clear(mc_gray_t gray)
{
    mc_display_fill_rect((mc_rect_t){0, 0, MC_DISPLAY_W, MC_DISPLAY_H}, gray);
}

static bool dirty_has_gray(void)
{
    for (int y = s_y0; y <= s_y1; y++) {
        for (int x = s_x0; x <= s_x1; x++) {
            mc_gray_t g = mc_display_get_pixel(x, y);
            if (g == MC_GRAY_DARK || g == MC_GRAY_LIGHT) {
                return true;
            }
        }
    }
    return false;
}

static mc_refresh_t plan(bool force_full)
{
    if (force_full || s_first || s_stats.partial_since_full >= MC_DISPLAY_PARTIAL_LIMIT) {
        return MC_REFRESH_FULL;
    }
    if (!s_dirty) {
        return MC_REFRESH_NONE;
    }
    long area = (long)(s_x1 - s_x0 + 1) * (s_y1 - s_y0 + 1);
    if (area * 100 >= (long)MC_DISPLAY_W * MC_DISPLAY_H * MC_DISPLAY_FULL_AREA_PCT) {
        return MC_REFRESH_FULL;
    }
    return s_panel.partial_gray && dirty_has_gray() ? MC_REFRESH_GRAY : MC_REFRESH_FAST;
}

mc_err_t mc_display_flush(bool force_full, mc_refresh_t *done)
{
    if (done) {
        *done = MC_REFRESH_NONE;
    }
    if (!s_fb) {
        return MC_ERR_INVALID_STATE;
    }
    /* Nothing changed: no refresh, unless a full one is asked for. */
    if (!s_dirty && !force_full) {
        return MC_OK;
    }
    mc_refresh_t mode = plan(force_full);
    mc_rect_t area = {0, 0, MC_DISPLAY_W, MC_DISPLAY_H};
    if (mode != MC_REFRESH_FULL) {
        area = (mc_rect_t){s_x0, s_y0, s_x1 - s_x0 + 1, s_y1 - s_y0 + 1};
    }

    mc_err_t err = s_panel.refresh(s_panel.ctx, mode, area, s_fb);
    if (err != MC_OK) {
        MC_LOGE(TAG, "%s refresh failed: %s", mc_refresh_name(mode), mc_err_name(err));
        return err; /* keep the dirty area for the next try */
    }

    switch (mode) {
    case MC_REFRESH_FULL:
        s_stats.full++;
        s_stats.partial_since_full = 0;
        break;
    case MC_REFRESH_GRAY:
        s_stats.gray++;
        s_stats.partial_since_full++;
        break;
    case MC_REFRESH_FAST:
        s_stats.fast++;
        s_stats.partial_since_full++;
        break;
    case MC_REFRESH_NONE:
        break;
    }
    s_first = false;
    s_dirty = false;
    if (done) {
        *done = mode;
    }
    return MC_OK;
}

mc_gray_t mc_display_gray_from_l8(uint8_t v)
{
    /* Round to the nearest level (0, 85, 170, 255) instead of cutting off the
     * low bits; keeps more of the anti-aliasing of text. */
    return (mc_gray_t)(((unsigned)v * 3u + 127u) / 255u);
}

void mc_display_get_stats(mc_display_stats_t *out)
{
    if (out) {
        *out = s_stats;
    }
}

const char *mc_refresh_name(mc_refresh_t mode)
{
    switch (mode) {
    case MC_REFRESH_NONE: return "none";
    case MC_REFRESH_FAST: return "fast";
    case MC_REFRESH_GRAY: return "gray";
    case MC_REFRESH_FULL: return "full";
    }
    return "?";
}
