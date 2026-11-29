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
 * favourite, mute, ping, trace, path by hand, share as QR code and link,
 * forget), adding contacts by key or link (also from clipboard.txt on the
 * card), channel settings (rename, share, notifications, retention,
 * participants, blocked senders, clear, remove), search over all messages and
 * the node settings (name, own position, automatic advert, flood scope, export
 * and import). Repeaters, rooms and sensors: login, status, telemetry, regions
 * and a console for commands; rooms show their posts in their chat. Every
 * contact can be asked for telemetry. Positions: contacts by distance and
 * direction from the own position.
 */
#include <stdio.h>
#include <string.h>

#include "app_meshcore.h"

const mc_app_manifest_t app_meshcore_manifest = {
    .id = "os.mosscode.meshcore",
    .name = "MeshCore",
    .version = "0.6.0",
    .caps = MC_CAP_LORA_TX | MC_CAP_LORA_RX | MC_CAP_SD, /* SD: links in clipboard.txt */
    .psram_kib = 32,
    .stack_kib = 8,
    .icon = MC_ICON_TOWER,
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
    LINK_MAX = 256,
    CLIP_MAX = 1024,      /* bytes of clipboard.txt read */
};

#define CLIPBOARD "clipboard.txt"

typedef enum {
    S_HOME, S_CHAT, S_MESSAGE, S_CONTACTS, S_CONTACT, S_CHANNEL, S_SETTINGS, S_QUICK, S_SEARCH, S_ADD,
    S_NEW_CONTACT, S_REMOTE, S_CONSOLE, S_MAP,
} screen_t;

typedef enum {
    A_NONE, A_BACK, A_CHAT, A_CONTACTS, A_ADD, A_SEARCH, A_SETTINGS, A_UNREAD_ONLY,
    A_MESSAGE, A_OLDER, A_QUICK, A_CHAT_INFO, A_REPLY, A_RESEND, A_BLOCK, A_DELETE,
    A_CONTACT, A_FILTER, A_SORT, A_WRITE, A_FAVOURITE, A_MUTE, A_RESET_PATH, A_SHARE, A_FORGET,
    A_NOTIFY, A_KEEP, A_UNBLOCK, A_CLEAR, A_REMOVE_CHANNEL,
    A_ADVERT, A_ADVERT_LOCAL, A_NEW_CONTACTS, A_EDIT_QUICK, A_QUICK_PICK,
    A_NEW_CONTACT, A_NEW_TYPE, A_CLIPBOARD, A_COPY, A_PING, A_TRACE, A_SHARE_POS, A_AUTO_ADVERT,
    A_REMOTE, A_LOGIN_GUEST, A_LOGOUT, A_STATUS, A_TELEMETRY, A_REGIONS, A_CONSOLE, A_REGION_PICK, A_CLI_PICK,
    A_MAP, A_SCOPE_CLEAR, A_EXPORT, A_IMPORT,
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
    mc_ui_id_t input2;           /* a second one (position, key, password), 0 none */
    mc_ui_id_t input3;           /* a third one (scope), 0 none */
    mc_ui_id_t confirm;          /* tapped once, waiting for the second tap */
    const char *hint;            /* result of the last action, shown once */
    char hint_buf[128];          /* for hints with numbers */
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
    bool probing;                /* a ping or trace of this contact was started here */
    uint8_t probe_seen;          /* its state when the page was built */
    bool remote_mine;            /* a login or request to this contact was started here */
    uint8_t remote_seen;         /* its state when the page was built */
    char new_name[32];           /* new contact: the name typed first */
    uint8_t new_type;            /* new contact: 0 chat .. 3 sensor */
    char query[MC_UI_INPUT_BUF];
    bool quick_pick;             /* quick messages: tap sends (else: tap deletes) */
    char quick[QUICK_MAX][QUICK_LEN];
    int n_quick;
    uint8_t keys[MAX_CONTACTS_SHOWN][MC_GATE_MESH_KEY_LEN];

    chat_t chats[MAX_CHATS];
    int n_chats;
    mc_gate_mesh_message_ex_t msg;   /* scratch, too big for the stack */
    mc_gate_mesh_contact_info_t info;
    mc_gate_mesh_remote_t remote;
    char text[512];
    char link[LINK_MAX];
    char clip[CLIP_MAX + 1];
} page_t;

static const char *const TYPE_NAMES[] = {"?", "Chat", "Repeater", "Raum", "Sensor"};
static const char *const FILTER_NAMES[F_COUNT_] = {"alle", "Favoriten", "Chats", "Repeater", "Räume", "Sensoren"};
static const uint8_t KEEP_DAYS[] = {0, 1, 7, 30};
static const uint16_t ADVERT_HOURS[] = {0, 1, 6, 12, 24};
static const char *const DEFAULT_QUICK[] = {"OK", "Bin unterwegs", "Alles gut hier", "Melde mich später",
                                            "Wo bist du?"};
static const char CLI_CHIPS[] = "ver|clock|clock sync|neighbors|get radio|advert";
static const char *const ROLE_NAMES[4] = {"Gast", "nur lesen", "lesen und schreiben", "Admin"};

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

/* Console lines (commands to a repeater or room and their replies) are not chat. */
static bool is_cli(const mc_gate_mesh_message_ex_t *x)
{
    return (x->flags & MC_GATE_MESH_MSGF_CLI) != 0;
}

