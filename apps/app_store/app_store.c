/*
 * Store: browse the signed catalog, install, update and remove apps. Pages
 * instead of scrolling, so every page change is a single refresh. Before an
 * install the rights of the app are shown as sentences, the critical ones
 * first.
 */
#include <stdio.h>
#include <string.h>

#include "app_store.h"

const mc_app_manifest_t app_store_manifest = {
    .id = "os.mosscode.store",
    .name = "Store",
    .version = "0.2.0",
    .caps = MC_CAP_INSTALL | MC_CAP_SD | MC_CAP_NET,
    .psram_kib = 16,
    .stack_kib = 12, /* checking a package runs on this task */
    .icon = MC_ICON_DOWNLOAD,
};

enum { PAGE_SIZE = 6, MAX_IDS = 40 };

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
    mc_ui_id_t items[PAGE_SIZE], prev, next, mine, reload, back_btn, action, remove, confirm, cancel, keep;
    uint32_t item_index[PAGE_SIZE];
    int n_items;
} store_t;

/* ---- texts ------------------------------------------------------------- */

static const struct {
    mc_caps_t cap;
    bool critical;
    const char *text;
} s_rights[] = {
    {MC_CAP_LORA_TX, true, "Darf über Funk senden (Mesh)"},
    {MC_CAP_SECRETS, true, "Darf auf Schlüssel und Passwörter zugreifen"},
    {MC_CAP_BACKGROUND, true, "Darf im Hintergrund weiterlaufen"},
    {MC_CAP_SYSTEM, true, "Darf Systemeinstellungen lesen und ändern"},
    {MC_CAP_INSTALL, true, "Darf Apps installieren und entfernen"},
    {MC_CAP_NET, false, "Darf ins Internet (WLAN)"},
    {MC_CAP_LORA_RX, false, "Darf Funknachrichten empfangen"},
    {MC_CAP_BT, false, "Darf Bluetooth nutzen"},
    {MC_CAP_NFC, false, "Darf NFC-Karten lesen"},
    {MC_CAP_SD, false, "Darf eigene Dateien auf der SD-Karte speichern"},
    {MC_CAP_NOTIFY, false, "Darf Mitteilungen anzeigen"},
    {MC_CAP_SENSORS, false, "Darf Lage- und Zeitsensoren lesen"},
    {MC_CAP_AUDIO, false, "Darf Mikrofon und Summer nutzen"},
    {MC_CAP_FRONTLIGHT, false, "Darf das Frontlicht steuern"},
    {MC_CAP_EPD_REFRESH, false, "Darf den Bildschirm komplett neu aufbauen"},
    {MC_CAP_CANVAS, false, "Darf frei auf den Bildschirm zeichnen"},
};

static const char *state_text(const mc_store_entry_t *e)
{
    switch (e->state) {
    case MC_STORE_INSTALLED: return "installiert";
    case MC_STORE_UPDATE: return "Update";
    case MC_STORE_NEEDS_OS: return "braucht neueres OS";
    default: return "neu";
    }
}

static const char *error_text(mc_err_t err)
{
    switch (err) {
    case MC_ERR_DENIED: return "Das Paket ist nicht richtig signiert.";
    case MC_ERR_INVALID_STATE: return "Die App läuft gerade. Bitte erst beenden.";
    case MC_ERR_NOT_FOUND: return "Das Paket liegt nicht auf der SD-Karte.";
    case MC_ERR_INVALID_ARG: return "Das Paket passt nicht zum Katalog.";
    case MC_ERR_NOT_SUPPORTED: return "Braucht eine neuere Mosscode-Version.";
    case MC_ERR_FULL:
    case MC_ERR_NO_MEM: return "Kein Platz auf der SD-Karte oder im Speicher.";
    default: return "Das hat nicht geklappt.";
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
    snprintf(buf, size, "%02d.%02d.%04d", d, m, y);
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
    s->prev = s->next = s->mine = s->reload = s->back_btn = 0;
    s->action = s->remove = s->confirm = s->cancel = s->keep = 0;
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
        add(s, card, MC_UI_TEXT, "Braucht keine besonderen Rechte.");
        return;
    }
    mc_ui_id_t list = add(s, card, MC_UI_LIST, NULL);
    for (int pass = 0; pass < 2; pass++) { /* critical rights first */
        for (size_t i = 0; i < sizeof(s_rights) / sizeof(s_rights[0]); i++) {
            if ((caps & s_rights[i].cap) && s_rights[i].critical == (pass == 0)) {
                char t[80];
                snprintf(t, sizeof(t), "%s%s", s_rights[i].text, s_rights[i].critical ? "\nWichtig" : "");
                mc_gate_ui_set_icon(s->app, add(s, list, MC_UI_LIST_ITEM, t),
                                    s_rights[i].critical ? MC_ICON_WARNING : MC_ICON_CHECK);
            }
        }
    }
}

