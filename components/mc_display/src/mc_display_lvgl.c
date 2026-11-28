/* LVGL integration of the display service. */
#include <string.h>

#include "lvgl.h"
#include "mc_fonts.h"
#include "mc_display_lvgl.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_clock.h"
#include "mc_mutex.h"
#include "mc_power.h"
#include "mc_tasks.h"

#ifdef ESP_PLATFORM
#include "esp_timer.h"
#else
#include <time.h>
#endif

static const char *TAG = "mc_display";

static mc_mutex_t s_ui_lock;
static bool s_lvgl_ready;
static lv_display_t *s_disp;
static mc_lock_t s_pointer_lock = MC_LOCK_INIT;
static struct {
    int x, y;
    bool pressed;
    bool raw;      /* finger down, as reported */
    bool suppress; /* ignore the finger until it lifts (it woke the device) */
    int64_t suppress_until; /* a touch starting before this uptime is that finger too */
} s_pointer;

/* ---- LVGL heap (LV_STDLIB_CUSTOM) on top of mc_mem ---------------------- */

static mc_mem_quota_t s_lv_heap;

void lv_mem_init(void)
{
    mc_mem_quota_init(&s_lv_heap, "os.lvgl", MC_DISPLAY_LVGL_HEAP_INTERNAL, MC_DISPLAY_LVGL_HEAP_PSRAM);
}

void lv_mem_deinit(void)
{
    mc_mem_release_all(&s_lv_heap);
}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    (void)mem;
    (void)bytes;
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool)
{
    (void)pool;
}

void *lv_malloc_core(size_t size)
{
    void *p = mc_mem_alloc(&s_lv_heap, MC_MEM_PSRAM, size);
    return p ? p : mc_mem_alloc(&s_lv_heap, MC_MEM_INTERNAL, size);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *r = mc_mem_realloc(&s_lv_heap, MC_MEM_PSRAM, p, new_size);
    if (!r && !p && new_size) {
        r = mc_mem_alloc(&s_lv_heap, MC_MEM_INTERNAL, new_size);
    }
    return r;
}

void lv_free_core(void *p)
{
    mc_mem_free(&s_lv_heap, p);
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon)
{
    memset(mon, 0, sizeof(*mon));
    size_t total = s_lv_heap.limit[MC_MEM_PSRAM] + s_lv_heap.limit[MC_MEM_INTERNAL];
    size_t used = s_lv_heap.used[MC_MEM_PSRAM] + s_lv_heap.used[MC_MEM_INTERNAL];
    mon->total_size = total;
    mon->free_size = total - used;
    mon->max_used = s_lv_heap.peak[MC_MEM_PSRAM] + s_lv_heap.peak[MC_MEM_INTERNAL];
    mon->used_pct = total ? (uint8_t)(used * 100u / total) : 0;
}

lv_result_t lv_mem_test_core(void)
{
    return LV_RESULT_OK;
}

/* ---- callbacks --------------------------------------------------------- */

static uint32_t tick_ms(void)
{
#ifdef ESP_PLATFORM
    return (uint32_t)(esp_timer_get_time() / 1000);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
#endif
}

static void log_cb(lv_log_level_t level, const char *buf)
{
    char line[160];
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) {
        n--;
    }
    if (n >= sizeof(line)) {
        n = sizeof(line) - 1;
    }
    memcpy(line, buf, n);
    line[n] = '\0';
    if (level >= LV_LOG_LEVEL_ERROR) {
        MC_LOGE("lvgl", "%s", line);
    } else {
        MC_LOGW("lvgl", "%s", line);
    }
}

/* LVGL rendered an area in 8-bit gray: round to 4 levels and, after the last
 * area of a frame, let the planner refresh the panel. */
static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    int32_t w = lv_area_get_width(area);
    uint32_t stride = lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_L8);
    for (int32_t y = area->y1; y <= area->y2; y++) {
        const uint8_t *row = px_map + (size_t)(y - area->y1) * stride;
        for (int32_t x = area->x1; x <= area->x2; x++) {
            mc_display_set_pixel((int)x, (int)y, mc_display_gray_from_l8(row[x - area->x1]));
        }
    }
    if (lv_display_flush_is_last(disp)) {
        mc_display_flush(false, NULL);
    }
    lv_display_flush_ready(disp);
}