/* Contacts that answer a login: repeater, room, sensor. */
static bool is_server(uint8_t type)
{
    return type >= 2 && type <= 4;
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

static mc_ui_id_t icon_item(page_t *p, mc_ui_id_t list, const char *text, const char *icon, action_t action,
                            int32_t arg)
{
    mc_ui_id_t id = item(p, list, text, action, arg);
    if (id && icon) {
        mc_gate_ui_set_icon(p->app, id, icon);
    }
    return id;
}

static mc_ui_id_t toggle(page_t *p, mc_ui_id_t parent, const char *text, const char *icon, bool on, action_t action)
{
    mc_ui_id_t id = add(p, parent, MC_UI_SWITCH, text);
    mc_gate_ui_set_value(p->app, id, on);
    if (icon) {
        mc_gate_ui_set_icon(p->app, id, icon);
    }
    on_tap(p, id, action, 0);
    return id;
}

static mc_ui_id_t input(page_t *p, mc_ui_id_t parent, const char *placeholder)
{
    p->input = add(p, parent, MC_UI_INPUT, placeholder);
    return p->input;
}

/* Initials for a round icon: first letters of the first two words. */
static void initials(const char *name, char out[8])
{
    size_t o = 0;
    const char *c = name;
    for (int word = 0; word < 2 && o < 6; word++) {
        while (*c == ' ' || *c == '#' || *c == '@' || *c == '-') {
            c++;
        }
        if (!*c) {
            break;
        }
        size_t n = 1;
        while (((unsigned char)c[n] & 0xC0) == 0x80) {
            n++;
        }
        memcpy(out + o, c, n);
        o += n;
        const char *sp = strchr(c, ' ');
        if (!sp) {
            break;
        }
        c = sp;
    }
    out[o] = '\0';
    for (size_t i = 0; i < o; i++) {
        if (out[i] >= 'a' && out[i] <= 'z') {
            out[i] = (char)(out[i] - 'a' + 'A');
        }
    }
    if (!o) {
        memcpy(out, "?", 2);
    }
}

static void clear(page_t *p, screen_t screen)
{
    for (int i = 0; i < p->n_root; i++) {
        mc_gate_ui_remove(p->app, p->root[i]);
    }
    p->n_root = p->n_taps = 0;
    p->input = p->input2 = p->input3 = p->confirm = 0;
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
        if (is_cli(&p->msg)) {
            continue;
        }
        chat_t *c = chat_find(p, m->channel, m->key);
        if (!c && m->channel == MC_GATE_MESH_DIRECT) {
            /* named after the contact: in a room, peer is the author of a post */
            bool known = mc_gate_mesh_contact_info(p->app, m->key, &p->info) == MC_OK;
            c = chat_add(p, m->channel, m->key,
                         known ? p->info.name : (p->msg.flags & MC_GATE_MESH_MSGF_ROOM) ? "Raum" : m->peer);
        } else if (!c && m->channel == MC_GATE_MESH_GONE) {
            c = chat_add(p, m->channel, NULL, "Entfernte Kanäle");
        }
        if (!c) {
            continue;
        }
        if (!c->newest) {
            c->newest = m->seq;
            const char *who = m->state != MC_GATE_MESH_IN                                    ? "Ich"
                              : m->channel != MC_GATE_MESH_DIRECT                          ? m->peer
                              : (p->msg.flags & MC_GATE_MESH_MSGF_ROOM) ? m->peer : NULL;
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

/* Icon of a conversation: the public channel, a channel, removed channels, or a contact's initials. */
static void chat_icon(const chat_t *c, char out[8])
{
    if (c->channel == 0) {
        memcpy(out, MC_ICON_TOWER, sizeof(MC_ICON_TOWER));
    } else if (c->channel == MC_GATE_MESH_GONE) {
        memcpy(out, MC_ICON_TRASH, sizeof(MC_ICON_TRASH));
    } else if (c->channel != MC_GATE_MESH_DIRECT) {
        memcpy(out, MC_ICON_HASHTAG, sizeof(MC_ICON_HASHTAG));
    } else {
        initials(c->name, out);
    }
}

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
        toggle(p, MC_UI_ROOT, p->text, MC_ICON_BELL, p->unread_only, A_UNREAD_ONLY);
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < p->n_chats; i++) {
        const chat_t *c = &p->chats[i];
        if (p->unread_only && !c->unread) {
            continue;
        }
        char icon[8];
        chat_icon(c, icon);
        snprintf(p->text, sizeof(p->text), "%s%s\n%s", c->name, c->mention ? " @" : "",
                 c->preview[0] ? c->preview : "Noch keine Nachrichten");
        mc_ui_id_t id = icon_item(p, list, p->text, icon, A_CHAT, i);
        mc_gate_ui_set_value(p->app, id, c->unread);
    }
    mc_ui_id_t nav = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    snprintf(p->text, sizeof(p->text), "Kontakte (%u)\nNeuer Chat, Details, Favoriten", (unsigned)info.contacts);
    icon_item(p, nav, p->text, MC_ICON_USER, A_CONTACTS, 0);
    icon_item(p, nav, "Positionen\nKontakte nach Entfernung und Richtung", MC_ICON_GPS, A_MAP, 0);
    icon_item(p, nav, "Kanal hinzufügen", MC_ICON_HASHTAG, A_ADD, 0);
    icon_item(p, nav, "Nachrichten durchsuchen", MC_ICON_SEARCH, A_SEARCH, 0);
    icon_item(p, nav, "Einstellungen", MC_ICON_SETTINGS, A_SETTINGS, 0);
}

/* Small line under a bubble: sender (channels), time, path or state. */
static void caption(page_t *p, const mc_gate_mesh_message_ex_t *x, char *out, size_t size)
{
    const mc_gate_mesh_message_t *m = &x->m;
    bool own = m->state != MC_GATE_MESH_IN, direct = m->channel == MC_GATE_MESH_DIRECT;
    bool post = (x->flags & MC_GATE_MESH_MSGF_ROOM) != 0;
    size_t o = 0;
    out[0] = '\0';
    if (!own && (!direct || post) && m->peer[0]) {
        o += (size_t)snprintf(out + o, size - o, "%s · ", m->peer);
    }
    mc_datetime_t dt;
    if (local_time(p, m->time, &dt) && o < size) {
        o += (size_t)snprintf(out + o, size - o, "%02d:%02d", dt.hour, dt.minute);
    }
    const char *sep = o ? " · " : "";
    if (o >= size) {
        return;
    }
    if (m->state == MC_GATE_MESH_DELIVERED) {
        snprintf(out + o, size - o, "%szugestellt", sep);
    } else if (m->state == MC_GATE_MESH_FAILED) {
        snprintf(out + o, size - o, "%snicht zugestellt", sep);
    } else if (m->state == MC_GATE_MESH_SENT && direct) {
        if (x->attempt > 1) {
            snprintf(out + o, size - o, "%sVersuch %u von %u", sep, x->attempt, MC_GATE_MESH_ATTEMPTS);
        } else {
            snprintf(out + o, size - o, "%sgesendet", sep);
        }
    } else if (own && x->repeats) {
        snprintf(out + o, size - o, "%s%u× wiederholt", sep, x->repeats);
    } else if (!own && x->hops != 0xFF) {
        if (x->hops == 0) {
            snprintf(out + o, size - o, "%sdirekt", sep);
        } else {
            snprintf(out + o, size - o, "%s%u %s", sep, x->hops, x->hops == 1 ? "Sprung" : "Sprünge");
        }
    }
}

/* One line for lists (search): sender, time, text. */
static void message_line(page_t *p, const mc_gate_mesh_message_ex_t *x, char *out, size_t size)
{
    const mc_gate_mesh_message_t *m = &x->m;
    char t[16] = "";
    mc_datetime_t dt;
    if (local_time(p, m->time, &dt)) {
        snprintf(t, sizeof(t), " · %02d:%02d", dt.hour, dt.minute);
    }
    const char *who = m->state != MC_GATE_MESH_IN ? "Ich" : m->peer[0] ? m->peer : "?";
    snprintf(out, size, "%s%s\n%s", who, t, m->text);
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

    /* Head: who or what this chat is; a tap opens its details. */
    char sub[48], icon[8];
    chat_t self = {.channel = p->chat_channel};
    snprintf(self.name, sizeof(self.name), "%s", p->chat_name);
    chat_icon(&self, icon);
    if (direct) {
        if (mc_gate_mesh_contact_info(p->app, p->chat_key, &p->info) != MC_OK) {
            snprintf(sub, sizeof(sub), "nicht mehr in den Kontakten");
        } else if (p->info.type == 3) {
            mc_gate_mesh_session_t ss;
            snprintf(sub, sizeof(sub), "Raum · %s", mc_gate_mesh_session(p->app, p->chat_key, &ss) == MC_OK
                                                        ? "angemeldet · Details"
                                                        : "erst anmelden (Details)");
        } else if (p->info.path_len == 0xFF) {
            snprintf(sub, sizeof(sub), "Weg unbekannt · Details");
        } else if (p->info.path_len == 0) {
            snprintf(sub, sizeof(sub), "direkt · Details");
        } else {
            snprintf(sub, sizeof(sub), "%u Sprünge · Details", p->info.path_len);
        }
    } else if (gone) {
        snprintf(sub, sizeof(sub), "Verlauf entfernter Kanäle");
    } else {
        snprintf(sub, sizeof(sub), "%s · Einstellungen", p->chat_channel == 0 ? "alle in Reichweite" : "Kanal");
    }
    mc_ui_id_t head = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    snprintf(p->text, sizeof(p->text), "%s\n%s", p->chat_name, sub);
    icon_item(p, head, p->text, icon, gone ? A_NONE : A_CHAT_INFO, 0);
    hint(p);

    /* indices of this chat's messages, newest first */
    uint32_t idx[CHAT_PAGE + 1];
    int n = 0, skip = p->older * CHAT_PAGE;
    for (uint32_t i = 0; n <= CHAT_PAGE && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        if (in_chat(p, &p->msg.m) && !is_cli(&p->msg) && skip-- <= 0) {
            idx[n++] = i;
        }
    }
    bool more = n > CHAT_PAGE;
    n = more ? CHAT_PAGE : n;
    if (more) {
        on_tap(p, add(p, MC_UI_ROOT, MC_UI_BUTTON, "↑ Ältere Nachrichten"), A_OLDER, 1);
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
                snprintf(p->text, sizeof(p->text), "Heute");
            } else {
                snprintf(p->text, sizeof(p->text), "%s, %d.%d.", days[dt.weekday % 7], dt.day, dt.month);
            }
            add(p, MC_UI_ROOT, MC_UI_DIVIDER, p->text);
            prev = dt;
        }
        if ((p->msg.flags & MC_GATE_MESH_MSGF_UNREAD) && !unread_mark) {
            add(p, MC_UI_ROOT, MC_UI_DIVIDER, "Ungelesen");
            unread_mark = true;
        }
        char cap[96];
        caption(p, &p->msg, cap, sizeof(cap));
        snprintf(p->text, sizeof(p->text), "%s%s%s%s", (p->msg.flags & MC_GATE_MESH_MSGF_MENTION) ? "@ " : "",
                 p->msg.m.text, cap[0] ? "\n" : "", cap);
        mc_ui_id_t b = add(p, MC_UI_ROOT, MC_UI_BUBBLE, p->text);
        mc_gate_ui_set_value(p->app, b, p->msg.m.state != MC_GATE_MESH_IN);
        on_tap(p, b, A_MESSAGE, (int32_t)p->msg.m.seq);
    }
    if (p->older) {
        on_tap(p, add(p, MC_UI_ROOT, MC_UI_BUTTON, "↓ Neuere Nachrichten"), A_OLDER, -1);
    }
    if (!gone) {
        if (p->n_quick) {
            char chips[QUICK_MAX * (QUICK_LEN + 1)] = "";
            for (int i = 0; i < p->n_quick; i++) {
                size_t o = strlen(chips);
                snprintf(chips + o, sizeof(chips) - o, "%s%s", i ? "|" : "", p->quick[i]);
            }
            on_tap(p, add(p, MC_UI_ROOT, MC_UI_CHIPS, chips), A_QUICK_PICK, -1);
        }
        input(p, MC_UI_ROOT, direct ? "Nachricht …" : "Nachricht an alle im Kanal …");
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
    if (gone) {
        icon_item(p, menu, "Verlauf löschen", MC_ICON_TRASH, A_CLEAR, 0);
    }
    item(p, menu, "← Chats", A_BACK, 0);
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
    mc_ui_id_t b = add(p, MC_UI_ROOT, MC_UI_BUBBLE, m->text);
    mc_gate_ui_set_value(p->app, b, own);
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
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_TEXT, p->text);
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (!own && m->channel != MC_GATE_MESH_GONE) {
        icon_item(p, list, direct ? "Antworten" : "Antworten mit @Erwähnung", MC_ICON_COMMENT, A_REPLY, 0);
    }
    if (own && m->channel != MC_GATE_MESH_GONE && (!direct || m->state != MC_GATE_MESH_DELIVERED)) {
        icon_item(p, list, "Erneut senden", MC_ICON_REFRESH, A_RESEND, 0);
    }
    if (!own && !direct && m->peer[0]) {
        snprintf(p->text, sizeof(p->text), "%s blockieren", m->peer);
        icon_item(p, list, p->text, MC_ICON_LOCK, A_BLOCK, 0);
    }
    icon_item(p, list, "Löschen", MC_ICON_TRASH, A_DELETE, 0);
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
    snprintf(p->text, sizeof(p->text), "Zeigen: %s\nTippen wechselt den Filter", FILTER_NAMES[p->filter % F_COUNT_]);
    icon_item(p, opts, p->text, MC_ICON_SLIDERS, A_FILTER, 0);
    icon_item(p, opts, p->sort_by_name ? "Sortiert nach Name" : "Sortiert: zuletzt gehört", MC_ICON_LIST, A_SORT, 0);
    icon_item(p, opts, "Kontakt hinzufügen\nPer Schlüssel oder Link", MC_ICON_USER, A_NEW_CONTACT, 0);
    input(p, MC_UI_ROOT, p->contact_query[0] ? p->contact_query : "Name suchen …");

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
        char hops[20], t[32], icon[8];
        if (p->info.path_len == 0xFF) {
            snprintf(hops, sizeof(hops), "Weg unbekannt");
        } else if (p->info.path_len == 0) {
            snprintf(hops, sizeof(hops), "direkt");
        } else {
            snprintf(hops, sizeof(hops), "%u Sprünge", p->info.path_len);
        }
        when(p, p->info.heard, t, sizeof(t));
        snprintf(p->text, sizeof(p->text), "%s\n%s%s · %s · %s", p->info.name, rows[i].fav ? "Favorit · " : "",
                 type_name(p->info.type), hops, p->info.heard ? t : "nie gehört");
        memcpy(p->keys[i], rows[i].key, MC_GATE_MESH_KEY_LEN);
        initials(p->info.name, icon);
        icon_item(p, list, p->text, icon, A_CONTACT, i);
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

/* ---- links, keys, positions ------------------------------------------------- */

static int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Exactly @p n bytes from hex digits (spaces between them are fine). */
static bool parse_hex(const char *s, uint8_t *out, size_t n)
{
    size_t i = 0;
    while (*s) {
        if (*s == ' ') {
            s++;
            continue;
        }
        if (i >= n || hexval(s[0]) < 0 || hexval(s[1]) < 0) {
            return false;
        }
        out[i++] = (uint8_t)(hexval(s[0]) << 4 | hexval(s[1]));
        s += 2;
    }
    return i == n;
}

