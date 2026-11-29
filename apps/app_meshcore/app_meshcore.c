/*
 * MeshCore: chat over LoRa with every MeshCore device in range, modelled on
 * the MeshCore companion app. The OS runs the node and keeps the messages
 * (on the microSD card), so they also come in while the app is closed.
 *
 * Screens: chats (public channel first, then by latest message, with unread
 * counts), a chat (date and unread dividers, tap a message for details,
 * drafts, quick messages), message details (path, signal, repeats, resend,
 * reply with @mention, block the sender, delete), contacts (filter by type
 * and favourites, sort, search), contact details (key, path, position,
 * favourite, mute, reset path, share link, forget), channel settings
 * (rename, notifications, retention, participants, blocked senders, clear,
 * remove), search over all messages and the node settings.
 */
#include <stdio.h>
#include <string.h>

#include "app_meshcore.h"

const mc_app_manifest_t app_meshcore_manifest = {
    .id = "os.mosscode.meshcore",
    .name = "MeshCore",
    .version = "0.3.0",
    .caps = MC_CAP_LORA_TX | MC_CAP_LORA_RX,
    .psram_kib = 32,
    .stack_kib = 8,
    .icon = MC_ICON_WIFI,
};

enum {
    MAX_TAPS = 44,
    MAX_CHATS = 16,
    MAX_CONTACTS_SHOWN = 16,
    CHAT_PAGE = 8,        /* messages per page of a chat */
    SEARCH_HITS = 12,
    QUICK_MAX = 6,
    QUICK_LEN = 48,
    PREVIEW = 40,         /* bytes of a message shown in the chat list */
    POLL_MS = 1000,
    KEY_HEX = 2 * MC_GATE_MESH_KEY_LEN + 1,
};

typedef enum {
    S_HOME, S_CHAT, S_MESSAGE, S_CONTACTS, S_CONTACT, S_CHANNEL, S_SETTINGS, S_QUICK, S_SEARCH, S_ADD,
} screen_t;

typedef enum {
    A_NONE, A_BACK, A_CHAT, A_CONTACTS, A_ADD, A_SEARCH, A_SETTINGS, A_UNREAD_ONLY,
    A_MESSAGE, A_OLDER, A_QUICK, A_CHAT_INFO, A_REPLY, A_RESEND, A_BLOCK, A_DELETE,
    A_CONTACT, A_FILTER, A_SORT, A_WRITE, A_FAVOURITE, A_MUTE, A_RESET_PATH, A_SHARE, A_FORGET,
    A_NOTIFY, A_KEEP, A_UNBLOCK, A_CLEAR, A_REMOVE_CHANNEL,
    A_ADVERT, A_ADVERT_LOCAL, A_NEW_CONTACTS, A_EDIT_QUICK, A_QUICK_PICK,
} action_t;

typedef enum { F_ALL, F_FAVOURITES, F_CHAT, F_REPEATER, F_ROOM, F_SENSOR, F_COUNT_ } filter_t;

typedef struct {
    mc_ui_id_t id;
    uint8_t action;
    int32_t arg;
} tap_t;

typedef struct {
    uint8_t channel;  /* slot, MC_GATE_MESH_DIRECT or MC_GATE_MESH_GONE */
    uint8_t key[MC_GATE_MESH_KEY_LEN];
    char name[32];
    uint32_t newest;  /* seq of its newest message, 0 none */
    uint16_t unread;
    bool mention;
    char preview[PREVIEW + 8];
} chat_t;

typedef struct {
    mc_app_t *app;
    screen_t screen;
    mc_ui_id_t root[MAX_TAPS];   /* widgets on the page */
    int n_root;
    tap_t taps[MAX_TAPS];
    int n_taps;
    mc_ui_id_t input;            /* the input of the screen, 0 none */
    mc_ui_id_t confirm;          /* tapped once, waiting for the second tap */
    const char *hint;            /* result of the last action, shown once */
    uint32_t seen;               /* signature of what the page shows */

    /* the open chat */
    uint8_t chat_channel;
    uint8_t chat_key[MC_GATE_MESH_KEY_LEN];
    char chat_name[32];
    int older;                   /* pages back from the newest */
    uint32_t msg_seq;            /* message of the details screen */
    char reply[48];              /* prefilled text of the compose input */

    /* lists */
    bool unread_only;
    uint8_t filter, sort_by_name;
    char contact_query[32];
    uint8_t contact_key[MC_GATE_MESH_KEY_LEN];
    screen_t contact_from;
    bool share_shown;
    char query[MC_UI_INPUT_BUF];
    bool quick_pick;             /* quick messages: tap sends (else: tap deletes) */
    char quick[QUICK_MAX][QUICK_LEN];
    int n_quick;
    uint8_t keys[MAX_CONTACTS_SHOWN][MC_GATE_MESH_KEY_LEN];

    chat_t chats[MAX_CHATS];
    int n_chats;
    mc_gate_mesh_message_ex_t msg;   /* scratch, too big for the stack */
    mc_gate_mesh_contact_info_t info;
    char text[512];
} page_t;

static const char *const TYPE_NAMES[] = {"?", "Chat", "Repeater", "Raum", "Sensor"};
static const char *const FILTER_NAMES[F_COUNT_] = {"alle", "Favoriten", "Chats", "Repeater", "Räume", "Sensoren"};
static const uint8_t KEEP_DAYS[] = {0, 1, 7, 30};
static const char *const DEFAULT_QUICK[] = {"OK", "Bin unterwegs", "Alles gut hier", "Melde mich später",
                                            "Wo bist du?"};

/* ---- helpers --------------------------------------------------------------- */

static const char *type_name(uint8_t type)
{
    return type < sizeof(TYPE_NAMES) / sizeof(TYPE_NAMES[0]) ? TYPE_NAMES[type] : "?";
}

static void hex(char *out, const uint8_t *data, size_t n)
{
    static const char digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = digits[data[i] >> 4];
        out[2 * i + 1] = digits[data[i] & 15];
    }
    out[2 * n] = '\0';
}

/* Cuts @p s to at most @p max bytes between UTF-8 characters, with "…". */
static void cut(char *s, size_t max)
{
    size_t n = strlen(s);
    if (n <= max) {
        return;
    }
    while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80) {
        max--;
    }
    memcpy(s + max, "\xE2\x80\xA6", 4);
}

/* Copies @p src, cut between UTF-8 characters if it does not fit. */
static void copy(char *dst, size_t size, const char *src)
{
    size_t n = strlen(src);
    if (n >= size) {
        n = size - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* Case-insensitive (ASCII) substring search. */
static bool contains(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && lower(hay[i]) == lower(needle[i])) {
            i++;
        }
        if (i == n) {
            return true;
        }
    }
    return n == 0;
}

static bool same_day(const mc_datetime_t *a, const mc_datetime_t *b)
{
    return a->year == b->year && a->month == b->month && a->day == b->day;
}

/* A timestamp as local time; false if it is unknown (no clock on either side). */
static bool local_time(page_t *p, uint32_t epoch, mc_datetime_t *out)
{
    return epoch > 1735689600u /* 2025 */ && mc_gate_time_from_epoch(p->app, epoch, out) == MC_OK;
}

