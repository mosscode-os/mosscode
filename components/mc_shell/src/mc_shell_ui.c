/* Status bar, home screen and foreground switching. All LVGL calls run under
 * the UI lock; the notify listener only sets a flag that a UI timer picks up. */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "mc_fonts.h"
#include "mc_clock.h"
#include "mc_display.h"
#include "mc_log.h"
#include "mc_alarm.h"
#include "mc_lock.h"
#include "mc_notify.h"
#include "mc_power.h"
#include "mc_shell_internal.h"

enum { BAR_H = 48, NOTIFY_SHOWN = 4, TILE_W = 212, TILE_H = 140, KB_H = 280 };

static bool s_started;
static atomic_bool s_notify_dirty;
static atomic_bool s_apps_dirty;
static lv_obj_t *s_grid; /* app tiles on the home screen */
static lv_obj_t *s_title;
static lv_obj_t *s_badge;
static lv_obj_t *s_clock;
static int s_clock_minute = -1;
static lv_obj_t *s_battery;
static int s_battery_shown = -2;  /* percent * 2 + charging, to skip unchanged texts */
static uint32_t s_battery_ticks;
static lv_obj_t *s_standby;       /* standby screen on the top layer while the device sleeps */
static lv_obj_t *s_ringing;       /* alarm notice on the top layer */
static mc_lock_t s_ring_lock = MC_LOCK_INIT;
static char s_ring_text[48];      /* under s_ring_lock; the UI timer shows it */
static bool s_ring_changed;
static lv_obj_t *s_home;
static lv_obj_t *s_app_area;
static lv_obj_t *s_notify_box;
static mc_shell_entry_t *s_fg;
static lv_obj_t *s_kb;
static _Atomic(const char *) s_fg_id;

void *mc_shell_app_area(void)
{
    return s_app_area;
}

mc_shell_entry_t *mc_shell_foreground_locked(void)
{
    return s_fg;
}

const char *mc_shell_foreground(void)
{
    return atomic_load(&s_fg_id);
}

static void set_hidden(lv_obj_t *obj, bool hidden)
{
    if (obj) {
        lv_obj_set_hidden(obj, hidden);
    }
}

/* ---- OS keyboard (German QWERTZ) ----------------------------------------- */

#define W(n) ((lv_buttonmatrix_ctrl_t)(n))

static const char *const KB_LOWER[] = {
    "q", "w", "e", "r", "t", "z", "u", "i", "o", "p", "ü", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "ö", "ä", "\n",
    "ABC", "y", "x", "c", "v", "b", "n", "m", "ß", LV_SYMBOL_BACKSPACE, "\n",
    "1#", ",", " ", ".", LV_SYMBOL_OK, ""};
static const char *const KB_UPPER[] = {
    "Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "Ü", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "Ö", "Ä", "\n",
    "abc", "Y", "X", "C", "V", "B", "N", "M", "ß", LV_SYMBOL_BACKSPACE, "\n",
    "1#", ",", " ", ".", LV_SYMBOL_OK, ""};
/* Rows of letters are 11 units wide; row 3 and 4 use 22 units, so a letter
 * key has the same width everywhere. */
static const lv_buttonmatrix_ctrl_t KB_CTRL[] = {
    W(1), W(1), W(1), W(1), W(1), W(1), W(1), W(1), W(1), W(1), W(1),
    W(1), W(1), W(1), W(1), W(1), W(1), W(1), W(1), W(1), W(1), W(1),
    W(3), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(2), W(3),
    W(3), W(2), W(12), W(2), W(3)};

static void set_page_height(int h)
{
    lv_obj_set_height(s_app_area, h);
}