/* A path by hand: "A1 7F", "A1 → 7F", "A1,7F" or "direkt"; -1 if it is none. */
static int parse_path(const char *s, uint8_t out[MC_GATE_MESH_PROBE_HOPS])
{
    char w[8];
    copy(w, sizeof(w), s);
    for (char *c = w; *c; c++) {
        *c = lower(*c);
    }
    if (strcmp(w, "direkt") == 0) {
        return 0;
    }
    int n = 0;
    while (*s) {
        if (hexval(*s) < 0) { /* separators */
            s++;
            continue;
        }
        if (n >= MC_GATE_MESH_PROBE_HOPS || hexval(s[1]) < 0 || (s[2] && hexval(s[2]) >= 0)) {
            return -1; /* one byte per hop */
        }
        out[n++] = (uint8_t)(hexval(s[0]) << 4 | hexval(s[1]));
        s += 2;
    }
    return n ? n : -1;
}

static void url_encode(char *out, size_t size, const char *s)
{
    size_t o = 0;
    for (const unsigned char *c = (const unsigned char *)s; *c && o + 4 < size; c++) {
        if ((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' ||
            *c == '_' || *c == '.') {
            out[o++] = (char)*c;
        } else {
            o += (size_t)snprintf(out + o, size - o, "%%%02X", *c);
        }
    }
    out[o] = '\0';
}

/* Value of @p key in the query of @p url, percent-decoded; false if missing. */
static bool query_param(const char *url, const char *key, char *out, size_t size)
{
    size_t kn = strlen(key);
    for (const char *q = strchr(url, '?'); q; q = strchr(q, '&')) {
        q++;
        if (strncmp(q, key, kn) != 0 || q[kn] != '=') {
            continue;
        }
        size_t o = 0;
        for (const char *v = q + kn + 1; *v && *v != '&' && o + 1 < size;) {
            if (*v == '%' && hexval(v[1]) >= 0 && hexval(v[2]) >= 0) {
                out[o++] = (char)(hexval(v[1]) << 4 | hexval(v[2]));
                v += 3;
            } else {
                out[o++] = *v == '+' ? ' ' : *v;
                v++;
            }
        }
        out[o] = '\0';
        return true;
    }
    return false;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_encode(const uint8_t *in, size_t n, char *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = B64[v >> 18 & 63];
        out[o++] = B64[v >> 12 & 63];
        out[o++] = i + 1 < n ? B64[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? B64[v & 63] : '=';
    }
    out[o] = '\0';
}

/* Bytes decoded, -1 if it is not base64 or longer than @p max. */
static int b64_decode(const char *in, uint8_t *out, size_t max)
{
    uint32_t v = 0;
    int bits = 0;
    size_t n = 0;
    for (; *in && *in != '='; in++) {
        const char *c = strchr(B64, *in);
        if (!c) {
            return -1;
        }
        v = v << 6 | (uint32_t)(c - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= max) {
                return -1;
            }
            out[n++] = (uint8_t)(v >> bits);
        }
    }
    return (int)n;
}

/* "meshcore://contact/add?name=…&public_key=…&type=…" as the MeshCore apps share it. */
static void contact_link(char *out, size_t size, const char *name, const uint8_t pub[32], uint8_t type)
{
    char enc[3 * 32 + 1], k[65];
    url_encode(enc, sizeof(enc), name);
    hex(k, pub, 32);
    snprintf(out, size, "meshcore://contact/add?name=%s&public_key=%s&type=%u", enc, k, type);
}

/* "meshcore://channel/add?name=…&secret=…" (the key in hex); false if the key is broken. */
static bool channel_link(char *out, size_t size, const mc_gate_mesh_channel_t *ch)
{
    uint8_t secret[32];
    int n = b64_decode(ch->psk, secret, sizeof(secret));
    if (n != 16 && n != 32) {
        return false;
    }
    char enc[3 * 32 + 1], k[65];
    url_encode(enc, sizeof(enc), ch->name);
    hex(k, secret, (size_t)n);
    snprintf(out, size, "meshcore://channel/add?name=%s&secret=%s", enc, k);
    return true;
}

typedef enum { L_NONE, L_CONTACT, L_CHANNEL } link_kind_t;

/* Adds the contact or channel of a MeshCore link; L_NONE if it is not one.
 * A contact's key goes to p->contact_key, a channel's slot to @p slot. */
static link_kind_t import_link(page_t *p, const char *t, mc_err_t *err, uint32_t *slot)
{
    char name[96], val[80], nm[32];
    *err = MC_ERR_INVALID_ARG;
    if (strncmp(t, "meshcore://contact/add?", 23) == 0) {
        uint8_t pub[32];
        uint32_t type = 1;
        if (query_param(t, "type", val, sizeof(val))) {
            type = val[0] >= '1' && val[0] <= '4' && !val[1] ? (uint32_t)(val[0] - '0') : 0;
        }
        if (query_param(t, "name", name, sizeof(name)) && query_param(t, "public_key", val, sizeof(val)) &&
            parse_hex(val, pub, sizeof(pub)) && type) {
            copy(nm, sizeof(nm), name);
            *err = mc_gate_mesh_contact_add(p->app, pub, nm, type);
            memcpy(p->contact_key, pub, MC_GATE_MESH_KEY_LEN);
        }
        return L_CONTACT;
    }
    if (strncmp(t, "meshcore://channel/add?", 23) == 0) {
        uint8_t secret[32];
        char psk[48];
        if (query_param(t, "name", name, sizeof(name)) && query_param(t, "secret", val, sizeof(val))) {
            size_t bytes = strlen(val) / 2;
            if ((bytes == 16 || bytes == 32) && parse_hex(val, secret, bytes)) {
                b64_encode(secret, bytes, psk);
                copy(nm, sizeof(nm), name);
                *err = mc_gate_mesh_channel_add(p->app, nm, psk, slot);
            }
        }
        return L_CHANNEL;
    }
    return L_NONE;
}

/* Reads the links in clipboard.txt (one per line) and adds them. */
static void import_clipboard(page_t *p)
{
    size_t got = 0;
    mc_err_t err = mc_gate_fs_read(p->app, MC_FS_AREA_DATA, CLIPBOARD, 0, p->clip, CLIP_MAX, &got);
    if (err != MC_OK) {
        p->hint = err == MC_ERR_NOT_SUPPORTED ? "Keine Speicherkarte."
                                              : "Kein clipboard.txt im Ordner data/" "os.mosscode.meshcore der Karte.";
        return;
    }
    p->clip[got] = '\0';
    int contacts = 0, channels = 0, failed = 0;
    for (char *line = p->clip; line && *line;) {
        char *next = strchr(line, '\n');
        if (next) {
            *next++ = '\0';
        }
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) {
            line[--n] = '\0';
        }
        while (*line == ' ') {
            line++;
        }
        uint32_t slot = 0;
        link_kind_t k = *line ? import_link(p, line, &err, &slot) : L_NONE;
        if (k != L_NONE && err == MC_OK) {
            contacts += k == L_CONTACT;
            channels += k == L_CHANNEL;
        } else if (k != L_NONE) {
            failed++;
        }
        line = next;
    }
    snprintf(p->hint_buf, sizeof(p->hint_buf), "Von der Karte geladen – Kontakte: %d, Kanäle: %d%s", contacts,
             channels, failed ? ". Einige Links waren ungültig oder es war kein Platz." : ".");
    p->hint = p->hint_buf;
}

/* Millionths of a degree as "52.520008". */
static void coord(char *out, size_t size, int32_t e6)
{
    long a = e6 < 0 ? -(long)e6 : e6;
    snprintf(out, size, "%s%ld.%06ld", e6 < 0 ? "-" : "", a / 1000000, a % 1000000);
}

/* One coordinate of "52.52, 13.405" (decimal point); moves @p sp past it. */
static bool parse_coord(const char **sp, int32_t limit, int32_t *out)
{
    const char *s = *sp;
    while (*s == ' ' || *s == ',' || *s == ';') {
        s++;
    }
    bool neg = *s == '-';
    if (*s == '-' || *s == '+') {
        s++;
    }
    if (*s < '0' || *s > '9') {
        return false;
    }
    int64_t v = 0;
    for (; *s >= '0' && *s <= '9'; s++) {
        v = v * 10 + (*s - '0');
        if (v > 180) {
            return false;
        }
    }
    v *= 1000000;
    if (*s == '.') {
        int64_t f = 100000;
        for (s++; *s >= '0' && *s <= '9'; s++) {
            v += (*s - '0') * f;
            f /= 10;
        }
    }
    if (v > limit) {
        return false;
    }
    *out = (int32_t)(neg ? -v : v);
    *sp = s;
    return true;
}

/* Tenths of a dB as "7,5" (SNR comes in quarters). */
static void snr_text(char *out, size_t size, int8_t x4)
{
    int t = x4 * 10 / 4;
    snprintf(out, size, "%s%d,%d", t < 0 ? "-" : "", (t < 0 ? -t : t) / 10, (t < 0 ? -t : t) % 10);
}

/* The link the screen shares: own contact, a contact or a channel. */
static bool share_link(page_t *p, char *out, size_t size)
{
    mc_gate_mesh_info_t info;
    mc_gate_mesh_channel_t ch;
    uint8_t pub[32];
    switch (p->screen) {
    case S_SETTINGS:
        if (mc_gate_mesh_info(p->app, &info) != MC_OK || mc_gate_mesh_self_pub(p->app, pub) != MC_OK) {
            return false;
        }
        contact_link(out, size, info.name, pub, 1);
        return true;
    case S_CONTACT:
        if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) != MC_OK) {
            return false;
        }
        contact_link(out, size, p->info.name, p->info.pub, p->info.type);
        return true;
    case S_CHANNEL:
        return mc_gate_mesh_channel(p->app, p->chat_channel, &ch) == MC_OK && channel_link(out, size, &ch);
    default:
        return false;
    }
}

/* QR code and link to share, and copying it to the card. */
static void share_card(page_t *p, const char *title)
{
    if (!share_link(p, p->link, sizeof(p->link))) {
        return;
    }
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, title);
    add(p, card, MC_UI_QR, p->link);
    add(p, card, MC_UI_TEXT, "Mit der MeshCore-App scannen, oder den Link weitergeben:");
    add(p, card, MC_UI_TEXT, p->link);
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, list, "Auf die Karte kopieren\nAls clipboard.txt im Ordner der App", MC_ICON_FILE, A_COPY, 0);
}