/* "14:05", "gestern 14:05" style is not needed: "Mo 23.11. 14:05" unless today. */
static void when(page_t *p, uint32_t epoch, char *out, size_t size)
{
    static const char *const days[7] = {"Mo", "Di", "Mi", "Do", "Fr", "Sa", "So"};
    mc_datetime_t t, now;
    if (!local_time(p, epoch, &t)) {
        snprintf(out, size, "Zeit unbekannt");
    } else if (mc_gate_time_local(p->app, &now) == MC_OK && same_day(&t, &now)) {
        snprintf(out, size, "%02d:%02d", t.hour, t.minute);
    } else {
        snprintf(out, size, "%s %d.%d. %02d:%02d", days[t.weekday % 7], t.day, t.month, t.hour, t.minute);
    }
}

static bool in_chat(const page_t *p, const mc_gate_mesh_message_t *m)
{
    if (p->chat_channel != MC_GATE_MESH_DIRECT) {
        return m->channel == p->chat_channel;
    }
    return m->channel == MC_GATE_MESH_DIRECT && memcmp(m->key, p->chat_key, MC_GATE_MESH_KEY_LEN) == 0;
}

static bool chat_direct(const page_t *p)
{
    return p->chat_channel == MC_GATE_MESH_DIRECT;
}

/* ---- page building --------------------------------------------------------- */

static mc_ui_id_t add(page_t *p, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text)
{
    mc_ui_id_t id = 0;
    if (mc_gate_ui_add(p->app, parent, kind, text, &id) == MC_OK && parent == MC_UI_ROOT && p->n_root < MAX_TAPS) {
        p->root[p->n_root++] = id;
    }
    return id;
}

static void on_tap(page_t *p, mc_ui_id_t id, action_t action, int32_t arg)
{
    if (id && p->n_taps < MAX_TAPS) {
        p->taps[p->n_taps++] = (tap_t){id, (uint8_t)action, arg};
    }
}

static mc_ui_id_t item(page_t *p, mc_ui_id_t list, const char *text, action_t action, int32_t arg)
{
    mc_ui_id_t id = 0;
    if (mc_gate_ui_add(p->app, list, MC_UI_LIST_ITEM, text, &id) == MC_OK) {
        on_tap(p, id, action, arg);
    }
    return id;
}

static mc_ui_id_t toggle(page_t *p, const char *text, bool on, action_t action)
{
    mc_ui_id_t id = add(p, MC_UI_ROOT, MC_UI_SWITCH, text);
    mc_gate_ui_set_value(p->app, id, on);
    on_tap(p, id, action, 0);
    return id;
}

static mc_ui_id_t input(page_t *p, const char *placeholder)
{
    p->input = add(p, MC_UI_ROOT, MC_UI_INPUT, placeholder);
    return p->input;
}

static void clear(page_t *p, screen_t screen)
{
    for (int i = 0; i < p->n_root; i++) {
        mc_gate_ui_remove(p->app, p->root[i]);
    }
    p->n_root = p->n_taps = 0;
    p->input = p->confirm = 0;
    p->screen = screen;
}

static void hint(page_t *p)
{
    if (p->hint) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->hint);
        p->hint = NULL;
    }
}

/* First tap asks, the second one acts. */
static bool confirmed(page_t *p, mc_ui_id_t id, const char *question)
{
    if (p->confirm == id) {
        p->confirm = 0;
        return true;
    }
    p->confirm = id;
    mc_gate_ui_set_text(p->app, id, question);
    return false;
}

/* ---- drafts and quick messages (app storage) --------------------------------- */

static void draft_key(const page_t *p, char out[16])
{
    char k[KEY_HEX];
    hex(k, p->chat_key, MC_GATE_MESH_KEY_LEN);
    snprintf(out, 16, "d%02X%s", p->chat_channel, chat_direct(p) ? k : "");
}

static void draft_load(page_t *p, char *out, size_t size);

static void draft_save(page_t *p)
{
    if (p->screen != S_CHAT || !p->input) {
        return;
    }
    char k[16], t[MC_UI_INPUT_BUF] = "", old[MC_UI_INPUT_BUF];
    draft_key(p, k);
    mc_gate_ui_get_text(p->app, p->input, t, sizeof(t));
    draft_load(p, old, sizeof(old));
    if (strcmp(t, old) != 0) { /* the store is flash: write only changes */
        mc_gate_kv_set(p->app, k, t, strlen(t) + 1);
    }
}

static void draft_load(page_t *p, char *out, size_t size)
{
    char k[16];
    draft_key(p, k);
    size_t len = size;
    if (mc_gate_kv_get(p->app, k, out, &len) != MC_OK || len == 0) {
        out[0] = '\0';
    }
    out[size - 1] = '\0';
}

static void quick_load(page_t *p)
{
    size_t len = sizeof(p->quick);
    p->n_quick = 0;
    if (mc_gate_kv_get(p->app, "quick", p->quick, &len) == MC_OK) {
        p->n_quick = (int)(len / QUICK_LEN);
        for (int i = 0; i < p->n_quick; i++) {
            p->quick[i][QUICK_LEN - 1] = '\0';
        }
        return;
    }
    for (size_t i = 0; i < sizeof(DEFAULT_QUICK) / sizeof(DEFAULT_QUICK[0]); i++) {
        snprintf(p->quick[p->n_quick++], QUICK_LEN, "%s", DEFAULT_QUICK[i]);
    }
}

static void quick_save(page_t *p)
{
    mc_gate_kv_set(p->app, "quick", p->quick, (size_t)p->n_quick * QUICK_LEN);
}

/* ---- chats ------------------------------------------------------------------ */

static chat_t *chat_find(page_t *p, uint8_t channel, const uint8_t *key)
{
    for (int i = 0; i < p->n_chats; i++) {
        chat_t *c = &p->chats[i];
        if (c->channel == channel &&
            (channel != MC_GATE_MESH_DIRECT || memcmp(c->key, key, MC_GATE_MESH_KEY_LEN) == 0)) {
            return c;
        }
    }
    return NULL;
}

static chat_t *chat_add(page_t *p, uint8_t channel, const uint8_t *key, const char *name)
{
    if (p->n_chats >= MAX_CHATS) {
        return NULL;
    }
    chat_t *c = &p->chats[p->n_chats++];
    memset(c, 0, sizeof(*c));
    c->channel = channel;
    if (key) {
        memcpy(c->key, key, MC_GATE_MESH_KEY_LEN);
    }
    snprintf(c->name, sizeof(c->name), "%s", name);
    return c;
}

static const char *channel_title(uint8_t slot, const char *name)
{
    return slot == 0 ? "Öffentlicher Kanal" : name;
}

