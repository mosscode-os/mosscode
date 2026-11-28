/*
 * Messages: MeshCore chat over LoRa. Contacts appear when other nodes
 * announce themselves; "Bekannt machen" announces this one. Direct messages
 * show whether they arrived; the public channel reaches every MeshCore
 * device in range. Own channels: "#name" is the hashtag channel everyone
 * finds by its name, "Name Schlüssel" joins a private one, a name alone
 * makes a new private channel (its key is shown to pass on). The OS keeps
 * the messages, so they also come in while the app is closed.
 */
#include <stdio.h>
#include <string.h>

#include "app_messages.h"

const mc_app_manifest_t app_messages_manifest = {
    .id = "os.mosscode.messages",
    .name = "Nachrichten",
    .version = "0.2.0",
    .caps = MC_CAP_LORA_TX | MC_CAP_LORA_RX,
    .psram_kib = 16,
    .stack_kib = 8,
    .icon = MC_ICON_WIFI,
};

enum { MAX_CONTACTS_SHOWN = 10, CHAT_LINES = 6, MAX_IDS = 32, POLL_MS = 1000 };

typedef struct {
    mc_app_t *app;
    mc_ui_id_t ids[MAX_IDS];
    int n_ids;
    bool in_chat;
    uint8_t chat_channel; /* slot, or MC_GATE_MESH_DIRECT */
    uint8_t chat_key[MC_GATE_MESH_KEY_LEN];
    char chat_name[32];
    bool confirm;         /* "remove" was tapped once */
    const char *hint;     /* result of the last action, shown once */
    uint32_t newest;      /* newest message shown */
    uint32_t contacts;    /* contacts shown */
    mc_ui_id_t advert, name_input, channel_input, back, remove, input, status;
    mc_ui_id_t channel_items[MC_GATE_MESH_CHANNELS];
    char channel_names[MC_GATE_MESH_CHANNELS][32];
    mc_ui_id_t items[MAX_CONTACTS_SHOWN];
    uint8_t item_keys[MAX_CONTACTS_SHOWN][MC_GATE_MESH_KEY_LEN];
    char item_names[MAX_CONTACTS_SHOWN][32];
    int n_items;
    mc_gate_mesh_message_t msg; /* scratch, too big for the stack */
} page_t;

static mc_ui_id_t add(page_t *p, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text)
{
    mc_ui_id_t id = 0;
    if (mc_gate_ui_add(p->app, parent, kind, text, &id) == MC_OK && parent == MC_UI_ROOT && p->n_ids < MAX_IDS) {
        p->ids[p->n_ids++] = id;
    }
    return id;
}

static void clear(page_t *p)
{
    for (int i = 0; i < p->n_ids; i++) {
        mc_gate_ui_remove(p->app, p->ids[i]);
    }
    p->n_ids = 0;
    p->n_items = 0;
    p->advert = p->name_input = p->channel_input = p->back = p->remove = p->input = p->status = 0;
    memset(p->channel_items, 0, sizeof(p->channel_items));
}

static void show_chat(page_t *p);

static void show_home(page_t *p)
{
    mc_gate_mesh_info_t info;
    mc_gate_mesh_info(p->app, &info);
    clear(p);
    p->in_chat = false;
    p->newest = info.newest;
    p->contacts = info.contacts;
    add(p, MC_UI_ROOT, MC_UI_HEADING, "Nachrichten");
    if (!info.ready) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, "Kein Funk: Das LoRa-Modul antwortet nicht.");
        return;
    }
    char t[80];
    snprintf(t, sizeof(t), "Ich: %s (%02X%02X%02X)", info.name, info.key[0], info.key[1], info.key[2]);
    p->status = add(p, MC_UI_ROOT, MC_UI_TEXT, t);
    p->advert = add(p, MC_UI_ROOT, MC_UI_BUTTON, "Bekannt machen");
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    for (uint32_t s = 0; s < MC_GATE_MESH_CHANNELS; s++) {
        mc_gate_mesh_channel_t ch;
        if (mc_gate_mesh_channel(p->app, s, &ch) != MC_OK) {
            continue;
        }
        snprintf(p->channel_names[s], sizeof(p->channel_names[0]), "%s", s == 0 ? "Öffentlicher Kanal" : ch.name);
        mc_gate_ui_add(p->app, list, MC_UI_LIST_ITEM, p->channel_names[s], &p->channel_items[s]);
    }
    for (uint32_t i = 0; i < info.contacts && p->n_items < MAX_CONTACTS_SHOWN; i++) {
        mc_gate_mesh_contact_t c;
        if (mc_gate_mesh_contact(p->app, i, &c) != MC_OK) {
            break;
        }
        char hops[24];
        if (c.hops == 0xFF) {
            snprintf(hops, sizeof(hops), "Weg unbekannt");
        } else if (c.hops == 0) {
            snprintf(hops, sizeof(hops), "direkt");
        } else {
            snprintf(hops, sizeof(hops), "%u Sprünge", (unsigned)c.hops);
        }
        snprintf(t, sizeof(t), "%s · %s", c.name, hops);
        memcpy(p->item_keys[p->n_items], c.key, MC_GATE_MESH_KEY_LEN);
        snprintf(p->item_names[p->n_items], sizeof(p->item_names[0]), "%s", c.name);
        mc_gate_ui_add(p->app, list, MC_UI_LIST_ITEM, t, &p->items[p->n_items]);
        p->n_items++;
    }
    if (info.contacts == 0) {
        add(p, MC_UI_ROOT, MC_UI_TEXT,
            "Noch keine Kontakte. Andere MeshCore-Geräte erscheinen hier, sobald sie sich melden.");
    }
    p->channel_input = add(p, MC_UI_ROOT, MC_UI_INPUT, "Kanal hinzufügen …");
    add(p, MC_UI_ROOT, MC_UI_TEXT, p->hint ? p->hint : "#name für einen offenen Kanal, „Name Schlüssel“ zum Beitreten.");
    p->hint = NULL;
    p->name_input = add(p, MC_UI_ROOT, MC_UI_INPUT, "Eigenen Namen ändern …");
}

