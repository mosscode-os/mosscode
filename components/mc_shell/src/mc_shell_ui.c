/* Status bar, home screen and foreground switching. All LVGL calls run under
 * the UI lock; the notify listener only sets a flag that a UI timer picks up.
 *
 * Look ("moss cushion"): a paper status bar, on the home screen a black clock
 * card with a moss cushion, round app icons with a count of their unread
 * notifications, and the newest notifications as cards. */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"
#include "mc_alarm.h"
#include "mc_art.h"
#include "mc_clock.h"
#include "mc_display.h"
#include "mc_fonts.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_notify.h"
#include "mc_power.h"
#include "mc_kbd.h"
#include "mc_lang.h"
#include "mc_shell_internal.h"
#include "shell_texts.h"

#define T(id) mc_lang_text(&shell_texts, T_##id)

enum {
    BAR_H = 44,
    KB_H = 280,
    NOTIFY_SHOWN = 3,  /* cards on the home screen */
    PAD = 16,          /* page margin */
    ICON_D = 80,       /* round app icon */
    TILE_W = 106,      /* 4 tiles in 448 px with 8 px gaps */
    CARD_H = 200,
};

#define INK lv_color_hex(MC_COLOR_INK)
#define DARK lv_color_hex(MC_COLOR_DARK)
#define LIGHT lv_color_hex(MC_COLOR_LIGHT)
#define PAPER lv_color_hex(MC_COLOR_PAPER)

static bool s_started;
static atomic_bool s_notify_dirty;
static atomic_bool s_apps_dirty;
static atomic_bool s_lang_dirty;
static lv_obj_t *s_grid;          /* app icons on the home screen */
static lv_obj_t *s_back;          /* status bar: "Mosscode", or a pill back to the home screen */
static lv_obj_t *s_title;
static lv_obj_t *s_badge;         /* status bar: bell with the unread count */
static lv_obj_t *s_badge_label;
static lv_obj_t *s_clock;         /* status bar time (apps only; the home card shows it) */
static lv_obj_t *s_card_date, *s_card_time, *s_card_info;
static int s_clock_minute = -1;
static char s_info_shown[64];
static lv_obj_t *s_battery;
static int s_battery_shown = -2;  /* percent * 2 + charging, to skip unchanged texts */
static uint32_t s_battery_ticks;
static lv_obj_t *s_standby;       /* standby screen on the top layer while the device sleeps */
static lv_obj_t *s_off;           /* "switched off" on the top layer; stays on the E-paper */
static lv_obj_t *s_ringing;       /* alarm notice on the top layer */
static mc_lock_t s_ring_lock = MC_LOCK_INIT;
static char s_ring_text[48];      /* under s_ring_lock; the UI timer shows it */
static bool s_ring_changed;
static lv_obj_t *s_home;
static lv_obj_t *s_app_area;
static lv_obj_t *s_notify_box;
static lv_obj_t *s_notify_title;
static lv_obj_t *s_notify_clear;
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

/* A plain container without the theme's surface; it lets taps through to
 * its clickable parent (rows, cards) unless made clickable itself. */
static lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_label_set_text(l, text);
    return l;
}