/* State of the probe as the page shows it, to notice when it changes. */
static uint8_t probe_state(page_t *p)
{
    mc_gate_mesh_probe_t r;
    return p->probing && mc_gate_mesh_probe(p->app, &r) == MC_OK ? r.state : 0;
}

/* Result of the last ping or trace of the open contact. */
static void probe_card(page_t *p)
{
    mc_gate_mesh_probe_t r;
    p->probe_seen = probe_state(p);
    if (!p->probing || mc_gate_mesh_probe(p->app, &r) != MC_OK || r.kind == MC_GATE_MESH_PROBE_NONE ||
        memcmp(r.key, p->contact_key, MC_GATE_MESH_KEY_LEN) != 0) {
        return;
    }
    bool ping = r.kind == MC_GATE_MESH_PROBE_PING;
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, ping ? "Ping" : "Trace");
    if (r.state == MC_GATE_MESH_PROBE_WAITING) {
        add(p, card, MC_UI_TEXT, "Warte auf Antwort …");
        return;
    }
    if (r.state == MC_GATE_MESH_PROBE_NO_ANSWER) {
        add(p, card, MC_UI_TEXT,
            ping ? "Keine Antwort. Der Kontakt ist nicht in Reichweite oder antwortet nicht auf Pings."
                 : "Keine Antwort: Ein Repeater auf dem Weg hat nicht weitergegeben.");
        return;
    }
    size_t o = (size_t)snprintf(p->text, sizeof(p->text), "Antwort nach %u,%u s", (unsigned)(r.rtt_ms / 1000),
                                (unsigned)(r.rtt_ms % 1000 / 100));
    if (ping) {
        if (r.out_hops == 0 && r.back_hops == 0) {
            o += (size_t)snprintf(p->text + o, sizeof(p->text) - o, "\nDirekt in Reichweite (Weg übernommen)");
        } else {
            o += (size_t)snprintf(p->text + o, sizeof(p->text) - o, "\n%u Sprünge hin, %u zurück (Weg übernommen)",
                                  r.out_hops, r.back_hops);
        }
        if (r.battery_mv) {
            snprintf(p->text + o, sizeof(p->text) - o, "\nAkku %u,%02u V", r.battery_mv / 1000,
                     r.battery_mv % 1000 / 10);
        }
    } else {
        char snr[12];
        for (unsigned i = 0; i < r.n && i < MC_GATE_MESH_PROBE_HOPS && o < sizeof(p->text); i++) {
            snr_text(snr, sizeof(snr), r.snr_x4[i]);
            o += (size_t)snprintf(p->text + o, sizeof(p->text) - o, "\n→ %02X hörte mit %s dB", r.hash[i], snr);
        }
        snr_text(snr, sizeof(snr), r.snr_x4[r.n < MC_GATE_MESH_PROBE_HOPS ? r.n : MC_GATE_MESH_PROBE_HOPS]);
        if (o < sizeof(p->text)) {
            snprintf(p->text + o, sizeof(p->text) - o, "\n← hier mit %s dB", snr);
        }
    }
    add(p, card, MC_UI_TEXT, p->text);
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
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    snprintf(p->text, sizeof(p->text), "Typ: %s\nZuletzt gehört: %s\nWeg: %s\nPosition: %s", type_name(c->type),
             c->heard ? t : "nie", path, pos);
    add(p, card, MC_UI_TEXT, p->text);
    add(p, card, MC_UI_DIVIDER, "Schlüssel");
    snprintf(p->text, sizeof(p->text), "%s\n%s", k1, k2);
    add(p, card, MC_UI_TEXT, p->text);
    mc_ui_id_t sw = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    toggle(p, sw, "Favorit", MC_ICON_STAR, (c->flags & MC_GATE_MESH_CF_FAVOURITE) != 0, A_FAVOURITE);
    toggle(p, sw, "Stumm (keine Mitteilungen)", MC_ICON_MOON, (c->flags & MC_GATE_MESH_CF_MUTED) != 0, A_MUTE);
    if (p->share_shown) {
        share_card(p, "Kontakt teilen");
    }

    /* the way there: ping, trace, by hand */
    bool can_trace = c->path_len != 0xFF && c->hash_size == 1 && (c->path_len > 0 || c->type == 2 || c->type == 3);
    uint8_t type = c->type, path_len = c->path_len;
    mc_ui_id_t tools = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, tools, "Ping\nSucht den Weg und fragt den Akku ab", MC_ICON_SEARCH, A_PING, 0);
    if (can_trace) {
        icon_item(p, tools, "Trace\nSignal an jedem Sprung, hin und zurück", MC_ICON_TOWER, A_TRACE, 0);
    }
    if (is_server(type)) {
        icon_item(p, tools, "Verwaltung\nAnmelden, Status, Telemetrie, Konsole", MC_ICON_SETTINGS, A_REMOTE, 0);
    } else {
        icon_item(p, tools, "Telemetrie\nAkku, Position und Sensoren abfragen", MC_ICON_SLIDERS, A_REMOTE, 0);
    }
    probe_card(p);
    input(p, MC_UI_ROOT, "Weg von Hand: z. B. A1 7F oder direkt");

    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (type == 1 || type == 3) {
        icon_item(p, list, type == 3 ? "Beiträge im Raum" : "Nachricht schreiben", MC_ICON_COMMENT, A_WRITE, 0);
    }
    if (path_len != 0xFF) {
        icon_item(p, list, "Weg zurücksetzen\nDie nächste Nachricht sucht einen neuen", MC_ICON_REFRESH,
                  A_RESET_PATH, 0);
    }
    if (!p->share_shown) {
        icon_item(p, list, "Als Link teilen", MC_ICON_SEND, A_SHARE, 0);
    }
    icon_item(p, list, "Kontakt vergessen", MC_ICON_TRASH, A_FORGET, 0);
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
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    if (p->chat_channel == 0) {
        add(p, card, MC_UI_TEXT, "Der öffentliche Kanal erreicht jedes MeshCore-Gerät in Reichweite.");
    } else if (ch.name[0] == '#') {
        add(p, card, MC_UI_TEXT, "Offener Kanal: Jedes MeshCore-Gerät findet ihn unter diesem Namen.");
    } else {
        add(p, card, MC_UI_TEXT, "Privater Kanal. Schlüssel zum Weitergeben:");
        add(p, card, MC_UI_TEXT, ch.psk);
    }
    if (p->chat_channel != 0) {
        input(p, card, "Umbenennen …");
        if (p->share_shown) {
            share_card(p, "Kanal teilen");
        } else {
            mc_ui_id_t sh = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
            icon_item(p, sh, "Kanal teilen\nAls QR-Code und Link", MC_ICON_SEND, A_SHARE, 0);
        }
    }

    card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_TEXT, "Mitteilungen");
    mc_ui_id_t c = add(p, card, MC_UI_CHOICE, "Alle|Nur @|Keine");
    mc_gate_ui_set_value(p->app, c, prefs.notify);
    on_tap(p, c, A_NOTIFY, 0);
    add(p, card, MC_UI_TEXT, "Aufbewahren");
    c = add(p, card, MC_UI_CHOICE, "immer|1 Tag|7 Tage|30 Tage");
    for (size_t k = 0; k < sizeof(KEEP_DAYS) / sizeof(KEEP_DAYS[0]); k++) {
        if (KEEP_DAYS[k] == prefs.keep_days) {
            mc_gate_ui_set_value(p->app, c, (int32_t)k);
        }
    }
    on_tap(p, c, A_KEEP, 0);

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
    add(p, card, MC_UI_TEXT, n ? p->text : "Noch niemand gehört.");

    char blocked[32];
    mc_ui_id_t bl = 0;
    for (uint32_t i = 0; mc_gate_mesh_blocked(p->app, i, blocked) == MC_OK; i++) {
        if (!bl) {
            add(p, MC_UI_ROOT, MC_UI_TEXT, "Blockiert (in allen Kanälen, tippen gibt frei):");
            bl = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
        }
        icon_item(p, bl, blocked, MC_ICON_LOCK, A_UNBLOCK, (int32_t)i);
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, menu, "Verlauf löschen", MC_ICON_TRASH, A_CLEAR, 0);
    if (p->chat_channel != 0) {
        icon_item(p, menu, "Kanal entfernen", MC_ICON_TRASH, A_REMOVE_CHANNEL, 0);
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
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    snprintf(p->text, sizeof(p->text), "Name: %s", info.name);
    add(p, card, MC_UI_TEXT, p->text);
    input(p, card, "Eigenen Namen ändern …");
    toggle(p, card, "Mitteilung bei neuen Kontakten", MC_ICON_BELL, prefs.notify_new_contacts, A_NEW_CONTACTS);

    card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, "Position");
    if (prefs.lat_e6 || prefs.lon_e6) {
        char la[16], lo[16];
        coord(la, sizeof(la), prefs.lat_e6);
        coord(lo, sizeof(lo), prefs.lon_e6);
        snprintf(p->text, sizeof(p->text), "Eigene Position: %s, %s", la, lo);
    } else {
        snprintf(p->text, sizeof(p->text), "Eigene Position: keine (ohne GPS von Hand eintragen)");
    }
    add(p, card, MC_UI_TEXT, p->text);
    p->input2 = add(p, card, MC_UI_INPUT, "Breite, Länge – z. B. 52.52, 13.405");
    toggle(p, card, "Position mitsenden\nAndere sehen sie beim Bekanntmachen", MC_ICON_GPS, prefs.share_position,
           A_SHARE_POS);
    add(p, card, MC_UI_DIVIDER, "Automatisch bekannt machen");
    mc_ui_id_t every = add(p, card, MC_UI_CHOICE, "nie|1 h|6 h|12 h|24 h");
    for (size_t k = 0; k < sizeof(ADVERT_HOURS) / sizeof(ADVERT_HOURS[0]); k++) {
        if (ADVERT_HOURS[k] == prefs.advert_hours) {
            mc_gate_ui_set_value(p->app, every, (int32_t)k);
        }
    }
    on_tap(p, every, A_AUTO_ADVERT, 0);

    card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, "Bereich (Region)");
    if (prefs.scope[0]) {
        snprintf(p->text, sizeof(p->text),
                 "Floods tragen den Bereich %s%s: Repeater mit Regionen geben sie nur weiter, wenn sie ihn kennen.",
                 prefs.scope[0] == '#' ? "" : "#", prefs.scope);
    } else {
        snprintf(p->text, sizeof(p->text), "Kein Bereich: Floods gehen an alle Repeater, die Floods ohne Bereich weitergeben.");
    }
    add(p, card, MC_UI_TEXT, p->text);
    p->input3 = add(p, card, MC_UI_INPUT, "Bereich, z. B. de-by");
    if (prefs.scope[0]) {
        mc_ui_id_t sc = add(p, card, MC_UI_LIST, NULL);
        icon_item(p, sc, "Bereich entfernen", MC_ICON_TRASH, A_SCOPE_CLEAR, 0);
    }

    mc_ui_id_t adv = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, adv, "Bekannt machen\nIm ganzen Netz", MC_ICON_TOWER, A_ADVERT, 0);
    icon_item(p, adv, "Bekannt machen\nNur bei direkten Nachbarn", MC_ICON_TOWER, A_ADVERT_LOCAL, 0);
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, menu, "Schnellnachrichten bearbeiten", MC_ICON_COMMENT, A_EDIT_QUICK, 0);
    icon_item(p, menu, "Exportieren\nIdentität und Einstellungen auf die Karte", MC_ICON_DOWNLOAD, A_EXPORT, 0);
    icon_item(p, menu, "Importieren\nAus " MC_GATE_MESH_EXPORT_FILE " im Ordner der App", MC_ICON_FILE, A_IMPORT,
              0);
    if (!p->share_shown) {
        icon_item(p, menu, "Mein Kontakt teilen\nAls QR-Code und Link", MC_ICON_SEND, A_SHARE, 0);
    }
    item(p, menu, "← Chats", A_BACK, 0);
    if (p->share_shown) {
        share_card(p, "Mein Kontakt");
    }
    add(p, MC_UI_ROOT, MC_UI_TEXT, "Funkfrequenz und Sendeleistung stehen in den System-Einstellungen.");
}