void mc_shell_keyboard_show_locked(void *textarea)
{
    if (!s_started) {
        return;
    }
    if (!s_kb) {
        s_kb = lv_keyboard_create(lv_screen_active());
        lv_obj_set_size(s_kb, MC_DISPLAY_W, KB_H);
        lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_keyboard_set_popovers(s_kb, false); /* no extra refreshes per key */
        lv_keyboard_set_map(s_kb, LV_KEYBOARD_MODE_TEXT_LOWER, KB_LOWER, KB_CTRL);
        lv_keyboard_set_map(s_kb, LV_KEYBOARD_MODE_TEXT_UPPER, KB_UPPER, KB_CTRL);
    }
    lv_keyboard_set_mode(s_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_textarea(s_kb, textarea);
    lv_obj_set_hidden(s_kb, false);
    lv_obj_move_foreground(s_kb);
    set_page_height(MC_DISPLAY_H - BAR_H - KB_H);
    lv_obj_scroll_to_view_recursive(textarea, LV_ANIM_OFF);
}

void mc_shell_keyboard_hide_locked(void)
{
    if (!s_kb || lv_obj_is_hidden(s_kb)) {
        return;
    }
    lv_keyboard_set_textarea(s_kb, NULL);
    lv_obj_set_hidden(s_kb, true);
    set_page_height(MC_DISPLAY_H - BAR_H);
}

/* ---- foreground ---------------------------------------------------------- */

void mc_shell_show_locked(mc_shell_entry_t *e)
{
    if (!s_started) {
        return;
    }
    mc_shell_keyboard_hide_locked();
    if (s_fg && s_fg != e) {
        set_hidden(mc_shell_appui_page(s_fg), true);
    }
    s_fg = e;
    atomic_store(&s_fg_id, e ? e->app.manifest->id : NULL);
    set_hidden(s_home, e != NULL);
    set_hidden(s_app_area, e == NULL);
    if (e) {
        set_hidden(mc_shell_appui_page(e), false);
        lv_label_set_text_fmt(s_title, LV_SYMBOL_LEFT " %s", e->app.manifest->name ? e->app.manifest->name
                                                                                   : e->app.manifest->id);
    } else {
        lv_label_set_text(s_title, "Mosscode");
    }
    lv_obj_set_clickable(s_title, e != NULL);
}

static void on_notify_change(void *ctx)
{
    (void)ctx;
    atomic_store(&s_notify_dirty, true);
}

static void update_notifications(void)
{
    size_t unread = mc_notify_unread();
    if (unread) {
        lv_label_set_text_fmt(s_badge, LV_SYMBOL_BELL " %u", (unsigned)unread);
    } else {
        lv_label_set_text(s_badge, "");
    }

    lv_obj_clean(s_notify_box);
    mc_notification_t list[NOTIFY_SHOWN];
    size_t n = mc_notify_list(list, NOTIFY_SHOWN);
    if (n == 0) {
        lv_obj_t *l = lv_label_create(s_notify_box);
        lv_label_set_text(l, "Keine Mitteilungen");
        return;
    }
    for (size_t i = 0; i < n; i++) {
        lv_obj_t *l = lv_label_create(s_notify_box);
        lv_obj_set_width(l, LV_PCT(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_label_set_text_fmt(l, "%s%s: %s", list[i].read ? "" : LV_SYMBOL_RIGHT " ",
                              mc_shell_app_name(list[i].app_id), list[i].text);
    }
}

/* Status bar clock; the text changes once a minute, so the panel too. */
static void update_clock(void)
{
    mc_datetime_t now;
    if (mc_clock_now(&now) != MC_OK) {
        if (s_clock_minute != -2) {
            lv_label_set_text(s_clock, "--:--");
            s_clock_minute = -2;
        }
        return;
    }
    if (now.minute != s_clock_minute) {
        s_clock_minute = now.minute;
        lv_label_set_text_fmt(s_clock, "%02d:%02d", now.hour, now.minute);
    }
}

void mc_shell_ui_apps_changed(void)
{
    atomic_store(&s_apps_dirty, true);
}

/* Battery in the status bar; read once a minute (each UI tick is 250 ms). */
static void update_battery(bool now)
{
    if (!now && ++s_battery_ticks < 240) {
        return;
    }
    s_battery_ticks = 0;
    mc_power_battery_t b;
    mc_power_battery(&b);
    int key = b.percent < 0 ? -1 : b.percent * 2 + (b.charging == 1);
    if (key == s_battery_shown) {
        return;
    }
    s_battery_shown = key;
    if (b.percent < 0) {
        lv_obj_set_hidden(s_battery, true);
        return;
    }
    const char *sym = b.charging == 1 ? LV_SYMBOL_CHARGE
                      : b.percent >= 90 ? LV_SYMBOL_BATTERY_FULL
                      : b.percent >= 65 ? LV_SYMBOL_BATTERY_3
                      : b.percent >= 40 ? LV_SYMBOL_BATTERY_2
                      : b.percent >= 15 ? LV_SYMBOL_BATTERY_1
                                        : LV_SYMBOL_BATTERY_EMPTY;
    lv_label_set_text_fmt(s_battery, "%s %d%%", sym, b.percent);
    lv_obj_set_hidden(s_battery, false);
}

/* ---- ringing alarm --------------------------------------------------------- */

static void ring_clicked(lv_event_t *ev)
{
    (void)ev;
    if (s_ringing) {
        lv_obj_delete(s_ringing);
        s_ringing = NULL;
    }
    mc_alarm_dismiss(); /* its listener only sets a flag */
}

static void ring_show_locked(const char *text)
{
    if (s_ringing) {
        lv_obj_delete(s_ringing);
        s_ringing = NULL;
    }
    if (!text[0]) {
        return;
    }
    s_ringing = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_ringing);
    lv_obj_set_size(s_ringing, MC_DISPLAY_W, MC_DISPLAY_H);
    lv_obj_set_style_bg_color(s_ringing, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_ringing, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(s_ringing, lv_color_white(), 0);
    lv_obj_set_style_text_font(s_ringing, &mc_font_28, 0);
    lv_obj_set_flex_flow(s_ringing, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_ringing, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_ringing, 24, 0);
    lv_obj_set_clickable(s_ringing, true);
    lv_obj_add_event_cb(s_ringing, ring_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *icon = lv_label_create(s_ringing);
    lv_obj_set_style_text_font(icon, &mc_font_mono_48, 0);
    lv_label_set_text(icon, LV_SYMBOL_BELL);
    lv_label_set_text(lv_label_create(s_ringing), text);
    lv_obj_t *hint = lv_label_create(s_ringing);
    lv_obj_set_style_text_font(hint, &mc_font_20, 0);
    lv_label_set_text(hint, "Zum Beenden tippen");
}

/* Alarm listener (alarm or power task): only notes the change. */
static void on_alarm(void *ctx, const char *text)
{
    (void)ctx;
    mc_lock(&s_ring_lock);
    snprintf(s_ring_text, sizeof(s_ring_text), "%s", text ? text : "");
    s_ring_changed = true;
    mc_unlock(&s_ring_lock);
}

static void ui_timer(lv_timer_t *t)
{
    (void)t;
    update_clock();
    update_battery(false);
    char text[sizeof(s_ring_text)];
    mc_lock(&s_ring_lock);
    bool changed = s_ring_changed;
    s_ring_changed = false;
    memcpy(text, s_ring_text, sizeof(text));
    mc_unlock(&s_ring_lock);
    if (changed) {
        ring_show_locked(text);
    }
    if (atomic_exchange(&s_apps_dirty, false)) {
        mc_shell_ui_apps_changed_locked();
    }
    if (atomic_exchange(&s_notify_dirty, false)) {
        update_notifications();
    }
}

static void badge_clicked(lv_event_t *e)
{
    (void)e;
    mc_notify_mark_all_read(); /* the listener schedules the update */
}

/* Back to the home screen. Apps without BACKGROUND (or in safe mode) are asked to quit. */
static void title_clicked(lv_event_t *ev)
{
    (void)ev;
    mc_shell_entry_t *e = s_fg;
    if (!e) {
        return;
    }
    mc_shell_show_locked(NULL);
    if (mc_shell_may_background(e->app.manifest->id)) {
        mc_shell_push_event(e, MC_UI_EV_BACKGROUND, MC_UI_ROOT, 0);
    } else {
        mc_shell_request_stop(e); /* QUIT with timeout */
    }
}

static void app_clicked(lv_event_t *ev)
{
    mc_shell_entry_t *e = lv_event_get_user_data(ev);
    mc_err_t err = mc_shell_open_locked(e);
    if (err != MC_OK) {
        MC_LOGW("mc_shell", "cannot open %s: %s", e->app.manifest->id, mc_err_name(err));
    }
}

static void build_status_bar(lv_obj_t *scr)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, MC_DISPLAY_W, BAR_H);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(bar, &mc_font_mono_20, 0); /* inherited by title, clock, bell */

    s_title = lv_label_create(bar);
    lv_label_set_text(s_title, "Mosscode");
    lv_obj_set_style_text_color(s_title, lv_color_white(), 0);
    lv_obj_align(s_title, LV_ALIGN_LEFT_MID, 16, 0);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s_title, 300); /* long names end with "..." before the clock */
    lv_obj_set_ext_click_area(s_title, 16);
    lv_obj_add_event_cb(s_title, title_clicked, LV_EVENT_CLICKED, NULL);

    /* Right side: bell with count, then the clock. A flex row keeps both in
     * place when the texts change. */
    lv_obj_t *right = lv_obj_create(bar);
    lv_obj_remove_style_all(right);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 20, 0);
    lv_obj_align(right, LV_ALIGN_RIGHT_MID, -16, 0);

    s_battery = lv_label_create(right);
    lv_obj_set_style_text_color(s_battery, lv_color_white(), 0);
    lv_label_set_text(s_battery, "");
    update_battery(true);

    s_badge = lv_label_create(right);
    lv_label_set_text(s_badge, "");
    lv_obj_set_style_text_color(s_badge, lv_color_white(), 0);
    lv_obj_set_clickable(s_badge, true);
    lv_obj_set_ext_click_area(s_badge, 16);
    lv_obj_add_event_cb(s_badge, badge_clicked, LV_EVENT_CLICKED, NULL);

    s_clock = lv_label_create(right);
    lv_obj_set_style_text_color(s_clock, lv_color_white(), 0);
    update_clock();
}

