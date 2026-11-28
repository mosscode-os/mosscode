#include "mc_display.h"
#include "mc_test.h"

static int s_calls;
static mc_refresh_t s_mode;
static mc_rect_t s_area;
static mc_err_t s_fail_with;

static mc_err_t rec_refresh(void *ctx, mc_refresh_t mode, mc_rect_t area, const uint8_t *fb)
{
    (void)ctx;
    (void)fb;
    if (s_fail_with != MC_OK) {
        return s_fail_with;
    }
    s_calls++;
    s_mode = mode;
    s_area = area;
    return MC_OK;
}

static mc_refresh_t flush(bool force)
{
    mc_refresh_t done = MC_REFRESH_NONE;
    CHECK_EQ(mc_display_flush(force, &done), MC_OK);
    return done;
}

void test_display(void)
{
    CHECK_EQ(mc_display_flush(false, NULL), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_display_init(NULL), MC_ERR_INVALID_ARG);

    mc_display_panel_t panel = {.refresh = rec_refresh, .partial_gray = true};
    CHECK_EQ(mc_display_init(&panel), MC_OK);
    CHECK_EQ(mc_display_init(&panel), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_display_get_pixel(0, 0), MC_GRAY_WHITE);

    /* first flush is always full */
    CHECK_EQ(flush(false), MC_REFRESH_FULL);
    CHECK_EQ(s_area.w, MC_DISPLAY_W);
    CHECK_EQ(s_area.h, MC_DISPLAY_H);

    /* nothing changed: no refresh; writing the same value is no change */
    mc_display_set_pixel(5, 5, MC_GRAY_WHITE);
    int calls = s_calls;
    CHECK_EQ(flush(false), MC_REFRESH_NONE);
    CHECK_EQ(s_calls, calls);

    /* black and white change: fast partial of the changed area only */
    mc_display_fill_rect((mc_rect_t){10, 20, 30, 40}, MC_GRAY_BLACK);
    CHECK_EQ(mc_display_get_pixel(10, 20), MC_GRAY_BLACK);
    CHECK_EQ(mc_display_get_pixel(39, 59), MC_GRAY_BLACK);
    CHECK_EQ(mc_display_get_pixel(40, 60), MC_GRAY_WHITE);
    CHECK_EQ(flush(false), MC_REFRESH_FAST);
    CHECK_EQ(s_area.x, 10);
    CHECK_EQ(s_area.y, 20);
    CHECK_EQ(s_area.w, 30);
    CHECK_EQ(s_area.h, 40);

    /* gray pixels: gray partial; area is the union of all changes */
    mc_display_set_pixel(100, 100, MC_GRAY_LIGHT);
    mc_display_set_pixel(0, 0, MC_GRAY_BLACK);
    CHECK_EQ(flush(false), MC_REFRESH_GRAY);
    CHECK_EQ(s_area.x, 0);
    CHECK_EQ(s_area.w, 101);
    CHECK_EQ(s_area.h, 101);

    /* clipping */
    mc_display_fill_rect((mc_rect_t){-5, MC_DISPLAY_H - 2, 10, 10}, MC_GRAY_BLACK);
    CHECK_EQ(flush(false), MC_REFRESH_FAST);
    CHECK_EQ(s_area.x, 0);
    CHECK_EQ(s_area.y, MC_DISPLAY_H - 2);
    CHECK_EQ(s_area.w, 5);
    CHECK_EQ(s_area.h, 2);

    /* forced full refresh */
    CHECK_EQ(flush(true), MC_REFRESH_FULL);
    mc_display_stats_t st;
    mc_display_get_stats(&st);
    CHECK_EQ(st.partial_since_full, 0);
    CHECK_EQ(st.full, 2);

    /* after MC_DISPLAY_PARTIAL_LIMIT partials the next one becomes full */
    for (int i = 0; i < MC_DISPLAY_PARTIAL_LIMIT; i++) {
        mc_display_set_pixel(200, 200, i % 2 ? MC_GRAY_WHITE : MC_GRAY_BLACK);
        CHECK_EQ(flush(false), MC_REFRESH_FAST);
    }
    mc_display_set_pixel(201, 200, MC_GRAY_BLACK);
    CHECK_EQ(flush(false), MC_REFRESH_FULL);

    /* large change: full */
    mc_display_fill_rect((mc_rect_t){0, 0, MC_DISPLAY_W, MC_DISPLAY_H * 2 / 3}, MC_GRAY_BLACK);
    CHECK_EQ(flush(false), MC_REFRESH_FULL);

    /* failed refresh keeps the changes for the next flush */
    mc_display_set_pixel(300, 300, MC_GRAY_WHITE);
    s_fail_with = MC_ERR_IO;
    CHECK_EQ(mc_display_flush(false, NULL), MC_ERR_IO);
    s_fail_with = MC_OK;
    CHECK_EQ(flush(false), MC_REFRESH_FAST);
    CHECK_EQ(s_area.x, 300);
}

/* Runs after test_display: LVGL renders into the framebuffer and the planner
 * refreshes only what changed. */
#include "lvgl.h"

void test_display_lvgl(void)
{
    mc_display_ui_lock();
    lv_obj_t *label = lv_label_create(lv_screen_active());
    lv_label_set_text(label, "Mosscode");
    lv_obj_set_pos(label, 100, 300);
    mc_display_ui_unlock();

    int calls = s_calls;
    mc_display_ui_render_now();
    CHECK(s_calls > calls);
    CHECK_EQ(mc_display_get_pixel(5, 5), MC_GRAY_WHITE); /* LVGL painted the page white */

    /* some text pixels are dark */
    int dark = 0;
    for (int y = 300; y < 330; y++) {
        for (int x = 100; x < 220; x++) {
            dark += mc_display_get_pixel(x, y) == MC_GRAY_BLACK;
        }
    }
    CHECK(dark > 50);

    /* changing the text refreshes only around the label */
    mc_display_ui_lock();
    lv_label_set_text(label, "Moos");
    mc_display_ui_unlock();
    calls = s_calls;
    mc_display_ui_render_now();
    CHECK(s_calls > calls);
    CHECK(s_mode == MC_REFRESH_FAST || s_mode == MC_REFRESH_GRAY);
    CHECK(s_area.x >= 100);
    CHECK(s_area.y >= 300);
    CHECK(s_area.w < 200);
    CHECK(s_area.h < 60);

    /* nothing changed: no refresh */
    calls = s_calls;
    mc_display_ui_render_now();
    CHECK_EQ(s_calls, calls);
    CHECK(mc_display_ui_step() > 0);
}

void test_display_gray(void)
{
    CHECK_EQ(mc_display_gray_from_l8(0), MC_GRAY_BLACK);
    CHECK_EQ(mc_display_gray_from_l8(42), MC_GRAY_BLACK);
    CHECK_EQ(mc_display_gray_from_l8(43), MC_GRAY_DARK);
    CHECK_EQ(mc_display_gray_from_l8(85), MC_GRAY_DARK);
    CHECK_EQ(mc_display_gray_from_l8(127), MC_GRAY_DARK);
    CHECK_EQ(mc_display_gray_from_l8(128), MC_GRAY_LIGHT);
    CHECK_EQ(mc_display_gray_from_l8(170), MC_GRAY_LIGHT);
    CHECK_EQ(mc_display_gray_from_l8(213), MC_GRAY_WHITE);
    CHECK_EQ(mc_display_gray_from_l8(255), MC_GRAY_WHITE);
}