/* All conversations: the channels, then every contact or removed channel with messages. */
static void chats_collect(page_t *p)
{
    p->n_chats = 0;
    for (uint32_t s = 0; s < MC_GATE_MESH_CHANNELS; s++) {
        mc_gate_mesh_channel_t ch;
        if (mc_gate_mesh_channel(p->app, s, &ch) == MC_OK) {
            chat_add(p, (uint8_t)s, NULL, channel_title((uint8_t)s, ch.name));
        }
    }
    for (uint32_t i = 0; mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        const mc_gate_mesh_message_t *m = &p->msg.m;
        chat_t *c = chat_find(p, m->channel, m->key);
        if (!c && m->channel == MC_GATE_MESH_DIRECT) {
            c = chat_add(p, m->channel, m->key, m->peer);
        } else if (!c && m->channel == MC_GATE_MESH_GONE) {
            c = chat_add(p, m->channel, NULL, "Entfernte Kanäle");
        }
        if (!c) {
            continue;
        }
        if (!c->newest) {
            c->newest = m->seq;
            const char *who = m->state != MC_GATE_MESH_IN ? "Ich" : m->channel == MC_GATE_MESH_DIRECT ? NULL : m->peer;
            snprintf(p->text, sizeof(p->text), "%s%s%s", who ? who : "", who ? ": " : "", m->text);
            cut(p->text, PREVIEW);
            copy(c->preview, sizeof(c->preview), p->text);
        }
        if (p->msg.flags & MC_GATE_MESH_MSGF_UNREAD) {
            c->unread++;
            c->mention |= (p->msg.flags & MC_GATE_MESH_MSGF_MENTION) != 0;
        }
    }
    /* public channel stays first, then by the latest message */
    for (int i = 2; i < p->n_chats; i++) {
        for (int j = i; j > 1 && p->chats[j].newest > p->chats[j - 1].newest; j--) {
            chat_t t = p->chats[j];
            p->chats[j] = p->chats[j - 1];
            p->chats[j - 1] = t;
        }
    }
}

/* Changes when anything in the log changes (new, read, delivered, repeated, deleted). */
static uint32_t log_signature(page_t *p)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        uint32_t v[2] = {p->msg.m.seq,
                         (uint32_t)p->msg.m.state | (uint32_t)p->msg.flags << 8 | (uint32_t)p->msg.repeats << 16 |
                             (uint32_t)p->msg.attempt << 24};
        for (int k = 0; k < 2; k++) {
            h = (h ^ v[k]) * 16777619u;
        }
    }
    mc_gate_mesh_info_t info;
    if (mc_gate_mesh_info(p->app, &info) == MC_OK) {
        h = (h ^ info.contacts) * 16777619u;
    }
    return h;
}

/* ---- screens ---------------------------------------------------------------- */

static void show(page_t *p, screen_t screen);

static void show_home(page_t *p)
{
    mc_gate_mesh_info_t info;
    mc_err_t err = mc_gate_mesh_info(p->app, &info);
    add(p, MC_UI_ROOT, MC_UI_HEADING, "MeshCore");
    if (err != MC_OK || !info.ready) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, "Kein Funk: Das LoRa-Modul antwortet nicht.");
        return;
    }
    snprintf(p->text, sizeof(p->text), "Ich: %s (%02X%02X%02X) · %u %s", info.name, info.key[0], info.key[1],
             info.key[2], (unsigned)info.contacts, info.contacts == 1 ? "Kontakt" : "Kontakte");
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    hint(p);
    chats_collect(p);
    int unread_chats = 0;
    for (int i = 0; i < p->n_chats; i++) {
        unread_chats += p->chats[i].unread > 0;
    }
    if (unread_chats || p->unread_only) {
        snprintf(p->text, sizeof(p->text), "Nur ungelesene (%d)", unread_chats);
        toggle(p, p->text, p->unread_only, A_UNREAD_ONLY);
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < p->n_chats; i++) {
        const chat_t *c = &p->chats[i];
        if (p->unread_only && !c->unread) {
            continue;
        }
        char count[24] = "";
        if (c->unread) {
            snprintf(count, sizeof(count), " (%u neu%s)", c->unread, c->mention ? ", @" : "");
        }
        snprintf(p->text, sizeof(p->text), "%s%s%s%s", c->name, count, c->preview[0] ? " – " : "", c->preview);
        item(p, list, p->text, A_CHAT, i);
    }
    mc_ui_id_t nav = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    snprintf(p->text, sizeof(p->text), "Kontakte (%u) – neuer Chat", (unsigned)info.contacts);
    item(p, nav, p->text, A_CONTACTS, 0);
    item(p, nav, "Kanal hinzufügen", A_ADD, 0);
    item(p, nav, "Nachrichten durchsuchen", A_SEARCH, 0);
    item(p, nav, "Einstellungen", A_SETTINGS, 0);
}

static void message_line(page_t *p, const mc_gate_mesh_message_ex_t *x, char *out, size_t size)
{
    const mc_gate_mesh_message_t *m = &x->m;
    char t[16] = "", state[32] = "";
    mc_datetime_t dt;
    if (local_time(p, m->time, &dt)) {
        snprintf(t, sizeof(t), "%02d:%02d ", dt.hour, dt.minute);
    }
    bool direct = m->channel == MC_GATE_MESH_DIRECT;
    if (m->state == MC_GATE_MESH_DELIVERED) {
        snprintf(state, sizeof(state), " · zugestellt");
    } else if (m->state == MC_GATE_MESH_FAILED) {
        snprintf(state, sizeof(state), " · nicht zugestellt");
    } else if (m->state == MC_GATE_MESH_SENT && direct) {
        if (x->attempt > 1) {
            snprintf(state, sizeof(state), " · Versuch %u/%u", x->attempt, MC_GATE_MESH_ATTEMPTS);
        } else {
            snprintf(state, sizeof(state), " · gesendet");
        }
    } else if (m->state != MC_GATE_MESH_IN && x->repeats) {
        snprintf(state, sizeof(state), " · %u× wiederholt", x->repeats);
    }
    const char *who = m->state != MC_GATE_MESH_IN ? "Ich" : m->peer[0] ? m->peer : "?";
    snprintf(out, size, "%s%s%s: %s%s", t, (x->flags & MC_GATE_MESH_MSGF_MENTION) ? "@ " : "", who, m->text, state);
}

