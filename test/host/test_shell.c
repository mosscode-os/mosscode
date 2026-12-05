#include <stdatomic.h>
#include <time.h>

#include "mc_display.h"
#include "lvgl.h"
#include "mc_kbd.h"
#include "mc_lang.h"
#include "mc_shell_internal.h"
#include "test_texts.h"
#include "mc_notify.h"
#include "mc_shell.h"
#include "mc_tasks.h"
#include "mc_test.h"

static atomic_int s_release;
static atomic_int s_ran;

static mc_err_t waiting_main(mc_app_t *app)
{
    (void)app;
    atomic_fetch_add(&s_ran, 1);
    while (!atomic_load(&s_release)) {
    }
    return MC_OK;
}

static const mc_app_manifest_t s_manifest = {
    .id = "test.shell", .name = "Shell-Test", .version = "1.0.0", .stack_kib = 4,
};

static void sleep_ms(int ms)
{
    struct timespec ts = {.tv_sec = 0, .tv_nsec = ms * 1000000L};
    nanosleep(&ts, NULL);
}

/* Runs after the gate is sealed and the display is up. */
void test_shell(void)
{
    mc_shell_app_t app = {.manifest = &s_manifest, .main = waiting_main};
    CHECK_EQ(mc_shell_register(NULL), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_shell_register(&app), MC_OK);
    CHECK_EQ(mc_shell_register(&app), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_shell_app_count(), 1);

    CHECK_EQ(mc_shell_launch("test.unknown"), MC_ERR_NOT_FOUND);
    CHECK(!mc_shell_running("test.shell"));
    CHECK_EQ(mc_shell_launch("test.shell"), MC_OK);
    CHECK(mc_shell_running("test.shell"));
    CHECK_EQ(mc_shell_launch("test.shell"), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_tasks_count("test.shell"), 1);

    atomic_store(&s_release, 1);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK(!mc_shell_running("test.shell"));
    CHECK_EQ(atomic_load(&s_ran), 1);

    /* can run again after it ended */
    CHECK_EQ(mc_shell_launch("test.shell"), MC_OK);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK_EQ(atomic_load(&s_ran), 2);

    /* unregister: not while it runs, then the slot can be used again */
    atomic_store(&s_release, 0);
    CHECK_EQ(mc_shell_launch("test.shell"), MC_OK);
    CHECK_EQ(mc_shell_unregister("test.shell"), MC_ERR_INVALID_STATE);
    atomic_store(&s_release, 1);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK_EQ(mc_shell_unregister("test.shell"), MC_OK);
    CHECK_EQ(mc_shell_unregister("test.shell"), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_shell_app_count(), 0);
    CHECK_EQ(mc_shell_launch("test.shell"), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_shell_register(&app), MC_OK);
    CHECK_EQ(mc_shell_launch("test.shell"), MC_OK);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK_EQ(atomic_load(&s_ran), 4);

    /* home screen, then a notification shows up after the UI timer ran */
    CHECK_EQ(mc_shell_ui_start(), MC_OK);
    CHECK_EQ(mc_shell_ui_start(), MC_ERR_INVALID_STATE);
    mc_display_ui_render_now();

    mc_display_stats_t before, after;
    mc_display_get_stats(&before);
    CHECK_EQ(mc_notify_post("test.shell", "Neue Nachricht"), MC_OK);
    sleep_ms(300);
    mc_display_ui_step();
    mc_display_ui_render_now();
    mc_display_get_stats(&after);
    CHECK(after.fast + after.gray + after.full > before.fast + before.gray + before.full);
    mc_notify_clear();
}

/* ---- app UI through the gate ------------------------------------------- */

static atomic_int s_ui_result; /* 0 pending, 1 ok, -n failed at check n */
static atomic_int s_fg_seen;

#define UI_CHECK(cond)                          \
    do {                                        \
        step++;                                 \
        if (!(cond)) {                          \
            atomic_store(&s_ui_result, -step);  \
            return MC_ERR_IO;                   \
        }                                       \
    } while (0)