static void build_list(store_t *s, bool mine)
{
    mc_ui_id_t list = add(s, MC_UI_ROOT, MC_UI_LIST, NULL);
    uint32_t first = s->page * PAGE_SIZE;
    bool more = false;
    for (uint32_t i = first;; i++) {
        mc_store_entry_t e;
        mc_err_t err = mine ? mc_gate_store_installed(s->app, i, &e) : mc_gate_store_entry(s->app, i, &e);
        if (err != MC_OK) {
            break;
        }
        if (i >= first + PAGE_SIZE) {
            more = true;
            break;
        }
        char t[96];
        if (e.state == MC_STORE_UPDATE) {
            snprintf(t, sizeof(t), "%s\nUpdate %s → %s", e.name, e.installed, e.version);
        } else {
            snprintf(t, sizeof(t), "%s\nVersion %s · %s", e.name, e.version, state_text(&e));
        }
        s->item_index[s->n_items] = i;
        mc_ui_id_t item = add(s, list, MC_UI_LIST_ITEM, t);
        mc_gate_ui_set_icon(s->app, item, e.state == MC_STORE_INSTALLED ? MC_ICON_CHECK
                                          : e.state == MC_STORE_UPDATE  ? MC_ICON_REFRESH
                                                                        : MC_ICON_DOWNLOAD);
        s->items[s->n_items++] = item;
    }
    if (s->n_items == 0) {
        add(s, MC_UI_ROOT, MC_UI_TEXT, mine ? "Keine Apps zum Entfernen." : "Der Katalog ist leer.");
    }
    if (s->page > 0) {
        s->prev = add(s, MC_UI_ROOT, MC_UI_BUTTON, "← Vorige Seite");
    }
    if (more) {
        s->next = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Nächste Seite →");
    }
}

static void show_browse(store_t *s)
{
    clear(s);
    s->screen = SCR_BROWSE;
    add(s, MC_UI_ROOT, MC_UI_HEADING, "Store");
    char t[96];
    if (s->loaded) {
        char date[16];
        format_date(s->info.timestamp, date, sizeof(date));
        snprintf(t, sizeof(t), "Katalog „%s“ vom %s · %u %s", s->info.name, date, (unsigned)s->info.count,
                 s->info.count == 1 ? "App" : "Apps");
        add(s, MC_UI_ROOT, MC_UI_TEXT, t);
    } else {
        add(s, MC_UI_ROOT, MC_UI_TEXT,
            s->load_err == MC_ERR_NOT_FOUND ? "Kein Katalog auf der SD-Karte (store/index.json)."
            : s->load_err == MC_ERR_DENIED ? "Der Katalog ist nicht richtig signiert oder veraltet."
                                           : "Der Katalog lässt sich nicht lesen.");
    }
    build_list(s, false); /* built-in apps show even without a catalog */
    s->mine = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Meine Apps");
    s->reload = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Katalog neu laden");
}