static void show_quick(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, "Schnellnachrichten");
    hint(p);
    add(p, MC_UI_ROOT, MC_UI_TEXT, "Sie stehen im Chat über dem Eingabefeld. Tippen entfernt eine.");
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < p->n_quick; i++) {
        icon_item(p, list, p->quick[i], MC_ICON_TRASH, A_QUICK_PICK, i);
    }
    if (p->n_quick < QUICK_MAX) {
        input(p, MC_UI_ROOT, "Neue Schnellnachricht …");
    }
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "← Zurück", A_BACK, 0);
}

static void show_search(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, "Suchen");
    input(p, MC_UI_ROOT, p->query[0] ? p->query : "Text in allen Chats …");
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
            icon_item(p, list, line, m->channel == MC_GATE_MESH_DIRECT ? MC_ICON_USER : MC_ICON_HASHTAG,
                      A_MESSAGE, (int32_t)m->seq);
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
    input(p, MC_UI_ROOT, "#name, Name oder „Name Schlüssel“");
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_TEXT, "#name: offener Kanal, den jedes MeshCore-Gerät unter dem Namen findet.");
    add(p, card, MC_UI_TEXT, "Name Schlüssel: einem privaten Kanal beitreten (Schlüssel als Base64).");
    add(p, card, MC_UI_TEXT, "Nur ein Name: neuer privater Kanal; den Schlüssel zeigen die Kanal-Einstellungen.");
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, menu, "Von der Karte laden\nLinks aus clipboard.txt", MC_ICON_DOWNLOAD, A_CLIPBOARD, 0);
    item(p, menu, "← Chats", A_BACK, 0);
}

static void show_new_contact(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, "Kontakt hinzufügen");
    hint(p);
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    input(p, card, p->new_name[0] ? p->new_name : "Name");
    p->input2 = add(p, card, MC_UI_INPUT, "Öffentlicher Schlüssel (64 Hex-Zeichen)");
    mc_ui_id_t c = add(p, card, MC_UI_CHOICE, "Chat|Repeater|Raum|Sensor");
    mc_gate_ui_set_value(p->app, c, p->new_type);
    on_tap(p, c, A_NEW_TYPE, 0);
    add(p, card, MC_UI_TEXT, "Erst den Namen, dann den Schlüssel eingeben: Mit dem Schlüssel wird der Kontakt angelegt.");
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    icon_item(p, list,
              "Von der Karte laden\nLinks meshcore://… aus clipboard.txt im Ordner data/os.mosscode.meshcore",
              MC_ICON_DOWNLOAD, A_CLIPBOARD, 0);
    item(p, list, "← Kontakte", A_BACK, 0);
}

/* ---- servers: login, status, telemetry, regions, console --------------------- */

/* @p v / 10^@p dec with a decimal comma: "12,34". */
static void fixed(char *out, size_t size, int32_t v, int dec)
{
    static const char *const FRAC[] = {"", "%s%lld,%01lld", "%s%lld,%02lld", "%s%lld,%03lld", "%s%lld,%04lld"};
    static const int32_t POW10[] = {1, 10, 100, 1000, 10000};
    int d = dec < 0 ? 0 : dec > 4 ? 4 : dec;
    long long a = v < 0 ? -(long long)v : v;
    if (d == 0) {
        snprintf(out, size, "%s%lld", v < 0 ? "-" : "", a);
    } else {
        snprintf(out, size, FRAC[d], v < 0 ? "-" : "", a / POW10[d], a % POW10[d]);
    }
}

/* Cayenne LPP types as MeshCore sensors send them: name, unit, decimals. */
typedef struct {
    uint8_t type;
    uint8_t dec;
    const char *name;
    const char *unit;
} lpp_kind_t;

static const lpp_kind_t LPP_KINDS[] = {
    {0, 0, "Digitaleingang", ""}, {1, 0, "Digitalausgang", ""}, {2, 2, "Analogeingang", ""},
    {3, 2, "Analogausgang", ""},  {100, 0, "Messwert", ""},      {101, 0, "Helligkeit", " lx"},
    {102, 0, "Anwesenheit", ""},  {103, 1, "Temperatur", " °C"}, {104, 1, "Luftfeuchte", " %"},
    {113, 3, "Beschleunigung", " g"}, {115, 1, "Luftdruck", " hPa"}, {116, 2, "Spannung", " V"},
    {117, 3, "Strom", " A"},      {118, 0, "Frequenz", " Hz"},   {120, 0, "Anteil", " %"},
    {121, 0, "Höhe", " m"},       {125, 0, "Konzentration", " ppm"}, {128, 0, "Leistung", " W"},
    {130, 3, "Entfernung", " m"}, {131, 3, "Energie", " kWh"},   {132, 0, "Richtung", "°"},
    {133, 0, "Zeit", ""},         {134, 2, "Drehrate", " °/s"},  {135, 0, "Farbe", ""},
    {136, 4, "Position", ""},     {142, 0, "Schalter", ""},
};

static void reading_line(page_t *p, const mc_gate_mesh_reading_t *r, char *out, size_t size)
{
    const lpp_kind_t *k = NULL;
    for (size_t i = 0; i < sizeof(LPP_KINDS) / sizeof(LPP_KINDS[0]); i++) {
        if (LPP_KINDS[i].type == r->type) {
            k = &LPP_KINDS[i];
        }
    }
    char a[24], b[24], c[24];
    size_t o;
    if (!k) {
        o = (size_t)snprintf(out, size, "Typ %u: %ld", r->type, (long)r->v[0]);
    } else if (r->type == 136) { /* lat, lon in 0.0001°, alt in 0.01 m */
        fixed(a, sizeof(a), r->v[0], 4);
        fixed(b, sizeof(b), r->v[1], 4);
        o = (size_t)snprintf(out, size, "Position: %s, %s", a, b);
        if (r->v[2] && o < size) { /* nodes without GPS send no altitude */
            fixed(c, sizeof(c), r->v[2], 2);
            o += (size_t)snprintf(out + o, size - o, " · Höhe %s m", c);
        }
    } else if (r->type == 0 || r->type == 1 || r->type == 102 || r->type == 142) {
        o = (size_t)snprintf(out, size, "%s: %s", k->name, r->v[0] ? "an" : "aus");
    } else if (r->type == 133) {
        when(p, (uint32_t)r->v[0], a, sizeof(a));
        o = (size_t)snprintf(out, size, "%s: %s", k->name, a);
    } else if (r->type == 135) {
        o = (size_t)snprintf(out, size, "Farbe: R %ld, G %ld, B %ld", (long)r->v[0], (long)r->v[1], (long)r->v[2]);
    } else if (r->n == 3) {
        fixed(a, sizeof(a), r->v[0], k->dec);
        fixed(b, sizeof(b), r->v[1], k->dec);
        fixed(c, sizeof(c), r->v[2], k->dec);
        o = (size_t)snprintf(out, size, "%s: %s / %s / %s%s", k->name, a, b, c, k->unit);
    } else {
        fixed(a, sizeof(a), r->type == 104 ? r->v[0] * 5 : r->v[0], k->dec); /* humidity in 0.5 % */
        o = (size_t)snprintf(out, size, "%s: %s%s", k->name, a, k->unit);
    }
    if (r->channel != 1 && o < size) {
        snprintf(out + o, size - o, " (Kanal %u)", r->channel);
    }
}

/* "3 T 4 h", "4 h 12 min", "12 min". */
static void duration(char *out, size_t size, uint32_t secs)
{
    uint32_t m = secs / 60, h = m / 60, d = h / 24;
    if (d) {
        snprintf(out, size, "%u T %u h", (unsigned)d, (unsigned)(h % 24));
    } else if (h) {
        snprintf(out, size, "%u h %u min", (unsigned)h, (unsigned)(m % 60));
    } else {
        snprintf(out, size, "%u min", (unsigned)m);
    }
}

static void status_text(const mc_gate_mesh_status_t *st, uint8_t type, char *out, size_t size)
{
    char v[16], up[24], air[24], snr[12];
    fixed(v, sizeof(v), st->battery_mv / 10, 2);
    duration(up, sizeof(up), st->uptime_secs);
    duration(air, sizeof(air), st->air_secs);
    snr_text(snr, sizeof(snr), (int8_t)(st->last_snr_x4 < -128 ? -128 : st->last_snr_x4 > 127 ? 127 : st->last_snr_x4));
    size_t o = (size_t)snprintf(out, size,
                                "Akku %s V · läuft seit %s\n"
                                "Empfangen %u (Flut %u, direkt %u)\n"
                                "Gesendet %u (Flut %u, direkt %u) · Sendezeit %s\n"
                                "Rauschen %d dBm · zuletzt RSSI %d dBm, SNR %s dB\n"
                                "Warteschlange %u · doppelt %u Flut, %u direkt",
                                v, up, (unsigned)st->packets_recv, (unsigned)st->recv_flood,
                                (unsigned)st->recv_direct, (unsigned)st->packets_sent, (unsigned)st->sent_flood,
                                (unsigned)st->sent_direct, air, st->noise_floor, st->last_rssi, snr,
                                st->tx_queue, st->flood_dups, st->direct_dups);
    if (o >= size) {
        return;
    }
    if (type == 3) {
        snprintf(out + o, size - o, "\nBeiträge: %u gespeichert, %u zugestellt", st->posted, st->pushed);
    } else if (st->rx_air_secs || st->recv_errors) {
        duration(air, sizeof(air), st->rx_air_secs);
        snprintf(out + o, size - o, "\nEmpfangszeit %s · Empfangsfehler %u", air, (unsigned)st->recv_errors);
    }
}