static mc_err_t ui_main(mc_app_t *app)
{
    int step = 0;
    mc_ui_id_t text, list, item, sw, bar;
    int32_t v = -1;
    mc_ui_event_t ev;
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "a", &text) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_LIST, NULL, &list) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, list, MC_UI_LIST_ITEM, "x", &item) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_LIST_ITEM, "x", NULL) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_add(app, text, MC_UI_TEXT, "x", NULL) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, (mc_ui_kind_t)99, "x", NULL) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_SWITCH, "s", &sw) == MC_OK);
    UI_CHECK(mc_gate_ui_set_value(app, sw, 1) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, sw, &v) == MC_OK && v == 1);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_PROGRESS, NULL, &bar) == MC_OK);
    UI_CHECK(mc_gate_ui_set_value(app, bar, 150) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, bar, &v) == MC_OK && v == 100);
    UI_CHECK(mc_gate_ui_set_value(app, text, 1) == MC_ERR_INVALID_ARG);
    mc_ui_id_t slider, big;
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_SLIDER, NULL, &slider) == MC_OK);
    UI_CHECK(mc_gate_ui_set_value(app, slider, -5) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, slider, &v) == MC_OK && v == 0);
    UI_CHECK(mc_gate_ui_set_value(app, slider, 64) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, slider, &v) == MC_OK && v == 64);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_BIG, "12:00", &big) == MC_OK);
    UI_CHECK(mc_gate_ui_set_text(app, big, "12:01") == MC_OK);
    UI_CHECK(mc_gate_ui_set_value(app, big, 1) == MC_ERR_INVALID_ARG);
    mc_ui_id_t input;
    char buf[16];
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_INPUT, "Platzhalter", &input) == MC_OK);
    UI_CHECK(mc_gate_ui_get_text(app, input, buf, sizeof(buf)) == MC_OK && buf[0] == '\0');
    UI_CHECK(mc_gate_ui_set_text(app, input, "Grüße") == MC_OK);
    UI_CHECK(mc_gate_ui_get_text(app, input, buf, sizeof(buf)) == MC_OK && strcmp(buf, "Grüße") == 0);
    UI_CHECK(mc_gate_ui_get_text(app, input, buf, 4) == MC_ERR_BUF_TOO_SMALL && strcmp(buf, "Gr") == 0); /* not half an ü */
    UI_CHECK(mc_gate_ui_get_text(app, input, NULL, 4) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_get_text(app, big, buf, sizeof(buf)) == MC_OK && strcmp(buf, "12:01") == 0);
    UI_CHECK(mc_gate_ui_get_text(app, slider, buf, sizeof(buf)) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_set_value(app, input, 1) == MC_ERR_INVALID_ARG);
    /* gate ABI 0.20: text area, several lines, at most MC_UI_TEXTAREA_MAX_CHARS */
    mc_ui_id_t area;
    static char long_in[MC_UI_TEXTAREA_MAX_CHARS + 40], long_out[MC_UI_TEXTAREA_BUF];
    memset(long_in, 'm', sizeof(long_in) - 1);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXTAREA, "Nachricht", &area) == MC_OK);
    UI_CHECK(mc_gate_ui_get_text(app, area, buf, sizeof(buf)) == MC_OK && buf[0] == '\0');
    UI_CHECK(mc_gate_ui_set_text(app, area, "Grüße aus dem Moos") == MC_OK);
    UI_CHECK(mc_gate_ui_get_text(app, area, long_out, sizeof(long_out)) == MC_OK &&
             strcmp(long_out, "Grüße aus dem Moos") == 0);
    UI_CHECK(mc_gate_ui_set_text(app, area, long_in) == MC_OK);
    UI_CHECK(mc_gate_ui_get_text(app, area, long_out, sizeof(long_out)) == MC_OK &&
             strlen(long_out) <= MC_UI_TEXTAREA_MAX_CHARS && strlen(long_out) > MC_UI_INPUT_MAX_CHARS);
    UI_CHECK(mc_gate_ui_set_value(app, area, 1) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_remove(app, area) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, (mc_ui_kind_t)(MC_UI_TABS + 1), "", NULL) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_set_text(app, item, "y") == MC_OK);
    UI_CHECK(mc_gate_ui_set_text(app, bar, "y") == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_remove(app, list) == MC_OK);
    UI_CHECK(mc_gate_ui_set_text(app, item, "z") == MC_ERR_NOT_FOUND); /* went with the list */
    UI_CHECK(mc_gate_ui_remove(app, 999) == MC_ERR_NOT_FOUND);
    UI_CHECK(mc_gate_ui_next_event(app, &ev, 10) == MC_ERR_TIMEOUT);

    /* page: shows as much as fits and says how much */
    static char long_text[4000];
    for (size_t i = 0; i + 6 < sizeof(long_text); i += 6) {
        memcpy(long_text + i, "Moose ", 6);
    }
    mc_ui_id_t page;
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_PAGE, "kurz", &page) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, page, &v) == MC_OK && v == 4);
    UI_CHECK(mc_gate_ui_set_text(app, page, long_text) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, page, &v) == MC_OK && v > 100 && v < (int32_t)strlen(long_text));
    UI_CHECK(v % 6 == 0); /* lines end after whole words */
    int32_t normal = v;
    UI_CHECK(mc_gate_ui_set_value(app, page, 1) == MC_OK); /* large text: less fits */
    UI_CHECK(mc_gate_ui_set_text(app, page, long_text) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, page, &v) == MC_OK && v > 0 && v < normal);
    UI_CHECK(mc_gate_ui_set_value(app, page, 2) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_set_text(app, page, "") == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, page, &v) == MC_OK && v == 0);
    UI_CHECK(mc_gate_ui_remove(app, page) == MC_OK);

    /* gate ABI 0.10: cards, rows with two lines, icon and count, bubbles, choice, chips */
    mc_ui_id_t card, clist, row, bubble, choice, chips, div, img;
    char line[64];
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CARD, NULL, &card) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, card, MC_UI_CARD, NULL, NULL) == MC_ERR_INVALID_ARG); /* no card in a card */
    UI_CHECK(mc_gate_ui_add(app, card, MC_UI_SWITCH, "Licht", &sw) == MC_OK);
    UI_CHECK(mc_gate_ui_set_icon(app, sw, MC_ICON_SETTINGS) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, card, MC_UI_LIST, NULL, &clist) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, clist, MC_UI_LIST_ITEM, "Anna\nBin am Bach", &row) == MC_OK);
    UI_CHECK(mc_gate_ui_get_text(app, row, line, sizeof(line)) == MC_OK && strcmp(line, "Anna\nBin am Bach") == 0);
    UI_CHECK(mc_gate_ui_set_text(app, row, "Bert") == MC_OK);
    UI_CHECK(mc_gate_ui_get_text(app, row, line, sizeof(line)) == MC_OK && strcmp(line, "Bert") == 0);
    UI_CHECK(mc_gate_ui_set_value(app, row, 3) == MC_OK); /* count */
    UI_CHECK(mc_gate_ui_set_value(app, row, 0) == MC_OK);
    UI_CHECK(mc_gate_ui_set_icon(app, row, "AB") == MC_OK);  /* initials */
    UI_CHECK(mc_gate_ui_set_icon(app, row, "") == MC_OK);    /* removed */
    UI_CHECK(mc_gate_ui_set_icon(app, row, "zu lang für ein Symbol") == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_set_icon(app, text, MC_ICON_BELL) == MC_ERR_INVALID_ARG); /* text has none */
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_BUBBLE, "Hallo\n10:02 · zugestellt", &bubble) == MC_OK);
    UI_CHECK(mc_gate_ui_set_value(app, bubble, 1) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, bubble, &v) == MC_OK && v == 1);
    UI_CHECK(mc_gate_ui_get_text(app, bubble, line, sizeof(line)) == MC_OK && strcmp(line, "Hallo\n10:02 · zugestellt") == 0);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CHOICE, "1 min|2 min|nie", &choice) == MC_OK);
    UI_CHECK(mc_gate_ui_set_value(app, choice, 2) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, choice, &v) == MC_OK && v == 2);
    UI_CHECK(mc_gate_ui_set_text(app, choice, "an|aus") == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_CHIPS, "OK|Bin unterwegs", &chips) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_DIVIDER, "Heute", &div) == MC_OK);
    UI_CHECK(mc_gate_ui_get_text(app, div, line, sizeof(line)) == MC_OK && strcmp(line, "Heute") == 0);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "moos", &img) == MC_OK);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "gibt es nicht", NULL) == MC_ERR_NOT_FOUND);
    /* gate ABI 0.21: drawn pictures and a tab bar */
    static uint8_t px[(MC_GATE_IMAGE_MAX_W / 4) * 40];
    memset(px, 0x1B, sizeof(px)); /* black, dark, light, white */
    mc_ui_id_t pic = 0, tabs = 0;
    UI_CHECK(mc_gate_ui_set_image(app, img, 4, 1, px, 1) == MC_ERR_INVALID_ARG); /* the moss is built in */
    UI_CHECK(mc_gate_ui_add(app, card, MC_UI_IMAGE, "", &pic) == MC_OK);
    UI_CHECK(mc_gate_ui_set_image(app, pic, MC_GATE_IMAGE_MAX_W, 40, px, sizeof(px)) == MC_OK);
    UI_CHECK(mc_gate_ui_set_image(app, pic, 7, 3, px, 6) == MC_OK); /* replaced */
    UI_CHECK(mc_gate_ui_set_image(app, pic, 7, 3, px, 5) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_set_image(app, pic, MC_GATE_IMAGE_MAX_W + 1, 1, px, sizeof(px)) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_set_image(app, text, 4, 1, px, 1) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_set_image(app, 999, 4, 1, px, 1) == MC_ERR_NOT_FOUND);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_IMAGE, "file:bild.mci", NULL) == MC_ERR_DENIED); /* no SD */
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TABS, "Chats|Kontakte|Karte", &tabs) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, tabs, &v) == MC_OK && v == 0);
    UI_CHECK(mc_gate_ui_set_value(app, tabs, 2) == MC_OK);
    UI_CHECK(mc_gate_ui_get_value(app, tabs, &v) == MC_OK && v == 2);
    UI_CHECK(mc_gate_ui_set_text(app, tabs, "Heute|Woche") == MC_OK);
    UI_CHECK(mc_gate_ui_remove(app, tabs) == MC_OK);
    mc_ui_id_t qr = 0;
    UI_CHECK(mc_gate_ui_add(app, card, MC_UI_QR, "meshcore://contact/add?name=Moos&type=1", &qr) == MC_OK);
    UI_CHECK(mc_gate_ui_set_text(app, qr, "meshcore://channel/add?name=%23moos") == MC_OK);
    UI_CHECK(mc_gate_ui_set_text(app, qr, "") == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_QR, "", NULL) == MC_ERR_INVALID_ARG);
    UI_CHECK(mc_gate_ui_remove(app, card) == MC_OK);
    UI_CHECK(mc_gate_ui_set_text(app, row, "z") == MC_ERR_NOT_FOUND); /* went with the card and its list */
    UI_CHECK(mc_gate_ui_get_value(app, sw, &v) == MC_ERR_NOT_FOUND);
    atomic_store(&s_ui_result, 1);

    for (;;) {
        if (mc_gate_ui_next_event(app, &ev, MC_UI_WAIT_FOREVER) != MC_OK) {
            return MC_ERR_IO;
        }
        if (ev.kind == MC_UI_EV_FOREGROUND) {
            atomic_store(&s_fg_seen, 1);
        } else if (ev.kind == MC_UI_EV_QUIT) {
            return MC_OK;
        }
    }
}