static void show_chat(page_t *p)
{
    bool direct = chat_direct(p), gone = p->chat_channel == MC_GATE_MESH_GONE;
    mc_gate_mesh_channel_t ch = {0};
    if (!direct && !gone) {
        if (mc_gate_mesh_channel(p->app, p->chat_channel, &ch) != MC_OK) {
            show(p, S_HOME); /* the channel is gone */
            return;
        }
        snprintf(p->chat_name, sizeof(p->chat_name), "%s", channel_title(p->chat_channel, ch.name));
    }
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->chat_name);
    hint(p);

    /* indices of this chat's messages, newest first */
    uint32_t idx[CHAT_PAGE + 1];
    int n = 0, skip = p->older * CHAT_PAGE;
    for (uint32_t i = 0; n <= CHAT_PAGE && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        if (in_chat(p, &p->msg.m) && skip-- <= 0) {
            idx[n++] = i;
        }
    }
    bool more = n > CHAT_PAGE;
    n = more ? CHAT_PAGE : n;
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (more) {
        item(p, list, "↑ Ältere Nachrichten", A_OLDER, 1);
    }
    if (n == 0) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, "Noch keine Nachrichten.");
    }
    mc_datetime_t prev = {0}, dt, now;
    bool have_now = mc_gate_time_local(p->app, &now) == MC_OK, unread_mark = false;
    for (int k = n - 1; k >= 0; k--) {
        if (mc_gate_mesh_message_ex(p->app, idx[k], &p->msg) != MC_OK) {
            continue;
        }
        if (local_time(p, p->msg.m.time, &dt) && !same_day(&dt, &prev)) {
            static const char *const days[7] = {"Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag",
                                                "Samstag", "Sonntag"};
            if (have_now && same_day(&dt, &now)) {
                snprintf(p->text, sizeof(p->text), "— Heute —");
            } else {
                snprintf(p->text, sizeof(p->text), "— %s, %d.%d.%d —", days[dt.weekday % 7], dt.day, dt.month,
                         dt.year);
            }
            item(p, list, p->text, A_NONE, 0);
            prev = dt;
        }
        if ((p->msg.flags & MC_GATE_MESH_MSGF_UNREAD) && !unread_mark) {
            item(p, list, "— Ungelesen —", A_NONE, 0);
            unread_mark = true;
        }
        message_line(p, &p->msg, p->text, sizeof(p->text));
        item(p, list, p->text, A_MESSAGE, (int32_t)p->msg.m.seq);
    }
    if (p->older) {
        item(p, list, "↓ Neuere Nachrichten", A_OLDER, -1);
    }
    if (!gone) {
        input(p, "Nachricht …");
        char draft[MC_UI_INPUT_BUF];
        if (p->reply[0]) {
            mc_gate_ui_set_text(p->app, p->input, p->reply);
            p->reply[0] = '\0';
        } else {
            draft_load(p, draft, sizeof(draft));
            if (draft[0]) {
                mc_gate_ui_set_text(p->app, p->input, draft);
            }
        }
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "← Chats", A_BACK, 0);
    if (!gone) {
        item(p, menu, "Schnellnachricht …", A_QUICK, 1);
    }
    if (direct) {
        item(p, menu, "Kontakt-Details", A_CHAT_INFO, 0);
    } else if (!gone) {
        item(p, menu, "Kanal-Einstellungen", A_CHAT_INFO, 0);
    } else {
        item(p, menu, "Verlauf löschen", A_CLEAR, 0);
    }
    /* what is on screen now counts as read */
    mc_gate_mesh_mark_read(p->app, p->chat_channel, p->chat_key);
}

static bool find_message(page_t *p, uint32_t seq)
{
    for (uint32_t i = 0; mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        if (p->msg.m.seq == seq) {
            return true;
        }
    }
    return false;
}

static void show_message(page_t *p)
{
    if (!find_message(p, p->msg_seq)) {
        show(p, S_CHAT);
        return;
    }
    const mc_gate_mesh_message_ex_t *x = &p->msg;
    const mc_gate_mesh_message_t *m = &x->m;
    bool own = m->state != MC_GATE_MESH_IN, direct = m->channel == MC_GATE_MESH_DIRECT;
    add(p, MC_UI_ROOT, MC_UI_HEADING, own ? "Eigene Nachricht" : m->peer[0] ? m->peer : "Nachricht");
    add(p, MC_UI_ROOT, MC_UI_TEXT, m->text);
    hint(p);
    char t[32];
    when(p, m->time, t, sizeof(t));
    if (!own) {
        char hops[24];
        if (x->hops == 0xFF) {
            snprintf(hops, sizeof(hops), "Weg unbekannt");
        } else if (x->hops == 0) {
            snprintf(hops, sizeof(hops), "direkt empfangen");
        } else {
            snprintf(hops, sizeof(hops), "%u Sprünge", x->hops);
        }
        int snr10 = x->snr_x4 * 10 / 4;
        snprintf(p->text, sizeof(p->text), "Empfangen: %s (Uhr des Absenders)\n%s · SNR %d,%d dB", t, hops,
                 snr10 / 10, (snr10 < 0 ? -snr10 : snr10) % 10);
    } else if (direct) {
        if (m->state == MC_GATE_MESH_DELIVERED) {
            snprintf(p->text, sizeof(p->text), "Gesendet: %s\nZugestellt beim %u. Versuch.", t, x->attempt);
        } else if (m->state == MC_GATE_MESH_FAILED) {
            snprintf(p->text, sizeof(p->text), "Gesendet: %s\nNicht zugestellt nach %u Versuchen (der letzte als Flut).",
                     t, x->attempt);
        } else {
            snprintf(p->text, sizeof(p->text), "Gesendet: %s\nWartet auf Bestätigung (Versuch %u von %u).", t,
                     x->attempt, MC_GATE_MESH_ATTEMPTS);
        }
    } else if (x->repeats) {
        snprintf(p->text, sizeof(p->text), "Gesendet: %s\n%u-mal von Repeatern weitergegeben gehört", t, x->repeats);
    } else {
        snprintf(p->text, sizeof(p->text),
                 "Gesendet: %s\nNoch von keinem Repeater gehört. Erneut senden erreicht vielleicht mehr.", t);
    }
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (!own && m->channel != MC_GATE_MESH_GONE) {
        item(p, list, direct ? "Antworten" : "Antworten mit @Erwähnung", A_REPLY, 0);
    }
    if (own && m->channel != MC_GATE_MESH_GONE && (!direct || m->state != MC_GATE_MESH_DELIVERED)) {
        item(p, list, "Erneut senden", A_RESEND, 0);
    }
    if (!own && !direct && m->peer[0]) {
        snprintf(p->text, sizeof(p->text), "%s blockieren", m->peer);
        item(p, list, p->text, A_BLOCK, 0);
    }
    item(p, list, "Löschen", A_DELETE, 0);
    item(p, list, "← Zurück", A_BACK, 0);
}

static bool contact_matches(const page_t *p, const mc_gate_mesh_contact_info_t *c)
{
    switch (p->filter) {
    case F_FAVOURITES:
        if (!(c->flags & MC_GATE_MESH_CF_FAVOURITE)) {
            return false;
        }
        break;
    case F_CHAT:
    case F_REPEATER:
    case F_ROOM:
    case F_SENSOR:
        if (c->type != p->filter - F_CHAT + 1) {
            return false;
        }
        break;
    default:
        break;
    }
    return contains(c->name, p->contact_query);
}

