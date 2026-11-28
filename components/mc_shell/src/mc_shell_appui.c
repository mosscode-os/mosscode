/*
 * Gate UI operations: every app gets a page (an LVGL container in the app
 * area) and a table of widgets addressed by id. Called from the app's task;
 * LVGL work happens under the UI lock. Widget events run in the UI thread
 * and only push to the app's event queue.
 */
#include <string.h>

#include "lvgl.h"
#include "src/misc/lv_text_private.h" /* lv_text_get_next_line: the label's own line breaking */
#include "mc_fonts.h"
#include "mc_display.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_shell_internal.h"

#define MAX_WIDGETS 48

typedef struct {
    lv_obj_t *obj;   /* outer object, deleted on remove */
    lv_obj_t *input; /* switch or bar inside, else NULL */
    mc_ui_kind_t kind;
    mc_ui_id_t parent;
    int32_t shown;   /* MC_UI_PAGE: bytes of its text that fit */
} widget_t;

struct mc_shell_appui {
    lv_obj_t *page;
    widget_t w[MAX_WIDGETS + 1]; /* index 0 = MC_UI_ROOT, unused */
};

static const char *TAG = "mc_shell";
static mc_mem_quota_t s_quota;
static bool s_quota_ready;

/* Entry of an app the shell launched and that still runs, or NULL. Other
 * contexts (e.g. opened directly at the gate) have no page. */
static mc_shell_entry_t *running_entry(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    return e && mc_shell_running(app_id) ? e : NULL;
}

static widget_t *widget(mc_shell_appui_t *ui, mc_ui_id_t id)
{
    if (!ui || id <= 0 || id > MAX_WIDGETS || !ui->w[id].obj) {
        return NULL;
    }
    return &ui->w[id];
}

static void widget_event(lv_event_t *ev)
{
    mc_shell_entry_t *e = lv_event_get_user_data(ev);
    lv_obj_t *target = lv_event_get_current_target(ev);
    if (!e->ui) {
        return;
    }
    for (mc_ui_id_t id = 1; id <= MAX_WIDGETS; id++) {
        widget_t *w = &e->ui->w[id];
        if (!w->obj || (w->obj != target && w->input != target)) {
            continue;
        }
        lv_event_code_t code = lv_event_get_code(ev);
        if (w->kind == MC_UI_INPUT) {
            if (code == LV_EVENT_CLICKED) {
                mc_shell_keyboard_show_locked(w->obj);
            } else if (code == LV_EVENT_READY) {
                mc_shell_keyboard_hide_locked();
                mc_shell_push_event(e, MC_UI_EV_CHANGE, id, (int32_t)strlen(lv_textarea_get_text(w->obj)));
            } else if (code == LV_EVENT_CANCEL) {
                mc_shell_keyboard_hide_locked();
            }
        } else if (lv_event_get_code(ev) == LV_EVENT_VALUE_CHANGED && w->kind == MC_UI_SWITCH) {
            mc_shell_push_event(e, MC_UI_EV_CHANGE, id, lv_obj_has_state(w->input, LV_STATE_CHECKED));
        } else if (lv_event_get_code(ev) == LV_EVENT_RELEASED && w->kind == MC_UI_SLIDER) {
            mc_shell_push_event(e, MC_UI_EV_CHANGE, id, lv_slider_get_value(w->input));
        } else if (lv_event_get_code(ev) == LV_EVENT_CLICKED && w->kind == MC_UI_PAGE) {
            lv_point_t pt = {0};
            lv_indev_t *indev = lv_indev_active();
            if (indev) {
                lv_indev_get_point(indev, &pt);
            }
            lv_area_t a;
            lv_obj_get_coords(w->obj, &a);
            int32_t width = lv_area_get_width(&a);
            int32_t pct = width > 0 ? (pt.x - a.x1) * 100 / width : 50;
            mc_shell_push_event(e, MC_UI_EV_CLICK, id, pct < 0 ? 0 : pct > 100 ? 100 : pct);
        } else if (lv_event_get_code(ev) == LV_EVENT_CLICKED) {
            mc_shell_push_event(e, MC_UI_EV_CLICK, id, 0);
        }
        return;
    }
}