static const mc_app_manifest_t s_ui_manifest = {
    .id = "test.ui", .name = "UI-Test", .version = "1.0.0", .stack_kib = 4,
};

static bool wait_for(atomic_int *flag, int ms)
{
    for (int t = 0; t < ms && !atomic_load(flag); t += 10) {
        sleep_ms(10);
    }
    return atomic_load(flag) != 0;
}

/* Runs after test_shell: shell UI is up. */
void test_shell_app_ui(void)
{
    mc_shell_app_t app = {.manifest = &s_ui_manifest, .main = ui_main};
    CHECK_EQ(mc_shell_register(&app), MC_OK);
    CHECK_EQ(mc_shell_stop("test.ui"), MC_ERR_INVALID_STATE);
    CHECK(mc_shell_foreground() == NULL);

    CHECK_EQ(mc_shell_open("test.ui"), MC_OK);
    CHECK_STR(mc_shell_foreground(), "test.ui");
    CHECK(wait_for(&s_ui_result, 2000));
    CHECK_EQ(atomic_load(&s_ui_result), 1);
    mc_display_ui_render_now();
    /* it built its page and now waits for events */
    bool idle = false;
    for (int t = 0; t < 2000 && !(idle = mc_shell_apps_idle()); t += 10) {
        mc_display_ui_step(); /* the shell's UI timer shows pending changes */
        sleep_ms(10);
    }
    CHECK(idle);

    /* opening a running app brings it to the front and tells it so */
    CHECK_EQ(mc_shell_open("test.ui"), MC_OK);
    CHECK(wait_for(&s_fg_seen, 2000));

    /* stop: the app ends, its page goes and the home screen comes back */
    CHECK_EQ(mc_shell_stop("test.ui"), MC_OK);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK(!mc_shell_running("test.ui"));
    CHECK(mc_shell_foreground() == NULL);
    mc_display_ui_render_now();
}

