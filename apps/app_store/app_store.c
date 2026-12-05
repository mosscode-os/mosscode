/*
 * Store: browse the signed catalog, install, update and remove apps. Pages
 * instead of scrolling, so every page change is a single refresh. Before an
 * install the rights of the app are shown as sentences, the critical ones
 * first.
 */
#include <stdio.h>
#include <string.h>

#include "app_store.h"
#include "store_texts.h"

static mc_app_t *s_app;
#define T(id) mc_gate_text(s_app, &store_texts, T_##id)

const mc_app_manifest_t app_store_manifest = {
    .id = "os.mosscode.store",
    .name = "Store",
    .version = "0.5.0",
    .caps = MC_CAP_INSTALL | MC_CAP_SD | MC_CAP_NET,
    .psram_kib = 16,
    .stack_kib = 12, /* checking a package runs on this task */
    .icon = MC_ICON_DOWNLOAD,
    .texts = &store_texts,
    .name_text = T_TITLE,
};

enum { PAGE_SIZE = 6, MAX_IDS = 40, MAX_CATS = 8 };

typedef enum { SCR_BROWSE, SCR_MINE, SCR_DETAIL, SCR_CONFIRM_INSTALL, SCR_CONFIRM_REMOVE } screen_t;

typedef struct {
    mc_app_t *app;
    mc_ui_id_t ids[MAX_IDS]; /* everything on the page, removed on a page change */
    int n_ids;
    screen_t screen, back;   /* back: where the detail page returns to */
    uint32_t page;
    bool loaded;
    mc_store_info_t info;
    mc_err_t load_err;
    mc_store_entry_t cur;    /* app of the detail and confirm pages */
    char status[96];         /* result of the last action, shown on the detail page */
    /* page buttons and list items */
    mc_ui_id_t items[PAGE_SIZE], prev, next, mine, reload, fetch, back_btn, action, remove, confirm, cancel, keep;
    bool fetched;            /* the catalog was loaded from the network: show the result */
    mc_err_t fetch_err;
    mc_ui_id_t search, cats, rollback;
    /* filter of the catalog list: words in name, description or id, and a category */
    char query[MC_UI_INPUT_BUF];
    char category[24];
    char cat_names[MAX_CATS][24]; /* the chips: "all" first, then these */
    int n_cats;
    uint32_t item_index[PAGE_SIZE];
    int n_items;
} store_t;

/* ---- texts ------------------------------------------------------------- */

static const struct {
    mc_caps_t cap;
    bool critical;
    unsigned text;
} s_rights[] = {
    {MC_CAP_LORA_TX, true, T_RIGHT_LORA_TX},
    {MC_CAP_SECRETS, true, T_RIGHT_SECRETS},
    {MC_CAP_BACKGROUND, true, T_RIGHT_BACKGROUND},
    {MC_CAP_SYSTEM, true, T_RIGHT_SYSTEM},
    {MC_CAP_INSTALL, true, T_RIGHT_INSTALL},
    {MC_CAP_NET, false, T_RIGHT_NET},
    {MC_CAP_LORA_RX, false, T_RIGHT_LORA_RX},
    {MC_CAP_BT, false, T_RIGHT_BT},
    {MC_CAP_NFC, false, T_RIGHT_NFC},
    {MC_CAP_SD, false, T_RIGHT_SD},
    {MC_CAP_NOTIFY, false, T_RIGHT_NOTIFY},
    {MC_CAP_SENSORS, false, T_RIGHT_SENSORS},
    {MC_CAP_AUDIO, false, T_RIGHT_AUDIO},
    {MC_CAP_FRONTLIGHT, false, T_RIGHT_FRONTLIGHT},
    {MC_CAP_EPD_REFRESH, false, T_RIGHT_EPD_REFRESH},
    {MC_CAP_CANVAS, false, T_RIGHT_CANVAS},
};

static const char *state_text(const mc_store_entry_t *e)
{
    switch (e->state) {
    case MC_STORE_INSTALLED: return T(STATE_INSTALLED);
    case MC_STORE_UPDATE: return T(STATE_UPDATE);
    case MC_STORE_NEEDS_OS: return T(STATE_NEEDS_OS);
    default: return T(STATE_NEW);
    }
}