static lv_obj_t *pill(lv_obj_t *parent)
{
    lv_obj_t *p = box(parent);
    lv_obj_set_size(p, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_ver(p, 3, 0);
    lv_obj_set_style_pad_hor(p, 12, 0);
    return p;
}

/* Icon of an app: its symbol, or the first letter of its name (a whole UTF-8 character). */
static lv_obj_t *app_icon(lv_obj_t *parent, const mc_app_manifest_t *m, bool big)
{
    if (m->icon) {
        return label(parent, big ? &mc_font_icons_32 : &mc_font_icons_20, m->icon);
    }
    const char *name = mc_shell_display_name(m);
    char first[5] = "?";
    size_t n = name[0] ? mc_utf8_seq((const unsigned char *)name, strlen(name)) : 0;
    if (n) {
        memcpy(first, name, n);
        first[n] = '\0';
    }
    return label(parent, big ? &mc_font_28 : &mc_font_20, first);
}

/* ---- OS keyboard (layouts from mc_kbd) ------------------------------------ *
 * An lv_keyboard for its look and textarea binding, with maps built from the
 * current layout and an own event handler (layers, one-shot shift, globe). */

#define KB_BUTTONS (MC_KBD_ROWS * (MC_KBD_ROW_KEYS + 4) + 1)

enum { KB_PAD = 0xFF }; /* kind of an invisible padding button */

static int s_kb_layer;      /* mc_kbd_layer_id_t shown */
static bool s_kb_one_shot;  /* upper case for one character */
static atomic_bool s_kb_dirty; /* layout changed: rebuild */
static const char *s_kb_map[KB_BUTTONS + MC_KBD_ROWS];
static lv_buttonmatrix_ctrl_t s_kb_ctrl[KB_BUTTONS];
static struct {
    uint8_t kind;
    const char *text;
} s_kb_keys[KB_BUTTONS];

static void set_page_height(int h)
{
    lv_obj_set_height(s_app_area, h);
}

static const char *kb_label(const mc_kbd_layout_t *l, const mc_kbd_key_t *k)
{
    switch (k->kind) {
    case MC_KBD_KEY_SHIFT:
        return s_kb_layer == MC_KBD_UPPER ? "abc" : "ABC";
    case MC_KBD_KEY_BKSP:
        return LV_SYMBOL_BACKSPACE;
    case MC_KBD_KEY_SYM:
        return "1#";
    case MC_KBD_KEY_ABC:
        return "abc";
    case MC_KBD_KEY_EXTRA:
        return l->extra_label;
    case MC_KBD_KEY_ENTER:
        return LV_SYMBOL_OK;
    case MC_KBD_KEY_CHAR:
        return k->text;
    default:
        return " ";
    }
}

/* Builds the button map of the shown layer; a globe key next to the first
 * key of the row with the space bar when more than one layout is active. */
static void kb_build(void)
{
    const mc_kbd_layout_t *l = mc_kbd_layout();
    if (!l->has[s_kb_layer]) {
        s_kb_layer = MC_KBD_LOWER;
    }
    const mc_kbd_layer_t *layer = &l->layer[s_kb_layer];
    bool globe = mc_kbd_active_count() > 1;
    size_t m = 0, b = 0;
    for (int r = 0; r < layer->rows; r++) {
        const mc_kbd_row_t *row = &layer->row[r];
        uint8_t units[MC_KBD_ROW_KEYS + 3];
        uint8_t kinds[MC_KBD_ROW_KEYS + 3];
        const char *labels[MC_KBD_ROW_KEYS + 3];
        size_t n = 0;
        bool has_space = false;
        for (int k = 0; k < row->count; k++) {
            has_space |= row->keys[k].kind == MC_KBD_KEY_SPACE;
        }
        if (row->pad_left) {
            units[n] = row->pad_left, kinds[n] = KB_PAD, labels[n++] = " ";
        }
        for (int k = 0; k < row->count; k++) {
            const mc_kbd_key_t *key = &row->keys[k];
            units[n] = key->units, kinds[n] = key->kind, labels[n++] = kb_label(l, key);
            if (globe && has_space && k == 0) {
                units[n] = 3, kinds[n] = MC_KBD_KEY_GLOBE, labels[n++] = LV_SYMBOL_KEYBOARD;
            }
        }
        if (globe && has_space) { /* the globe takes its room from the space bar */
            for (size_t k = 0; k < n; k++) {
                if (kinds[k] == MC_KBD_KEY_SPACE) {
                    units[k] = units[k] > 4 ? units[k] - 3 : 1;
                    break;
                }
            }
        }
        if (row->pad_right) {
            units[n] = row->pad_right, kinds[n] = KB_PAD, labels[n++] = " ";
        }
        /* LVGL takes widths up to 15 per button; widths count only within a row. */
        unsigned widest = 0;
        for (size_t k = 0; k < n; k++) {
            widest = units[k] > widest ? units[k] : widest;
        }
        for (size_t k = 0; k < n; k++) {
            unsigned w = widest > 15 ? (units[k] + 1) / 2 : units[k];
            bool hidden = kinds[k] == KB_PAD || kinds[k] == MC_KBD_KEY_GAP;
            s_kb_ctrl[b] = (lv_buttonmatrix_ctrl_t)((w ? w : 1) | (hidden ? LV_BUTTONMATRIX_CTRL_HIDDEN : 0));
            s_kb_keys[b].kind = kinds[k];
            s_kb_keys[b].text = labels[k];
            b++;
            s_kb_map[m++] = labels[k];
        }
        if (r + 1 < layer->rows) {
            s_kb_map[m++] = "\n";
        }
    }
    s_kb_map[m] = "";
    lv_buttonmatrix_set_map(s_kb, s_kb_map);
    lv_buttonmatrix_set_ctrl_map(s_kb, s_kb_ctrl);
}

static void kb_layer(int layer)
{
    s_kb_layer = layer;
    kb_build();
}

static void kb_event(lv_event_t *ev)
{
    uint32_t id = lv_buttonmatrix_get_selected_button(s_kb);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE || id >= KB_BUTTONS) {
        return;
    }
    lv_obj_t *ta = lv_keyboard_get_textarea(s_kb);
    (void)ev;
    switch (s_kb_keys[id].kind) {
    case MC_KBD_KEY_CHAR:
        if (ta) {
            lv_textarea_add_text(ta, s_kb_keys[id].text);
        }
        if (s_kb_layer == MC_KBD_UPPER && s_kb_one_shot) {
            kb_layer(MC_KBD_LOWER);
        }
        break;
    case MC_KBD_KEY_SPACE:
        if (ta) {
            lv_textarea_add_char(ta, ' ');
        }
        break;
    case MC_KBD_KEY_BKSP:
        if (ta) {
            lv_textarea_delete_char(ta);
        }
        break;
    case MC_KBD_KEY_ENTER:
        if (lv_obj_send_event(s_kb, LV_EVENT_READY, NULL) == LV_RESULT_OK && ta) {
            lv_obj_send_event(ta, LV_EVENT_READY, NULL);
        }
        break;
    case MC_KBD_KEY_SHIFT:
        s_kb_one_shot = s_kb_layer != MC_KBD_UPPER;
        kb_layer(s_kb_layer == MC_KBD_UPPER ? MC_KBD_LOWER : MC_KBD_UPPER);
        break;
    case MC_KBD_KEY_SYM:
        kb_layer(MC_KBD_SYMBOLS);
        break;
    case MC_KBD_KEY_ABC:
        kb_layer(MC_KBD_LOWER);
        break;
    case MC_KBD_KEY_EXTRA:
        kb_layer(MC_KBD_EXTRA);
        break;
    case MC_KBD_KEY_GLOBE:
        mc_kbd_next(); /* its listener only sets a flag */
        atomic_store(&s_kb_dirty, false);
        kb_layer(MC_KBD_LOWER);
        break;
    default:
        break;
    }
}