/* ---- canvas ---------------------------------------------------------------- */

static atomic_int s_cv_step;   /* > 0: drawn; < 0: failed check */
static atomic_int s_cv_tap;    /* x << 16 | y + 1 of the last tap */
static atomic_int s_cv_quit;

static mc_err_t canvas_main(mc_app_t *app)
{
    int step = 0;
#define CV_CHECK(cond)                         \
    do {                                       \
        step++;                                \
        if (!(cond)) {                         \
            atomic_store(&s_cv_step, -step);   \
            return MC_ERR_IO;                  \
        }                                      \
    } while (0)
    mc_ui_id_t text = 0;
    CV_CHECK(mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "Seite", &text) == MC_OK);
    CV_CHECK(mc_gate_canvas_fill(app, 0, 0, MC_GATE_CANVAS_W, MC_GATE_CANVAS_H, MC_GATE_CANVAS_BLACK) == MC_OK);
    /* 4 x 2 pixels: white, light, dark, black / black, dark, light, white */
    static const uint8_t px[2] = {0xE4, 0x1B};
    CV_CHECK(mc_gate_canvas_draw(app, 10, 20, 4, 2, px, sizeof(px)) == MC_OK);
    /* cut off at the left edge: only the last two pixels land at 0 and 1 */
    CV_CHECK(mc_gate_canvas_draw(app, -2, 30, 4, 1, px, 1) == MC_OK);
    CV_CHECK(mc_gate_canvas_show(app, true) == MC_OK);
    CV_CHECK(mc_gate_canvas_flush(app) == MC_OK);
    atomic_store(&s_cv_step, step);
    for (;;) {
        mc_ui_event_t ev;
        if (mc_gate_ui_next_event(app, &ev, MC_UI_WAIT_FOREVER) != MC_OK) {
            return MC_ERR_IO;
        }
        if (ev.kind == MC_UI_EV_TAP) {
            atomic_store(&s_cv_tap, ev.value + 1);
        } else if (ev.kind == MC_UI_EV_QUIT) {
            atomic_store(&s_cv_quit, 1);
            return MC_OK;
        }
    }
