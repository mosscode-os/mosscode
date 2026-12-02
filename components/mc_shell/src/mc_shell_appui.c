/*
 * Gate UI operations: every app gets a page (an LVGL container in the app
 * area) and a table of widgets addressed by id. Called from the app's task;
 * LVGL work happens under the UI lock. Widget events run in the UI thread
 * and only push to the app's event queue.
 *
 * Look ("moss cushion"): lists are paper cards with rows, rows may carry a
 * round icon, a second line and a count; cards group other widgets; chat
 * bubbles, choices, chips, dividers and the moss picture complete the set.
 */
#include <string.h>

#include "lvgl.h"
#include "src/misc/lv_text_private.h" /* lv_text_get_next_line: the label's own line breaking */
#include "mc_art.h"
#include "mc_fonts.h"
#include "mc_display.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_shell_internal.h"

#define MAX_WIDGETS 64
#define QR_SIZE 240  /* px; a contact link (about 130 bytes) gets 4 px per module */
#define TEXT_MAX 512 /* longest text of a row or bubble that is split into its lines */

#define INK lv_color_hex(MC_COLOR_INK)
#define DARK lv_color_hex(MC_COLOR_DARK)
#define LIGHT lv_color_hex(MC_COLOR_LIGHT)
#define PAPER lv_color_hex(MC_COLOR_PAPER)

typedef struct {
    lv_obj_t *obj;   /* outer object, deleted on remove */
    lv_obj_t *input; /* switch, bar or slider inside, else NULL */
    lv_obj_t *label; /* main text, if the widget has one */
    lv_obj_t *sub;   /* second line (rows) or caption (bubbles) */
    lv_obj_t *icon;  /* round icon (rows, buttons, switches), created on demand */
    lv_obj_t *count; /* count at the end of a row, created on demand */
    lv_obj_t *bubble;
    lv_obj_t *qr;    /* MC_UI_QR: the code, centered in obj */
    lv_obj_t *img;   /* MC_UI_IMAGE: the picture, centered in obj */
    mc_ui_kind_t kind;
    mc_ui_id_t parent;
    int32_t value;   /* MC_UI_PAGE: bytes shown; CHOICE: chosen; BUBBLE: own */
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

/* ---- small helpers ------------------------------------------------------------ */

/* A plain container without the theme's surface; it lets taps through to
 * its clickable parent (rows, cards) unless made clickable itself. */
static lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *wrapped_label(lv_obj_t *parent, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, text ? text : "");
    return l;
}

/* Paper card with a black outline. */
static void card_style(lv_obj_t *o)
{
    lv_obj_set_style_bg_color(o, PAPER, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, INK, 0);
    lv_obj_set_style_border_width(o, 2, 0);
    lv_obj_set_style_radius(o, 24, 0);
}

/* "Title\nsecond line": sets the main label and the optional second line. */
static void set_lines(widget_t *w, const char *text)
{
    const char *nl = strchr(text, '\n');
    if (!nl || !w->sub) {
        lv_label_set_text(w->label, text);
        if (w->sub) {
            lv_obj_set_hidden(w->sub, true);
        }
        return;
    }
    char first[TEXT_MAX];
    size_t n = (size_t)(nl - text) < sizeof(first) - 1 ? (size_t)(nl - text) : sizeof(first) - 1;
    memcpy(first, text, n);
    first[n] = '\0';
    lv_label_set_text(w->label, first);
    lv_label_set_text(w->sub, nl + 1);
    lv_obj_set_hidden(w->sub, false);
}

/* The text as the app gave it (second line after '\n'). */
static void get_lines(const widget_t *w, char *buf, size_t size)
{
    const char *a = lv_label_get_text(w->label);
    bool two = w->sub && !lv_obj_is_hidden(w->sub);
    size_t n = strlen(a);
    if (n >= size) {
        n = size - 1;
    }
    memcpy(buf, a, n);
    buf[n] = '\0';
    if (two && n + 1 < size - 1) {
        buf[n++] = '\n';
        size_t m = strlen(lv_label_get_text(w->sub));
        if (n + m >= size) {
            m = size - 1 - n;
        }
        memcpy(buf + n, lv_label_get_text(w->sub), m);
        buf[n + m] = '\0';
    }
}