static void pointer_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    mc_lock(&s_pointer_lock);
    data->point.x = s_pointer.x;
    data->point.y = s_pointer.y;
    data->state = s_pointer.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    mc_unlock(&s_pointer_lock);
}

/* ---- Mosscode theme ------------------------------------------------------
 * On top of the mono theme: no frames around buttons, bars and sliders, but
 * light gray surfaces (one of the 4 panel levels). Pressed buttons turn black
 * with white text, so a tap shows at once even on E-paper.
 */

#define MC_LIGHT_GRAY lv_color_hex(0xAAAAAA) /* exactly panel level 2 */

static lv_theme_t *s_theme;
static lv_style_t s_btn, s_btn_pressed, s_track, s_indicator, s_knob, s_switch_knob;
static lv_style_t s_input, s_input_focused, s_cursor, s_kb, s_key, s_key_pressed;

static void theme_styles_init(void)
{
    lv_style_init(&s_btn);
    lv_style_set_bg_color(&s_btn, MC_LIGHT_GRAY);
    lv_style_set_bg_opa(&s_btn, LV_OPA_COVER);
    lv_style_set_border_width(&s_btn, 0);
    lv_style_set_outline_width(&s_btn, 0);
    lv_style_set_shadow_width(&s_btn, 0);
    lv_style_set_radius(&s_btn, 10);
    lv_style_set_pad_ver(&s_btn, 12);
    lv_style_set_pad_hor(&s_btn, 16);
    lv_style_set_text_color(&s_btn, lv_color_black());

    lv_style_init(&s_btn_pressed);
    lv_style_set_bg_color(&s_btn_pressed, lv_color_black());
    lv_style_set_text_color(&s_btn_pressed, lv_color_white());

    lv_style_init(&s_track);
    lv_style_set_bg_color(&s_track, MC_LIGHT_GRAY);
    lv_style_set_bg_opa(&s_track, LV_OPA_COVER);
    lv_style_set_border_width(&s_track, 0);
    lv_style_set_outline_width(&s_track, 0);
    lv_style_set_radius(&s_track, LV_RADIUS_CIRCLE);

    lv_style_init(&s_indicator);
    lv_style_set_bg_color(&s_indicator, lv_color_black());
    lv_style_set_bg_opa(&s_indicator, LV_OPA_COVER);
    lv_style_set_border_width(&s_indicator, 0);
    lv_style_set_radius(&s_indicator, LV_RADIUS_CIRCLE);

    lv_style_init(&s_knob);
    lv_style_set_bg_color(&s_knob, lv_color_black());
    lv_style_set_bg_opa(&s_knob, LV_OPA_COVER);
    lv_style_set_border_width(&s_knob, 0);
    lv_style_set_radius(&s_knob, LV_RADIUS_CIRCLE);
    lv_style_set_pad_all(&s_knob, 6);

    lv_style_init(&s_switch_knob);
    lv_style_set_bg_color(&s_switch_knob, lv_color_white());
    lv_style_set_bg_opa(&s_switch_knob, LV_OPA_COVER);
    lv_style_set_border_color(&s_switch_knob, lv_color_black());
    lv_style_set_border_width(&s_switch_knob, 2);
    lv_style_set_radius(&s_switch_knob, LV_RADIUS_CIRCLE);
    lv_style_set_pad_all(&s_switch_knob, -3);

    /* Input: white with a line below; the cursor does not blink (blinking
     * would refresh the E-paper twice a second). */
    lv_style_init(&s_input);
    lv_style_set_bg_color(&s_input, lv_color_white());
    lv_style_set_bg_opa(&s_input, LV_OPA_COVER);
    lv_style_set_border_width(&s_input, 2);
    lv_style_set_border_side(&s_input, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_color(&s_input, lv_color_black());
    lv_style_set_radius(&s_input, 0);
    lv_style_set_pad_all(&s_input, 8);

    /* Focused: a thicker line instead of the mono theme's frame. */
    lv_style_init(&s_input_focused);
    lv_style_set_border_width(&s_input_focused, 4);
    lv_style_set_border_side(&s_input_focused, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_outline_width(&s_input_focused, 0);

    lv_style_init(&s_cursor);
    lv_style_set_anim_duration(&s_cursor, 0);
    lv_style_set_border_color(&s_cursor, lv_color_black());
    lv_style_set_border_width(&s_cursor, 2);
    lv_style_set_border_side(&s_cursor, LV_BORDER_SIDE_LEFT);

    /* Keyboard: light gray keys on white, pressed key black. */
    lv_style_init(&s_kb);
    lv_style_set_bg_color(&s_kb, lv_color_white());
    lv_style_set_bg_opa(&s_kb, LV_OPA_COVER);
    lv_style_set_border_width(&s_kb, 0);
    lv_style_set_border_side(&s_kb, LV_BORDER_SIDE_TOP);
    lv_style_set_radius(&s_kb, 0);
    lv_style_set_pad_all(&s_kb, 6);
    lv_style_set_pad_gap(&s_kb, 6);

    lv_style_init(&s_key);
    lv_style_set_bg_color(&s_key, MC_LIGHT_GRAY);
    lv_style_set_bg_opa(&s_key, LV_OPA_COVER);
    lv_style_set_border_width(&s_key, 0);
    lv_style_set_outline_width(&s_key, 0);
    lv_style_set_shadow_width(&s_key, 0);
    lv_style_set_radius(&s_key, 6);
    lv_style_set_text_color(&s_key, lv_color_black());

    lv_style_init(&s_key_pressed);
    lv_style_set_bg_color(&s_key_pressed, lv_color_black());
    lv_style_set_text_color(&s_key_pressed, lv_color_white());
}

static void theme_apply(lv_theme_t *th, lv_obj_t *obj)
{
    (void)th;
    if (lv_obj_check_type(obj, &lv_button_class)) {
        lv_obj_add_style(obj, &s_btn, 0);
        lv_obj_add_style(obj, &s_btn_pressed, LV_STATE_PRESSED);
    } else if (lv_obj_check_type(obj, &lv_bar_class)) {
        lv_obj_add_style(obj, &s_track, 0);
        lv_obj_add_style(obj, &s_indicator, LV_PART_INDICATOR);
    } else if (lv_obj_check_type(obj, &lv_slider_class)) {
        lv_obj_add_style(obj, &s_track, 0);
        lv_obj_add_style(obj, &s_indicator, LV_PART_INDICATOR);
        lv_obj_add_style(obj, &s_knob, LV_PART_KNOB);
    } else if (lv_obj_check_type(obj, &lv_textarea_class)) {
        lv_obj_add_style(obj, &s_input, 0);
        lv_obj_add_style(obj, &s_input_focused, LV_STATE_FOCUSED);
        lv_obj_add_style(obj, &s_cursor, LV_PART_CURSOR);
    } else if (lv_obj_check_type(obj, &lv_keyboard_class)) {
        lv_obj_add_style(obj, &s_kb, 0);
        lv_obj_add_style(obj, &s_key, LV_PART_ITEMS);
        lv_obj_add_style(obj, &s_key_pressed, LV_PART_ITEMS | LV_STATE_PRESSED);
    } else if (lv_obj_check_type(obj, &lv_switch_class)) {
        lv_obj_add_style(obj, &s_track, 0);
        lv_obj_add_style(obj, &s_indicator, LV_PART_INDICATOR | LV_STATE_CHECKED);
        lv_obj_add_style(obj, &s_switch_knob, LV_PART_KNOB);
    }
}

static void theme_init(lv_display_t *disp)
{
    lv_theme_t *mono = lv_theme_mono_init(disp, false, &mc_font_20);
    theme_styles_init();
    s_theme = lv_theme_create();
    if (!mono || !s_theme) {
        return;
    }
    lv_theme_copy(s_theme, mono);
    lv_theme_set_parent(s_theme, mono);
    lv_theme_set_apply_cb(s_theme, theme_apply);
    lv_display_set_theme(disp, s_theme);
}

/* ---- service API ------------------------------------------------------- */

mc_err_t mc_display_lvgl_init(mc_mem_quota_t *quota)
{
    mc_mutex_init(&s_ui_lock);
    lv_init();
    lv_tick_set_cb(tick_ms);
    lv_log_register_print_cb(log_cb);

    s_disp = lv_display_create(MC_DISPLAY_W, MC_DISPLAY_H);
    if (!s_disp) {
        return MC_ERR_NO_MEM;
    }
    void *buf = mc_mem_alloc(quota, MC_MEM_PSRAM, MC_DISPLAY_LVGL_BUF_BYTES);
    if (!buf) {
        buf = mc_mem_alloc(quota, MC_MEM_INTERNAL, MC_DISPLAY_LVGL_BUF_BYTES);
    }
    if (!buf) {
        MC_LOGE(TAG, "no memory for the LVGL draw buffer");
        return MC_ERR_NO_MEM;
    }
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_L8);
    lv_display_set_buffers(s_disp, buf, NULL, MC_DISPLAY_LVGL_BUF_BYTES, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(s_disp, flush_cb);

    theme_init(s_disp);
    /* Text font for everything: inherited from the screen, because the mono
     * theme does not apply its font to every widget. */
    lv_obj_set_style_text_font(lv_display_get_screen_active(s_disp), &mc_font_20, 0);

    lv_indev_t *pointer = lv_indev_create();
    if (pointer) {
        lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(pointer, pointer_read_cb);
        lv_indev_set_display(pointer, s_disp);
    }
    s_lvgl_ready = true;
    return MC_OK;
}

void mc_display_ui_lock(void)
{
    if (s_lvgl_ready) {
        mc_mutex_lock(&s_ui_lock);
    }
}

void mc_display_ui_unlock(void)
{
    if (s_lvgl_ready) {
        mc_mutex_unlock(&s_ui_lock);
    }
}

uint32_t mc_display_ui_step(void)
{
    if (!s_lvgl_ready) {
        return 1000;
    }
    mc_mutex_lock(&s_ui_lock);
    uint32_t next = lv_timer_handler();
    mc_mutex_unlock(&s_ui_lock);
    return next;
}

void mc_display_ui_render_now(void)
{
    if (!s_lvgl_ready) {
        return;
    }
    mc_mutex_lock(&s_ui_lock);
    lv_refr_now(s_disp);
    mc_mutex_unlock(&s_ui_lock);
}

void mc_display_pointer(int x, int y, bool pressed)
{
    int64_t now = mc_clock_uptime_ms();
    mc_lock(&s_pointer_lock);
    s_pointer.x = x;
    s_pointer.y = y;
    if (pressed && !s_pointer.raw && now < s_pointer.suppress_until) {
        s_pointer.suppress = true; /* the touch that woke the device, seen late */
    }
    s_pointer.raw = pressed;
    if (!pressed) {
        s_pointer.suppress = false;
    }
    s_pointer.pressed = pressed && !s_pointer.suppress;
    mc_unlock(&s_pointer_lock);
    if (pressed) {
        mc_power_activity();
    }
}

void mc_display_pointer_suppress(void)
{
    int64_t now = mc_clock_uptime_ms();
    mc_lock(&s_pointer_lock);
    s_pointer.suppress = s_pointer.raw;
    s_pointer.suppress_until = now + 300;
    s_pointer.pressed = false;
    mc_unlock(&s_pointer_lock);
}

static void ui_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t wait = mc_display_ui_step();
        mc_tasks_sleep_ms(wait < 20 ? 20 : wait > 100 ? 100 : wait);
    }
}

mc_err_t mc_display_ui_start_task(void)
{
    if (!s_lvgl_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_task_params_t p = {
        .owner = "os",
        .name = "ui",
        .fn = ui_task,
        .stack_bytes = 8192,
        .priority = 4,
    };
    return mc_tasks_start(&p);
}