/* Keyboard listener (any task): the UI timer rebuilds. */
static void on_kbd(void *ctx)
{
    (void)ctx;
    atomic_store(&s_kb_dirty, true);
}

void *mc_shell_keyboard_obj_locked(void)
{
    return s_kb;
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
        lv_obj_remove_event_cb(s_kb, lv_keyboard_def_event_cb);
        lv_obj_add_event_cb(s_kb, kb_event, LV_EVENT_VALUE_CHANGED, NULL);
    }
    s_kb_one_shot = false;
    kb_layer(MC_KBD_LOWER);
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
    set_hidden(s_clock, e == NULL); /* the home screen shows the time on its card */
    if (e) {
        set_hidden(mc_shell_appui_page(e), false);
        lv_label_set_text_fmt(s_title, LV_SYMBOL_LEFT " %s", mc_shell_display_name(e->app.manifest));
        lv_obj_set_style_bg_opa(s_back, LV_OPA_COVER, 0);
    } else {
        lv_label_set_text(s_title, "Mosscode");
        lv_obj_set_style_bg_opa(s_back, LV_OPA_TRANSP, 0);
    }
    lv_obj_set_clickable(s_back, e != NULL);
    mc_shell_canvas_show_locked(e);
}

static void on_notify_change(void *ctx)
{
    (void)ctx;
    atomic_store(&s_notify_dirty, true);
}

/* ---- home screen: app icons ------------------------------------------------ */

static void app_clicked(lv_event_t *ev)
{
    mc_shell_entry_t *e = lv_event_get_user_data(ev);
    mc_err_t err = mc_shell_open_locked(e);
    if (err != MC_OK) {
        MC_LOGW("mc_shell", "cannot open %s: %s", e->app.manifest->id, mc_err_name(err));
    }
}

/* Unread notifications of an app. */
static unsigned unread_of(const mc_notification_t *list, size_t n, const char *app_id)
{
    unsigned count = 0;
    for (size_t i = 0; i < n; i++) {
        count += !list[i].read && strcmp(list[i].app_id, app_id) == 0;
    }
    return count;
}