static lv_obj_t *heading(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &mc_font_28, 0);
    return l;
}

static lv_obj_t *content_area(lv_obj_t *scr)
{
    lv_obj_t *area = lv_obj_create(scr);
    lv_obj_set_size(area, MC_DISPLAY_W, MC_DISPLAY_H - BAR_H);
    lv_obj_set_pos(area, 0, BAR_H);
    lv_obj_set_style_border_width(area, 0, 0);
    lv_obj_set_style_radius(area, 0, 0);
    lv_obj_set_style_pad_all(area, 0, 0);
    return area;
}

/* App tile: big icon (or first letter) above the name. */
static void add_tile(lv_obj_t *parent, mc_shell_entry_t *e)
{
    const mc_app_manifest_t *m = e->app.manifest;
    const char *name = m->name ? m->name : m->id;

    lv_obj_t *tile = lv_button_create(parent);
    lv_obj_set_size(tile, TILE_W, TILE_H);
    lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(tile, 10, 0);
    lv_obj_set_style_radius(tile, 16, 0); /* surface and press style come from the theme */
    lv_obj_add_event_cb(tile, app_clicked, LV_EVENT_CLICKED, e);

    lv_obj_t *icon = lv_label_create(tile);
    lv_obj_set_style_text_font(icon, &mc_font_mono_48, 0);
    if (m->icon) {
        lv_label_set_text(icon, m->icon);
    } else {
        lv_label_set_text_fmt(icon, "%c", name[0]);
    }
    lv_label_set_text(lv_label_create(tile), name);
}

