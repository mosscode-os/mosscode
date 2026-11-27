/* Status bar and home screen. All LVGL calls run under the UI lock; the
 * notify listener only sets a flag that a UI timer picks up. */
#include <stdatomic.h>
#include <stdio.h>

#include "lvgl.h"
#include "mc_display.h"
#include "mc_log.h"
#include "mc_notify.h"
#include "mc_shell_internal.h"

enum { BAR_H = 48, NOTIFY_SHOWN = 5 };

static bool s_started;
static atomic_bool s_notify_dirty;
static lv_obj_t *s_badge;
static lv_obj_t *s_notify_box;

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

static void ui_timer(lv_timer_t *t)
{
    (void)t;
    if (atomic_exchange(&s_notify_dirty, false)) {
        update_notifications();
    }
}

static void badge_clicked(lv_event_t *e)
{
    (void)e;
    mc_notify_mark_all_read(); /* the listener schedules the update */
}

static void app_clicked(lv_event_t *e)
{
    const mc_shell_entry_t *entry = lv_event_get_user_data(e);
    mc_err_t err = mc_shell_launch(entry->app.manifest->id);
    if (err != MC_OK && err != MC_ERR_INVALID_STATE) {
        MC_LOGW("mc_shell", "launch of %s failed: %s", entry->app.manifest->id, mc_err_name(err));
    }
}

static void build_status_bar(lv_obj_t *scr)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, MC_DISPLAY_W, BAR_H);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, "Mosscode");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 16, 0);

    s_badge = lv_label_create(bar);
    lv_label_set_text(s_badge, "");
    lv_obj_set_style_text_color(s_badge, lv_color_white(), 0);
    lv_obj_align(s_badge, LV_ALIGN_RIGHT_MID, -16, 0);
    lv_obj_set_clickable(s_badge, true);
    lv_obj_set_ext_click_area(s_badge, 16);
    lv_obj_add_event_cb(s_badge, badge_clicked, LV_EVENT_CLICKED, NULL);
}

static lv_obj_t *heading(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_28, 0);
    return l;
}

static void build_home(lv_obj_t *scr)
{
    lv_obj_t *home = lv_obj_create(scr);
    lv_obj_set_size(home, MC_DISPLAY_W, MC_DISPLAY_H - BAR_H);
    lv_obj_set_pos(home, 0, BAR_H);
    lv_obj_set_style_border_width(home, 0, 0);
    lv_obj_set_style_radius(home, 0, 0);
    lv_obj_set_style_pad_all(home, 16, 0);
    lv_obj_set_style_pad_row(home, 12, 0);
    lv_obj_set_flex_flow(home, LV_FLEX_FLOW_COLUMN);

    heading(home, "Apps");
    for (size_t i = 0;; i++) {
        const mc_shell_entry_t *e = mc_shell_entry(i);
        if (!e) {
            break;
        }
        lv_obj_t *btn = lv_button_create(home);
        lv_obj_set_width(btn, LV_PCT(100));
        lv_obj_add_event_cb(btn, app_clicked, LV_EVENT_CLICKED, (void *)e);
        lv_obj_t *label = lv_label_create(btn);
        lv_label_set_text(label, e->app.manifest->name ? e->app.manifest->name : e->app.manifest->id);
    }

    heading(home, "Mitteilungen");
    s_notify_box = lv_obj_create(home);
    lv_obj_remove_style_all(s_notify_box);
    lv_obj_set_width(s_notify_box, LV_PCT(100));
    lv_obj_set_height(s_notify_box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_notify_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_notify_box, 8, 0);
}

mc_err_t mc_shell_ui_start(void)
{
    if (!mc_display_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (s_started) {
        return MC_ERR_INVALID_STATE;
    }
    s_started = true;

    mc_display_ui_lock();
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    build_status_bar(scr);
    build_home(scr);
    update_notifications();
    lv_timer_create(ui_timer, 250, NULL);
    mc_display_ui_unlock();

    mc_notify_set_listener(on_notify_change, NULL);
    atomic_store(&s_notify_dirty, true); /* catch posts made before the listener was set */
    return MC_OK;
}
