/*
 * Gate canvas operations: an app with CANVAS may show a picture of its own
 * on the whole screen instead of its widget page. The picture is an LVGL
 * canvas (L8, one byte per pixel) above the status bar and the app area;
 * the top layer (keyboard, alarm notice, standby screen) stays above it.
 *
 * The app draws into the buffer from its own task under the UI lock; flush
 * invalidates what changed, and the display service picks the refresh.
 * A tap goes to the app as MC_UI_EV_TAP, a long press leaves the app like
 * the pill in the status bar.
 */
#include <string.h>

#include "lvgl.h"
#include "src/misc/lv_area_private.h" /* lv_area_join */
#include "mc_display.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_shell_internal.h"

_Static_assert(MC_GATE_CANVAS_W == MC_DISPLAY_W && MC_GATE_CANVAS_H == MC_DISPLAY_H, "canvas is the screen");

#define CANVAS_MAX 2 /* canvases at a time, MC_DISPLAY_W * MC_DISPLAY_H bytes of PSRAM each */
#define CANVAS_BYTES ((size_t)MC_DISPLAY_W * MC_DISPLAY_H)

struct mc_shell_canvas {
    lv_obj_t *obj;
    uint8_t *buf;  /* L8, rows of MC_DISPLAY_W */
    bool on;       /* shown instead of the page while the app is in front */
    bool pages;    /* page mode: large changes refresh partially (gate ABI 0.17) */
    bool dirty;
    lv_area_t area; /* changed since the last flush */
};

static const char *TAG = "mc_shell";
static const uint8_t LEVEL[4] = {0x00, 0x55, 0xAA, 0xFF}; /* MC_GATE_CANVAS_* -> L8 */
static mc_mem_quota_t s_quota;
static bool s_quota_ready;

static mc_shell_entry_t *running_entry(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    return e && mc_shell_running(app_id) ? e : NULL;
}

/* UI thread: a tap goes to the app, a long press leaves it. */
static void canvas_event(lv_event_t *ev)
{
    mc_shell_entry_t *e = lv_event_get_user_data(ev);
    lv_event_code_t code = lv_event_get_code(ev);
    if (code == LV_EVENT_LONG_PRESSED) {
        mc_shell_leave_locked();
        return;
    }
    lv_point_t p;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) {
        return;
    }
    lv_indev_get_point(indev, &p);
    if (p.x < 0 || p.y < 0 || p.x >= MC_DISPLAY_W || p.y >= MC_DISPLAY_H) {
        return;
    }
    mc_shell_push_event(e, MC_UI_EV_TAP, MC_UI_ROOT, (int32_t)((uint32_t)p.x << 16 | (uint32_t)p.y));
}

/* Caller holds the UI lock. */
static mc_err_t ensure_canvas(mc_shell_entry_t *e)
{
    if (e->canvas) {
        return MC_OK;
    }
    if (!s_quota_ready) {
        mc_mem_quota_init(&s_quota, "os.canvas", 0, CANVAS_MAX * (CANVAS_BYTES + sizeof(mc_shell_canvas_t)));
        s_quota_ready = true;
    }
    mc_shell_canvas_t *c = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, sizeof(*c));
    uint8_t *buf = c ? mc_mem_alloc(&s_quota, MC_MEM_PSRAM, CANVAS_BYTES) : NULL;
    if (!buf) {
        MC_LOGW(TAG, "%s: no memory for a canvas", e->app.manifest->id);
        mc_mem_free(&s_quota, c);
        return MC_ERR_NO_MEM;
    }
    memset(c, 0, sizeof(*c));
    memset(buf, 0xFF, CANVAS_BYTES);
    c->buf = buf;
    c->obj = lv_canvas_create(lv_screen_active());
    lv_canvas_set_buffer(c->obj, buf, MC_DISPLAY_W, MC_DISPLAY_H, LV_COLOR_FORMAT_L8);
    lv_obj_set_pos(c->obj, 0, 0);
    lv_obj_set_clickable(c->obj, true);
    lv_obj_set_scrollable(c->obj, false);
    lv_obj_add_event_cb(c->obj, canvas_event, LV_EVENT_SHORT_CLICKED, e);
    lv_obj_add_event_cb(c->obj, canvas_event, LV_EVENT_LONG_PRESSED, e);
    lv_obj_set_hidden(c->obj, true);
    e->canvas = c;
    return MC_OK;
}

static void mark(mc_shell_canvas_t *c, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_area_t a = {x, y, x + w - 1, y + h - 1};
    if (!c->dirty) {
        c->area = a;
        c->dirty = true;
        return;
    }
    lv_area_join(&c->area, &c->area, &a);
}