/* The options of a choice or chips: one child per part of "a|b|c". */
static void set_options(widget_t *w, const char *text, mc_shell_entry_t *e, lv_event_cb_t cb);

/* ---- events -------------------------------------------------------------------- */

static void widget_event(lv_event_t *ev)
{
    mc_shell_entry_t *e = lv_event_get_user_data(ev);
    lv_obj_t *target = lv_event_get_current_target(ev);
    if (!e->ui) {
        return;
    }
    lv_event_code_t code = lv_event_get_code(ev);
    for (mc_ui_id_t id = 1; id <= MAX_WIDGETS; id++) {
        widget_t *w = &e->ui->w[id];
        if (!w->obj) {
            continue;
        }
        bool part = (w->kind == MC_UI_CHOICE || w->kind == MC_UI_TABS || w->kind == MC_UI_CHIPS) &&
                    lv_obj_get_parent(target) == w->obj;
        if (w->obj != target && w->input != target && w->bubble != target && !part) {
            continue;
        }
        if (w->kind == MC_UI_INPUT || w->kind == MC_UI_TEXTAREA) {
            if (code == LV_EVENT_CLICKED) {
                mc_shell_keyboard_show_locked(w->obj);
            } else if (code == LV_EVENT_READY) {
                mc_shell_keyboard_hide_locked();
                mc_shell_push_event(e, MC_UI_EV_CHANGE, id, (int32_t)strlen(lv_textarea_get_text(w->obj)));
            } else if (code == LV_EVENT_CANCEL) {
                mc_shell_keyboard_hide_locked();
            }
        } else if (code == LV_EVENT_VALUE_CHANGED && w->kind == MC_UI_SWITCH) {
            mc_shell_push_event(e, MC_UI_EV_CHANGE, id, lv_obj_has_state(w->input, LV_STATE_CHECKED));
        } else if (code == LV_EVENT_RELEASED && w->kind == MC_UI_SLIDER) {
            mc_shell_push_event(e, MC_UI_EV_CHANGE, id, lv_slider_get_value(w->input));
        } else if (code == LV_EVENT_CLICKED && (w->kind == MC_UI_CHOICE || w->kind == MC_UI_TABS) && part) {
            int32_t i = (int32_t)lv_obj_get_index(target);
            for (uint32_t k = 0; k < lv_obj_get_child_count(w->obj); k++) {
                lv_obj_set_state(lv_obj_get_child(w->obj, (int32_t)k), LV_STATE_CHECKED, (int32_t)k == i);
            }
            w->value = i;
            mc_shell_push_event(e, MC_UI_EV_CHANGE, id, i);
        } else if (code == LV_EVENT_CLICKED && w->kind == MC_UI_CHIPS && part) {
            mc_shell_push_event(e, MC_UI_EV_CLICK, id, (int32_t)lv_obj_get_index(target));
        } else if (code == LV_EVENT_CLICKED && w->kind == MC_UI_PAGE) {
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
        } else if (code == LV_EVENT_CLICKED) {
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
    lv_obj_set_style_bg_opa(ui->page, LV_OPA_TRANSP, 0); /* the screen shows through */
    lv_obj_set_scrollbar_mode(ui->page, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_border_width(ui->page, 0, 0);
    lv_obj_set_style_radius(ui->page, 0, 0);
    lv_obj_set_style_pad_all(ui->page, 16, 0);
    lv_obj_set_style_pad_row(ui->page, 14, 0);
    lv_obj_set_flex_flow(ui->page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_hidden(ui->page, mc_shell_foreground_locked() != e);
    e->ui = ui;
    return MC_OK;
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

/* ---- icons and counts ----------------------------------------------------------- */

/* A Font Awesome symbol (U+F000..U+F8FF) starts with 0xEF in UTF-8. */
static bool is_symbol(const char *icon)
{
    return (unsigned char)icon[0] == 0xEF;
}

/* Round icon before the text of a row, button or switch; "" removes it. */
static mc_err_t set_icon(widget_t *w, const char *icon)
{
    if (w->kind != MC_UI_LIST_ITEM && w->kind != MC_UI_BUTTON && w->kind != MC_UI_SWITCH) {
        return MC_ERR_INVALID_ARG;
    }
    if (!icon[0]) {
        if (w->icon) {
            lv_obj_delete(w->icon);
            w->icon = NULL;
        }
        return MC_OK;
    }
    if (!w->icon) {
        w->icon = box(w->obj);
        lv_obj_set_size(w->icon, 40, 40);
        lv_obj_set_style_radius(w->icon, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(w->icon, LV_OPA_COVER, 0);
        lv_obj_move_to_index(w->icon, 0);
        lv_obj_center(lv_label_create(w->icon));
    }
    bool sym = is_symbol(icon);
    lv_obj_t *l = lv_obj_get_child(w->icon, 0);
    lv_obj_set_style_bg_color(w->icon, sym ? LIGHT : INK, 0);
    lv_obj_set_style_text_color(l, sym ? INK : PAPER, 0);
    lv_obj_set_style_text_font(l, sym ? &mc_font_icons_20 : &mc_font_20, 0);
    lv_label_set_text(l, icon);
    return MC_OK;
}

/* Count at the end of a row (black pill); 0 hides it. */
static void set_count(widget_t *w, int32_t n)
{
    if (n <= 0) {
        if (w->count) {
            lv_obj_set_hidden(w->count, true);
        }
        return;
    }
    if (!w->count) {
        w->count = lv_label_create(w->obj);
        lv_obj_set_style_text_font(w->count, &mc_font_16, 0);
        lv_obj_set_style_min_width(w->count, 28, 0);
        lv_obj_set_style_pad_hor(w->count, 8, 0);
        lv_obj_set_style_pad_ver(w->count, 3, 0);
        lv_obj_set_style_text_align(w->count, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_radius(w->count, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(w->count, INK, 0);
        lv_obj_set_style_bg_opa(w->count, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(w->count, PAPER, 0);
    }
    lv_label_set_text_fmt(w->count, "%d", (int)n);
    lv_obj_set_hidden(w->count, false);
}

/* ---- options (choice, chips) ------------------------------------------------------ */

static void set_options(widget_t *w, const char *text, mc_shell_entry_t *e, lv_event_cb_t cb)
{
    lv_obj_clean(w->obj);
    const char *p = text;
    int32_t i = 0;
    do {
        const char *bar = strchr(p, '|');
        size_t n = bar ? (size_t)(bar - p) : strlen(p);
        char part[64];
        if (n >= sizeof(part)) {
            n = sizeof(part) - 1;
        }
        memcpy(part, p, n);
        part[n] = '\0';
        lv_obj_t *o;
        if (w->kind == MC_UI_CHOICE) {
            o = box(w->obj);
            lv_obj_set_height(o, LV_SIZE_CONTENT);
            lv_obj_set_flex_grow(o, 1);
            lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_pad_ver(o, 8, 0);
            lv_obj_set_style_bg_color(o, INK, LV_STATE_CHECKED);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_CHECKED);
            lv_obj_set_style_text_color(o, PAPER, LV_STATE_CHECKED);
            lv_obj_set_style_bg_color(o, INK, LV_STATE_PRESSED);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
            lv_obj_set_style_text_color(o, PAPER, LV_STATE_PRESSED);
            lv_obj_set_clickable(o, true);
            lv_obj_set_state(o, LV_STATE_CHECKED, i == w->value);
            lv_obj_t *l = lv_label_create(o);
            lv_obj_set_width(l, LV_PCT(100));
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
            lv_label_set_text(l, part);
        } else if (w->kind == MC_UI_TABS) {
            /* the open tab: black text on a thick line, the others gray */
            o = box(w->obj);
            lv_obj_set_height(o, LV_SIZE_CONTENT);
            lv_obj_set_flex_grow(o, 1);
            lv_obj_set_style_pad_top(o, 8, 0);
            lv_obj_set_style_pad_bottom(o, 10, 0);
            lv_obj_set_style_text_color(o, DARK, 0);
            lv_obj_set_style_text_color(o, INK, LV_STATE_CHECKED);
            lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
            lv_obj_set_style_border_color(o, INK, 0);
            lv_obj_set_style_border_width(o, 0, 0);
            lv_obj_set_style_border_width(o, 4, LV_STATE_CHECKED);
            lv_obj_set_style_bg_color(o, LIGHT, LV_STATE_PRESSED);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
            lv_obj_set_clickable(o, true);
            lv_obj_set_state(o, LV_STATE_CHECKED, i == w->value);
            lv_obj_t *l = lv_label_create(o);
            lv_obj_set_width(l, LV_PCT(100));
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
            lv_label_set_text(l, part);
        } else {
            o = lv_button_create(w->obj);
            lv_obj_set_style_pad_ver(o, 6, 0);
            lv_obj_set_style_pad_hor(o, 14, 0);
            lv_label_set_text(lv_label_create(o), part);
        }
        lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, e);
        i++;
        p = bar ? bar + 1 : NULL;
    } while (p);
}

/* ---- pictures (gate ABI 0.21) ---------------------------------------------------------- */

/* The picture of an image widget lives in the LVGL heap as an 8-bit grey
 * image (drawn without decoding), freed with its object. */
typedef struct {
    lv_image_dsc_t dsc;
    uint8_t px[];
} picture_t;

static void image_deleted(lv_event_t *ev)
{
    lv_obj_t *img = lv_event_get_current_target(ev);
    picture_t *pic = lv_obj_get_user_data(img);
    if (pic) {
        lv_obj_set_user_data(img, NULL);
        lv_free(pic);
    }
}

static mc_err_t ui_set_image(const char *app_id, mc_ui_id_t id, int32_t w, int32_t h, const uint8_t *px)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    static const uint8_t GREY[4] = {0x00, 0x55, 0xAA, 0xFF}; /* MC_GATE_CANVAS_BLACK .. WHITE */
    size_t stride = (size_t)(w + 3) / 4;
    mc_display_ui_lock(); /* LVGL's heap and objects */
    picture_t *pic = lv_malloc(sizeof(*pic) + (size_t)w * (size_t)h);
    if (!pic) {
        mc_display_ui_unlock();
        return MC_ERR_NO_MEM;
    }
    for (int32_t y = 0; y < h; y++) {
        const uint8_t *row = px + (size_t)y * stride;
        uint8_t *out = pic->px + (size_t)y * (size_t)w;
        for (int32_t x = 0; x < w; x++) {
            out[x] = GREY[(row[x / 4] >> (6 - 2 * (x % 4))) & 3];
        }
    }
    pic->dsc = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_L8, .w = (uint32_t)w, .h = (uint32_t)h,
                   .stride = (uint32_t)w},
        .data_size = (uint32_t)(w * h),
        .data = pic->px,
    };
    mc_err_t err = MC_OK;
    widget_t *wd = widget(e->ui, id);
    if (!wd) {
        err = MC_ERR_NOT_FOUND;
    } else if (wd->kind != MC_UI_IMAGE || !wd->img) {
        err = MC_ERR_INVALID_ARG; /* the moss picture is built in */
    } else {
        picture_t *old = lv_obj_get_user_data(wd->img);
        lv_image_set_src(wd->img, &pic->dsc);
        lv_obj_set_user_data(wd->img, pic);
        pic = old; /* freed below, now that the image shows the new one */
    }
    if (pic) {
        lv_free(pic);
    }
    mc_display_ui_unlock();
    return err;
}

/* ---- creating widgets ------------------------------------------------------------- */

/* A row of a list: [icon] title / second line [count]. */
static void make_row(mc_shell_entry_t *e, widget_t *w, lv_obj_t *parent, const char *t)
{
    bool first = lv_obj_get_child_count(parent) == 0;
    w->obj = lv_button_create(parent);
    lv_obj_set_width(w->obj, LV_PCT(100));
    lv_obj_set_style_min_height(w->obj, 56, 0);
    lv_obj_set_style_radius(w->obj, 12, 0);
    lv_obj_set_style_bg_opa(w->obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(w->obj, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(w->obj, first ? 0 : 2, 0);
    lv_obj_set_style_border_side(w->obj, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(w->obj, LIGHT, 0);
    lv_obj_set_style_pad_ver(w->obj, 10, 0);
    lv_obj_set_style_pad_hor(w->obj, 4, 0);
    lv_obj_set_style_pad_column(w->obj, 14, 0);
    lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(w->obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *col = box(w->obj);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, 0);
    w->label = wrapped_label(col, "");
    w->sub = wrapped_label(col, "");
    lv_obj_set_style_text_font(w->sub, &mc_font_16, 0);
    lv_obj_set_style_text_color(w->sub, DARK, 0);
    lv_obj_set_style_text_color(w->sub, PAPER, LV_STATE_PRESSED);
    set_lines(w, t);
    lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CLICKED, e);
    lv_obj_set_hidden(parent, false); /* a list shows once it has rows */
}

static void make_bubble(mc_shell_entry_t *e, widget_t *w, lv_obj_t *parent, const char *t)
{
    w->obj = box(parent);
    lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(w->obj, 3, 0);

    w->bubble = box(w->obj);
    lv_obj_set_size(w->bubble, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(w->bubble, 22, 0);
    lv_obj_set_style_pad_ver(w->bubble, 10, 0);
    lv_obj_set_style_pad_hor(w->bubble, 16, 0);
    lv_obj_set_style_bg_opa(w->bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(w->bubble, INK, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(w->bubble, 3, LV_STATE_PRESSED);
    lv_obj_set_clickable(w->bubble, true);
    lv_obj_add_event_cb(w->bubble, widget_event, LV_EVENT_CLICKED, e);
    w->label = lv_label_create(w->bubble);
    lv_label_set_long_mode(w->label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_max_width(w->label, 330, 0);

    w->sub = lv_label_create(w->obj);
    lv_obj_set_style_text_font(w->sub, &mc_font_16, 0);
    lv_obj_set_style_text_color(w->sub, DARK, 0);
    lv_obj_set_style_pad_hor(w->sub, 8, 0);
    set_lines(w, t);
}

/* Received bubbles are light and on the left, own ones black and on the right. */
static void bubble_side(widget_t *w, bool own)
{
    w->value = own;
    lv_obj_set_flex_align(w->obj, LV_FLEX_ALIGN_START, own ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_bg_color(w->bubble, own ? INK : LIGHT, 0);
    lv_obj_set_style_text_color(w->bubble, own ? PAPER : INK, 0);
    lv_obj_set_style_border_color(w->bubble, own ? LIGHT : INK, LV_STATE_PRESSED);
}

static void make_divider(widget_t *w, lv_obj_t *parent, const char *t)
{
    w->obj = box(parent);
    lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(w->obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(w->obj, 10, 0);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *line = box(w->obj);
        lv_obj_set_height(line, 2);
        lv_obj_set_flex_grow(line, 1);
        lv_obj_set_style_bg_color(line, INK, 0);
        lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
        if (i == 0) {
            w->label = lv_label_create(w->obj);
            lv_obj_set_style_text_font(w->label, &mc_font_16, 0);
            lv_obj_set_style_bg_color(w->label, PAPER, 0);
            lv_obj_set_style_bg_opa(w->label, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(w->label, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_border_color(w->label, INK, 0);
            lv_obj_set_style_border_width(w->label, 2, 0);
            lv_obj_set_style_pad_hor(w->label, 12, 0);
            lv_obj_set_style_pad_ver(w->label, 2, 0);
        }
    }
    lv_label_set_text(w->label, t);
    lv_obj_set_hidden(w->label, !t[0]);
}

/* Creates the LVGL objects of a widget; caller holds the UI lock. */
static mc_err_t create_widget(mc_shell_entry_t *e, widget_t *w, lv_obj_t *parent, bool in_card, mc_ui_kind_t kind,
                              const char *text)
{
    const char *t = text ? text : "";
    switch (kind) {
    case MC_UI_TEXT:
        w->obj = w->label = wrapped_label(parent, t);
        break;
    case MC_UI_HEADING:
        w->obj = w->label = wrapped_label(parent, t);
        lv_obj_set_style_text_font(w->obj, &mc_font_28, 0);
        break;
    case MC_UI_BUTTON:
        w->obj = lv_button_create(parent);
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(w->obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(w->obj, 12, 0);
        w->label = lv_label_create(w->obj);
        lv_label_set_text(w->label, t);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CLICKED, e);
        break;
    case MC_UI_SWITCH:
        w->obj = box(parent);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(w->obj, 48, 0);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(w->obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(w->obj, 14, 0);
        w->label = lv_label_create(w->obj);
        lv_obj_set_flex_grow(w->label, 1);
        lv_label_set_long_mode(w->label, LV_LABEL_LONG_MODE_WRAP);
        lv_label_set_text(w->label, t);
        w->input = lv_switch_create(w->obj);
        lv_obj_add_event_cb(w->input, widget_event, LV_EVENT_VALUE_CHANGED, e);
        break;
    case MC_UI_LIST: /* a card of rows; hidden until it has one */
        w->obj = box(parent);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_COLUMN);
        if (!in_card) {
            card_style(w->obj);
            lv_obj_set_style_pad_hor(w->obj, 12, 0);
            lv_obj_set_style_pad_ver(w->obj, 4, 0);
        }
        lv_obj_set_hidden(w->obj, true);
        break;
    case MC_UI_LIST_ITEM:
        make_row(e, w, parent, t);
        break;
    case MC_UI_PROGRESS:
        w->obj = lv_bar_create(parent);
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_obj_set_height(w->obj, 14);
        lv_bar_set_range(w->obj, 0, 100);
        w->input = w->obj;
        break;
    case MC_UI_SLIDER:
        w->obj = lv_slider_create(parent);
        /* margins only take pixels; they keep the knob inside the page */
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_obj_set_height(w->obj, 14);
        lv_obj_set_style_margin_hor(w->obj, 16, 0);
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
    case MC_UI_TEXTAREA:
        /* grows with its text up to five lines, then scrolls inside */
        w->obj = lv_textarea_create(parent);
        lv_textarea_set_max_length(w->obj, MC_UI_TEXTAREA_MAX_CHARS);
        lv_textarea_set_placeholder_text(w->obj, t);
        lv_obj_set_width(w->obj, LV_PCT(100));
        lv_obj_set_height(w->obj, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(w->obj, 5 * lv_font_get_line_height(lv_obj_get_style_text_font(w->obj, 0)) + 32, 0);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CLICKED, e);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_READY, e);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CANCEL, e);
        break;
    case MC_UI_BIG:
        w->obj = w->label = wrapped_label(parent, t);
        lv_obj_set_style_text_font(w->obj, &mc_font_mono_48, 0);
        lv_obj_set_style_text_align(w->obj, LV_TEXT_ALIGN_CENTER, 0);
        break;
    case MC_UI_PAGE:
        w->obj = w->label = wrapped_label(parent, "");
        /* a sheet of paper; wraps like a text, page_set_text()
         * keeps the text short enough */
        lv_obj_set_style_bg_color(w->obj, PAPER, 0);
        lv_obj_set_style_bg_opa(w->obj, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(w->obj, 16, 0);
        lv_obj_set_style_pad_all(w->obj, 12, 0);
        lv_obj_set_flex_grow(w->obj, 1); /* the rest of the page */
        lv_obj_set_clickable(w->obj, true);
        lv_obj_add_event_cb(w->obj, widget_event, LV_EVENT_CLICKED, e);
        w->kind = kind;
        w->value = page_set_text(w->obj, t);
        return MC_OK;
    case MC_UI_CARD:
        w->obj = box(parent);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        card_style(w->obj);
        lv_obj_set_style_pad_hor(w->obj, 16, 0);
        lv_obj_set_style_pad_ver(w->obj, 12, 0);
        lv_obj_set_style_pad_row(w->obj, 10, 0);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_COLUMN);
        break;
    case MC_UI_BUBBLE:
        make_bubble(e, w, parent, t);
        bubble_side(w, false);
        break;
    case MC_UI_CHOICE:
        w->obj = box(parent);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(w->obj, LIGHT, 0);
        lv_obj_set_style_bg_opa(w->obj, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(w->obj, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_pad_all(w->obj, 4, 0);
        lv_obj_set_style_pad_column(w->obj, 4, 0);
        lv_obj_set_style_text_font(w->obj, &mc_font_16, 0);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
        w->kind = kind;
        set_options(w, t, e, widget_event);
        break;
    case MC_UI_TABS:
        w->obj = box(parent);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_border_side(w->obj, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(w->obj, 2, 0);
        lv_obj_set_style_border_color(w->obj, LIGHT, 0);
        lv_obj_set_style_text_font(w->obj, &mc_font_20, 0);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
        w->kind = kind;
        set_options(w, t, e, widget_event);
        break;
    case MC_UI_CHIPS:
        w->obj = box(parent);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_column(w->obj, 8, 0);
        lv_obj_set_style_pad_row(w->obj, 8, 0);
        lv_obj_set_style_text_font(w->obj, &mc_font_16, 0);
        w->kind = kind;
        set_options(w, t, e, widget_event);
        break;
    case MC_UI_DIVIDER:
        make_divider(w, parent, t);
        break;
    case MC_UI_IMAGE:
        if (strcmp(t, "moos") == 0) {
            w->obj = lv_image_create(parent);
            lv_image_set_src(w->obj, &mc_art_moss_edge);
            break;
        }
        if (t[0]) {
            return MC_ERR_NOT_FOUND;
        }
        /* empty until mc_gate_ui_set_image (or the gate's file loading) fills it */
        w->obj = box(parent);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(w->obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        w->img = lv_image_create(w->obj);
        lv_obj_add_event_cb(w->img, image_deleted, LV_EVENT_DELETE, NULL);
        break;
    case MC_UI_QR:
        if (!t[0]) {
            return MC_ERR_INVALID_ARG;
        }
        w->obj = box(parent);
        lv_obj_set_size(w->obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(w->obj, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(w->obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        w->qr = lv_qrcode_create(w->obj);
        lv_qrcode_set_size(w->qr, QR_SIZE);
        lv_qrcode_set_dark_color(w->qr, INK);
        lv_qrcode_set_light_color(w->qr, PAPER);
        lv_qrcode_set_quiet_zone(w->qr, true);
        if (lv_qrcode_update(w->qr, t, (uint32_t)strlen(t)) != LV_RESULT_OK) {
            return MC_ERR_INVALID_ARG; /* too long for a QR code */
        }
        break;
    default:
        return MC_ERR_INVALID_ARG;
    }
    w->kind = kind;
    return w->obj ? MC_OK : MC_ERR_NO_MEM;
}

/* ---- gate ops ----------------------------------------------------------------------- */

static mc_err_t ui_add(const char *app_id, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text, mc_ui_id_t *out)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (!mc_display_ready() || !mc_shell_app_area()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (kind < MC_UI_TEXT || kind > MC_UI_TABS) {
        return MC_ERR_INVALID_ARG;
    }

    mc_display_ui_lock();
    mc_err_t err = ensure_page(e);
    lv_obj_t *parent_obj = NULL;
    bool in_card = false;
    if (err == MC_OK) {
        widget_t *p = parent == MC_UI_ROOT ? NULL : widget(e->ui, parent);
        if (kind == MC_UI_LIST_ITEM) {
            parent_obj = p && p->kind == MC_UI_LIST ? p->obj : NULL;
        } else if (parent == MC_UI_ROOT) {
            parent_obj = e->ui->page;
        } else if (p && p->kind == MC_UI_CARD && kind != MC_UI_CARD) {
            parent_obj = p->obj; /* a card holds anything but cards */
            in_card = true;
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
        err = create_widget(e, w, parent_obj, in_card, kind, text);
        if (err != MC_OK) {
            if (w->obj) {
                lv_obj_delete(w->obj);
            }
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
        case MC_UI_BUTTON:
        case MC_UI_SWITCH:
            lv_label_set_text(w->label, text);
            break;
        case MC_UI_DIVIDER:
            lv_label_set_text(w->label, text);
            lv_obj_set_hidden(w->label, !text[0]);
            break;
        case MC_UI_LIST_ITEM:
        case MC_UI_BUBBLE:
            set_lines(w, text);
            break;
        case MC_UI_CHOICE:
        case MC_UI_TABS:
        case MC_UI_CHIPS:
            set_options(w, text, e, widget_event);
            break;
        case MC_UI_INPUT:
        case MC_UI_TEXTAREA:
            lv_textarea_set_text(w->obj, text);
            break;
        case MC_UI_PAGE:
            w->value = page_set_text(w->obj, text);
            break;
        case MC_UI_QR:
            err = text[0] && lv_qrcode_update(w->qr, text, (uint32_t)strlen(text)) == LV_RESULT_OK
                      ? MC_OK
                      : MC_ERR_INVALID_ARG;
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
        w->value = 0;
    } else if (w->kind == MC_UI_LIST_ITEM) {
        set_count(w, value);
    } else if (w->kind == MC_UI_BUBBLE) {
        bubble_side(w, value != 0);
    } else if (w->kind == MC_UI_CHOICE || w->kind == MC_UI_TABS) {
        w->value = value;
        for (uint32_t k = 0; k < lv_obj_get_child_count(w->obj); k++) {
            lv_obj_set_state(lv_obj_get_child(w->obj, (int32_t)k), LV_STATE_CHECKED, (int32_t)k == value);
        }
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
    } else if (w->kind == MC_UI_PAGE || w->kind == MC_UI_CHOICE || w->kind == MC_UI_TABS || w->kind == MC_UI_BUBBLE) {
        *out = w->value;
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
    char lines[TEXT_MAX];
    mc_display_ui_lock();
    widget_t *w = widget(e->ui, id);
    if (!w) {
        err = MC_ERR_NOT_FOUND;
    } else {
        switch (w->kind) {
        case MC_UI_INPUT:
        case MC_UI_TEXTAREA:
            text = lv_textarea_get_text(w->obj);
            break;
        case MC_UI_TEXT:
        case MC_UI_HEADING:
        case MC_UI_BIG:
        case MC_UI_PAGE:
        case MC_UI_BUTTON:
        case MC_UI_SWITCH:
        case MC_UI_DIVIDER:
            text = lv_label_get_text(w->label);
            break;
        case MC_UI_LIST_ITEM:
        case MC_UI_BUBBLE:
            get_lines(w, lines, sizeof(lines));
            text = lines;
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

static mc_err_t ui_set_icon(const char *app_id, mc_ui_id_t id, const char *icon)
{
    mc_shell_entry_t *e = running_entry(app_id);
    if (!e) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_display_ui_lock();
    widget_t *w = widget(e->ui, id);
    mc_err_t err = w ? set_icon(w, icon) : MC_ERR_NOT_FOUND;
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
        lv_obj_t *parent = lv_obj_get_parent(w->obj);
        bool row = w->kind == MC_UI_LIST_ITEM;
        lv_obj_delete(w->obj); /* deletes the LVGL children too */
        forget(e->ui, id);
        if (row && lv_obj_get_child_count(parent) == 0) {
            lv_obj_set_hidden(parent, true); /* an empty list does not show */
        } else if (row) {
            lv_obj_set_style_border_width(lv_obj_get_child(parent, 0), 0, 0); /* the new first row */
        }
        if (parent == e->ui->page && lv_obj_get_child_count(parent) == 0) {
            /* The app cleared its page for a new one: start at the top, or a
             * short new page stays out of sight below a long old one. */
            lv_obj_scroll_to_y(parent, 0, LV_ANIM_OFF);
        }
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
 * Page and canvas are created and deleted only by the app's own task (UI calls and
 * the close at its end), so e->ui can be checked here without the lock. A
 * failed launch from the UI thread therefore never takes the UI lock twice.
 */
static void app_closed(const char *app_id)
{
    mc_shell_entry_t *e = mc_shell_find(app_id);
    if (!e || (!e->ui && !e->canvas)) {
        return;
    }
    mc_display_ui_lock();
    mc_shell_canvas_destroy_locked(e);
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
    ops->ui_set_icon = ui_set_icon;
    ops->ui_set_image = ui_set_image;
    ops->app_closed = app_closed;
}