static void show_contacts(page_t *p)
{
    mc_gate_mesh_info_t info = {0};
    mc_gate_mesh_info(p->app, &info);
    snprintf(p->text, sizeof(p->text), "Kontakte (%u)", (unsigned)info.contacts);
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->text);
    hint(p);
    mc_ui_id_t opts = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    snprintf(p->text, sizeof(p->text), "Zeigen: %s", FILTER_NAMES[p->filter % F_COUNT_]);
    item(p, opts, p->text, A_FILTER, 0);
    item(p, opts, p->sort_by_name ? "Sortiert: nach Name" : "Sortiert: zuletzt gehört", A_SORT, 0);
    input(p, p->contact_query[0] ? p->contact_query : "Name suchen …");

    /* matching contacts, then sorted */
    typedef struct {
        uint8_t key[MC_GATE_MESH_KEY_LEN];
        char name[32];
        uint32_t heard;
        bool fav;
    } row_t;
    row_t rows[MAX_CONTACTS_SHOWN];
    int n = 0, total = 0;
    for (uint32_t i = 0; i < info.contacts; i++) {
        mc_gate_mesh_contact_t c;
        if (mc_gate_mesh_contact(p->app, i, &c) != MC_OK ||
            mc_gate_mesh_contact_info(p->app, c.key, &p->info) != MC_OK || !contact_matches(p, &p->info)) {
            continue;
        }
        total++;
        if (n < MAX_CONTACTS_SHOWN) {
            memcpy(rows[n].key, c.key, MC_GATE_MESH_KEY_LEN);
            snprintf(rows[n].name, sizeof(rows[n].name), "%s", c.name);
            rows[n].heard = p->info.heard;
            rows[n].fav = (p->info.flags & MC_GATE_MESH_CF_FAVOURITE) != 0;
            n++;
        }
    }
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0; j--) {
            const row_t *a = &rows[j - 1], *b = &rows[j];
            bool swap = a->fav != b->fav ? b->fav
                        : p->sort_by_name ? strcmp(a->name, b->name) > 0
                                          : a->heard < b->heard;
            if (!swap) {
                break;
            }
            row_t t = rows[j];
            rows[j] = rows[j - 1];
            rows[j - 1] = t;
        }
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < n; i++) {
        if (mc_gate_mesh_contact_info(p->app, rows[i].key, &p->info) != MC_OK) {
            continue;
        }
        char hops[20], t[32];
        if (p->info.path_len == 0xFF) {
            snprintf(hops, sizeof(hops), "Weg unbekannt");
        } else if (p->info.path_len == 0) {
            snprintf(hops, sizeof(hops), "direkt");
        } else {
            snprintf(hops, sizeof(hops), "%u Sprünge", p->info.path_len);
        }
        when(p, p->info.heard, t, sizeof(t));
        snprintf(p->text, sizeof(p->text), "%s%s · %s · %s · %s", rows[i].fav ? "* " : "", p->info.name,
                 type_name(p->info.type), hops, p->info.heard ? t : "nie gehört");
        memcpy(p->keys[i], rows[i].key, MC_GATE_MESH_KEY_LEN);
        item(p, list, p->text, A_CONTACT, i);
    }
    if (total > n) {
        snprintf(p->text, sizeof(p->text), "%d weitere – Suche oder Filter grenzen ein.", total - n);
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    } else if (total == 0) {
        add(p, MC_UI_ROOT, MC_UI_TEXT,
            info.contacts ? "Kein Kontakt passt."
                          : "Noch keine Kontakte. Andere MeshCore-Geräte erscheinen, sobald sie sich bekannt machen.");
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "← Chats", A_BACK, 0);
}

/* "meshcore://contact/add?name=…&public_key=…&type=…" as the MeshCore apps share it. */
static void contact_link(char *out, size_t size, const char *name, const uint8_t pub[32], uint8_t type)
{
    char enc[3 * 32 + 1], k[65];
    size_t o = 0;
    for (const unsigned char *c = (const unsigned char *)name; *c && o + 4 < sizeof(enc); c++) {
        if ((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' ||
            *c == '_' || *c == '.') {
            enc[o++] = (char)*c;
        } else {
            o += (size_t)snprintf(enc + o, sizeof(enc) - o, "%%%02X", *c);
        }
    }
    enc[o] = '\0';
    hex(k, pub, 32);
    snprintf(out, size, "meshcore://contact/add?name=%s&public_key=%s&type=%u", enc, k, type);
}

static void show_contact(page_t *p)
{
    if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) != MC_OK) {
        p->hint = "Kontakt nicht mehr da.";
        show(p, S_CONTACTS);
        return;
    }
    const mc_gate_mesh_contact_info_t *c = &p->info;
    add(p, MC_UI_ROOT, MC_UI_HEADING, c->name);
    hint(p);
    char path[3 * 64 + 40] = "", t[32];
    if (c->path_len == 0xFF) {
        snprintf(path, sizeof(path), "unbekannt (Nachrichten gehen als Flut)");
    } else if (c->path_len == 0) {
        snprintf(path, sizeof(path), "direkt (Nachbar)");
    } else {
        size_t o = (size_t)snprintf(path, sizeof(path), "%u Sprünge über ", c->path_len);
        for (unsigned h = 0; h < c->path_len && o + 12 < sizeof(path); h++) {
            char b[2 * 4 + 1];
            unsigned sz = c->hash_size > 4 ? 4 : c->hash_size;
            if ((h + 1) * sz > sizeof(c->path)) {
                break;
            }
            hex(b, c->path + h * sz, sz);
            o += (size_t)snprintf(path + o, sizeof(path) - o, "%s%s", h ? " → " : "", b);
        }
    }
    when(p, c->heard, t, sizeof(t));
    char pos[48];
    if (c->lat_e6 || c->lon_e6) {
        snprintf(pos, sizeof(pos), "%s%ld.%06ld, %s%ld.%06ld", c->lat_e6 < 0 ? "-" : "",
                 (long)(c->lat_e6 < 0 ? -c->lat_e6 : c->lat_e6) / 1000000,
                 (long)(c->lat_e6 < 0 ? -c->lat_e6 : c->lat_e6) % 1000000, c->lon_e6 < 0 ? "-" : "",
                 (long)(c->lon_e6 < 0 ? -c->lon_e6 : c->lon_e6) / 1000000,
                 (long)(c->lon_e6 < 0 ? -c->lon_e6 : c->lon_e6) % 1000000);
    } else {
        snprintf(pos, sizeof(pos), "keine");
    }
    char k1[33], k2[33];
    hex(k1, c->pub, 16);
    hex(k2, c->pub + 16, 16);
    snprintf(p->text, sizeof(p->text), "Typ: %s\nZuletzt gehört: %s\nWeg: %s\nPosition: %s\nSchlüssel:\n%s\n%s",
             type_name(c->type), c->heard ? t : "nie", path, pos, k1, k2);
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    toggle(p, "Favorit", (c->flags & MC_GATE_MESH_CF_FAVOURITE) != 0, A_FAVOURITE);
    toggle(p, "Stumm (keine Mitteilungen)", (c->flags & MC_GATE_MESH_CF_MUTED) != 0, A_MUTE);
    if (p->share_shown) {
        contact_link(p->text, sizeof(p->text), c->name, c->pub, c->type);
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (c->type == 1 || c->type == 3) {
        item(p, list, "Nachricht schreiben", A_WRITE, 0);
    }
    if (c->path_len != 0xFF) {
        item(p, list, "Weg zurücksetzen", A_RESET_PATH, 0);
    }
    if (!p->share_shown) {
        item(p, list, "Als Link teilen", A_SHARE, 0);
    }
    item(p, list, "Kontakt vergessen", A_FORGET, 0);
    item(p, list, "← Zurück", A_BACK, 0);
}