void mc_shell_canvas_show_locked(mc_shell_entry_t *fg)
{
    bool pages = false;
    for (size_t i = 0; i < MC_SHELL_MAX_APPS; i++) {
        mc_shell_entry_t *e = mc_shell_entry(i);
        if (!e || !e->canvas) {
            continue;
        }
        bool show = e == fg && e->canvas->on;
        if (show) {
            mc_shell_keyboard_hide_locked();
            lv_obj_move_foreground(e->canvas->obj);
            lv_obj_invalidate(e->canvas->obj);
            e->canvas->dirty = false;
            pages = e->canvas->pages;
        }
        lv_obj_set_hidden(e->canvas->obj, !show);
    }
    mc_display_set_page_mode(pages);
}

bool mc_shell_canvas_on_locked(const mc_shell_entry_t *e)
{
    return e && e->canvas && e->canvas->on;
}

void mc_shell_canvas_destroy_locked(mc_shell_entry_t *e)
{
    mc_shell_canvas_t *c = e->canvas;
    if (!c) {
        return;
    }
    bool was_on = c->on;
    e->canvas = NULL;
    lv_obj_delete(c->obj);
    mc_mem_free(&s_quota, c->buf);
    mc_mem_free(&s_quota, c);
    if (was_on && mc_shell_foreground_locked() == e) {
        mc_shell_show_locked(NULL); /* not the empty app area of an ended app */
    }
}

/* ---- gate ops ------------------------------------------------------------- */

static mc_err_t canvas_show(const char *app_id, bool on)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e || !mc_display_ready() || !mc_shell_app_area()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_display_ui_lock();
    mc_err_t err = ensure_canvas(e);
    if (err == MC_OK && e->canvas->on != on) {
        e->canvas->on = on;
        if (mc_shell_foreground_locked() == e) {
            mc_shell_canvas_show_locked(e);
        }
    }
    mc_display_ui_unlock();
    return err;
}

static mc_err_t canvas_pages(const char *app_id, bool on)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e || !mc_display_ready() || !mc_shell_app_area()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_display_ui_lock();
    mc_err_t err = ensure_canvas(e);
    if (err == MC_OK) {
        e->canvas->pages = on;
        if (mc_shell_foreground_locked() == e) {
            mc_display_set_page_mode(on && e->canvas->on);
        }
    }
    mc_display_ui_unlock();
    return err;
}

static mc_err_t canvas_draw(const char *app_id, int32_t x, int32_t y, int32_t w, int32_t h, const uint8_t *px,
                            uint32_t stride, int32_t src_x, int32_t src_y)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e || !mc_display_ready() || !mc_shell_app_area()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_display_ui_lock();
    mc_err_t err = ensure_canvas(e);
    if (err == MC_OK) {
        mc_shell_canvas_t *c = e->canvas;
        for (int32_t r = 0; r < h; r++) {
            const uint8_t *src = px + (size_t)(src_y + r) * stride;
            uint8_t *dst = c->buf + (size_t)(y + r) * MC_DISPLAY_W + x;
            for (int32_t i = 0; i < w; i++) {
                uint32_t sx = (uint32_t)(src_x + i);
                dst[i] = LEVEL[(src[sx >> 2] >> (6 - 2 * (sx & 3))) & 3];
            }
        }
        mark(c, x, y, w, h);
    }
    mc_display_ui_unlock();
    return err;
}

static mc_err_t canvas_fill(const char *app_id, int32_t x, int32_t y, int32_t w, int32_t h, uint8_t level)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e || !mc_display_ready() || !mc_shell_app_area()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_display_ui_lock();
    mc_err_t err = ensure_canvas(e);
    if (err == MC_OK) {
        mc_shell_canvas_t *c = e->canvas;
        for (int32_t r = 0; r < h; r++) {
            memset(c->buf + (size_t)(y + r) * MC_DISPLAY_W + x, LEVEL[level & 3], (size_t)w);
        }
        mark(c, x, y, w, h);
    }
    mc_display_ui_unlock();
    return err;
}

static mc_err_t canvas_flush(const char *app_id)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e || !mc_display_ready() || !mc_shell_app_area()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_display_ui_lock();
    mc_shell_canvas_t *c = e->canvas;
    if (c && c->dirty) {
        lv_obj_invalidate_area(c->obj, &c->area); /* the canvas sits at 0/0: screen coordinates */
        c->dirty = false;
    }
    mc_display_ui_unlock();
    return MC_OK;
}

void mc_shell_canvas_fill_ops(mc_gate_ops_t *ops)
{
    ops->canvas_show = canvas_show;
    ops->canvas_draw = canvas_draw;
    ops->canvas_fill = canvas_fill;
    ops->canvas_flush = canvas_flush;
    ops->canvas_pages = canvas_pages;
}