static const char *error_text(mc_err_t err)
{
    switch (err) {
    case MC_ERR_DENIED: return T(ERROR_DENIED);
    case MC_ERR_INVALID_STATE: return T(ERROR_RUNNING);
    case MC_ERR_NOT_FOUND: return T(ERROR_NOT_FOUND);
    case MC_ERR_INVALID_ARG: return T(ERROR_MISMATCH);
    case MC_ERR_NOT_SUPPORTED: return T(ERROR_UNSUPPORTED);
    case MC_ERR_FULL:
    case MC_ERR_NO_MEM: return T(ERROR_FULL);
    default: return T(ERROR_OTHER);
    }
}

/* Date of a Unix time (UTC), e.g. "28.11.2026". */
static void format_date(int64_t t, char *buf, size_t size)
{
    int64_t z = t / 86400 + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int d = (int)(doy - (153 * mp + 2) / 5 + 1);
    int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    int y = (int)(yoe + era * 400 + (m <= 2));
    char dd[8], mm[8], yy[8];
    snprintf(dd, sizeof(dd), "%02d", d);
    snprintf(mm, sizeof(mm), "%02d", m);
    snprintf(yy, sizeof(yy), "%04d", y);
    mc_text_fmt(buf, size, T(DATE), dd, mm, yy);
}

/* ---- page building -------------------------------------------------------- */

static mc_ui_id_t add(store_t *s, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text)
{
    mc_ui_id_t id = 0;
    if (mc_gate_ui_add(s->app, parent, kind, text, &id) == MC_OK && parent == MC_UI_ROOT && s->n_ids < MAX_IDS) {
        s->ids[s->n_ids++] = id;
    }
    return id;
}

static void clear(store_t *s)
{
    for (int i = 0; i < s->n_ids; i++) {
        mc_gate_ui_remove(s->app, s->ids[i]);
    }
    s->n_ids = 0;
    s->n_items = 0;
    s->prev = s->next = s->mine = s->reload = s->fetch = s->back_btn = 0;
    s->action = s->remove = s->confirm = s->cancel = s->keep = 0;
    s->search = s->cats = s->rollback = 0;
}

/* Lower case for comparing: ASCII and the German capitals Ä Ö Ü. */
static void lower(char *out, size_t size, const char *in)
{
    size_t o = 0;
    for (const unsigned char *c = (const unsigned char *)in; *c && o + 1 < size; c++) {
        unsigned char ch = *c;
        if (ch >= 'A' && ch <= 'Z') {
            ch = (unsigned char)(ch + 32);
        } else if (c > (const unsigned char *)in && c[-1] == 0xC3 && (ch == 0x84 || ch == 0x96 || ch == 0x9C)) {
            ch = (unsigned char)(ch + 0x20); /* Ä Ö Ü -> ä ö ü */
        }
        out[o++] = (char)ch;
    }
    out[o] = '\0';
}

/* Every word of the query is in the name, description or id. */
static bool matches(const store_t *s, const mc_store_entry_t *e)
{
    if (s->category[0] && strcmp(e->category, s->category) != 0) {
        return false;
    }
    if (!s->query[0]) {
        return true;
    }
    char hay[32 + 200 + MC_APP_ID_MAX + 4], q[MC_UI_INPUT_BUF], all[sizeof(hay)];
    snprintf(all, sizeof(all), "%s\n%s\n%s", e->name, e->description, e->id);
    lower(hay, sizeof(hay), all);
    lower(q, sizeof(q), s->query);
    for (char *w = q; *w;) {
        while (*w == ' ') {
            w++;
        }
        char *end = w;
        while (*end && *end != ' ') {
            end++;
        }
        char keep = *end;
        *end = '\0';
        bool found = !*w || strstr(hay, w) != NULL;
        *end = keep;
        if (!found) {
            return false;
        }
        w = end;
    }
    return true;
}

/* Categories of the catalog, in the order they come. */
static void collect_categories(store_t *s)
{
    s->n_cats = 0;
    mc_store_entry_t e;
    for (uint32_t i = 0; s->n_cats < MAX_CATS && mc_gate_store_entry(s->app, i, &e) == MC_OK; i++) {
        bool known = !e.category[0];
        for (int k = 0; k < s->n_cats && !known; k++) {
            known = strcmp(s->cat_names[k], e.category) == 0;
        }
        if (!known) {
            snprintf(s->cat_names[s->n_cats++], sizeof(s->cat_names[0]), "%s", e.category);
        }
    }
}