static void fill_grid(void)
{
    for (size_t i = 0;; i++) {
        mc_shell_entry_t *e = mc_shell_entry(i);
        if (!e) {
            break;
        }
        add_tile(s_grid, e);
    }
}

void mc_shell_ui_apps_changed_locked(void)
{
    if (!s_grid) {
        return;
    }
    lv_obj_clean(s_grid);
    fill_grid();
}

static void build_home(lv_obj_t *scr)
{
    s_home = content_area(scr);
    lv_obj_set_style_pad_all(s_home, 16, 0);
    lv_obj_set_style_pad_row(s_home, 16, 0);
    lv_obj_set_flex_flow(s_home, LV_FLEX_FLOW_COLUMN);

    s_grid = lv_obj_create(s_home);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_size(s_grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(s_grid, 16, 0);
    lv_obj_set_style_pad_row(s_grid, 16, 0);
    fill_grid();

    lv_obj_t *line = lv_obj_create(s_home);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, LV_PCT(100), 2);
    lv_obj_set_style_bg_color(line, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);

    heading(s_home, "Mitteilungen");
    s_notify_box = lv_obj_create(s_home);
    lv_obj_remove_style_all(s_notify_box);
    lv_obj_set_width(s_notify_box, LV_PCT(100));
    lv_obj_set_height(s_notify_box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_notify_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_notify_box, 8, 0);

    /* App pages live here; only the foreground page is visible. */
    s_app_area = content_area(scr);
    lv_obj_set_hidden(s_app_area, true);
}