static void show_channel(page_t *p)
{
    mc_gate_mesh_channel_t ch;
    mc_gate_mesh_channel_prefs_t prefs = {0};
    if (mc_gate_mesh_channel(p->app, p->chat_channel, &ch) != MC_OK) {
        show(p, S_HOME);
        return;
    }
    mc_gate_mesh_channel_prefs(p->app, p->chat_channel, &prefs);
    add(p, MC_UI_ROOT, MC_UI_HEADING, channel_title(p->chat_channel, ch.name));
    hint(p);
    if (p->chat_channel == 0) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, "Der öffentliche Kanal erreicht jedes MeshCore-Gerät in Reichweite.");
    } else if (ch.name[0] == '#') {
        add(p, MC_UI_ROOT, MC_UI_TEXT, "Offener Kanal: Jedes MeshCore-Gerät findet ihn unter diesem Namen.");
    } else {
        snprintf(p->text, sizeof(p->text), "Privater Kanal. Schlüssel zum Weitergeben:\n%s", ch.psk);
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    }
    if (p->chat_channel != 0) {
        input(p, "Umbenennen …");
    }
    mc_ui_id_t opts = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    static const char *const notify[] = {"alle", "nur Erwähnungen", "keine"};
    snprintf(p->text, sizeof(p->text), "Mitteilungen: %s", notify[prefs.notify % 3]);
    item(p, opts, p->text, A_NOTIFY, 0);
    if (prefs.keep_days) {
        snprintf(p->text, sizeof(p->text), "Aufbewahren: %u %s", prefs.keep_days, prefs.keep_days == 1 ? "Tag" : "Tage");
    } else {
        snprintf(p->text, sizeof(p->text), "Aufbewahren: unbegrenzt");
    }
    item(p, opts, p->text, A_KEEP, 0);

    /* participants: senders seen in this channel */
    char names[8][32];
    int n = 0;
    for (uint32_t i = 0; n < 8 && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        const mc_gate_mesh_message_t *m = &p->msg.m;
        if (m->channel != p->chat_channel || m->state != MC_GATE_MESH_IN || !m->peer[0]) {
            continue;
        }
        bool dup = false;
        for (int k = 0; k < n && !dup; k++) {
            dup = strcmp(names[k], m->peer) == 0;
        }
        if (!dup) {
            snprintf(names[n++], sizeof(names[0]), "%s", m->peer);
        }
    }
    size_t o = (size_t)snprintf(p->text, sizeof(p->text), "Gehört von: ");
    for (int k = 0; k < n && o < sizeof(p->text); k++) {
        o += (size_t)snprintf(p->text + o, sizeof(p->text) - o, "%s%s", k ? ", " : "", names[k]);
    }
    add(p, MC_UI_ROOT, MC_UI_TEXT, n ? p->text : "Noch niemand gehört.");

    char blocked[32];
    mc_ui_id_t bl = 0;
    for (uint32_t i = 0; mc_gate_mesh_blocked(p->app, i, blocked) == MC_OK; i++) {
        if (!bl) {
            add(p, MC_UI_ROOT, MC_UI_TEXT, "Blockiert (in allen Kanälen, tippen gibt frei):");
            bl = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
        }
        item(p, bl, blocked, A_UNBLOCK, (int32_t)i);
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "Verlauf löschen", A_CLEAR, 0);
    if (p->chat_channel != 0) {
        item(p, menu, "Kanal entfernen", A_REMOVE_CHANNEL, 0);
    }
    item(p, menu, "← Zurück", A_BACK, 0);
}

static void show_settings(page_t *p)
{
    mc_gate_mesh_info_t info = {0};
    mc_gate_mesh_prefs_t prefs = {0};
    mc_gate_mesh_info(p->app, &info);
    mc_gate_mesh_prefs(p->app, &prefs);
    add(p, MC_UI_ROOT, MC_UI_HEADING, "Einstellungen");
    hint(p);
    snprintf(p->text, sizeof(p->text), "Name: %s", info.name);
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    input(p, "Eigenen Namen ändern …");
    mc_ui_id_t adv = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, adv, "Bekannt machen (ganzes Netz)", A_ADVERT, 0);
    item(p, adv, "Bekannt machen (nur Nachbarn)", A_ADVERT_LOCAL, 0);
    toggle(p, "Mitteilung bei neuen Kontakten", prefs.notify_new_contacts, A_NEW_CONTACTS);
    add(p, MC_UI_ROOT, MC_UI_TEXT,
        "Funkfrequenz und Sendeleistung stehen in den System-Einstellungen unter „Funk“.");
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "Schnellnachrichten bearbeiten", A_EDIT_QUICK, 0);
    item(p, menu, "Mein Kontakt als Link", A_SHARE, 0);
    item(p, menu, "← Chats", A_BACK, 0);
    uint8_t pub[32];
    if (p->share_shown && mc_gate_mesh_self_pub(p->app, pub) == MC_OK) {
        p->share_shown = false;
        contact_link(p->text, sizeof(p->text), info.name, pub, 1);
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    }
}

static void show_quick(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->quick_pick ? "Schnellnachricht" : "Schnellnachrichten");
    hint(p);
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->quick_pick ? "Tippen sendet sie in diesen Chat." : "Tippen entfernt eine.");
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < p->n_quick; i++) {
        item(p, list, p->quick[i], A_QUICK_PICK, i);
    }
    if (!p->quick_pick && p->n_quick < QUICK_MAX) {
        input(p, "Neue Schnellnachricht …");
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "← Zurück", A_BACK, 0);
}

static void show_search(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, "Suchen");
    input(p, p->query[0] ? p->query : "Text in allen Chats …");
    if (p->query[0]) {
        mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
        int hits = 0;
        for (uint32_t i = 0; hits < SEARCH_HITS && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
            const mc_gate_mesh_message_t *m = &p->msg.m;
            if (!contains(m->text, p->query) && !contains(m->peer, p->query)) {
                continue;
            }
            char line[sizeof(p->text)];
            message_line(p, &p->msg, line, sizeof(line));
            cut(line, 120);
            item(p, list, line, A_MESSAGE, (int32_t)m->seq);
            hits++;
        }
        if (!hits) {
            add(p, MC_UI_ROOT, MC_UI_TEXT, "Nichts gefunden.");
        }
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "← Chats", A_BACK, 0);
}

static void show_add(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, "Kanal hinzufügen");
    hint(p);
    input(p, "#name, Name oder „Name Schlüssel“");
    add(p, MC_UI_ROOT, MC_UI_TEXT,
        "#name: offener Kanal, den jedes MeshCore-Gerät unter dem Namen findet.\n"
        "Name Schlüssel: einem privaten Kanal beitreten (Schlüssel als Base64).\n"
        "Nur ein Name: neuer privater Kanal; den Schlüssel zeigen die Kanal-Einstellungen.");
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "← Chats", A_BACK, 0);
}

static void show(page_t *p, screen_t screen)
{
    draft_save(p);
    clear(p, screen);
    switch (screen) {
    case S_HOME: show_home(p); break;
    case S_CHAT: show_chat(p); break;
    case S_MESSAGE: show_message(p); break;
    case S_CONTACTS: show_contacts(p); break;
    case S_CONTACT: show_contact(p); break;
    case S_CHANNEL: show_channel(p); break;
    case S_SETTINGS: show_settings(p); break;
    case S_QUICK: show_quick(p); break;
    case S_SEARCH: show_search(p); break;
    case S_ADD: show_add(p); break;
    }
    p->seen = log_signature(p);
}

/* ---- actions ---------------------------------------------------------------- */

static void open_chat(page_t *p, uint8_t channel, const uint8_t *key, const char *name)
{
    p->chat_channel = channel;
    memset(p->chat_key, 0, sizeof(p->chat_key));
    if (key) {
        memcpy(p->chat_key, key, MC_GATE_MESH_KEY_LEN);
    }
    snprintf(p->chat_name, sizeof(p->chat_name), "%s", name ? name : "");
    p->older = 0;
    show(p, S_CHAT);
}