static void load_catalog(store_t *s)
{
    s->load_err = mc_gate_store_load(s->app, &s->info);
    s->loaded = s->load_err == MC_OK;
}

/* The rights as rows of a list in a card, critical ones first and marked. */
static void show_rights(store_t *s, mc_ui_id_t card, mc_caps_t caps)
{
    if (!caps) {
        add(s, card, MC_UI_TEXT, T(RIGHT_NONE));
        return;
    }
    mc_ui_id_t list = add(s, card, MC_UI_LIST, NULL);
    for (int pass = 0; pass < 2; pass++) { /* critical rights first */
        for (size_t i = 0; i < sizeof(s_rights) / sizeof(s_rights[0]); i++) {
            if ((caps & s_rights[i].cap) && s_rights[i].critical == (pass == 0)) {
                char t[96];
                const char *text = mc_gate_text(s_app, &store_texts, s_rights[i].text);
                if (s_rights[i].critical) {
                    mc_text_fmt(t, sizeof(t), T(RIGHT_CRITICAL), text);
                } else {
                    mc_text_copy(t, sizeof(t), text);
                }
                mc_gate_ui_set_icon(s->app, add(s, list, MC_UI_LIST_ITEM, t),
                                    s_rights[i].critical ? MC_ICON_WARNING : MC_ICON_CHECK);
            }
        }
    }
}

/* Section of an entry: 0 apps, 1 language packs, 2 keyboard layouts. */
static int section_of(const mc_store_entry_t *e)
{
    return e->is_keyboard ? 2 : e->is_lang ? 1 : 0;
}

/* Apps first, then language packs and keyboard layouts under their own headings. */
static void build_list(store_t *s, bool mine)
{
    uint32_t first = s->page * PAGE_SIZE, pos = 0;
    bool more = false;
    for (int pass = 0; pass < 3 && !more; pass++) {
        mc_ui_id_t list = 0;
        for (uint32_t i = 0;; i++) {
            mc_store_entry_t e;
            mc_err_t err = mine ? mc_gate_store_installed(s->app, i, &e) : mc_gate_store_entry(s->app, i, &e);
            if (err != MC_OK) {
                break;
            }
            if (section_of(&e) != pass || (!mine && !matches(s, &e)) || pos++ < first) {
                continue;
            }
            if (s->n_items >= PAGE_SIZE) {
                more = true;
                break;
            }
            if (!list) {
                if (pass) {
                    add(s, MC_UI_ROOT, MC_UI_HEADING, pass == 1 ? T(LANGUAGES) : T(KEYBOARDS));
                }
                list = add(s, MC_UI_ROOT, MC_UI_LIST, NULL);
            }
            char t[96];
            if (e.state == MC_STORE_UPDATE) {
                mc_text_fmt(t, sizeof(t), T(ITEM_UPDATE), e.name, e.installed, e.version);
            } else {
                mc_text_fmt(t, sizeof(t), T(ITEM_VERSION), e.name, e.version, state_text(&e));
            }
            s->item_index[s->n_items] = i;
            mc_ui_id_t item = add(s, list, MC_UI_LIST_ITEM, t);
            mc_gate_ui_set_icon(s->app, item, e.state == MC_STORE_INSTALLED ? MC_ICON_CHECK
                                              : e.state == MC_STORE_UPDATE  ? MC_ICON_REFRESH
                                                                            : MC_ICON_DOWNLOAD);
            s->items[s->n_items++] = item;
        }
    }
    if (s->n_items == 0) {
        add(s, MC_UI_ROOT, MC_UI_TEXT,
            mine                                ? T(LIST_EMPTY_MINE)
            : s->query[0] || s->category[0] ? T(LIST_EMPTY_FILTER)
                                                : T(LIST_EMPTY));
    }
    if (s->page > 0) {
        s->prev = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(PAGE_PREV));
    }
    if (more) {
        s->next = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(PAGE_NEXT));
    }
}