/* State of the last login or request, if it was started here. */
static uint8_t remote_state(page_t *p)
{
    return p->remote_mine && mc_gate_mesh_remote(p->app, &p->remote) == MC_OK ? p->remote.state : 0;
}

/* Region @p n of the last answer ("*" left out); false past the end. */
static bool region_at(const char *list, int n, char *out, size_t size)
{
    int i = 0;
    for (const char *c = list; *c;) {
        const char *e = strchr(c, ',');
        size_t len = e ? (size_t)(e - c) : strlen(c);
        if (len && !(len == 1 && c[0] == '*')) {
            if (i++ == n) {
                snprintf(out, size, "%.*s", (int)(len < size ? len : size - 1), c);
                return true;
            }
        }
        c += len + (e ? 1 : 0);
    }
    return false;
}

static void remote_card(page_t *p, uint8_t type)
{
    p->remote_seen = remote_state(p);
    mc_gate_mesh_remote_t *r = &p->remote;
    if (!p->remote_mine || mc_gate_mesh_remote(p->app, r) != MC_OK || r->kind == MC_GATE_MESH_REMOTE_NONE ||
        memcmp(r->key, p->contact_key, MC_GATE_MESH_KEY_LEN) != 0) {
        return;
    }
    static const char *const TITLES[] = {"", "Anmelden", "Status", "Telemetrie", "Regionen"};
    mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
    add(p, card, MC_UI_DIVIDER, TITLES[r->kind < 5 ? r->kind : 0]);
    switch (r->state) {
    case MC_GATE_MESH_REMOTE_WAITING:
        add(p, card, MC_UI_TEXT, "Warte auf Antwort …");
        return;
    case MC_GATE_MESH_REMOTE_DENIED:
        add(p, card, MC_UI_TEXT, "Abgelehnt.");
        return;
    case MC_GATE_MESH_REMOTE_NO_ANSWER:
        add(p, card, MC_UI_TEXT,
            r->kind == MC_GATE_MESH_REMOTE_LOGIN
                ? "Keine Antwort: falsches Passwort, oder der Knoten ist nicht erreichbar."
                : "Keine Antwort. Der Knoten ist nicht erreichbar oder gibt das nicht heraus.");
        return;
    default:
        break;
    }
    switch (r->kind) {
    case MC_GATE_MESH_REMOTE_LOGIN:
        snprintf(p->text, sizeof(p->text), "Angemeldet als %s.%s", r->admin ? "Admin" : ROLE_NAMES[r->permissions & 3],
                 type == 3 ? "\nNeue Beiträge kommen im Chat des Raums an." : "");
        add(p, card, MC_UI_TEXT, p->text);
        break;
    case MC_GATE_MESH_REMOTE_STATUS:
        status_text(&r->status, type, p->text, sizeof(p->text));
        add(p, card, MC_UI_TEXT, p->text);
        break;
    case MC_GATE_MESH_REMOTE_TELEMETRY:
        if (!r->n) {
            add(p, card, MC_UI_TEXT, "Keine Werte: Er gibt nichts heraus, oder nur angemeldeten Kontakten.");
        }
        for (unsigned i = 0; i < r->n && i < MC_GATE_MESH_READINGS_MAX; i++) {
            reading_line(p, &r->readings[i], p->text, sizeof(p->text));
            add(p, card, MC_UI_TEXT, p->text);
        }
        break;
    case MC_GATE_MESH_REMOTE_REGIONS: {
        char chips[MC_GATE_MESH_TEXT_MAX + 1] = "", name[32];
        for (int i = 0; region_at(r->text, i, name, sizeof(name)); i++) {
            size_t o = strlen(chips);
            snprintf(chips + o, sizeof(chips) - o, "%s%s", i ? "|" : "", name);
        }
        bool wildcard = strcmp(r->text, "*") == 0 || strncmp(r->text, "*,", 2) == 0 || strstr(r->text, ",*") != NULL;
        if (!chips[0]) {
            add(p, card, MC_UI_TEXT,
                wildcard ? "Keine Regionen: gibt alle Floods weiter." : "Gibt keine Floods weiter.");
            break;
        }
        add(p, card, MC_UI_TEXT, "Gibt Floods dieser Regionen weiter. Antippen nimmt sie als eigenen Bereich:");
        on_tap(p, add(p, card, MC_UI_CHIPS, chips), A_REGION_PICK, -1);
        add(p, card, MC_UI_TEXT, wildcard ? "Floods ohne Bereich gibt er auch weiter." : "Floods ohne Bereich nicht.");
        break;
    }
    default:
        break;
    }
}

static void show_remote(page_t *p)
{
    if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) != MC_OK) {
        p->hint = "Kontakt nicht mehr da.";
        show(p, S_CONTACTS);
        return;
    }
    uint8_t type = p->info.type;
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->info.name);
    hint(p);
    mc_gate_mesh_session_t ss;
    bool in = is_server(type) && mc_gate_mesh_session(p->app, p->contact_key, &ss) == MC_OK;
    if (is_server(type)) {
        mc_ui_id_t card = add(p, MC_UI_ROOT, MC_UI_CARD, NULL);
        if (in) {
            char t[32];
            when(p, ss.since, t, sizeof(t));
            snprintf(p->text, sizeof(p->text), "Angemeldet als %s%s%s", ss.admin ? "Admin" : ROLE_NAMES[ss.permissions & 3],
                     ss.since > 1735689600u ? " seit " : "", ss.since > 1735689600u ? t : "");
            add(p, card, MC_UI_TEXT, p->text);
        } else {
            add(p, card, MC_UI_TEXT,
                type == 3 ? "Nicht angemeldet. Ein Raum schickt seine Beiträge, Status und Telemetrie erst nach "
                            "dem Anmelden."
                          : "Nicht angemeldet. Status und Telemetrie gibt es nach dem Anmelden (auch als Gast), "
                            "die Konsole nur für Admins.");
            p->input2 = add(p, card, MC_UI_INPUT, "Passwort …");
        }
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    if (is_server(type) && !in) {
        icon_item(p, list, "Als Gast anmelden\nOhne Passwort, oder wenn er mich kennt", MC_ICON_USER, A_LOGIN_GUEST, 0);
    }
    /* servers answer requests only to those in their access list: after a login */
    if (in) {
        icon_item(p, list, "Status abfragen\nAkku, Laufzeit, Pakete, Signal", MC_ICON_LIST, A_STATUS, 0);
    }
    if (in || !is_server(type)) {
        icon_item(p, list, "Telemetrie abfragen\nAkku, Position, Sensoren", MC_ICON_SLIDERS, A_TELEMETRY, 0);
    }
    if (type == 2) {
        icon_item(p, list, "Regionen abfragen\nFür welche Bereiche er Floods weitergibt", MC_ICON_TOWER, A_REGIONS, 0);
    }
    if (in && ss.admin) {
        icon_item(p, list, "Konsole\nBefehle an den Knoten", MC_ICON_EDIT, A_CONSOLE, 0);
    }
    if (in) {
        icon_item(p, list, "Abmelden", MC_ICON_LOCK, A_LOGOUT, 0);
    }
    remote_card(p, type);
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "← Zurück", A_BACK, 0);
}

static void show_console(page_t *p)
{
    char name[32] = "";
    if (mc_gate_mesh_contact_info(p->app, p->contact_key, &p->info) == MC_OK) {
        snprintf(name, sizeof(name), "%s", p->info.name);
    }
    snprintf(p->text, sizeof(p->text), "Konsole: %s", name);
    add(p, MC_UI_ROOT, MC_UI_HEADING, p->text);
    hint(p);
    uint32_t idx[CHAT_PAGE];
    int n = 0;
    for (uint32_t i = 0; n < CHAT_PAGE && mc_gate_mesh_message_ex(p->app, i, &p->msg) == MC_OK; i++) {
        const mc_gate_mesh_message_t *m = &p->msg.m;
        if (is_cli(&p->msg) && m->channel == MC_GATE_MESH_DIRECT &&
            memcmp(m->key, p->contact_key, MC_GATE_MESH_KEY_LEN) == 0) {
            idx[n++] = i;
        }
    }
    if (!n) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, "Noch keine Befehle. Er antwortet nur Admins.");
    }
    for (int k = n - 1; k >= 0; k--) {
        if (mc_gate_mesh_message_ex(p->app, idx[k], &p->msg) != MC_OK) {
            continue;
        }
        char t[32];
        when(p, p->msg.m.time, t, sizeof(t));
        snprintf(p->text, sizeof(p->text), "%s\n%s", p->msg.m.text, t);
        mc_ui_id_t b = add(p, MC_UI_ROOT, MC_UI_BUBBLE, p->text);
        mc_gate_ui_set_value(p->app, b, p->msg.m.state != MC_GATE_MESH_IN);
    }
    on_tap(p, add(p, MC_UI_ROOT, MC_UI_CHIPS, CLI_CHIPS), A_CLI_PICK, -1);
    input(p, MC_UI_ROOT, "Befehl …");
    mc_ui_id_t menu = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    item(p, menu, "← Zurück", A_BACK, 0);
}

/* ---- positions -------------------------------------------------------------- */

/* cos of degrees, without libm (series, enough for distances on the ground). */
static double cos_deg(double d)
{
    double x = d * 3.14159265358979 / 180.0, x2 = x * x;
    return 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132)))));
}

static double sqrt_d(double v)
{
    if (v <= 0) {
        return 0;
    }
    double r = v > 1 ? v / 2 : 1;
    for (int i = 0; i < 64; i++) {
        r = 0.5 * (r + v / r);
    }
    return r;
}

/* Metres and compass direction (8 points) from @p a to @p b, flat-earth
 * approximation (fine within radio range). */