/* ---- standby -------------------------------------------------------------- */

static void standby_build_locked(void)
{
    s_standby = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_standby);
    lv_obj_set_size(s_standby, MC_DISPLAY_W, MC_DISPLAY_H);
    lv_obj_set_style_bg_color(s_standby, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_standby, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(s_standby, &mc_font_20, 0); /* the top layer does not inherit the screen font */
    lv_obj_set_style_text_color(s_standby, lv_color_black(), 0);
    lv_obj_set_flex_flow(s_standby, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_standby, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_standby, 16, 0);
    lv_obj_set_clickable(s_standby, true); /* takes every touch while it shows */

    lv_obj_t *name = lv_label_create(s_standby);
    lv_obj_set_style_text_font(name, &mc_font_28, 0);
    lv_label_set_text(name, "Mosscode");

    mc_datetime_t now;
    if (mc_clock_now(&now) == MC_OK) {
        lv_obj_t *t = lv_label_create(s_standby);
        lv_obj_set_style_text_font(t, &mc_font_mono_48, 0);
        lv_label_set_text_fmt(t, "%02d:%02d", now.hour, now.minute);
        lv_obj_t *d = lv_label_create(s_standby);
        lv_label_set_text_fmt(d, "%s, %d.%d.%d", mc_clock_weekday_name(now.weekday), now.day, now.month, now.year);
    }
    mc_power_battery_t b;
    mc_power_battery(&b);
    if (b.percent >= 0) {
        lv_obj_t *l = lv_label_create(s_standby);
        lv_label_set_text_fmt(l, "Akku %d %%%s", b.percent, b.charging == 1 ? ", lädt" : "");
    }
    lv_obj_t *hint = lv_label_create(s_standby);
    lv_obj_set_style_pad_top(hint, 40, 0);
    lv_label_set_text(hint, "Ruhezustand – zum Aufwecken tippen");
}

/* Power listener (power task): standby screen before sleeping, the old
 * screen again after waking. Both show with a full refresh. */
static void on_power(void *ctx, bool sleeping)
{
    (void)ctx;
    if (sleeping) {
        mc_display_ui_lock();
        mc_shell_keyboard_hide_locked();
        standby_build_locked();
        mc_display_ui_unlock();
        mc_display_ui_render_now(); /* the whole screen changes: full refresh */
        mc_display_refresh_idle(10000);
        return;
    }
    mc_display_pointer_suppress(); /* the touch that woke the device is no tap */
    mc_display_ui_lock();
    if (s_standby) {
        lv_obj_delete(s_standby);
        s_standby = NULL;
    }
    s_clock_minute = -1; /* time and battery may have changed */
    update_clock();
    update_battery(true);
    mc_display_ui_unlock();
    mc_display_ui_render_now();
}

mc_err_t mc_shell_ui_start(void)
{
    if (!mc_display_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (s_started) {
        return MC_ERR_INVALID_STATE;
    }

    mc_display_ui_lock();
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    build_status_bar(scr);
    build_home(scr);
    update_notifications();
    lv_timer_create(ui_timer, 250, NULL); /* cheap: only changed texts cause a refresh */
    s_started = true;
    mc_display_ui_unlock();

    mc_notify_set_listener(on_notify_change, NULL);
    mc_power_set_listener(on_power, NULL);
    mc_alarm_set_listener(on_alarm, NULL);
    atomic_store(&s_notify_dirty, true); /* catch posts made before the listener was set */
    return MC_OK;
}