static void show_browse(store_t *s)
{
    clear(s);
    s->screen = SCR_BROWSE;
    add(s, MC_UI_ROOT, MC_UI_HEADING, T(TITLE));
    char t[96];
    if (s->loaded) {
        char date[16];
        format_date(s->info.timestamp, date, sizeof(date));
        char count[16];
        snprintf(count, sizeof(count), "%u", (unsigned)s->info.count);
        mc_text_fmt(t, sizeof(t), mc_gate_text_n(s->app, &store_texts, T_CATALOG_ONE, T_CATALOG_OTHER, s->info.count), s->info.name, date, count);
        add(s, MC_UI_ROOT, MC_UI_TEXT, t);
    } else {
        add(s, MC_UI_ROOT, MC_UI_TEXT,
            s->load_err == MC_ERR_NOT_FOUND ? T(CATALOG_MISSING)
            : s->load_err == MC_ERR_DENIED ? T(CATALOG_DENIED)
                                           : T(CATALOG_UNREADABLE));
    }
    /* search and categories */
    s->search = add(s, MC_UI_ROOT, MC_UI_INPUT, T(SEARCH));
    if (s->query[0]) {
        mc_gate_ui_set_text(s->app, s->search, s->query);
    }
    collect_categories(s);
    if (s->n_cats > 1 || s->category[0] || s->query[0]) {
        char chips[MAX_CATS * 26 + 32];
        snprintf(chips, sizeof(chips), "%s", T(CATEGORY_ALL));
        for (int k = 0; k < s->n_cats; k++) {
            size_t o = strlen(chips);
            snprintf(chips + o, sizeof(chips) - o, "|%s", s->cat_names[k]);
        }
        s->cats = add(s, MC_UI_ROOT, MC_UI_CHIPS, chips);
        if (s->category[0]) {
            mc_text_fmt(t, sizeof(t), T(CATEGORY_ONLY), s->category);
            add(s, MC_UI_ROOT, MC_UI_TEXT, t);
        }
    }
    build_list(s, false); /* built-in apps show even without a catalog */
    s->mine = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(MINE));
    s->fetch = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(FETCH));
    if (s->fetched) {
        add(s, MC_UI_ROOT, MC_UI_TEXT, s->fetch_err == MC_OK                  ? T(FETCH_DONE)
                                       : s->fetch_err == MC_ERR_INVALID_STATE ? T(FETCH_OFFLINE)
                                       : s->fetch_err == MC_ERR_DENIED        ? T(FETCH_DENIED)
                                       : s->fetch_err == MC_ERR_NOT_SUPPORTED ? T(FETCH_NO_CARD)
                                                                              : T(FETCH_FAILED));
    }
    s->reload = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(RELOAD));
}

static void show_mine(store_t *s)
{
    clear(s);
    s->screen = SCR_MINE;
    add(s, MC_UI_ROOT, MC_UI_HEADING, T(MINE));
    build_list(s, true);
    s->back_btn = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(BACK));
}

static void show_detail(store_t *s)
{
    const mc_store_entry_t *e = &s->cur;
    clear(s);
    s->screen = SCR_DETAIL;
    add(s, MC_UI_ROOT, MC_UI_HEADING, e->name);
    mc_ui_id_t card = add(s, MC_UI_ROOT, MC_UI_CARD, NULL);
    char t[96];
    if (e->size_kib) {
        char kib[16];
        snprintf(kib, sizeof(kib), "%u", (unsigned)e->size_kib);
        mc_text_fmt(t, sizeof(t), T(DETAIL_SIZE), e->version, kib);
    } else { /* built in: no package */
        mc_text_fmt(t, sizeof(t), T(DETAIL_BUILTIN), e->version);
    }
    if (e->category[0]) {
        snprintf(t + strlen(t), sizeof(t) - strlen(t), " · %s", e->category);
    }
    add(s, card, MC_UI_DIVIDER, t);
    if (e->installed[0]) {
        mc_text_fmt(t, sizeof(t), e->verified ? T(DETAIL_INSTALLED) : T(DETAIL_INSTALLED_UNSIGNED), e->installed);
        add(s, card, MC_UI_TEXT, t);
    }
    if (e->description[0]) {
        add(s, card, MC_UI_TEXT, e->description);
    }
    if (!e->is_lang && !e->is_keyboard) { /* language and keyboard packs have no permissions */
        card = add(s, MC_UI_ROOT, MC_UI_CARD, NULL);
        add(s, card, MC_UI_HEADING, T(RIGHTS));
        show_rights(s, card, e->caps);
    }
    if (s->status[0]) {
        add(s, MC_UI_ROOT, MC_UI_TEXT, s->status);
    }
    if (e->state == MC_STORE_AVAILABLE) {
        s->action = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(INSTALL));
    } else if (e->state == MC_STORE_UPDATE) {
        s->action = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(UPDATE));
    } else if (e->state == MC_STORE_NEEDS_OS && !e->installed[0]) {
        add(s, MC_UI_ROOT, MC_UI_TEXT, T(ERROR_UNSUPPORTED));
    }
    if (e->installed[0] && e->has_prev) {
        char t[96];
        if (e->prev_version[0]) {
            mc_text_fmt(t, sizeof(t), T(ROLLBACK_VERSION), e->prev_version);
        } else {
            mc_text_copy(t, sizeof(t), T(ROLLBACK));
        }
        s->rollback = add(s, MC_UI_ROOT, MC_UI_BUTTON, t);
    }
    if (e->installed[0]) {
        s->remove = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(REMOVE));
    }
    s->back_btn = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(BACK));
}