static uint32_t distance(int32_t lat_a, int32_t lon_a, int32_t lat_b, int32_t lon_b, const char **dir)
{
    static const char *const DIRS[8] = {"N", "NO", "O", "SO", "S", "SW", "W", "NW"};
    double dlat = (lat_b - lat_a) / 1e6, dlon = (lon_b - lon_a) / 1e6;
    if (dlon > 180) {
        dlon -= 360;
    } else if (dlon < -180) {
        dlon += 360;
    }
    double north = dlat * 111195.0, east = dlon * 111195.0 * cos_deg((lat_a + lat_b) / 2e6);
    double ax = east < 0 ? -east : east, ay = north < 0 ? -north : north;
    int s;
    if (ax <= ay * 0.41421) {
        s = north >= 0 ? 0 : 4;
    } else if (ay <= ax * 0.41421) {
        s = east >= 0 ? 2 : 6;
    } else {
        s = east >= 0 ? (north >= 0 ? 1 : 3) : (north >= 0 ? 7 : 5);
    }
    *dir = DIRS[s];
    double m = sqrt_d(north * north + east * east);
    return m > 4e9 ? 4000000000u : (uint32_t)m;
}

static void distance_text(char *out, size_t size, uint32_t m)
{
    if (m < 1000) {
        snprintf(out, size, "%u m", (unsigned)m);
    } else if (m < 10000) {
        snprintf(out, size, "%u,%u km", (unsigned)(m / 1000), (unsigned)(m % 1000 / 100));
    } else {
        snprintf(out, size, "%u km", (unsigned)((m + 500) / 1000));
    }
}

static void show_map(page_t *p)
{
    add(p, MC_UI_ROOT, MC_UI_HEADING, "Positionen");
    hint(p);
    mc_gate_mesh_prefs_t prefs = {0};
    mc_gate_mesh_info_t info = {0};
    mc_gate_mesh_prefs(p->app, &prefs);
    mc_gate_mesh_info(p->app, &info);
    bool own = prefs.lat_e6 || prefs.lon_e6;
    typedef struct {
        uint8_t key[MC_GATE_MESH_KEY_LEN];
        uint32_t dist;
        const char *dir;
        char name[32];
    } row_t;
    row_t rows[MAX_CONTACTS_SHOWN];
    int n = 0, without = 0, more = 0;
    for (uint32_t i = 0; i < info.contacts; i++) {
        mc_gate_mesh_contact_t c;
        if (mc_gate_mesh_contact(p->app, i, &c) != MC_OK || mc_gate_mesh_contact_info(p->app, c.key, &p->info) != MC_OK) {
            continue;
        }
        if (!p->info.lat_e6 && !p->info.lon_e6) {
            without++;
            continue;
        }
        row_t r = {.dir = ""};
        memcpy(r.key, c.key, MC_GATE_MESH_KEY_LEN);
        snprintf(r.name, sizeof(r.name), "%s", p->info.name);
        r.dist = own ? distance(prefs.lat_e6, prefs.lon_e6, p->info.lat_e6, p->info.lon_e6, &r.dir) : 0;
        /* the nearest (or, without an own position, by name) */
        int at = n;
        while (at > 0 && (own ? rows[at - 1].dist > r.dist : strcmp(rows[at - 1].name, r.name) > 0)) {
            at--;
        }
        if (at >= MAX_CONTACTS_SHOWN) {
            more++;
            continue;
        }
        if (n == MAX_CONTACTS_SHOWN) {
            more++;
            n--;
        }
        memmove(&rows[at + 1], &rows[at], sizeof(rows[0]) * (size_t)(n - at));
        rows[at] = r;
        n++;
    }
    if (own) {
        char la[16], lo[16];
        coord(la, sizeof(la), prefs.lat_e6);
        coord(lo, sizeof(lo), prefs.lon_e6);
        snprintf(p->text, sizeof(p->text), "Von meiner Position %s, %s aus, die nächsten zuerst.", la, lo);
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    } else {
        add(p, MC_UI_ROOT, MC_UI_TEXT,
            "Ohne eigene Position fehlen Entfernung und Richtung. Sie steht in den Einstellungen.");
    }
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (int i = 0; i < n; i++) {
        if (mc_gate_mesh_contact_info(p->app, rows[i].key, &p->info) != MC_OK) {
            continue;
        }
        char la[16], lo[16], d[24], icon[8];
        coord(la, sizeof(la), p->info.lat_e6);
        coord(lo, sizeof(lo), p->info.lon_e6);
        if (own) {
            distance_text(d, sizeof(d), rows[i].dist);
            snprintf(p->text, sizeof(p->text), "%s\n%s %s · %s · %s, %s", p->info.name, d, rows[i].dir,
                     type_name(p->info.type), la, lo);
        } else {
            snprintf(p->text, sizeof(p->text), "%s\n%s · %s, %s", p->info.name, type_name(p->info.type), la, lo);
        }
        memcpy(p->keys[i], rows[i].key, MC_GATE_MESH_KEY_LEN);
        initials(p->info.name, icon);
        icon_item(p, list, p->text, icon, A_CONTACT, i);
    }
    if (!n) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, "Noch hat kein Kontakt eine Position gesendet.");
    }
    if (more || without) {
        size_t o = 0;
        p->text[0] = '\0';
        if (more) {
            o = (size_t)snprintf(p->text, sizeof(p->text), own ? "%d weitere, weiter weg." : "%d weitere.", more);
        }
        if (without && o < sizeof(p->text)) {
            snprintf(p->text + o, sizeof(p->text) - o, "%s%d ohne Position.", o ? " " : "", without);
        }
        add(p, MC_UI_ROOT, MC_UI_TEXT, p->text);
    }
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
    case S_NEW_CONTACT: show_new_contact(p); break;
    case S_REMOTE: show_remote(p); break;
    case S_CONSOLE: show_console(p); break;
    case S_MAP: show_map(p); break;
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
    p->share_shown = p->probing = false;
    switch (p->screen) {
    case S_MESSAGE:
    case S_CHANNEL:
        show(p, S_CHAT);
        break;
    case S_CONTACT:
        show(p, p->contact_from);
        break;
    case S_NEW_CONTACT:
        show(p, S_CONTACTS);
        break;
    case S_QUICK:
        show(p, S_SETTINGS);
        break;
    case S_REMOTE:
        p->remote_mine = false;
        show(p, S_CONTACT);
        break;
    case S_CONSOLE:
        show(p, S_REMOTE);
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

/* After a link: the new contact or channel, or the error. */
static void link_added(page_t *p, link_kind_t k, mc_err_t err, uint32_t slot, screen_t stay)
{
    if (err == MC_OK && k == L_CHANNEL) {
        open_chat(p, (uint8_t)slot, NULL, NULL);
        return;
    }
    if (err == MC_OK) {
        p->hint = "Kontakt hinzugefügt.";
        p->contact_from = S_CONTACTS;
        show(p, S_CONTACT);
        return;
    }
    p->hint = err == MC_ERR_FULL ? (k == L_CHANNEL ? "Alle Kanäle belegt: erst einen entfernen."
                                                   : "Kontaktliste voll: erst einen Kontakt vergessen.")
                                 : "Link ungültig.";
    show(p, stay);
}

/* "#name", "Name" or "Name Schlüssel". */
static void add_channel(page_t *p, char *t)
{
    mc_err_t lerr;
    uint32_t lslot = 0;
    link_kind_t k = import_link(p, t, &lerr, &lslot);
    if (k != L_NONE) {
        link_added(p, k, lerr, lslot, S_ADD);
        return;
    }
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
    case S_NEW_CONTACT: {
        mc_err_t err;
        uint32_t slot = 0;
        link_kind_t k = import_link(p, t, &err, &slot);
        if (k != L_NONE) {
            link_added(p, k, err, slot, S_NEW_CONTACT);
        } else {
            copy(p->new_name, sizeof(p->new_name), t); /* the key follows */
        }
        break;
    }
    case S_CONTACT:
        if (t[0]) {
            uint8_t hops[MC_GATE_MESH_PROBE_HOPS];
            int n = parse_path(t, hops);
            mc_err_t err = n < 0 ? MC_ERR_INVALID_ARG : mc_gate_mesh_set_path(p->app, p->contact_key, hops, (uint32_t)n);
            p->hint = err == MC_OK ? "Weg gesetzt." : "Weg ungültig: ein Byte je Sprung in Hex wie A1 7F, oder „direkt“.";
            show(p, S_CONTACT);
        }
        break;
    case S_CONSOLE:
        if (t[0]) {
            mc_err_t err = mc_gate_mesh_command(p->app, p->contact_key, t);
            p->hint = err == MC_OK ? NULL : "Senden ging nicht.";
            show(p, S_CONSOLE);
        }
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

/* The second input: own position (settings) or the key of a new contact. */
static void on_input2(page_t *p)
{
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->input2, t, sizeof(t)) != MC_OK || !t[0]) {
        return;
    }
    if (p->screen == S_SETTINGS) {
        mc_gate_mesh_prefs_t prefs;
        const char *c = t;
        int32_t lat = 0, lon = 0;
        while (*c == ' ') {
            c++;
        }
        bool ok = parse_coord(&c, 90000000, &lat) && parse_coord(&c, 180000000, &lon);
        while (ok && *c == ' ') {
            c++;
        }
        if (ok && !*c && mc_gate_mesh_prefs(p->app, &prefs) == MC_OK) {
            prefs.lat_e6 = lat;
            prefs.lon_e6 = lon;
            ok = mc_gate_mesh_set_prefs(p->app, &prefs) == MC_OK;
        } else {
            ok = false;
        }
        p->hint = !ok          ? "Position ungültig: Breite, Länge in Grad mit Punkt, z. B. 52.52, 13.405."
                  : lat || lon ? "Position gespeichert."
                               : "Position entfernt.";
        show(p, S_SETTINGS);
    } else if (p->screen == S_REMOTE) {
        mc_err_t err = strlen(t) > MC_GATE_MESH_PASSWORD_MAX ? MC_ERR_INVALID_ARG
                                                             : mc_gate_mesh_login(p->app, p->contact_key, t);
        p->remote_mine = err == MC_OK;
        p->hint = err == MC_OK              ? NULL
                  : err == MC_ERR_INVALID_ARG ? "Passwort zu lang: MeshCore nimmt bis 15 Zeichen."
                                              : "Senden ging nicht.";
        show(p, S_REMOTE);
    } else if (p->screen == S_NEW_CONTACT) {
        uint8_t pub[32];
        mc_err_t err = MC_ERR_INVALID_ARG;
        if (!p->new_name[0]) {
            p->hint = "Erst den Namen eingeben.";
        } else if (!parse_hex(t, pub, sizeof(pub))) {
            p->hint = "Schlüssel ungültig: 64 Hex-Zeichen (32 Bytes).";
        } else {
            err = mc_gate_mesh_contact_add(p->app, pub, p->new_name, (uint32_t)p->new_type + 1);
            p->hint = err == MC_ERR_FULL ? "Kontaktliste voll: erst einen Kontakt vergessen."
                                         : "Das ist kein fremder Schlüssel.";
        }
        if (err == MC_OK) {
            memcpy(p->contact_key, pub, MC_GATE_MESH_KEY_LEN);
            p->new_name[0] = '\0';
            p->hint = "Kontakt hinzugefügt.";
            p->contact_from = S_CONTACTS;
            show(p, S_CONTACT);
            return;
        }
        show(p, S_NEW_CONTACT);
    }
}