/* Caller holds the UI lock. */
static mc_err_t ensure_page(mc_shell_entry_t *e)
{
    if (e->ui) {
        return MC_OK;
    }
    if (!s_quota_ready) {
        mc_mem_quota_init(&s_quota, "os.shell", 0, MC_SHELL_MAX_APPS * sizeof(mc_shell_appui_t));
        s_quota_ready = true;
    }
    mc_shell_appui_t *ui = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, sizeof(*ui));
    if (!ui) {
        MC_LOGW(TAG, "%s: no memory for the page", e->app.manifest->id);
        return MC_ERR_NO_MEM;
    }
    memset(ui, 0, sizeof(*ui));
    ui->page = lv_obj_create(mc_shell_app_area());
    lv_obj_set_size(ui->page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_border_width(ui->page, 0, 0);
    lv_obj_set_style_radius(ui->page, 0, 0);
    lv_obj_set_style_pad_all(ui->page, 16, 0);
    lv_obj_set_style_pad_row(ui->page, 12, 0);
    lv_obj_set_flex_flow(ui->page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_hidden(ui->page, mc_shell_foreground_locked() != e);
    e->ui = ui;
    return MC_OK;
}

static lv_obj_t *wrapped_label(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, text ? text : "");
    return l;
}

/*
 * MC_UI_PAGE: shows the start of @p text that fits into the label and
 * returns its length in bytes. Breaks lines exactly like the label does.
 * Caller holds the UI lock.
 */
static int32_t page_set_text(lv_obj_t *label, const char *text)
{
    lv_obj_update_layout(lv_obj_get_parent(label));
    lv_area_t c;
    lv_obj_get_content_coords(label, &c);
    int32_t h = lv_area_get_height(&c);
    const lv_font_t *font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    lv_text_attributes_t attr = {0};
    attr.letter_space = lv_obj_get_style_text_letter_space(label, LV_PART_MAIN);
    attr.line_space = lv_obj_get_style_text_line_space(label, LV_PART_MAIN);
    attr.max_width = lv_area_get_width(&c);
    attr.text_flags = LV_TEXT_FLAG_NONE;
    int32_t lh = lv_font_get_line_height(font);
    uint32_t len = (uint32_t)strlen(text);
    uint32_t pos = 0;
    for (int32_t y = 0; pos < len && y + lh <= h && attr.max_width > 0; y += lh + attr.line_space) {
        uint32_t n = lv_text_get_next_line(text + pos, len - pos, font, NULL, &attr);
        if (n == 0) {
            break;
        }
        pos += n;
    }
    /* Show only the lines that fit (no half line at the bottom). */
    char *shown = lv_malloc(pos + 1);
    if (!shown) {
        lv_label_set_text(label, "");
        return 0;
    }
    memcpy(shown, text, pos);
    shown[pos] = '\0';
    lv_label_set_text(label, shown);
    lv_free(shown);
    return (int32_t)pos;
}

/* Creates the LVGL objects of a widget; caller holds the UI lock. */
static mc_err_t create_widget(mc_shell_entry_t *e, widget_t *w, lv_obj_t *parent, mc_ui_kind_t kind,
                              const char *text)
{
    const char *t = text ? text : "";
    switch (kind) {
    case MC_UI_TEXT:
        w->obj = wrapped_label(parent, t);
        break;
    case MC_UI_HEADING:
        w->obj = wrapped_label(parent, t);
        lv_obj_set_style_text_font(w->obj, &mc_font_28, 0);
        break;
    case MC_UI_BUTTON:
        w->obj = lv_button_create(parent);
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_label_set_text(lv_label_create(w->obj), t);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CLICKED, e);
        break;
    case MC_UI_SWITCH:
        w->obj = lv_obj_create(parent);
        lv_obj_remove_style_all(w->obj);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(w->obj, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_label_set_text(lv_label_create(w->obj), t);
        w->input = lv_switch_create(w->obj);
        lv_obj_add_event_cb(w->input, widget_event, LV_EVENT_VALUE_CHANGED, e);
        break;
    case MC_UI_LIST: /* flex column, no frame */
        w->obj = lv_obj_create(parent);
        lv_obj_remove_style_all(w->obj);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_COLUMN);
        break;
    case MC_UI_LIST_ITEM: /* row with a thin line below, no surface */
        w->obj = lv_button_create(parent);
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_obj_set_style_radius(w->obj, 0, 0);
        lv_obj_set_style_bg_opa(w->obj, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(w->obj, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_border_side(w->obj, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(w->obj, 1, 0);
        lv_obj_set_style_border_color(w->obj, lv_color_black(), 0);
        lv_label_set_text(lv_label_create(w->obj), t);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CLICKED, e);
        break;
    case MC_UI_PROGRESS:
        w->obj = lv_bar_create(parent);
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_bar_set_range(w->obj, 0, 100);
        w->input = w->obj;
        break;
    case MC_UI_SLIDER:
        w->obj = lv_slider_create(parent);
        /* margins only take pixels; they keep the knob inside the page */
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_obj_set_height(w->obj, 14);
        lv_obj_set_style_margin_hor(w->obj, 14, 0);
        lv_obj_set_style_margin_ver(w->obj, 16, 0);
        lv_slider_set_range(w->obj, 0, 100);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_RELEASED, e);
        w->input = w->obj;
        break;
    case MC_UI_INPUT:
        w->obj = lv_textarea_create(parent);
        lv_textarea_set_one_line(w->obj, true);
        lv_textarea_set_max_length(w->obj, MC_UI_INPUT_MAX_CHARS);
        lv_textarea_set_placeholder_text(w->obj, t);
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CLICKED, e);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_READY, e);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CANCEL, e);
        break;
    case MC_UI_BIG:
        w->obj = wrapped_label(parent, t);
        lv_obj_set_style_text_font(w->obj, &mc_font_mono_48, 0);
        lv_obj_set_style_text_align(w->obj, LV_TEXT_ALIGN_CENTER, 0);
        break;
    case MC_UI_PAGE:
        w->obj = wrapped_label(parent, "");
        /* wraps like a text; page_set_text() keeps the text short enough */
        lv_obj_set_flex_grow(w->obj, 1); /* the rest of the page */
        lv_obj_set_clickable(w->obj, true);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CLICKED, e);
        w->kind = kind;
        w->shown = page_set_text(w->obj, t);
        return MC_OK;
    default:
        return MC_ERR_INVALID_ARG;
    }
    w->kind = kind;
    return w->obj ? MC_OK : MC_ERR_NO_MEM;
}