/* "#name", "Name" or "Name Schlüssel". */
static void add_channel(page_t *p)
{
    char t[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->channel_input, t, sizeof(t)) != MC_OK || !t[0]) {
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
        p->chat_channel = (uint8_t)slot;
        show_chat(p);
        return;
    }
    p->hint = err == MC_ERR_FULL ? "Alle Kanäle belegt: erst einen entfernen."
              : err == MC_ERR_INVALID_ARG ? "Name oder Schlüssel ungültig (Schlüssel: Base64, 16 oder 32 Bytes)."
                                          : "Kanal ließ sich nicht anlegen.";
    show_home(p);
}

static bool belongs_to_chat(const page_t *p, const mc_gate_mesh_message_t *m)
{
    if (p->chat_channel != MC_GATE_MESH_DIRECT) {
        return m->channel == p->chat_channel;
    }
    return m->channel == MC_GATE_MESH_DIRECT && memcmp(m->key, p->chat_key, MC_GATE_MESH_KEY_LEN) == 0;
}

static void show_chat(page_t *p)
{
    mc_gate_mesh_info_t info;
    mc_gate_mesh_info(p->app, &info);
    clear(p);
    p->in_chat = true;
    p->confirm = false;
    p->newest = info.newest;
    bool direct = p->chat_channel == MC_GATE_MESH_DIRECT;
    mc_gate_mesh_channel_t ch = {0};
    if (!direct && mc_gate_mesh_channel(p->app, p->chat_channel, &ch) != MC_OK) {
        show_home(p); /* the channel is gone */
        return;
    }
    add(p, MC_UI_ROOT, MC_UI_HEADING, direct ? p->chat_name : p->chat_channel == 0 ? "Öffentlicher Kanal" : ch.name);
    if (!direct && p->chat_channel != 0 && ch.name[0] != '#') {
        char t[80];
        snprintf(t, sizeof(t), "Schlüssel: %s", ch.psk); /* to pass on to others */
        add(p, MC_UI_ROOT, MC_UI_TEXT, t);
    }

    /* The last CHAT_LINES messages of this chat, oldest first. */
    uint32_t idx[CHAT_LINES];
    int n = 0;
    for (uint32_t i = 0; n < CHAT_LINES && mc_gate_mesh_message(p->app, i, &p->msg) == MC_OK; i++) {
        if (belongs_to_chat(p, &p->msg)) {
            idx[n++] = i;
        }
    }
    if (n == 0) {
        add(p, MC_UI_ROOT, MC_UI_TEXT, "Noch keine Nachrichten.");
    }
    for (int k = n - 1; k >= 0; k--) {
        if (mc_gate_mesh_message(p->app, idx[k], &p->msg) != MC_OK) {
            continue;
        }
        const mc_gate_mesh_message_t *m = &p->msg;
        char line[MC_GATE_MESH_TEXT_MAX + 64];
        const char *state = m->state == MC_GATE_MESH_DELIVERED ? " · zugestellt"
                            : m->state == MC_GATE_MESH_FAILED  ? " · nicht zugestellt"
                            : m->state == MC_GATE_MESH_SENT && direct ? " · gesendet"
                                                                            : "";
        snprintf(line, sizeof(line), "%s: %s%s", m->state == MC_GATE_MESH_IN ? m->peer : "Ich", m->text, state);
        add(p, MC_UI_ROOT, MC_UI_TEXT, line);
    }
    p->input = add(p, MC_UI_ROOT, MC_UI_INPUT, "Nachricht …");
    mc_ui_id_t list = add(p, MC_UI_ROOT, MC_UI_LIST, NULL);
    mc_gate_ui_add(p->app, list, MC_UI_LIST_ITEM, "← Zurück", &p->back);
    if (direct) {
        mc_gate_ui_add(p->app, list, MC_UI_LIST_ITEM, "Kontakt vergessen", &p->remove);
    } else if (p->chat_channel != 0) {
        mc_gate_ui_add(p->app, list, MC_UI_LIST_ITEM, "Kanal entfernen", &p->remove);
    }
}