static void show_confirm_install(store_t *s)
{
    const mc_store_entry_t *e = &s->cur;
    clear(s);
    s->screen = SCR_CONFIRM_INSTALL;
    char t[96];
    mc_text_fmt(t, sizeof(t), e->state == MC_STORE_UPDATE ? T(CONFIRM_UPDATE) : T(CONFIRM_INSTALL), e->name);
    add(s, MC_UI_ROOT, MC_UI_HEADING, t);
    bool pack = e->is_lang || e->is_keyboard;
    mc_ui_id_t card = pack ? 0 : add(s, MC_UI_ROOT, MC_UI_CARD, NULL); /* no permissions to show */
    if (pack) {
        /* nothing to confirm but the install itself */
    } else if (e->state == MC_STORE_UPDATE) {
        add(s, card, MC_UI_TEXT, e->new_caps ? T(CONFIRM_NEW_RIGHTS) : T(CONFIRM_NO_NEW_RIGHTS));
        if (e->new_caps) {
            show_rights(s, card, e->new_caps);
        }
    } else {
        add(s, card, MC_UI_TEXT, T(CONFIRM_RIGHTS));
        show_rights(s, card, e->caps);
    }
    s->confirm = add(s, MC_UI_ROOT, MC_UI_BUTTON, e->caps ? T(CONFIRM_ALLOW) : T(INSTALL));
    s->cancel = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(CANCEL));
}

static void show_confirm_remove(store_t *s)
{
    clear(s);
    s->screen = SCR_CONFIRM_REMOVE;
    char t[96];
    mc_text_fmt(t, sizeof(t), T(CONFIRM_REMOVE), s->cur.name);
    add(s, MC_UI_ROOT, MC_UI_HEADING, t);
    s->keep = add(s, MC_UI_ROOT, MC_UI_SWITCH, T(KEEP_DATA));
    s->confirm = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(REMOVE));
    s->cancel = add(s, MC_UI_ROOT, MC_UI_BUTTON, T(CANCEL));
}

/* Reloads the current app's entry after a change (catalog first, else installed). */
static void refresh_cur(store_t *s)
{
    mc_store_entry_t e;
    for (uint32_t i = 0; mc_gate_store_entry(s->app, i, &e) == MC_OK; i++) {
        if (strcmp(e.id, s->cur.id) == 0) {
            s->cur = e;
            return;
        }
    }
    for (uint32_t i = 0; mc_gate_store_installed(s->app, i, &e) == MC_OK; i++) {
        if (strcmp(e.id, s->cur.id) == 0) {
            s->cur = e;
            return;
        }
    }
    s->cur.installed[0] = '\0';
    s->cur.state = MC_STORE_AVAILABLE;
}

static void show_list(store_t *s)
{
    if (s->back == SCR_MINE) {
        show_mine(s);
    } else {
        show_browse(s);
    }
}

/* ---- events ------------------------------------------------------------- */