static mc_err_t ui_add(const char *app_id, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text, mc_ui_id_t *out)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (!mc_display_ready() || !mc_shell_app_area()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (kind < MC_UI_TEXT || kind > MC_UI_PAGE) {
        return MC_ERR_INVALID_ARG;
    }

    mc_display_ui_lock();
    mc_err_t err = ensure_page(e);
    lv_obj_t *parent_obj = NULL;
    if (err == MC_OK) {
        if (kind == MC_UI_LIST_ITEM) {
            widget_t *p = widget(e->ui, parent);
            parent_obj = p && p->kind == MC_UI_LIST ? p->obj : NULL;
        } else if (parent == MC_UI_ROOT) {
            parent_obj = e->ui->page;
        }
        if (!parent_obj) {
            err = MC_ERR_INVALID_ARG;
        }
    }
    mc_ui_id_t id = 0;
    if (err == MC_OK) {
        for (mc_ui_id_t i = 1; i <= MAX_WIDGETS && !id; i++) {
            if (!e->ui->w[i].obj) {
                id = i;
            }
        }
        if (!id) {
            err = MC_ERR_FULL;
        }
    }
    if (err == MC_OK) {
        widget_t *w = &e->ui->w[id];
        memset(w, 0, sizeof(*w));
        w->parent = parent;
        err = create_widget(e, w, parent_obj, kind, text);
        if (err != MC_OK) {
            memset(w, 0, sizeof(*w));
        }
    }
    mc_display_ui_unlock();

    if (err == MC_OK) {
        *out = id;
    }
    return err;
}

static mc_err_t ui_set_text(const char *app_id, mc_ui_id_t id, const char *text)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    mc_display_ui_lock();
    widget_t *w = widget(e->ui, id);
    if (!w) {
        err = MC_ERR_NOT_FOUND;
    } else {
        switch (w->kind) {
        case MC_UI_TEXT:
        case MC_UI_HEADING:
        case MC_UI_BIG:
            lv_label_set_text(w->obj, text);
            break;
        case MC_UI_BUTTON:
        case MC_UI_SWITCH:
        case MC_UI_LIST_ITEM:
            lv_label_set_text(lv_obj_get_child(w->obj, 0), text);
            break;
        case MC_UI_INPUT:
            lv_textarea_set_text(w->obj, text);
            break;
        case MC_UI_PAGE:
            w->shown = page_set_text(w->obj, text);
            break;
        default:
            err = MC_ERR_INVALID_ARG;
        }
    }
    mc_display_ui_unlock();
    return err;
}

static mc_err_t ui_set_value(const char *app_id, mc_ui_id_t id, int32_t value)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    mc_display_ui_lock();
    widget_t *w = widget(e->ui, id);
    if (!w) {
        err = MC_ERR_NOT_FOUND;
    } else if (w->kind == MC_UI_SWITCH) {
        lv_obj_set_state(w->input, LV_STATE_CHECKED, value != 0);
    } else if (w->kind == MC_UI_PROGRESS) {
        lv_bar_set_value(w->input, value < 0 ? 0 : value > 100 ? 100 : value, LV_ANIM_OFF);
    } else if (w->kind == MC_UI_SLIDER) {
        lv_slider_set_value(w->input, value < 0 ? 0 : value > 100 ? 100 : value, LV_ANIM_OFF);
    } else if (w->kind == MC_UI_PAGE && (value == 0 || value == 1)) {
        lv_obj_set_style_text_font(w->obj, value ? &mc_font_28 : &mc_font_20, 0);
        lv_label_set_text(w->obj, ""); /* the app sets the text again for the new size */
        w->shown = 0;
    } else {
        err = MC_ERR_INVALID_ARG;
    }
    mc_display_ui_unlock();
    return err;
}