/* First tap asks, the second removes. */
static void remove_chat(page_t *p)
{
    bool direct = p->chat_channel == MC_GATE_MESH_DIRECT;
    if (!p->confirm) {
        p->confirm = true;
        mc_gate_ui_set_text(p->app, p->remove,
                            direct ? "Wirklich vergessen? Nochmal tippen" : "Wirklich entfernen? Nochmal tippen");
        return;
    }
    mc_err_t err = direct ? mc_gate_mesh_contact_remove(p->app, p->chat_key)
                          : mc_gate_mesh_channel_remove(p->app, p->chat_channel);
    p->hint = err != MC_OK ? "Entfernen ging nicht."
              : direct     ? "Kontakt vergessen. Er erscheint wieder, wenn er sich meldet."
                           : "Kanal entfernt.";
    show_home(p);
}

static void send_text(page_t *p)
{
    char text[MC_UI_INPUT_BUF];
    if (mc_gate_ui_get_text(p->app, p->input, text, sizeof(text)) != MC_OK || !text[0]) {
        return;
    }
    text[MC_GATE_MESH_TEXT_MAX] = '\0'; /* longer texts are cut (rarely: the input holds 80 characters) */
    mc_err_t err = p->chat_channel != MC_GATE_MESH_DIRECT ? mc_gate_mesh_send_channel(p->app, p->chat_channel, text)
                                                         : mc_gate_mesh_send(p->app, p->chat_key, text);
    if (err != MC_OK) {
        mc_gate_ui_set_text(p->app, p->input, "");
        return;
    }
    show_chat(p);
}

mc_err_t app_messages_main(mc_app_t *app)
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
    show_home(p);

    for (;;) {
        mc_ui_event_t ev;
        err = mc_gate_ui_next_event(app, &ev, POLL_MS);
        if (err == MC_ERR_TIMEOUT) {
            /* New messages or contacts: show them. */
            mc_gate_mesh_info_t info;
            if (mc_gate_mesh_info(app, &info) == MC_OK &&
                (info.newest != p->newest || (!p->in_chat && info.contacts != p->contacts))) {
                if (p->in_chat) {
                    show_chat(p);
                } else {
                    show_home(p);
                }
            }
            continue;
        }
        if (err != MC_OK || ev.kind == MC_UI_EV_QUIT) {
            break;
        }
        if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->input && p->in_chat) {
            send_text(p);
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->channel_input) {
            add_channel(p);
        } else if (ev.kind == MC_UI_EV_CLICK && ev.id == p->remove && p->remove) {
            remove_chat(p);
        } else if (ev.kind == MC_UI_EV_CHANGE && ev.id == p->name_input) {
            char name[MC_UI_INPUT_BUF];
            if (mc_gate_ui_get_text(app, p->name_input, name, sizeof(name)) == MC_OK && name[0] && strlen(name) < 32) {
                mc_gate_mesh_set_name(app, name);
                mc_gate_mesh_advert(app);
            }
            show_home(p);
        } else if (ev.kind == MC_UI_EV_CLICK && ev.id == p->advert) {
            bool ok = mc_gate_mesh_advert(app) == MC_OK;
            mc_gate_ui_set_text(app, p->advert, ok ? "Bekannt gemacht" : "Senden ging nicht");
        } else if (ev.kind == MC_UI_EV_CLICK && ev.id == p->back) {
            show_home(p);
        } else if (ev.kind == MC_UI_EV_CLICK) {
            for (uint32_t s = 0; s < MC_GATE_MESH_CHANNELS; s++) {
                if (p->channel_items[s] && ev.id == p->channel_items[s]) {
                    p->chat_channel = (uint8_t)s;
                    show_chat(p);
                    break;
                }
            }
            for (int i = 0; i < p->n_items && !p->in_chat; i++) {
                if (ev.id == p->items[i]) {
                    p->chat_channel = MC_GATE_MESH_DIRECT;
                    memcpy(p->chat_key, p->item_keys[i], MC_GATE_MESH_KEY_LEN);
                    snprintf(p->chat_name, sizeof(p->chat_name), "%s", p->item_names[i]);
                    show_chat(p);
                    break;
                }
            }
        } else if (ev.kind == MC_UI_EV_FOREGROUND) {
            if (p->in_chat) {
                show_chat(p);
            } else {
                show_home(p);
            }
        }
    }
    mc_gate_mem_free(app, p);
    return err == MC_OK ? MC_OK : err;
}