#undef CV_CHECK
}

static const mc_app_manifest_t s_cv_manifest = {
    .id = "test.canvas", .name = "Canvas-Test", .version = "1.0.0", .stack_kib = 4, .caps = MC_CAP_CANVAS,
};

/* Presses for @p hold_ms and lets LVGL read the pointer meanwhile. */
static void tap(int x, int y, int hold_ms)
{
    mc_display_pointer(x, y, true);
    for (int t = 0; t <= hold_ms + 40; t += 20) {
        sleep_ms(20);
        mc_display_ui_step();
    }
    mc_display_pointer(x, y, false);
    for (int t = 0; t < 100; t += 20) {
        sleep_ms(20);
        mc_display_ui_step();
    }
}

/* Runs after test_shell_app_ui: shell UI is up, no app in front. */
void test_shell_canvas(void)
{
    mc_shell_app_t app = {.manifest = &s_cv_manifest, .main = canvas_main};
    CHECK_EQ(mc_shell_register(&app), MC_OK);
    CHECK_EQ(mc_shell_open("test.canvas"), MC_OK);
    CHECK(wait_for(&s_cv_step, 2000));
    CHECK(atomic_load(&s_cv_step) > 0);
    mc_display_ui_render_now();

    /* the canvas covers the whole screen, status bar included */
    CHECK_EQ(mc_display_get_pixel(0, 0), MC_GRAY_BLACK);
    CHECK_EQ(mc_display_get_pixel(MC_DISPLAY_W - 1, MC_DISPLAY_H - 1), MC_GRAY_BLACK);
    CHECK_EQ(mc_display_get_pixel(10, 20), MC_GRAY_WHITE);
    CHECK_EQ(mc_display_get_pixel(11, 20), MC_GRAY_LIGHT);
    CHECK_EQ(mc_display_get_pixel(12, 20), MC_GRAY_DARK);
    CHECK_EQ(mc_display_get_pixel(13, 20), MC_GRAY_BLACK);
    CHECK_EQ(mc_display_get_pixel(10, 21), MC_GRAY_BLACK);
    CHECK_EQ(mc_display_get_pixel(13, 21), MC_GRAY_WHITE);
    CHECK_EQ(mc_display_get_pixel(0, 30), MC_GRAY_DARK);
    CHECK_EQ(mc_display_get_pixel(1, 30), MC_GRAY_BLACK);

    /* a tap goes to the app with its position */
    tap(123, 456, 0);
    CHECK(wait_for(&s_cv_tap, 2000));
    CHECK_EQ(atomic_load(&s_cv_tap) - 1, 123 << 16 | 456);

    /* a long press leaves the app: without BACKGROUND it is paused, not ended */
    tap(200, 200, 1000);
    CHECK(mc_shell_foreground() == NULL);
    CHECK(mc_shell_running("test.canvas"));
    CHECK_EQ(mc_shell_paused_count(), 1);
    CHECK_EQ(mc_shell_end_paused("test.canvas", 3000), MC_OK);
    CHECK(wait_for(&s_cv_quit, 2000));
    CHECK(mc_tasks_wait_idle(2000));
    mc_display_ui_render_now();
    CHECK(mc_display_get_pixel(0, 0) != MC_GRAY_BLACK || mc_display_get_pixel(479, 799) != MC_GRAY_BLACK);
    CHECK_EQ(mc_shell_unregister("test.canvas"), MC_OK);
}