/* The third input: the flood scope (settings). */
static void set_scope(page_t *p, const char *name)
{
    mc_gate_mesh_prefs_t prefs;
    if (mc_gate_mesh_prefs(p->app, &prefs) != MC_OK) {
        return;
    }
    snprintf(prefs.scope, sizeof(prefs.scope), "%s", name);
    mc_err_t err = strlen(name) < sizeof(prefs.scope) ? mc_gate_mesh_set_prefs(p->app, &prefs) : MC_ERR_INVALID_ARG;
    if (err != MC_OK) {
        p->hint = "Bereich ungültig: Buchstaben, Ziffern, - _ . (bis 31 Zeichen).";
    } else if (name[0]) {
        snprintf(p->hint_buf, sizeof(p->hint_buf), "Bereich %s%s gesetzt.", name[0] == '#' ? "" : "#", name);
        p->hint = p->hint_buf;
    } else {
        p->hint = "Bereich entfernt: Floods gehen ohne Bereich.";
    }
}

static void on_input3(page_t *p)
{
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->input3, t, sizeof(t)) != MC_OK || !t[0] || p->screen != S_SETTINGS) {
        return;
    }
    set_scope(p, t);
    show(p, S_SETTINGS);
}

/* Starts a login or request here; the page shows its answer. */
static void remote_start(page_t *p, mc_err_t err)
{
    p->remote_mine = err == MC_OK;
    p->hint = err == MC_OK              ? NULL
              : err == MC_ERR_INVALID_STATE ? "Regionen brauchen einen bekannten Weg: erst Ping oder eine Nachricht."
                                            : "Senden ging nicht.";
    show(p, S_REMOTE);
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
    case A_QUICK_PICK: {
        int32_t i = tap->arg >= 0 ? tap->arg : value; /* chips tell which one in the value */
        if (i < 0 || i >= p->n_quick) {
            break;
        }
        if (p->screen == S_CHAT) {
            send_text(p, p->quick[i]);
        } else if (confirmed(p, id, "Entfernen? Nochmal tippen")) {
            memmove(p->quick[i], p->quick[i + 1], (size_t)(p->n_quick - i - 1) * QUICK_LEN);
            p->n_quick--;
            quick_save(p);
            show(p, S_QUICK);
        }
        break;
    }
    case A_CHAT_INFO:
        if (chat_direct(p)) {
            memcpy(p->contact_key, p->chat_key, MC_GATE_MESH_KEY_LEN);
            p->contact_from = S_CHAT;
            p->share_shown = p->probing = false;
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
            p->contact_from = p->screen == S_MAP ? S_MAP : S_CONTACTS;
            p->share_shown = p->probing = false;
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
    case A_KEEP: { /* a choice: the value is the chosen option */
        mc_gate_mesh_channel_prefs_t prefs = {0};
        mc_gate_mesh_channel_prefs(p->app, p->chat_channel, &prefs);
        if (tap->action == A_NOTIFY && value >= 0 && value <= MC_GATE_MESH_NOTIFY_NONE) {
            prefs.notify = (uint8_t)value;
        } else if (tap->action == A_KEEP && value >= 0 && (size_t)value < sizeof(KEEP_DAYS) / sizeof(KEEP_DAYS[0])) {
            prefs.keep_days = KEEP_DAYS[value];
        }
        mc_gate_mesh_channel_set_prefs(p->app, p->chat_channel, &prefs);
        break; /* the choice already shows it */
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
    case A_NEW_CONTACTS:
    case A_SHARE_POS:
    case A_AUTO_ADVERT: { /* change one setting, keep the others */
        mc_gate_mesh_prefs_t prefs;
        if (mc_gate_mesh_prefs(p->app, &prefs) != MC_OK) {
            break;
        }
        if (tap->action == A_NEW_CONTACTS) {
            prefs.notify_new_contacts = value != 0;
        } else if (tap->action == A_SHARE_POS) {
            prefs.share_position = value != 0;
        } else if (value >= 0 && (size_t)value < sizeof(ADVERT_HOURS) / sizeof(ADVERT_HOURS[0])) {
            prefs.advert_hours = ADVERT_HOURS[value];
        }
        mc_gate_mesh_set_prefs(p->app, &prefs);
        break; /* the switch or choice already shows it */
    }
    case A_NEW_CONTACT:
        p->new_name[0] = '\0';
        show(p, S_NEW_CONTACT);
        break;
    case A_NEW_TYPE:
        p->new_type = value >= 0 && value <= 3 ? (uint8_t)value : 0;
        break;
    case A_CLIPBOARD:
        import_clipboard(p);
        show(p, p->screen);
        break;
    case A_COPY:
        if (share_link(p, p->link, sizeof(p->link))) {
            err = mc_gate_fs_write(p->app, CLIPBOARD, p->link, strlen(p->link));
            mc_gate_ui_set_text(p->app, id, err == MC_OK ? "Kopiert\nclipboard.txt im Ordner data/os.mosscode.meshcore"
                                                          : "Kopieren ging nicht\nIst eine Karte eingelegt?");
        }
        break;
    case A_PING:
    case A_TRACE:
        err = tap->action == A_PING ? mc_gate_mesh_ping(p->app, p->contact_key)
                                    : mc_gate_mesh_trace(p->app, p->contact_key);
        p->probing = err == MC_OK;
        p->hint = err == MC_OK              ? NULL
                  : err == MC_ERR_INVALID_STATE ? "Trace braucht einen bekannten Weg über Repeater."
                                                : "Senden ging nicht.";
        show(p, S_CONTACT);
        break;
    case A_REMOTE:
        p->remote_mine = false;
        show(p, S_REMOTE);
        break;
    case A_LOGIN_GUEST:
        remote_start(p, mc_gate_mesh_login(p->app, p->contact_key, ""));
        break;
    case A_LOGOUT:
        mc_gate_mesh_logout(p->app, p->contact_key);
        p->remote_mine = false;
        p->hint = "Abgemeldet.";
        show(p, S_REMOTE);
        break;
    case A_STATUS:
    case A_TELEMETRY:
    case A_REGIONS: {
        uint32_t kind = tap->action == A_STATUS      ? MC_GATE_MESH_REMOTE_STATUS
                        : tap->action == A_TELEMETRY ? MC_GATE_MESH_REMOTE_TELEMETRY
                                                     : MC_GATE_MESH_REMOTE_REGIONS;
        remote_start(p, mc_gate_mesh_request(p->app, p->contact_key, kind));
        break;
    }
    case A_CONSOLE:
        show(p, S_CONSOLE);
        break;
    case A_REGION_PICK: {
        char name[32];
        if (mc_gate_mesh_remote(p->app, &p->remote) == MC_OK && region_at(p->remote.text, value, name, sizeof(name))) {
            set_scope(p, name);
            show(p, S_REMOTE);
        }
        break;
    }
    case A_CLI_PICK: {
        char cmd[24]; /* chip @p value of CLI_CHIPS */
        int i = 0;
        const char *c = CLI_CHIPS;
        while (i < value && (c = strchr(c, '|')) != NULL) {
            c++;
            i++;
        }
        if (!c || value < 0) {
            break;
        }
        const char *e = strchr(c, '|');
        snprintf(cmd, sizeof(cmd), "%.*s", (int)(e ? (size_t)(e - c) : strlen(c)), c);
        err = mc_gate_mesh_command(p->app, p->contact_key, cmd);
        p->hint = err == MC_OK ? NULL : "Senden ging nicht.";
        show(p, S_CONSOLE);
        break;
    }
    case A_MAP:
        show(p, S_MAP);
        break;
    case A_SCOPE_CLEAR:
        set_scope(p, "");
        show(p, S_SETTINGS);
        break;
    case A_EXPORT:
        if (confirmed(p, id, "Enthält den privaten Schlüssel!\nNochmal tippen zum Exportieren")) {
            err = mc_gate_mesh_export(p->app);
            mc_gate_ui_set_text(p->app, id,
                                err == MC_OK ? "Exportiert\n" MC_GATE_MESH_EXPORT_FILE " – sicher aufbewahren"
                                : err == MC_ERR_NOT_SUPPORTED ? "Export ging nicht\nIst eine Karte eingelegt?"
                                                              : "Export ging nicht");
        }
        break;
    case A_IMPORT:
        if (confirmed(p, id, "Übernimmt Identität und Einstellungen\nNochmal tippen zum Importieren")) {
            mc_gate_mesh_import_t im = {0};
            err = mc_gate_mesh_import(p->app, &im);
            if (err == MC_OK) {
                snprintf(p->hint_buf, sizeof(p->hint_buf), "Importiert%s: %u Kontakte, %u Kanäle%s.",
                         im.identity ? " (mit Identität)" : "", im.contacts, im.channels,
                         im.skipped ? ", einige ohne Platz" : "");
                p->hint = p->hint_buf;
            } else {
                p->hint = err == MC_ERR_INVALID_ARG ? "Datei ungültig: keine Mosscode-Sicherung und kein privater Schlüssel."
                          : err == MC_ERR_NOT_SUPPORTED
                              ? "Keine Karte, oder die Datei stammt aus einer neueren Version."
                              : "Keine " MC_GATE_MESH_EXPORT_FILE " im Ordner data/os.mosscode.meshcore der Karte.";
            }
            show(p, S_SETTINGS);
        }
        break;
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
            if (p->screen != S_ADD && p->screen != S_SEARCH && p->screen != S_NEW_CONTACT &&
                (log_signature(p) != p->seen || (p->screen == S_CONTACT && probe_state(p) != p->probe_seen) ||
                 (p->screen == S_REMOTE && remote_state(p) != p->remote_seen))) {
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
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->input2 && p->input2) {
            on_input2(p);
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->input3 && p->input3) {
            on_input3(p);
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