/* Round icon with the name below, and the unread count at its corner. */
static void add_tile(lv_obj_t *parent, mc_shell_entry_t *e, unsigned unread)
{
    const mc_app_manifest_t *m = e->app.manifest;
    lv_obj_t *tile = box(parent);
    lv_obj_set_size(tile, TILE_W, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(tile, 8, 0);

    lv_obj_t *icon = lv_button_create(tile);
    lv_obj_set_size(icon, ICON_D, ICON_D);
    lv_obj_set_style_bg_color(icon, LIGHT, 0);
    lv_obj_set_style_border_width(icon, 0, 0);
    lv_obj_set_style_pad_all(icon, 0, 0);
    lv_obj_set_overflow_visible(icon, true); /* the count sits on the corner */
    lv_obj_set_ext_click_area(icon, 12);
    lv_obj_add_event_cb(icon, app_clicked, LV_EVENT_CLICKED, e);
    lv_obj_center(app_icon(icon, m, true));

    lv_obj_t *name = label(tile, &mc_font_16, mc_shell_display_name(m));
    lv_obj_set_width(name, LV_PCT(100));
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_clickable(name, true); /* the name opens the app too */
    lv_obj_add_event_cb(name, app_clicked, LV_EVENT_CLICKED, e);

    if (unread) {
        lv_obj_t *badge = label(icon, &mc_font_16, "");
        lv_label_set_text_fmt(badge, "%u", unread);
        lv_obj_set_style_min_width(badge, 30, 0);
        lv_obj_set_height(badge, 30);
        lv_obj_set_style_pad_hor(badge, 6, 0);
        lv_obj_set_style_pad_top(badge, 2, 0);
        lv_obj_set_style_text_align(badge, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_bg_color(badge, INK, 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(badge, PAPER, 0);
        lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_color(badge, PAPER, 0);
        lv_obj_set_style_border_width(badge, 3, 0);
        lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, 8, -6);
    }
}

static void fill_grid(void)
{
    mc_notification_t list[MC_NOTIFY_MAX];
    size_t n = mc_notify_list(list, MC_NOTIFY_MAX);
    for (size_t i = 0;; i++) {
        mc_shell_entry_t *e = mc_shell_entry(i);
        if (!e) {
            break;
        }
        add_tile(s_grid, e, unread_of(list, n, e->app.manifest->id));
    }
}

static void rebuild_grid(void)
{
    lv_obj_clean(s_grid);
    fill_grid();
}

static void update_notifications(void);

/* The notification cards point at apps too: both are rebuilt. */
void mc_shell_ui_apps_changed_locked(void)
{
    if (!s_grid) {
        return;
    }
    update_notifications();
}

void mc_shell_ui_apps_changed(void)
{
    atomic_store(&s_apps_dirty, true);
}

/* ---- home screen: notifications --------------------------------------------- */

static void notification_clicked(lv_event_t *ev)
{
    mc_shell_entry_t *e = lv_event_get_user_data(ev);
    if (e) {
        mc_shell_open_locked(e);
    }
}

static void clear_clicked(lv_event_t *ev)
{
    (void)ev;
    mc_notify_clear(); /* the listener schedules the update */
}

static void add_notification(const mc_notification_t *n)
{
    mc_shell_entry_t *e = mc_shell_find(n->app_id);
    lv_obj_t *card = box(s_notify_box);
    lv_obj_set_size(card, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, PAPER, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, INK, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_border_width(card, 4, LV_STATE_PRESSED);
    lv_obj_set_style_radius(card, 22, 0);
    lv_obj_set_style_pad_ver(card, 10, 0);
    lv_obj_set_style_pad_hor(card, 14, 0);
    lv_obj_set_style_pad_column(card, 14, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (e) {
        lv_obj_set_clickable(card, true);
        lv_obj_add_event_cb(card, notification_clicked, LV_EVENT_CLICKED, e);
    }

    lv_obj_t *dot = box(card);
    lv_obj_set_size(dot, 40, 40);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, INK, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(dot, PAPER, 0);
    if (e) {
        lv_obj_center(app_icon(dot, e->app.manifest, false));
    }

    lv_obj_t *col = box(card);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *head = box(col);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_text_color(head, DARK, 0);
    lv_obj_t *app = label(head, &mc_font_16, "");
    lv_label_set_text_fmt(app, "%s%s", n->read ? "" : LV_SYMBOL_BULLET " ", mc_shell_app_name(n->app_id));
    mc_datetime_t t;
    if (n->time && mc_clock_local(n->time, &t) == MC_OK) {
        lv_obj_t *when = label(head, &mc_font_16, "");
        lv_label_set_text_fmt(when, "%02d:%02d", t.hour, t.minute);
    }

    lv_obj_t *text = label(col, &mc_font_20, n->text);
    lv_obj_set_width(text, LV_PCT(100));
    lv_obj_set_height(text, lv_font_get_line_height(&mc_font_20));
    lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_DOTS);
}

static void update_notifications(void)
{
    size_t unread = mc_notify_unread();
    if (unread) {
        lv_label_set_text_fmt(s_badge_label, LV_SYMBOL_BELL " %u", (unsigned)unread);
    }
    set_hidden(s_badge, unread == 0);

    lv_obj_clean(s_notify_box);
    mc_notification_t list[MC_NOTIFY_MAX];
    size_t n = mc_notify_list(list, MC_NOTIFY_MAX);
    set_hidden(s_notify_clear, n == 0);
    if (n == 0) {
        lv_obj_t *l = label(s_notify_box, &mc_font_16, T(HOME_NO_NOTIFICATIONS));
        lv_obj_set_style_text_color(l, DARK, 0);
        lv_obj_set_style_pad_left(l, 6, 0);
    }
    for (size_t i = 0; i < n && i < NOTIFY_SHOWN; i++) {
        add_notification(&list[i]);
    }
    if (n > NOTIFY_SHOWN) {
        char count[12], text[48];
        snprintf(count, sizeof(count), "%u", (unsigned)(n - NOTIFY_SHOWN));
        mc_text_fmt(text, sizeof(text), T(HOME_MORE), count);
        lv_obj_t *l = label(s_notify_box, &mc_font_16, text);
        lv_obj_set_style_text_color(l, DARK, 0);
        lv_obj_set_style_pad_left(l, 6, 0);
    }
    rebuild_grid(); /* the counts on the app icons */
}

/* ---- clock: status bar and home card ---------------------------------------- */

/* The next alarm ("Wecker 7:30", "Schlummert bis 7:40" or "Kein Wecker");
 * true if there is one. */
static bool alarm_next(const mc_datetime_t *now, char *out, size_t size)
{
    uint32_t snooze = mc_alarm_snooze_left_s();
    if (snooze) {
        /* the minute in which it rings again */
        int end = (now->hour * 60 + now->minute + (int)((snooze + now->second) / 60)) % (24 * 60);
        char at[8];
        snprintf(at, sizeof(at), "%d:%02d", end / 60, end % 60);
        mc_text_fmt(out, size, T(CLOCK_SNOOZED), at);
        return true;
    }
    uint32_t best = UINT32_MAX;
    mc_alarm_t next = {0};
    for (int i = 0; i < MC_ALARM_MAX; i++) {
        mc_alarm_t a;
        if (mc_alarm_get(i, &a) == MC_OK && a.used && a.on) {
            uint32_t ms = mc_alarm_ms_until(now, &a);
            if (ms < best) {
                best = ms;
                next = a;
            }
        }
    }
    if (best == UINT32_MAX) {
        mc_text_copy(out, size, T(CLOCK_NO_ALARM));
        return false;
    }
    char at[8];
    snprintf(at, sizeof(at), "%d:%02d", next.hour, next.minute);
    mc_text_fmt(out, size, T(CLOCK_ALARM), at);
    return true;
}

/* "Wecker 7:30 · Timer bis 10:45", or what is not set. */
static void alarm_info(const mc_datetime_t *now, char *out, size_t size)
{
    char alarm[40], timer[40];
    alarm_next(now, alarm, sizeof(alarm));
    uint32_t left = mc_alarm_timer_left_s();
    if (left) {
        int end = (now->hour * 60 + now->minute + (int)((left + 59) / 60)) % (24 * 60);
        char at[8];
        snprintf(at, sizeof(at), "%d:%02d", end / 60, end % 60);
        mc_text_fmt(timer, sizeof(timer), T(CLOCK_TIMER_UNTIL), at);
    } else {
        mc_text_copy(timer, sizeof(timer), T(CLOCK_TIMER_OFF));
    }
    mc_text_fmt(out, size, "{1} · {2}", alarm, timer);
}

/* Texts change once a minute (the alarm line when it changes), so the panel too. */
static void update_clock(void)
{
    mc_datetime_t now;
    if (mc_clock_now(&now) != MC_OK) {
        if (s_clock_minute != -2) {
            lv_label_set_text(s_clock, "--:--");
            lv_label_set_text(s_card_time, "--:--");
            lv_label_set_text(s_card_date, T(CLOCK_NOT_SET));
            s_clock_minute = -2;
        }
        return;
    }
    if (now.minute != s_clock_minute) {
        s_clock_minute = now.minute;
        lv_label_set_text_fmt(s_clock, "%02d:%02d", now.hour, now.minute);
        lv_label_set_text_fmt(s_card_time, "%02d:%02d", now.hour, now.minute);
        char date[64];
        mc_clock_format_date(&now, date, sizeof(date));
        lv_label_set_text(s_card_date, date);
    }
    char info[sizeof(s_info_shown)];
    alarm_info(&now, info, sizeof(info));
    if (strcmp(info, s_info_shown) != 0) {
        memcpy(s_info_shown, info, sizeof(info));
        lv_label_set_text(s_card_info, info);
    }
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
    lv_label_set_text_fmt(s_battery, "%s %d %%", sym, b.percent);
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

static void snooze_clicked(lv_event_t *ev)
{
    (void)ev;
    if (s_ringing) {
        lv_obj_delete(s_ringing);
        s_ringing = NULL;
    }
    mc_alarm_snooze();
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
    lv_obj_set_style_bg_color(s_ringing, INK, 0);
    lv_obj_set_style_bg_opa(s_ringing, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(s_ringing, PAPER, 0);
    lv_obj_set_style_text_font(s_ringing, &mc_font_28, 0);
    lv_obj_set_flex_flow(s_ringing, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_ringing, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_ringing, 24, 0);
    lv_obj_set_clickable(s_ringing, true);
    lv_obj_add_event_cb(s_ringing, ring_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *ring = box(s_ringing);
    lv_obj_set_size(ring, 120, 120);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(ring, PAPER, 0);
    lv_obj_set_style_border_width(ring, 4, 0);
    lv_obj_center(label(ring, &mc_font_icons_32, LV_SYMBOL_BELL));
    lv_label_set_text(lv_label_create(s_ringing), text);
    lv_obj_t *hint = label(s_ringing, &mc_font_20, T(RING_HINT));
    lv_obj_set_style_text_color(hint, LIGHT, 0);

    /* Snooze: a paper pill of its own; its tap does not reach the notice. */
    lv_obj_t *snooze = pill(s_ringing);
    lv_obj_set_style_pad_ver(snooze, 14, 0);
    lv_obj_set_style_pad_hor(snooze, 28, 0);
    lv_obj_set_style_bg_color(snooze, PAPER, 0);
    lv_obj_set_style_bg_opa(snooze, LV_OPA_COVER, 0);
    lv_obj_set_clickable(snooze, true);
    lv_obj_add_event_cb(snooze, snooze_clicked, LV_EVENT_CLICKED, NULL);
    char min[8], snooze_text[48];
    snprintf(min, sizeof(min), "%d", MC_ALARM_SNOOZE_MIN);
    mc_text_fmt(snooze_text, sizeof(snooze_text), T(RING_SNOOZE), min);
    lv_obj_t *l = label(snooze, &mc_font_20, snooze_text);
    lv_obj_set_style_text_color(l, INK, 0);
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

bool mc_shell_ui_pending(void)
{
    mc_lock(&s_ring_lock);
    bool ring = s_ring_changed;
    mc_unlock(&s_ring_lock);
    return ring || atomic_load(&s_notify_dirty) || atomic_load(&s_apps_dirty) || atomic_load(&s_lang_dirty) ||
           atomic_load(&s_kb_dirty);
}

/* Fixed texts of the home screen (also after a language change). */
static void apply_texts(void)
{
    lv_label_set_text(s_notify_title, T(HOME_NOTIFICATIONS));
    lv_label_set_text(s_notify_clear, T(HOME_CLEAR_ALL));
}

/* Language listener (the switching task): only notes the change. */
static void on_lang(void *ctx)
{
    (void)ctx;
    atomic_store(&s_lang_dirty, true);
}

/* New language: texts of the shell, names, and the apps start again. */
static void lang_changed_locked(void)
{
    apply_texts();
    s_clock_minute = -1; /* date and alarm line */
    s_info_shown[0] = '\0';
    mc_shell_show_locked(s_fg); /* the title */
    update_notifications();     /* "no notifications", app names on the icons */
    mc_shell_restart_apps_locked();
}

static void ui_timer(lv_timer_t *t)
{
    (void)t;
    if (atomic_exchange(&s_lang_dirty, false)) {
        lang_changed_locked();
    }
    if (atomic_exchange(&s_kb_dirty, false) && s_kb) {
        kb_layer(MC_KBD_LOWER); /* another layout, or the globe key comes or goes */
    }
    mc_shell_relaunch_locked();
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
    if (atomic_exchange(&s_notify_dirty, false)) {
        update_notifications(); /* rebuilds the app icons too */
        atomic_store(&s_apps_dirty, false);
    }
    if (atomic_exchange(&s_apps_dirty, false)) {
        mc_shell_ui_apps_changed_locked();
    }
}

/* ---- status bar -------------------------------------------------------------- */

static void badge_clicked(lv_event_t *e)
{
    (void)e;
    mc_notify_mark_all_read(); /* the listener schedules the update */
}

/* Back to the home screen. Apps without BACKGROUND (or in safe mode) are paused. */
void mc_shell_leave_locked(void)
{
    mc_shell_entry_t *e = s_fg;
    if (!e) {
        return;
    }
    mc_shell_show_locked(NULL);
    if (mc_shell_may_background(e->app.manifest->id)) {
        mc_shell_push_event(e, MC_UI_EV_BACKGROUND, MC_UI_ROOT, 0);
    } else {
        mc_shell_pause(e); /* BACKGROUND, then asleep until it is opened again */
    }
}

static void title_clicked(lv_event_t *ev)
{
    (void)ev;
    mc_shell_leave_locked();
}

static void build_status_bar(lv_obj_t *scr)
{
    lv_obj_t *bar = box(scr);
    lv_obj_set_size(bar, MC_DISPLAY_W, BAR_H);
    lv_obj_set_style_bg_color(bar, PAPER, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(bar, PAD, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_text_color(bar, INK, 0);

    /* Left: the name, or in an app a light pill back to the home screen. */
    s_back = pill(bar);
    lv_obj_set_style_pad_left(s_back, 8, 0);
    lv_obj_set_style_bg_color(s_back, LIGHT, 0);
    lv_obj_set_style_bg_color(s_back, INK, LV_STATE_PRESSED);
    lv_obj_set_style_text_color(s_back, PAPER, LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(s_back, 12);
    lv_obj_add_event_cb(s_back, title_clicked, LV_EVENT_CLICKED, NULL);
    s_title = label(s_back, &mc_font_20, "Mosscode");
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_width(s_title, 240, 0); /* long names end with "..." */

    /* Right: bell with count, battery, time. */
    lv_obj_t *right = box(bar);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 12, 0);
    lv_obj_set_style_text_font(right, &mc_font_16, 0);

    s_badge = pill(right);
    lv_obj_set_style_pad_ver(s_badge, 1, 0);
    lv_obj_set_style_pad_hor(s_badge, 9, 0);
    lv_obj_set_style_border_color(s_badge, INK, 0);
    lv_obj_set_style_border_width(s_badge, 2, 0);
    lv_obj_set_style_bg_color(s_badge, INK, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(s_badge, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_text_color(s_badge, PAPER, LV_STATE_PRESSED);
    lv_obj_set_clickable(s_badge, true);
    lv_obj_set_ext_click_area(s_badge, 12);
    lv_obj_add_event_cb(s_badge, badge_clicked, LV_EVENT_CLICKED, NULL);
    s_badge_label = lv_label_create(s_badge);
    lv_label_set_text(s_badge_label, "");
    lv_obj_set_hidden(s_badge, true);

    s_battery = lv_label_create(right);
    lv_label_set_text(s_battery, "");
    update_battery(true);

    s_clock = lv_label_create(right);
    lv_label_set_text(s_clock, "");
    lv_obj_set_hidden(s_clock, true);
}

/* ---- home screen -------------------------------------------------------------- */

static lv_obj_t *content_area(lv_obj_t *scr)
{
    lv_obj_t *area = lv_obj_create(scr);
    lv_obj_set_size(area, MC_DISPLAY_W, MC_DISPLAY_H - BAR_H);
    lv_obj_set_pos(area, 0, BAR_H);
    lv_obj_set_style_bg_opa(area, LV_OPA_TRANSP, 0); /* the screen shows through */
    lv_obj_set_style_border_width(area, 0, 0);
    lv_obj_set_style_radius(area, 0, 0);
    lv_obj_set_style_pad_all(area, 0, 0);
    lv_obj_set_scrollbar_mode(area, LV_SCROLLBAR_MODE_OFF); /* no extra refreshes */
    return area;
}

/* Black card with date, time and the next alarm; a moss cushion grows in its corner. */
static void build_clock_card(lv_obj_t *parent)
{
    lv_obj_t *card = box(parent);
    lv_obj_set_size(card, LV_PCT(100), CARD_H);
    lv_obj_set_style_bg_color(card, INK, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, 28, 0);
    lv_obj_set_style_clip_corner(card, true, 0);
    lv_obj_set_style_pad_left(card, 26, 0);
    lv_obj_set_style_pad_top(card, 20, 0);
    lv_obj_set_style_pad_row(card, 4, 0);
    lv_obj_set_style_text_color(card, PAPER, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *moss = lv_image_create(card);
    lv_image_set_src(moss, &mc_art_moss_card);
    lv_obj_set_floating(moss, true);
    lv_obj_align(moss, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_image_recolor(moss, PAPER, 0);
    lv_obj_set_style_image_recolor_opa(moss, LV_OPA_COVER, 0);

    s_card_date = label(card, &mc_font_20, "");
    s_card_time = label(card, &mc_font_mono_72, "--:--");
    s_card_info = label(card, &mc_font_16, "");
    lv_obj_set_style_text_color(s_card_info, LIGHT, 0);
}

static void build_home(lv_obj_t *scr)
{
    s_home = content_area(scr);
    lv_obj_set_style_pad_hor(s_home, PAD, 0);
    lv_obj_set_style_pad_top(s_home, 4, 0);
    lv_obj_set_style_pad_bottom(s_home, PAD, 0);
    lv_obj_set_style_pad_row(s_home, 22, 0);
    lv_obj_set_flex_flow(s_home, LV_FLEX_FLOW_COLUMN);

    build_clock_card(s_home);

    s_grid = box(s_home);
    lv_obj_set_size(s_grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(s_grid, 8, 0);
    lv_obj_set_style_pad_row(s_grid, 18, 0);
    lv_obj_set_style_pad_top(s_grid, 6, 0);
    fill_grid();

    lv_obj_t *head = box(s_home);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(head, 6, 0);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    s_notify_title = label(head, &mc_font_20, "");
    s_notify_clear = label(head, &mc_font_16, "");
    lv_obj_set_style_text_decor(s_notify_clear, LV_TEXT_DECOR_UNDERLINE, 0);
    lv_obj_set_clickable(s_notify_clear, true);
    lv_obj_set_ext_click_area(s_notify_clear, 12);
    lv_obj_add_event_cb(s_notify_clear, clear_clicked, LV_EVENT_CLICKED, NULL);

    s_notify_box = box(s_home);
    lv_obj_set_size(s_notify_box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_notify_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_notify_box, 10, 0);

    /* App pages live here; only the foreground page is visible. */
    s_app_area = content_area(scr);
    lv_obj_set_hidden(s_app_area, true);
}

/* ---- standby -------------------------------------------------------------- */

static void standby_build_locked(void)
{
    s_standby = box(lv_layer_top());
    lv_obj_set_size(s_standby, MC_DISPLAY_W, MC_DISPLAY_H);
    lv_obj_set_style_bg_color(s_standby, PAPER, 0);
    lv_obj_set_style_bg_opa(s_standby, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(s_standby, &mc_font_20, 0); /* the top layer does not inherit the screen font */
    lv_obj_set_style_text_color(s_standby, INK, 0);
    lv_obj_set_clickable(s_standby, true); /* takes every touch while it shows */

    lv_obj_t *moss = lv_image_create(s_standby);
    lv_image_set_src(moss, &mc_art_moss_hill);
    lv_obj_align(moss, LV_ALIGN_BOTTOM_MID, 0, 0);

    mc_datetime_t now;
    bool have_time = mc_clock_now(&now) == MC_OK;
    lv_obj_t *col = box(s_standby);
    lv_obj_set_size(col, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 14, 0);
    lv_obj_align(col, LV_ALIGN_TOP_MID, 0, 140);
    if (have_time) {
        char date[64];
        mc_clock_format_date(&now, date, sizeof(date));
        lv_label_set_text(lv_label_create(col), date);
        lv_obj_t *t = label(col, &mc_font_mono_120, "");
        lv_label_set_text_fmt(t, "%02d:%02d", now.hour, now.minute);
    } else {
        label(col, &mc_font_28, "Mosscode");
    }

    /* Pills: unread notifications, next alarm. */
    lv_obj_t *row = box(col);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 10, 0);
    lv_obj_set_style_pad_top(row, 10, 0);
    lv_obj_set_style_text_font(row, &mc_font_16, 0);
    size_t unread = mc_notify_unread();
    if (unread) {
        lv_obj_t *p = pill(row);
        lv_obj_set_style_pad_ver(p, 6, 0);
        lv_obj_set_style_pad_hor(p, 14, 0);
        lv_obj_set_style_bg_color(p, INK, 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(p, PAPER, 0);
        char count[12], text[64];
        snprintf(count, sizeof(count), "%u", (unsigned)unread);
        mc_text_fmt(text, sizeof(text), mc_lang_text_n(&shell_texts, T_STANDBY_UNREAD_ONE, T_STANDBY_UNREAD_OTHER, (uint32_t)unread), count);
        lv_label_set_text_fmt(lv_label_create(p), LV_SYMBOL_BELL " %s", text);
    }
    if (have_time) {
        char info[40];
        if (alarm_next(&now, info, sizeof(info))) {
            lv_obj_t *p = pill(row);
            lv_obj_set_style_pad_ver(p, 4, 0);
            lv_obj_set_style_border_color(p, INK, 0);
            lv_obj_set_style_border_width(p, 2, 0);
            lv_label_set_text(lv_label_create(p), info);
        }
    }

    mc_power_battery_t b;
    mc_power_battery(&b);
    if (b.percent >= 0) {
        char pct[12], text[48];
        snprintf(pct, sizeof(pct), "%d", b.percent);
        mc_text_fmt(text, sizeof(text), b.charging == 1 ? T(STANDBY_CHARGING) : T(STANDBY_BATTERY), pct);
        lv_obj_t *l = label(col, &mc_font_16, text);
        lv_obj_set_style_text_color(l, DARK, 0);
    }
    lv_obj_t *hint = label(s_standby, &mc_font_16, T(STANDBY_HINT));
    lv_obj_set_style_text_color(hint, DARK, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -236);
}

/* Power listener (power task): standby screen before sleeping, the old
 * screen again after waking. Both show with a full refresh. An app that shows
 * its canvas (a badge, a picture) keeps it on the screen instead. */
static void on_power(void *ctx, bool sleeping)
{
    (void)ctx;
    if (sleeping) {
        mc_display_ui_lock();
        mc_shell_keyboard_hide_locked();
        bool keep = mc_shell_canvas_on_locked(s_fg);
        if (!keep) {
            standby_build_locked();
        }
        mc_display_ui_unlock();
        if (!keep) {
            mc_display_ui_render_now(); /* the whole screen changes: full refresh */
        }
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

/* Off listener (the task that switches off): a calm last picture, since the
 * E-paper keeps it while the device is off, unless an app shows its own
 * picture (a badge): that stays. Removed again if the device stays on. */
static void on_off(void *ctx, bool off)
{
    (void)ctx;
    mc_display_ui_lock();
    mc_shell_keyboard_hide_locked();
    if (off && mc_shell_canvas_on_locked(s_fg)) {
        /* An app's own picture (a badge) stays on the E-paper while the
         * device is off: one full refresh for clean grey levels. */
        mc_display_flush(true, NULL);
        mc_display_ui_unlock();
        mc_display_refresh_idle(10000);
        return;
    }
    if (off && !s_off) {
        s_off = box(lv_layer_top());
        lv_obj_set_size(s_off, MC_DISPLAY_W, MC_DISPLAY_H);
        lv_obj_set_style_bg_color(s_off, PAPER, 0);
        lv_obj_set_style_bg_opa(s_off, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(s_off, INK, 0);
        lv_obj_set_clickable(s_off, true);
        lv_obj_t *moss = lv_image_create(s_off);
        lv_image_set_src(moss, &mc_art_moss_hill);
        lv_obj_align(moss, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_t *t = label(s_off, &mc_font_28, T(OFF_TITLE));
        lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 260);
        lv_obj_t *h = label(s_off, &mc_font_16, T(OFF_HINT));
        lv_obj_set_style_text_color(h, DARK, 0);
        lv_obj_align(h, LV_ALIGN_TOP_MID, 0, 310);
    } else if (!off && s_off) {
        lv_obj_delete(s_off);
        s_off = NULL;
    }
    mc_display_ui_unlock();
    mc_display_ui_render_now(); /* the whole screen changes: full refresh */
    mc_display_refresh_idle(10000);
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
    apply_texts();
    update_clock();
    update_notifications();
    lv_timer_create(ui_timer, 250, NULL); /* cheap: only changed texts cause a refresh */
    s_started = true;
    mc_display_ui_unlock();

    mc_notify_set_listener(on_notify_change, NULL);
    mc_power_set_listener(on_power, NULL);
    mc_power_set_off_listener(on_off, NULL);
    mc_alarm_set_listener(on_alarm, NULL);
    mc_lang_add_listener(on_lang, NULL);
    mc_kbd_add_listener(on_kbd, NULL);
    atomic_store(&s_notify_dirty, true); /* catch posts made before the listener was set */
    return MC_OK;
}