/* ---- pausing ----------------------------------------------------------------
 * Four apps without BACKGROUND; each counts what it gets. Waits have a short
 * timeout, so a paused app that still ran would count timeouts. */
enum { PA_N = 4 };
static atomic_int s_pa_bg[PA_N], s_pa_fg[PA_N], s_pa_quit[PA_N], s_pa_timeouts[PA_N], s_pa_ready[PA_N];

static mc_err_t pa_main(mc_app_t *app, int i)
{
    mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "pause", NULL);
    atomic_store(&s_pa_ready[i], 1);
    for (;;) {
        mc_ui_event_t ev;
        mc_err_t err = mc_gate_ui_next_event(app, &ev, 50);
        if (err == MC_ERR_TIMEOUT) {
            atomic_fetch_add(&s_pa_timeouts[i], 1);
            continue;
        }
        if (err != MC_OK) {
            return err;
        }
        if (ev.kind == MC_UI_EV_BACKGROUND) {
            atomic_fetch_add(&s_pa_bg[i], 1);
        } else if (ev.kind == MC_UI_EV_FOREGROUND) {
            atomic_fetch_add(&s_pa_fg[i], 1);
        } else if (ev.kind == MC_UI_EV_QUIT) {
            atomic_fetch_add(&s_pa_quit[i], 1);
            return MC_OK;
        }
    }
}

static mc_err_t pa_main0(mc_app_t *app) { return pa_main(app, 0); }
static mc_err_t pa_main1(mc_app_t *app) { return pa_main(app, 1); }
static mc_err_t pa_main2(mc_app_t *app) { return pa_main(app, 2); }
static mc_err_t pa_main3(mc_app_t *app) { return pa_main(app, 3); }

static const mc_app_manifest_t s_pa_manifest[PA_N] = {
    {.id = "test.pause0", .name = "P0", .version = "1.0.0", .stack_kib = 4},
    {.id = "test.pause1", .name = "P1", .version = "1.0.0", .stack_kib = 4},
    {.id = "test.pause2", .name = "P2", .version = "1.0.0", .stack_kib = 4},
    {.id = "test.pause3", .name = "P3", .version = "1.0.0", .stack_kib = 4},
};

static void pa_leave(void)
{
    mc_display_ui_lock();
    mc_shell_leave_locked();
    mc_display_ui_unlock();
}

/* Apps without BACKGROUND are paused when left, come back as they were, and
 * the one paused longest ends when a fourth is paused. */
void test_shell_pause(void)
{
    mc_err_t (*mains[PA_N])(mc_app_t *) = {pa_main0, pa_main1, pa_main2, pa_main3};
    for (int i = 0; i < PA_N; i++) {
        mc_shell_app_t app = {.manifest = &s_pa_manifest[i], .main = mains[i]};
        CHECK_EQ(mc_shell_register(&app), MC_OK);
    }
    CHECK_EQ(mc_shell_open("test.pause0"), MC_OK);
    CHECK(wait_for(&s_pa_ready[0], 2000));
    pa_leave();
    CHECK(wait_for(&s_pa_bg[0], 2000)); /* it may store its state */
    sleep_ms(100);
    int before = atomic_load(&s_pa_timeouts[0]);
    sleep_ms(400); /* about eight timeouts if it still ran */
    CHECK_EQ(atomic_load(&s_pa_timeouts[0]), before);
    CHECK(mc_shell_running("test.pause0"));
    CHECK_EQ(mc_shell_paused_count(), 1);
    /* opened again: the same run goes on */
    CHECK_EQ(mc_shell_open("test.pause0"), MC_OK);
    CHECK(wait_for(&s_pa_fg[0], 2000));
    CHECK_EQ(mc_shell_paused_count(), 0);
    sleep_ms(200);
    CHECK(atomic_load(&s_pa_timeouts[0]) > before); /* runs again */
    pa_leave();
    /* three more paused: the oldest (pause0) ends */
    for (int i = 1; i < PA_N; i++) {
        CHECK_EQ(mc_shell_open(s_pa_manifest[i].id), MC_OK);
        CHECK(wait_for(&s_pa_ready[i], 2000));
        pa_leave();
    }
    CHECK(wait_for(&s_pa_quit[0], 3000));
    for (int t = 0; t < 100 && mc_shell_running("test.pause0"); t++) {
        sleep_ms(20);
    }
    CHECK(!mc_shell_running("test.pause0"));
    CHECK_EQ(mc_shell_paused_count(), 3);
    for (int i = 1; i < PA_N; i++) {
        CHECK_EQ(atomic_load(&s_pa_quit[i]), 0);
        CHECK_EQ(mc_shell_end_paused(s_pa_manifest[i].id, 3000), MC_OK);
        CHECK_EQ(atomic_load(&s_pa_quit[i]), 1);
    }
    CHECK_EQ(mc_shell_paused_count(), 0);
    for (int i = 0; i < PA_N; i++) {
        CHECK_EQ(mc_shell_unregister(s_pa_manifest[i].id), MC_OK);
    }
}