static void back(page_t *p)
{
    switch (p->screen) {
    case S_MESSAGE:
    case S_CHANNEL:
        show(p, S_CHAT);
        break;
    case S_CONTACT:
        p->share_shown = false;
        show(p, p->contact_from);
        break;
    case S_QUICK:
        show(p, p->quick_pick ? S_CHAT : S_SETTINGS);
        break;
    default:
        show(p, S_HOME);
    }
}

static void send_text(page_t *p, const char *text)
{
    char t[MC_GATE_MESH_TEXT_MAX + 1];
    snprintf(t, sizeof(t), "%s", text);
    mc_err_t err = chat_direct(p) ? mc_gate_mesh_send(p->app, p->chat_key, t)
                                  : mc_gate_mesh_send_channel(p->app, p->chat_channel, t);
    if (err == MC_OK) {
        if (p->screen == S_CHAT && p->input) {
            mc_gate_ui_set_text(p->app, p->input, ""); /* the draft is sent */
        }
        p->older = 0;
    } else {
        p->hint = err == MC_ERR_NOT_FOUND ? "Kontakt unbekannt: Er muss sich erst wieder bekannt machen."
                                          : "Senden ging nicht.";
    }
    show(p, S_CHAT);
}

/* "#name", "Name" or "Name Schlüssel". */
static void add_channel(page_t *p, char *t)
{
    char *psk = strchr(t, ' ');
    if (psk) {
        *psk++ = '\0';
        while (*psk == ' ') {
            psk++;
        }
    }
    uint32_t slot = 0;
    mc_err_t err = mc_gate_mesh_channel_add(p->app, t, psk, &slot);
    if (err == MC_OK) {
        open_chat(p, (uint8_t)slot, NULL, NULL);
        return;
    }
    p->hint = err == MC_ERR_FULL ? "Alle Kanäle belegt: erst einen entfernen."
              : err == MC_ERR_INVALID_ARG ? "Name oder Schlüssel ungültig (Schlüssel: Base64, 16 oder 32 Bytes)."
                                          : "Kanal ließ sich nicht anlegen.";
    show(p, S_ADD);
}

static void on_input(page_t *p)
{
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->input, t, sizeof(t)) != MC_OK) {
        return;
    }
    switch (p->screen) {
    case S_CHAT:
        if (t[0]) {
            send_text(p, t);
        }
        break;
    case S_CONTACTS:
        copy(p->contact_query, sizeof(p->contact_query), t);
        show(p, S_CONTACTS);
        break;
    case S_SEARCH:
        snprintf(p->query, sizeof(p->query), "%s", t);
        show(p, S_SEARCH);
        break;
    case S_ADD:
        if (t[0]) {
            add_channel(p, t);
        }
        break;
    case S_CHANNEL:
        if (t[0]) {
            mc_err_t err = mc_gate_mesh_channel_rename(p->app, p->chat_channel, t);
            p->hint = err == MC_OK ? "Umbenannt." : "Name ungültig (bis 31 Bytes).";
            show(p, S_CHANNEL);
        }
        break;
    case S_SETTINGS:
        if (t[0] && strlen(t) < 32 && mc_gate_mesh_set_name(p->app, t) == MC_OK) {
            mc_gate_mesh_advert(p->app);
            p->hint = "Name geändert und bekannt gemacht.";
        } else if (t[0]) {
            p->hint = "Name ungültig (bis 31 Bytes).";
        }
        show(p, S_SETTINGS);
        break;
    case S_QUICK:
        if (t[0] && p->n_quick < QUICK_MAX) {
            copy(p->quick[p->n_quick++], QUICK_LEN, t);
            quick_save(p);
        }
        show(p, S_QUICK);
        break;
    default:
        break;
    }
}