static mc_err_t ui_get_value(const char *app_id, mc_ui_id_t id, int32_t *out)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    mc_display_ui_lock();
    widget_t *w = widget(e->ui, id);
    if (!w) {
        err = MC_ERR_NOT_FOUND;
    } else if (w->kind == MC_UI_SWITCH) {
        *out = lv_obj_has_state(w->input, LV_STATE_CHECKED) ? 1 : 0;
    } else if (w->kind == MC_UI_PROGRESS) {
        *out = lv_bar_get_value(w->input);
    } else if (w->kind == MC_UI_SLIDER) {
        *out = lv_slider_get_value(w->input);
    } else if (w->kind == MC_UI_PAGE) {
        *out = w->shown;
    } else {
        err = MC_ERR_INVALID_ARG;
    }
    mc_display_ui_unlock();
    return err;
}

static mc_err_t ui_get_text(const char *app_id, mc_ui_id_t id, char *buf, size_t size)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    const char *text = NULL;
    mc_display_ui_lock();
    widget_t *w = widget(e->ui, id);
    if (!w) {
        err = MC_ERR_NOT_FOUND;
    } else {
        switch (w->kind) {
        case MC_UI_INPUT:
            text = lv_textarea_get_text(w->obj);
            break;
        case MC_UI_TEXT:
        case MC_UI_HEADING:
        case MC_UI_BIG:
        case MC_UI_PAGE:
            text = lv_label_get_text(w->obj);
            break;
        case MC_UI_BUTTON:
        case MC_UI_SWITCH:
        case MC_UI_LIST_ITEM:
            text = lv_label_get_text(lv_obj_get_child(w->obj, 0));
            break;
        default:
            err = MC_ERR_INVALID_ARG;
        }
    }
    if (text) {
        size_t n = strlen(text);
        if (n >= size) {
            n = size - 1;
            while (n > 0 && ((unsigned char)text[n] & 0xC0) == 0x80) {
                n--; /* do not cut a UTF-8 character in half */
            }
            err = MC_ERR_BUF_TOO_SMALL;
        }
        memcpy(buf, text, n);
        buf[n] = '\0';
    }
    mc_display_ui_unlock();
    return err;
}

/* Forgets a widget and, recursively, its children; caller holds the UI lock. */
static void forget(mc_shell_appui_t *ui, mc_ui_id_t id)
{
    memset(&ui->w[id], 0, sizeof(ui->w[id]));
    for (mc_ui_id_t i = 1; i <= MAX_WIDGETS; i++) {
        if (ui->w[i].obj && ui->w[i].parent == id) {
            forget(ui, i);
        }
    }
}

static mc_err_t ui_remove(const char *app_id, mc_ui_id_t id)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    mc_display_ui_lock();
    widget_t *w = widget(e->ui, id);
    if (!w) {
        err = MC_ERR_NOT_FOUND;
    } else {
        lv_obj_delete(w->obj); /* deletes the LVGL children too */
        forget(e->ui, id);
    }
    mc_display_ui_unlock();
    return err;
}

static mc_err_t ui_next_event(const char *app_id, mc_ui_event_t *ev, uint32_t timeout_ms)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    return mc_shell_pop_event(e, ev, timeout_ms);
}

void *mc_shell_appui_page(mc_shell_entry_t *e)
{
    return e->ui ? e->ui->page : NULL;
}

void mc_shell_appui_destroy_locked(mc_shell_entry_t *e)
{
    if (!e->ui) {
        return;
    }
    if (mc_shell_foreground_locked() == e) {
        mc_shell_show_locked(NULL); /* also hides the keyboard */
    }
    lv_obj_delete(e->ui->page);
    mc_mem_free(&s_quota, e->ui);
    e->ui = NULL;
}

/*
 * The page is created and deleted only by the app's own task (UI calls and
 * the close at its end), so e->ui can be checked here without the lock. A
 * failed launch from the UI thread therefore never takes the UI lock twice.
 */
static void app_closed(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    if (!e || !e->ui) {
        return;
    }
    mc_display_ui_lock();
    mc_shell_appui_destroy_locked(e);
    mc_display_ui_unlock();
}

void mc_shell_appui_fill_ops(mc_gate_ops_t *ops)
{
    ops->ui_add = ui_add;
    ops->ui_set_text = ui_set_text;
    ops->ui_set_value = ui_set_value;
    ops->ui_get_value = ui_get_value;
    ops->ui_get_text = ui_get_text;
    ops->ui_remove = ui_remove;
    ops->ui_next_event = ui_next_event;
    ops->app_closed = app_closed;
}