/* A C app that ignores QUIT cannot be stopped by force: the user is told. */
static atomic_int s_stubborn_release;

static mc_err_t stubborn_main(mc_app_t *app)
{
    (void)app;
    while (!atomic_load(&s_stubborn_release)) {
        sleep_ms(5);
    }
    return MC_OK;
}

static const mc_app_manifest_t s_stubborn = {.id = "test.stubborn", .name = "Stur", .stack_kib = 4};

void test_shell_stop_timeout(void)
{
    mc_shell_set_quit_timeout(100);
    mc_shell_app_t app = {.manifest = &s_stubborn, .main = stubborn_main};
    CHECK_EQ(mc_shell_register(&app), MC_OK);
    CHECK_EQ(mc_shell_launch("test.stubborn"), MC_OK);
    CHECK(!mc_shell_apps_idle()); /* busy without waiting for events */
    CHECK_EQ(mc_shell_stop("test.stubborn"), MC_OK);
    sleep_ms(400);
    CHECK(mc_shell_running("test.stubborn"));
    mc_notification_t n;
    CHECK_EQ(mc_notify_list(&n, 1), 1);
    CHECK_STR(n.app_id, "test.stubborn");
    CHECK_STR(n.text, "Reagiert nicht. Ein Neustart des Geräts beendet sie.");
    atomic_store(&s_stubborn_release, 1);
    CHECK(mc_tasks_wait_idle(2000));
    CHECK(!mc_shell_running("test.stubborn"));
    CHECK_EQ(mc_shell_stop("test.stubborn"), MC_ERR_INVALID_STATE);
    mc_shell_set_quit_timeout(MC_SHELL_QUIT_TIMEOUT_MS);
}

/* ---- language change ------------------------------------------------------ */

static atomic_int s_lang_runs;

static mc_err_t quit_main(mc_app_t *app)
{
    atomic_fetch_add(&s_lang_runs, 1);
    mc_ui_event_t ev;
    for (;;) {
        if (mc_gate_ui_next_event(app, &ev, 1000) == MC_OK && ev.kind == MC_UI_EV_QUIT) {
            return MC_OK;
        }
    }
}

static const mc_app_manifest_t s_lang_app = {
    .id = "test.lang", .name = "Hallo", .version = "1.0.0", .stack_kib = 8,
    .texts = &test_texts, .name_text = T_GREETING,
};

static void ui_steps(int n)
{
    for (int i = 0; i < n; i++) {
        sleep_ms(260);
        mc_display_ui_step();
    }
}

/* A new language: names follow, the foreground app ends and comes back. */
void test_shell_lang(void)
{
    mc_shell_app_t app = {.manifest = &s_lang_app, .main = quit_main};
    CHECK_EQ(mc_shell_register(&app), MC_OK);
    CHECK_STR(mc_shell_display_name(&s_lang_app), "Hallo");
    CHECK_STR(mc_shell_display_name(&s_manifest), "Shell-Test");
    CHECK_EQ(mc_shell_open("test.lang"), MC_OK);
    CHECK(mc_shell_running("test.lang"));
    for (int i = 0; i < 100 && atomic_load(&s_lang_runs) < 1; i++) {
        sleep_ms(10); /* its task starts */
    }
    CHECK_EQ(atomic_load(&s_lang_runs), 1);

    CHECK_EQ(mc_lang_set("en"), MC_OK);
    CHECK_STR(mc_shell_display_name(&s_lang_app), "Hello");
    for (int i = 0; i < 20 && atomic_load(&s_lang_runs) < 2; i++) {
        ui_steps(1); /* asks it to quit, then starts it again */
    }
    CHECK_EQ(atomic_load(&s_lang_runs), 2);
    CHECK(mc_shell_running("test.lang"));
    CHECK_STR(mc_shell_foreground(), "test.lang");

    CHECK_EQ(mc_lang_set("de"), MC_OK);
    for (int i = 0; i < 20 && atomic_load(&s_lang_runs) < 3; i++) {
        ui_steps(1);
    }
    CHECK_EQ(atomic_load(&s_lang_runs), 3);
    CHECK_EQ(mc_shell_stop("test.lang"), MC_OK);
    CHECK(mc_tasks_wait_idle(3000));
    mc_display_ui_lock();
    mc_shell_leave_locked();
    mc_display_ui_unlock();
    CHECK_EQ(mc_shell_unregister("test.lang"), MC_OK);
}