static void on_click(page_t *p, mc_ui_id_t id, const tap_t *tap, int32_t value)
{
    mc_err_t err;
    switch ((action_t)tap->action) {
    case A_NONE:
        break;
    case A_BACK:
        back(p);
        break;
    case A_CHAT:
        if (tap->arg < p->n_chats) {
            const chat_t *c = &p->chats[tap->arg];
            open_chat(p, c->channel, c->key, c->name);
        }
        break;
    case A_CONTACTS:
        show(p, S_CONTACTS);
        break;
    case A_ADD:
        show(p, S_ADD);
        break;
    case A_SEARCH:
        show(p, S_SEARCH);
        break;
    case A_SETTINGS:
        show(p, S_SETTINGS);
        break;
    case A_UNREAD_ONLY:
        p->unread_only = value != 0;
        show(p, S_HOME);
        break;
    case A_MESSAGE:
        p->msg_seq = (uint32_t)tap->arg;
        if (p->screen == S_SEARCH && find_message(p, p->msg_seq)) {
            const mc_gate_mesh_message_t *m = &p->msg.m;
            p->chat_channel = m->channel;
            memcpy(p->chat_key, m->key, MC_GATE_MESH_KEY_LEN);
            if (m->channel == MC_GATE_MESH_DIRECT) {
                snprintf(p->chat_name, sizeof(p->chat_name), "%s", m->peer);
            } else if (m->channel == MC_GATE_MESH_GONE) {
                snprintf(p->chat_name, sizeof(p->chat_name), "Entfernte Kanäle");
            }
            p->older = 0;
        }
        show(p, S_MESSAGE);
        break;
    case A_OLDER:
        p->older += tap->arg;
        p->older = p->older < 0 ? 0 : p->older;
        show(p, S_CHAT);
        break;
    case A_QUICK:
        p->quick_pick = true;
        show(p, S_QUICK);
        break;
    case A_EDIT_QUICK:
        p->quick_pick = false;
        show(p, S_QUICK);
        break;
    case A_QUICK_PICK:
        if (tap->arg >= p->n_quick) {
            break;
        }
        if (p->quick_pick) {
            send_text(p, p->quick[tap->arg]);
        } else if (confirmed(p, id, "Entfernen? Nochmal tippen")) {
            memmove(p->quick[tap->arg], p->quick[tap->arg + 1], (size_t)(p->n_quick - tap->arg - 1) * QUICK_LEN);
            p->n_quick--;
            quick_save(p);
            show(p, S_QUICK);
        }
        break;
    case A_CHAT_INFO:
        if (chat_direct(p)) {
            memcpy(p->contact_key, p->chat_key, MC_GATE_MESH_KEY_LEN);
            p->contact_from = S_CHAT;
            show(p, S_CONTACT);
        } else {
            show(p, S_CHANNEL);
        }
        break;
    case A_REPLY:
        if (find_message(p, p->msg_seq) && p->msg.m.channel != MC_GATE_MESH_DIRECT) {
            snprintf(p->reply, sizeof(p->reply), "@[%s] ", p->msg.m.peer);
        }
        show(p, S_CHAT);
        break;
    case A_RESEND:
        err = mc_gate_mesh_resend(p->app, p->msg_seq);
        p->hint = err == MC_OK ? "Erneut gesendet." : "Senden ging nicht.";
        show(p, S_MESSAGE);
        break;
    case A_BLOCK:
        if (find_message(p, p->msg_seq) && confirmed(p, id, "Wirklich blockieren? Nochmal tippen")) {
            err = mc_gate_mesh_block(p->app, p->msg.m.peer, true);
            p->hint = err == MC_OK     ? "Blockiert: Nachrichten dieses Namens kommen nicht mehr an."
                      : err == MC_ERR_FULL ? "Zu viele Blockierte: erst jemanden freigeben."
                                           : "Blockieren ging nicht.";
            show(p, S_CHAT);
        }
        break;
    case A_DELETE:
        if (confirmed(p, id, "Wirklich löschen? Nochmal tippen")) {
            mc_gate_mesh_message_delete(p->app, p->msg_seq);
            show(p, p->screen == S_MESSAGE ? S_CHAT : p->screen);
        }
        break;
    case A_CONTACT:
        if (tap->arg < MAX_CONTACTS_SHOWN) {
            memcpy(p->contact_key, p->keys[tap->arg], MC_GATE_MESH_KEY_LEN);
            p->contact_from = S_CONTACTS;
            p->share_shown = false;
            show(p, S_CONTACT);
        }
        break;
    case A_FILTER:
        p->filter = (uint8_t)((p->filter + 1) % F_COUNT_);
        show(p, S_CONTACTS);
        break;
    case A_SORT:
        p->sort_by_name = !p->sort_by_name;
        show(p, S_CONTACTS);
        break;
    case A_WRITE:
        if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) == MC_OK) {
            open_chat(p, MC_GATE_MESH_DIRECT, p->contact_key, p->info.name);
        }
        break;
    case A_FAVOURITE:
    case A_MUTE:
        if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) == MC_OK) {
            uint8_t bit = tap->action == A_FAVOURITE ? MC_GATE_MESH_CF_FAVOURITE : MC_GATE_MESH_CF_MUTED;
            uint8_t flags = p->info.flags & (MC_GATE_MESH_CF_FAVOURITE | MC_GATE_MESH_CF_MUTED);
            flags = value ? (uint8_t)(flags | bit) : (uint8_t)(flags & ~bit);
            mc_gate_mesh_contact_set_flags(p->app, p->contact_key, flags);
        }
        break;
    case A_RESET_PATH:
        err = mc_gate_mesh_reset_path(p->app, p->contact_key);
        p->hint = err == MC_OK ? "Weg vergessen: Die nächste Nachricht sucht einen neuen." : "Ging nicht.";
        show(p, S_CONTACT);
        break;
    case A_SHARE:
        p->share_shown = true;
        show(p, p->screen);
        break;
    case A_FORGET:
        if (confirmed(p, id, "Wirklich vergessen? Nochmal tippen")) {
            err = mc_gate_mesh_contact_remove(p->app, p->contact_key);
            p->hint = err == MC_OK ? "Kontakt vergessen. Er erscheint wieder, wenn er sich bekannt macht."
                                   : "Vergessen ging nicht.";
            show(p, S_CONTACTS);
        }
        break;
    case A_NOTIFY:
    case A_KEEP: {
        mc_gate_mesh_channel_prefs_t prefs = {0};
        mc_gate_mesh_channel_prefs(p->app, p->chat_channel, &prefs);
        if (tap->action == A_NOTIFY) {
            prefs.notify = (uint8_t)((prefs.notify + 1) % 3);
        } else {
            size_t k = 0, n = sizeof(KEEP_DAYS) / sizeof(KEEP_DAYS[0]);
            while (k < n && KEEP_DAYS[k] != prefs.keep_days) {
                k++;
            }
            prefs.keep_days = KEEP_DAYS[(k + 1) % n];
        }
        mc_gate_mesh_channel_set_prefs(p->app, p->chat_channel, &prefs);
        show(p, S_CHANNEL);
        break;
    }
    case A_UNBLOCK: {
        char name[32];
        if (mc_gate_mesh_blocked(p->app, (uint32_t)tap->arg, name) == MC_OK) {
            mc_gate_mesh_block(p->app, name, false);
        }
        show(p, S_CHANNEL);
        break;
    }
    case A_CLEAR:
        if (confirmed(p, id, "Ganzen Verlauf löschen? Nochmal tippen")) {
            mc_gate_mesh_chat_clear(p->app, p->chat_channel, p->chat_key);
            p->hint = "Verlauf gelöscht.";
            show(p, p->chat_channel == MC_GATE_MESH_GONE ? S_HOME : S_CHAT);
        }
        break;
    case A_REMOVE_CHANNEL:
        if (confirmed(p, id, "Wirklich entfernen? Nochmal tippen")) {
            err = mc_gate_mesh_channel_remove(p->app, p->chat_channel);
            p->hint = err == MC_OK ? "Kanal entfernt." : "Entfernen ging nicht.";
            show(p, S_HOME);
        }
        break;
    case A_ADVERT:
    case A_ADVERT_LOCAL:
        err = tap->action == A_ADVERT ? mc_gate_mesh_advert(p->app) : mc_gate_mesh_advert_local(p->app);
        mc_gate_ui_set_text(p->app, id, err == MC_OK ? "Bekannt gemacht" : "Senden ging nicht");
        break;
    case A_NEW_CONTACTS: {
        mc_gate_mesh_prefs_t prefs = {.notify_new_contacts = value != 0};
        mc_gate_mesh_set_prefs(p->app, &prefs);
        break;
    }
    }
}

mc_err_t app_meshcore_main(mc_app_t *app)
{
    page_t *p = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, sizeof(*p));
    if (!p) {
        return MC_ERR_NO_MEM;
    }
    memset(p, 0, sizeof(*p));
    p->app = app;
    mc_ui_id_t probe = 0;
    mc_err_t err = mc_gate_ui_add(app, MC_UI_ROOT, MC_UI_TEXT, "", &probe);
    if (err != MC_OK) {
        mc_gate_mem_free(app, p);
        return err == MC_ERR_NOT_SUPPORTED ? MC_OK : err;
    }
    mc_gate_ui_remove(app, probe);
    quick_load(p);
    show(p, S_HOME);

    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, POLL_MS);
        if (err == MC_ERR_TIMEOUT) {
            /* new, read or delivered messages, new contacts: show them (not while typing a search) */
            if (p->screen != S_ADD && p->screen != S_SEARCH && log_signature(p) != p->seen) {
                show(p, p->screen);
            }
            continue;
        }
        if (err != MC_OK || ev.kind == MC_UI_EV_QUIT) {
            break;
        }
        if (ev.kind == MC_UI_EV_FOREGROUND) {
            show(p, p->screen);
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->input && p->input) {
            on_input(p);
        } else if (ev.kind == MC_UI_EV_CLICK || ev.kind == MC_UI_EV_CHANGE) {
            for (int i = 0; i < p->n_taps; i++) {
                if (p->taps[i].id == ev.id) {
                    tap_t t = p->taps[i]; /* the page may be rebuilt */
                    if (p->confirm && p->confirm != ev.id) {
                        p->confirm = 0;
                    }
                    on_click(p, ev.id, &t, ev.value);
                    break;
                }
            }
        }
    }
    draft_save(p);
    mc_gate_mem_free(app, p);
    return err == MC_OK ? MC_OK : err;
}