static void show_mine(store_t *s)
{
    clear(s);
    s->screen = SCR_MINE;
    add(s, MC_UI_ROOT, MC_UI_HEADING, "Meine Apps");
    build_list(s, true);
    s->back_btn = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Zurück");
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
        snprintf(t, sizeof(t), "Version %s · %u KiB%s%s", e->version, (unsigned)e->size_kib,
                 e->category[0] ? " · " : "", e->category);
    } else { /* built in: no package */
        snprintf(t, sizeof(t), "Version %s%s%s", e->version, e->category[0] ? " · " : "", e->category);
    }
    add(s, card, MC_UI_DIVIDER, t);
    if (e->installed[0]) {
        snprintf(t, sizeof(t), "Installiert: %s%s", e->installed, e->verified ? "" : " (ohne Signatur)");
        add(s, card, MC_UI_TEXT, t);
    }
    if (e->description[0]) {
        add(s, card, MC_UI_TEXT, e->description);
    }
    card = add(s, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(s, card, MC_UI_HEADING, "Rechte");
    show_rights(s, card, e->caps);
    if (s->status[0]) {
        add(s, MC_UI_ROOT, MC_UI_TEXT, s->status);
    }
    if (e->state == MC_STORE_AVAILABLE) {
        s->action = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Installieren");
    } else if (e->state == MC_STORE_UPDATE) {
        s->action = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Aktualisieren");
    } else if (e->state == MC_STORE_NEEDS_OS && !e->installed[0]) {
        add(s, MC_UI_ROOT, MC_UI_TEXT, "Braucht eine neuere Mosscode-Version.");
    }
    if (e->installed[0]) {
        s->remove = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Entfernen");
    }
    s->back_btn = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Zurück");
}

static void show_confirm_install(store_t *s)
{
    const mc_store_entry_t *e = &s->cur;
    clear(s);
    s->screen = SCR_CONFIRM_INSTALL;
    char t[96];
    snprintf(t, sizeof(t), "„%s“ %s?", e->name, e->state == MC_STORE_UPDATE ? "aktualisieren" : "installieren");
    add(s, MC_UI_ROOT, MC_UI_HEADING, t);
    mc_ui_id_t card = add(s, MC_UI_ROOT, MC_UI_CARD, NULL);
    if (e->state == MC_STORE_UPDATE) {
        add(s, card, MC_UI_TEXT, e->new_caps ? "Die neue Version möchte zusätzlich:" : "Keine neuen Rechte.");
        if (e->new_caps) {
            show_rights(s, card, e->new_caps);
        }
    } else {
        add(s, card, MC_UI_TEXT, "Die App darf dann:");
        show_rights(s, card, e->caps);
    }
    s->confirm = add(s, MC_UI_ROOT, MC_UI_BUTTON, e->caps ? "Erlauben und installieren" : "Installieren");
    s->cancel = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Abbrechen");
}

static void show_confirm_remove(store_t *s)
{
    clear(s);
    s->screen = SCR_CONFIRM_REMOVE;
    char t[96];
    snprintf(t, sizeof(t), "„%s“ entfernen?", s->cur.name);
    add(s, MC_UI_ROOT, MC_UI_HEADING, t);
    s->keep = add(s, MC_UI_ROOT, MC_UI_SWITCH, "Daten behalten");
    s->confirm = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Entfernen");
    s->cancel = add(s, MC_UI_ROOT, MC_UI_BUTTON, "Abbrechen");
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

static void on_click(store_t *s, mc_ui_id_t id)
{
    if (id == s->prev && s->page > 0) {
        s->page--;
        show_list(s);
    } else if (id == s->next) {
        s->page++;
        show_list(s);
    } else if (id == s->mine) {
        s->page = 0;
        s->back = SCR_MINE;
        show_mine(s);
    } else if (id == s->reload) {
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
    } else if (id == s->cancel) {
        show_detail(s);
    } else if (id == s->confirm && s->screen == SCR_CONFIRM_INSTALL) {
        mc_gate_ui_set_text(s->app, s->confirm, "Wird installiert …");
        mc_err_t err = mc_gate_store_install(s->app, s->cur.id);
        snprintf(s->status, sizeof(s->status), "%s",
                 err == MC_OK ? "Installiert. Die App ist jetzt auf dem Startbildschirm." : error_text(err));
        refresh_cur(s);
        show_detail(s);
    } else if (id == s->confirm && s->screen == SCR_CONFIRM_REMOVE) {
        int32_t keep = 0;
        mc_gate_ui_get_value(s->app, s->keep, &keep);
        mc_err_t err = mc_gate_store_remove(s->app, s->cur.id, keep != 0);
        snprintf(s->status, sizeof(s->status), "%s", err == MC_OK ? "Entfernt." : error_text(err));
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
            on_click(s, ev.id);
        } else if (ev.kind == MC_UI_EV_FOREGROUND && s->screen == SCR_BROWSE) {
            show_browse(s); /* apps may have changed meanwhile */
        }
    }
    mc_gate_mem_free(app, s);
    return err == MC_OK ? MC_OK : err;
}