/* ---- OS keyboard from layouts ------------------------------------------- */

static mc_err_t kb_size(void *ctx, const char *code, const char *file, uint32_t *size);
static mc_err_t kb_read(void *ctx, const char *code, const char *file, void *buf, size_t size);
static const char KB_PL[] = "extra=ąę\n[lower]\nq w e r t y u i o p\na s d f g h j k l\n"
                            "{shift} z x c v b n m {bksp}\n{sym} {extra} , {space} . {enter}\n"
                            "[upper]\nQ W E R T Y U I O P\nA S D F G H J K L\n"
                            "{shift} Z X C V B N M {bksp}\n{sym} {extra} , {space} . {enter}\n"
                            "[extra]\ną ć ę ł ń ó ś ź ż\n{abc} {space} {bksp}\n";

static mc_err_t kb_size(void *ctx, const char *code, const char *file, uint32_t *size)
{
    (void)ctx;
    (void)code;
    if (strcmp(file, "layout.txt") != 0) {
        return MC_ERR_NOT_FOUND;
    }
    *size = sizeof(KB_PL) - 1;
    return MC_OK;
}

static mc_err_t kb_read(void *ctx, const char *code, const char *file, void *buf, size_t size)
{
    (void)ctx;
    (void)code;
    (void)file;
    memcpy(buf, KB_PL, size);
    return MC_OK;
}

/* Presses the first key with this label; false if there is none. UI lock held. */
static bool press(lv_obj_t *kb, const char *label)
{
    for (uint32_t i = 0;; i++) {
        const char *t = lv_buttonmatrix_get_button_text(kb, i);
        if (!t) {
            return false;
        }
        if (strcmp(t, label) == 0) {
            lv_buttonmatrix_set_selected_button(kb, i);
            lv_obj_send_event(kb, LV_EVENT_VALUE_CHANGED, NULL);
            return true;
        }
    }
}

void test_shell_keyboard(void)
{
    mc_display_ui_lock();
    lv_obj_t *ta = lv_textarea_create(lv_screen_active());
    mc_shell_keyboard_show_locked(ta);
    lv_obj_t *kb = mc_shell_keyboard_obj_locked();
    CHECK(kb != NULL);
    /* German QWERTZ: one-shot shift, symbols, no globe with one layout */
    CHECK(press(kb, "h") && press(kb, "ABC") && press(kb, "A") && press(kb, "l"));
    CHECK(press(kb, "1#") && press(kb, "1") && press(kb, "abc"));
    CHECK(press(kb, "ß"));
    CHECK_STR(lv_textarea_get_text(ta), "hAl1ß");
    CHECK(!press(kb, LV_SYMBOL_KEYBOARD));
    CHECK(press(kb, LV_SYMBOL_BACKSPACE));
    CHECK_STR(lv_textarea_get_text(ta), "hAl1");
    mc_display_ui_unlock();

    /* a second layout: the globe key appears and switches to it */
    CHECK_EQ(mc_kbd_set_active("en-qwerty", true), MC_OK);
    mc_display_ui_lock();
    mc_shell_keyboard_show_locked(ta); /* the UI timer would rebuild it too */
    CHECK(press(kb, LV_SYMBOL_KEYBOARD));
    CHECK_STR(lv_buttonmatrix_get_button_text(kb, 5), "y");
    CHECK(!press(kb, "ß"));
    CHECK(press(kb, "y"));
    mc_display_ui_unlock();
    char code[MC_KBD_CODE_MAX];
    mc_kbd_current(code);
    CHECK_STR(code, "en-qwerty");

    /* a pack with a layer of special letters */
    mc_kbd_source_t src = {.size = kb_size, .read = kb_read, .stamp = 7};
    CHECK_EQ(mc_kbd_pack_add("pl-test", "Polski (Test)", &src), MC_OK);
    CHECK_EQ(mc_kbd_select("pl-test"), MC_OK);
    mc_display_ui_lock();
    mc_shell_keyboard_show_locked(ta);
    CHECK(press(kb, "ąę") && press(kb, "ł") && press(kb, "abc") && press(kb, "a"));
    CHECK_STR(lv_textarea_get_text(ta), "hAl1ył" "a");
    mc_shell_keyboard_hide_locked();
    lv_obj_delete(ta);
    mc_display_ui_unlock();

    CHECK_EQ(mc_kbd_select("de-qwertz"), MC_OK);
    CHECK_EQ(mc_kbd_set_active("en-qwerty", false), MC_OK);
    CHECK_EQ(mc_kbd_set_active("pl-test", false), MC_OK);
    CHECK_EQ(mc_kbd_pack_remove("pl-test"), MC_OK);
}