static void on_click(store_t *s, mc_ui_id_t id, int32_t value)
{
    if (id == s->cats && s->cats) { /* chip 0: all (also clears the search), then the categories */
        snprintf(s->category, sizeof(s->category), "%s",
                 value > 0 && value <= s->n_cats ? s->cat_names[value - 1] : "");
        if (value <= 0) {
            s->query[0] = '\0';
        }
        s->page = 0;
        show_browse(s);
    } else if (id == s->prev && s->page > 0) {
        s->page--;
        show_list(s);
    } else if (id == s->next) {
        s->page++;
        show_list(s);
    } else if (id == s->mine) {
        s->page = 0;
        s->back = SCR_MINE;
        show_mine(s);
    } else if (id == s->fetch) {
        mc_gate_ui_set_text(s->app, s->fetch, T(FETCHING));
        s->fetch_err = mc_gate_store_refresh(s->app);
        s->fetched = true;
        load_catalog(s);
        s->page = 0;
        show_browse(s);
    } else if (id == s->reload) {
        s->fetched = false;
        load_catalog(s);
        s->page = 0;
        show_browse(s);
    } else if (id == s->back_btn) {
        if (s->screen == SCR_DETAIL) {
            show_list(s);
        } else {
            s->page = 0;
            s->back = SCR_BROWSE;
            show_browse(s);
        }
    } else if (id == s->action) {
        s->status[0] = '\0';
        show_confirm_install(s);
    } else if (id == s->remove) {
        s->status[0] = '\0';
        show_confirm_remove(s);
    } else if (id == s->rollback) {
        char was[16];
        snprintf(was, sizeof(was), "%s", s->cur.installed);
        mc_gate_ui_set_text(s->app, s->rollback, T(INSTALLING));
        mc_err_t err = mc_gate_store_rollback(s->app, s->cur.id);
        refresh_cur(s);
        if (err == MC_OK) {
            mc_text_fmt(s->status, sizeof(s->status), T(ROLLED_BACK), s->cur.installed, was);
        } else {
            snprintf(s->status, sizeof(s->status), "%s", error_text(err));
        }
        show_detail(s);
    } else if (id == s->cancel) {
        show_detail(s);
    } else if (id == s->confirm && s->screen == SCR_CONFIRM_INSTALL) {
        mc_gate_ui_set_text(s->app, s->confirm, T(INSTALLING));
        mc_err_t err = mc_gate_store_install(s->app, s->cur.id);
        snprintf(s->status, sizeof(s->status), "%s",
                 err == MC_OK ? (s->cur.is_lang       ? T(INSTALLED_LANG)
                                 : s->cur.is_keyboard ? T(INSTALLED_KEYBOARD)
                                                      : T(INSTALLED))
                              : error_text(err));
        refresh_cur(s);
        show_detail(s);
    } else if (id == s->confirm && s->screen == SCR_CONFIRM_REMOVE) {
        int32_t keep = 0;
        mc_gate_ui_get_value(s->app, s->keep, &keep);
        mc_err_t err = mc_gate_store_remove(s->app, s->cur.id, keep != 0);
        snprintf(s->status, sizeof(s->status), "%s", err == MC_OK ? T(REMOVED) : error_text(err));
        refresh_cur(s);
        show_detail(s);
    } else {
        for (int i = 0; i < s->n_items; i++) {
            if (s->items[i] == id) {
                mc_err_t err = s->screen == SCR_MINE ? mc_gate_store_installed(s->app, s->item_index[i], &s->cur)
                                                     : mc_gate_store_entry(s->app, s->item_index[i], &s->cur);
                if (err == MC_OK) {
                    s->back = s->screen;
                    s->status[0] = '\0';
                    show_detail(s);
                }
                break;
            }
        }
    }
}

mc_err_t app_store_main(mc_app_t *app)
{
    store_t *s = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, sizeof(*s));
    if (!s) {
        return MC_ERR_NO_MEM;
    }
    memset(s, 0, sizeof(*s));
    s_app = app;
    s->app = app;
    load_catalog(s);
    mc_ui_id_t probe = 0; /* is there a display? */
    mc_err_t err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "", &probe);
    if (err != MC_OK) {
        mc_gate_mem_free(app, s);
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err;
    }
    mc_gate_ui_remove(app, probe);
    show_browse(s);
    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, MC_UI_WAIT_FOREVER);
        if (err != MC_OK || ev.kind == MC_UI_EV_QUIT) {
            break;
        }
        if (ev.kind == MC_UI_EV_CLICK) {
            on_click(s, ev.id, ev.value);
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == s->search && s->search) {
            mc_gate_ui_get_text(app, s->search, s->query, sizeof(s->query));
            s->page = 0;
            show_browse(s);
        } else if (ev.kind == MC_UI_EV_FOREGROUND && s->screen == SCR_BROWSE) {
            show_browse(s); /* apps may have changed meanwhile */
        }
    }
    mc_gate_mem_free(app, s);
    return err == MC_OK ? MC_OK : err;
}
