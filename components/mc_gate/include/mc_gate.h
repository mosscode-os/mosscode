/*
 * Gate app API (L4). Apps include only this header (plus mc_caps.h and
 * mc_base.h). Every call names the calling app and is checked against its
 * capabilities; a missing capability returns MC_ERR_DENIED and logs a line.
 */
#pragma once

#include "mc_base.h"
#include "mc_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Gate ABI version. os_min in a manifest refers to it. */
#define MC_GATE_ABI_MAJOR 0
#define MC_GATE_ABI_MINOR 23 /* 0.2: developer mode, app store; 0.3: power; 0.4: files, page widget;
                               0.5: alarms and timer; 0.6: mesh (MeshCore);
                               0.7: mesh channels, forgetting contacts, radio settings;
                               0.8: WebAssembly imports for frontlight, system information,
                                    full refresh, power, alarms and timer, mesh, radio;
                               0.9: mesh details (read/unread, retries, contact details and flags,
                                    channel settings, blocking), local time of a timestamp;
                               0.10: widgets card, bubble, choice, chips, divider, image, QR code;
                                     icons and counts on rows; more icons; mesh contacts by key,
                                     own position, automatic advert, path by hand, ping, trace;
                               0.11: mesh login to repeaters and rooms, status, telemetry, regions,
                                     remote commands, room posts, flood scope, export and import;
                               0.12: canvas (own full-screen picture, taps), files of the package;
                               0.13: switching the device off (C apps);
                               0.14: languages: language code, texts of the app (strings.txt),
                                     built-in text tables, switching (C apps);
                               0.15: keyboard layouts (C apps);
                               0.16: display info and refresh mode (C apps);
                               0.17: writing files in pieces, canvas page mode (C apps);
                               0.18: Meshtastic (C apps), radio set by another app;
                               0.19: NFC: reading and writing tags, emulating one;
                               0.20: widget text area (input over several lines);
                               0.21: mesh: scope per channel, access list and neighbours
                                     of a repeater; pictures from files and drawn ones
                                     (MC_UI_IMAGE, mc_gate_ui_set_image), widget tab bar;
                                     store: rollback to the previous version;
                                     WebAssembly imports for the mesh functions of 0.9-0.11;
                               0.22: setting the time; texts for numbers (plural forms);
                                     store: version of the kept previous one; WebAssembly
                                     imports for power, radio, developer mode, store, languages,
                                     keyboard layouts and display;
                               0.23: WLAN, downloads (NET), OS updates, loading the
                                     store catalog from the network */

#define MC_GATE_LANG_CODE_MAX 8  /* language code incl. NUL */
#define MC_GATE_LANG_NAME_MAX 32 /* language name incl. NUL */
#define MC_GATE_KBD_CODE_MAX 16  /* keyboard layout code incl. NUL */
#define MC_GATE_KBD_NAME_MAX 32

/* Launcher icons (symbols of the built-in font). */
#define MC_ICON_SETTINGS  "\xEF\x80\x93"
#define MC_ICON_HOME      "\xEF\x80\x95"
#define MC_ICON_LIST      "\xEF\x80\x8B"
#define MC_ICON_IMAGE     "\xEF\x80\xBE"
#define MC_ICON_ENVELOPE  "\xEF\x83\xA0"
#define MC_ICON_BELL      "\xEF\x83\xB3"
#define MC_ICON_EDIT      "\xEF\x8C\x84"
#define MC_ICON_WIFI      "\xEF\x87\xAB"
#define MC_ICON_GPS       "\xEF\x84\xA4"
#define MC_ICON_CALL      "\xEF\x82\x95"
#define MC_ICON_DIRECTORY "\xEF\x81\xBB"
#define MC_ICON_REFRESH   "\xEF\x80\xA1"
#define MC_ICON_DOWNLOAD  "\xEF\x80\x99"
#define MC_ICON_FILE      "\xEF\x85\x9B"
/* since gate ABI 0.10 */
#define MC_ICON_CLOCK     "\xEF\x80\x97"
#define MC_ICON_BOOK      "\xEF\x80\xAD"
#define MC_ICON_SLIDERS   "\xEF\x87\x9E"
#define MC_ICON_TOWER     "\xEF\x94\x99"
#define MC_ICON_SMILE     "\xEF\x84\x98"
#define MC_ICON_COMMENT   "\xEF\x81\xB5"
#define MC_ICON_USER      "\xEF\x80\x87"
#define MC_ICON_HASHTAG   "\xEF\x8A\x92"
#define MC_ICON_SEND      "\xEF\x87\x98"
#define MC_ICON_SEARCH    "\xEF\x80\x82"
#define MC_ICON_SEEDLING  "\xEF\x93\x98"
#define MC_ICON_LEAF      "\xEF\x81\xAC"
#define MC_ICON_INFO      "\xEF\x81\x9A"
#define MC_ICON_TRASH     "\xEF\x8B\xAD"
#define MC_ICON_STAR      "\xEF\x80\x85"
#define MC_ICON_LOCK      "\xEF\x80\xA3"
#define MC_ICON_LIGHT     "\xEF\x83\xAB"
#define MC_ICON_MOON      "\xEF\x86\x86"
#define MC_ICON_CHECK     "\xEF\x80\x8C"
#define MC_ICON_WARNING   "\xEF\x81\xB1"

typedef struct {
    const char *id;       /**< reverse DNS, e.g. "de.example.weather" */
    const char *name;     /**< display name */
    const char *version;  /**< semver */
    mc_caps_t caps;
    uint32_t psram_kib;   /**< PSRAM quota */
    uint32_t internal_kib;/**< internal SRAM quota, keep small */
    uint32_t stack_kib;   /**< stack of the app task */
    const char *icon;     /**< MC_ICON_* for the launcher, NULL = first letter of the name */
    /** Built-in C apps (gate ABI 0.14): their text table; the shown name is
     *  text name_text in the active language, @p name stays the German one. */
    const mc_text_table_t *texts;
    uint16_t name_text;
    /** Gate ABI 0.22: all files of the data folder together may hold this
     *  many KiB (app.json "data_kib", default 64 MiB); 0 = no limit (built-in apps). */
    uint32_t data_kib;
} mc_app_manifest_t;

/** Opaque app context, created by the OS when it starts the app. */
typedef struct mc_app mc_app_t;

typedef enum {
    MC_GATE_MEM_INTERNAL = 0,
    MC_GATE_MEM_PSRAM = 1,
} mc_gate_mem_t;

/* Own key/value store of the app (no capability needed). Keys: 1..15 chars. */
mc_err_t mc_gate_kv_get(mc_app_t *app, const char *key, void *buf, size_t *len);
mc_err_t mc_gate_kv_set(mc_app_t *app, const char *key, const void *buf, size_t len);

/* Milliseconds since boot. */
mc_err_t mc_gate_time_now_ms(mc_app_t *app, int64_t *out);

/* Local date and time. MC_ERR_NOT_FOUND while the clock is not set. */
mc_err_t mc_gate_time_local(mc_app_t *app, mc_datetime_t *out);
/* Local date and time of @p epoch (seconds since 1970, UTC). */
mc_err_t mc_gate_time_from_epoch(mc_app_t *app, uint32_t epoch, mc_datetime_t *out);

/* Frontlight: on/off and brightness 1..100 %. Needs FRONTLIGHT. */
mc_err_t mc_gate_frontlight_set(mc_app_t *app, bool on, int level);
mc_err_t mc_gate_frontlight_get(mc_app_t *app, bool *on, int *level);

typedef struct {
    char os_version[16];
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t uptime_s;
    uint32_t apps_registered;
    uint32_t apps_running;
    uint32_t notifications;
} mc_sysinfo_t;

/* System information. Needs SYSTEM. */
mc_err_t mc_gate_sysinfo(mc_app_t *app, mc_sysinfo_t *out);

/* ---- Files ----------------------------------------------------------------
 * Need SD. Every app has its own folder on the card (MC_FS_AREA_DATA, read
 * and write; removed with the app) and may read the shared book folder
 * /books (MC_FS_AREA_BOOKS). Names are plain file names (no '/'), up to 63
 * bytes; MC_ERR_NOT_SUPPORTED without a card.
 */
typedef enum {
    MC_FS_AREA_DATA = 0,
    MC_FS_AREA_BOOKS = 1,
} mc_fs_area_t;

#define MC_FS_FILE_NAME_MAX 64 /* incl. NUL */

/* Reads up to @p size bytes at @p offset; @p got receives how many. */
mc_err_t mc_gate_fs_read(mc_app_t *app, mc_fs_area_t area, const char *name, uint32_t offset, void *buf,
                         size_t size, size_t *got);
mc_err_t mc_gate_fs_size(mc_app_t *app, mc_fs_area_t area, const char *name, uint32_t *size);
/* File number @p index, sorted by name. MC_ERR_NOT_FOUND past the end. */
mc_err_t mc_gate_fs_list(mc_app_t *app, mc_fs_area_t area, uint32_t index, char *name, size_t name_size,
                         uint32_t *size);
/* Replaces a file in the app's own folder (all or nothing). */
mc_err_t mc_gate_fs_write(mc_app_t *app, const char *name, const void *data, size_t len);
mc_err_t mc_gate_fs_remove(mc_app_t *app, const char *name);

/* Gate ABI 0.22: the data folder's size and quota ("data_kib" in app.json,
 * default 64 MiB; 0 = no limit). Writing past the quota fails with
 * MC_ERR_QUOTA; replacing a file counts its new size. Needs SD. */
typedef struct {
    uint32_t used_kib;
    uint32_t quota_kib;
} mc_gate_fs_usage_t;
mc_err_t mc_gate_fs_usage(mc_app_t *app, mc_gate_fs_usage_t *out);

/* Writing a file of the data folder in pieces (gate ABI 0.17, C apps), e.g. a
 * cache: open, append, then close with @p commit (the new file replaces the
 * old one at once) or without (it is thrown away). Writers still open when
 * the app ends are thrown away. At most MC_GATE_FS_WRITERS at a time. Needs SD. */
#define MC_GATE_FS_WRITERS 2
mc_err_t mc_gate_fs_writer_open(mc_app_t *app, const char *name, uint32_t *handle);
mc_err_t mc_gate_fs_writer_append(mc_app_t *app, uint32_t handle, const void *data, size_t len);
mc_err_t mc_gate_fs_writer_close(mc_app_t *app, uint32_t handle, bool commit);

/* ---- Files of the package (gate ABI 0.12) -----------------------------------
 * Read only, no capability: the files an app brings in its package (assets/
 * in the .spore, or the folder assets/ of an unpacked app in developer mode).
 * Names are plain file names as in the package. MC_ERR_NOT_FOUND for apps
 * without a package (built-in apps) or an unknown name.
 */
mc_err_t mc_gate_asset_read(mc_app_t *app, const char *name, uint32_t offset, void *buf, size_t size, size_t *got);
mc_err_t mc_gate_asset_size(mc_app_t *app, const char *name, uint32_t *size);

/* ---- Languages (gate ABI 0.14) ----------------------------------------------
 * German and English are built in, more come as language packs. When the
 * language changes, the shell stops the apps; they start in the new one.
 */

/* Active language code ("de", "en", "pl", ...). Free. */
mc_err_t mc_gate_lang_get(mc_app_t *app, char *buf, size_t size);
/* Text @p key in the active language: the language pack's section for this
 * app, then the app's assets/strings.txt (active language, en, de). Not
 * found: the key itself and MC_ERR_NOT_FOUND. Placeholders {1}..{9} stay
 * (mc_text_fmt). Free. */
mc_err_t mc_gate_app_text(mc_app_t *app, const char *key, char *buf, size_t size);
/* Built-in C apps: text @p id of their generated table (strings.tsv) in the
 * active language. Valid until the restart. Free. */
const char *mc_gate_text(mc_app_t *app, const mc_text_table_t *table, unsigned id);
/* Gate ABI 0.22: text for the number @p n (plural forms). Tables have
 * KEY.one and KEY.other; a language pack may add KEY.zero, KEY.two, KEY.few
 * and KEY.many where its language needs them (Polish: 2 few, 5 many).
 * Built-in C apps pass the ids of KEY.one and KEY.other. Free. */
const char *mc_gate_text_n(mc_app_t *app, const mc_text_table_t *table, unsigned id_one, unsigned id_other,
                           uint32_t n);
#define MC_GATE_TEXT_KEY_MAX 64 /* longest KEY of mc_gate_app_text_n */
/* Gate ABI 0.22: like mc_gate_app_text for KEY.<form of n> ("hops" with 2
 * in Polish: hops.few), falling back to KEY.other. Free. */
mc_err_t mc_gate_app_text_n(mc_app_t *app, const char *key, uint32_t n, char *buf, size_t size);

typedef struct {
    char code[MC_GATE_LANG_CODE_MAX];
    char name[MC_GATE_LANG_NAME_MAX]; /* in the language itself */
} mc_gate_lang_t;

/* Installed languages, built-in first (C apps). Free. */
mc_err_t mc_gate_lang_info(mc_app_t *app, uint32_t index, mc_gate_lang_t *out);
/* Switches and stores the language (C apps). Needs SYSTEM. */
mc_err_t mc_gate_lang_set(mc_app_t *app, const char *code);

/* ---- Keyboard layouts (gate ABI 0.15, C apps) ------------------------------ */
typedef struct {
    char code[MC_GATE_KBD_CODE_MAX];
    char name[MC_GATE_KBD_NAME_MAX];
    bool active;  /* on the OS keyboard (the globe key cycles through them) */
    bool current; /* shown now */
} mc_gate_kbd_t;

/* Installed layouts, built-in first. Free. */
mc_err_t mc_gate_kbd_info(mc_app_t *app, uint32_t index, mc_gate_kbd_t *out);
/* Switches a layout on or off; the last active one stays (MC_ERR_INVALID_STATE). Needs SYSTEM. */
mc_err_t mc_gate_kbd_set_active(mc_app_t *app, const char *code, bool on);

/* ---- Alarms and timer ------------------------------------------------------
 * Need NOTIFY. A due alarm or timer rings even in standby (it wakes the
 * device), shows a notice to dismiss and leaves a notification.
 */
#define MC_GATE_ALARM_MAX 4
#define MC_GATE_ALARM_DAILY 0x7F /* days: bit 0 = Monday .. bit 6 = Sunday */
#define MC_GATE_ALARM_ONCE 0     /* no day: rings at the next occurrence, then switches itself off */

typedef struct {
    bool used;
    bool on;
    uint8_t hour;
    uint8_t minute;
    uint8_t days;
} mc_gate_alarm_t;

mc_err_t mc_gate_alarm_get(mc_app_t *app, int index, mc_gate_alarm_t *out);
/* used = false deletes the alarm. */
mc_err_t mc_gate_alarm_set(mc_app_t *app, int index, const mc_gate_alarm_t *alarm);
/* Countdown of 1 s .. 24 h; replaces a running one. */
mc_err_t mc_gate_timer_start(mc_app_t *app, uint32_t seconds);
mc_err_t mc_gate_timer_stop(mc_app_t *app);
/* Seconds left, 0 if no timer runs. */
mc_err_t mc_gate_timer_left(mc_app_t *app, uint32_t *seconds);

/* ---- Mesh (MeshCore over LoRa) -------------------------------------------
 * Reading needs LORA_RX; sending, the node's name, adverts, channels and
 * forgetting contacts need LORA_TX. Contacts are named by the first
 * MC_GATE_MESH_KEY_LEN bytes of their key. Channels live in slots
 * 0..MC_GATE_MESH_CHANNELS-1; slot 0 is the public channel.
 */
#define MC_GATE_MESH_KEY_LEN 6
#define MC_GATE_MESH_TEXT_MAX 160
#define MC_GATE_MESH_CHANNELS 4
#define MC_GATE_MESH_DIRECT 0xFF /* mc_gate_mesh_message_t.channel of a direct message */
#define MC_GATE_MESH_GONE 0xFE   /* ... of a message on a removed channel */

typedef struct {
    bool ready;            /* radio and mesh run */
    char name[32];         /* this node */
    uint8_t key[MC_GATE_MESH_KEY_LEN];
    uint32_t contacts;
    uint32_t messages;
    uint32_t newest;       /* seq of the newest message, 0 if none */
} mc_gate_mesh_info_t;

typedef struct {
    char name[32];
    uint8_t key[MC_GATE_MESH_KEY_LEN];
    uint8_t type;          /* 1 chat, 2 repeater, 3 room, 4 sensor */
    uint8_t hops;          /* 0xFF: path unknown */
    uint32_t heard;        /* their clock, seconds since 1970 */
} mc_gate_mesh_contact_t;

typedef enum {
    MC_GATE_MESH_IN = 0,
    MC_GATE_MESH_SENT,
    MC_GATE_MESH_DELIVERED,
    MC_GATE_MESH_FAILED,
} mc_gate_mesh_state_t;

typedef struct {
    uint32_t seq;
    uint32_t time;         /* seconds since 1970 */
    uint8_t channel;       /* channel slot, or MC_GATE_MESH_DIRECT */
    uint8_t key[MC_GATE_MESH_KEY_LEN];
    char peer[32];         /* contact, or the sender on a channel */
    uint8_t state;         /* mc_gate_mesh_state_t */
    char text[MC_GATE_MESH_TEXT_MAX + 1];
} mc_gate_mesh_message_t;

mc_err_t mc_gate_mesh_info(mc_app_t *app, mc_gate_mesh_info_t *out);
mc_err_t mc_gate_mesh_contact(mc_app_t *app, uint32_t index, mc_gate_mesh_contact_t *out);
/* Message @p index, 0 = newest. */
mc_err_t mc_gate_mesh_message(mc_app_t *app, uint32_t index, mc_gate_mesh_message_t *out);
mc_err_t mc_gate_mesh_send(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *text);
mc_err_t mc_gate_mesh_send_channel(mc_app_t *app, uint32_t slot, const char *text);
mc_err_t mc_gate_mesh_advert(mc_app_t *app);
mc_err_t mc_gate_mesh_set_name(mc_app_t *app, const char *name);
/* Forgets a contact; it comes back with its next advert. */
mc_err_t mc_gate_mesh_contact_remove(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN]);

typedef struct {
    char name[32];
    char psk[48];          /* key to share with others, base64 */
} mc_gate_mesh_channel_t;

/* MC_ERR_NOT_FOUND for a free slot. */
mc_err_t mc_gate_mesh_channel(mc_app_t *app, uint32_t slot, mc_gate_mesh_channel_t *out);
/* @p psk: base64 key (16 or 32 bytes). Without one, "#name" makes the
 * hashtag channel every MeshCore app finds under that name, any other name
 * a new private channel with a random key. A channel with the same key
 * returns its slot. MC_ERR_FULL if all slots are used. */
mc_err_t mc_gate_mesh_channel_add(mc_app_t *app, const char *name, const char *psk, uint32_t *slot);
/* Not the public channel (slot 0). */
mc_err_t mc_gate_mesh_channel_remove(mc_app_t *app, uint32_t slot);

/* ---- Mesh details (gate ABI 0.9; WebAssembly apps since 0.21) -------------
 * Reading and marking as read need LORA_RX; everything else LORA_TX. A chat
 * is a channel slot, or MC_GATE_MESH_DIRECT with a contact key. */
#define MC_GATE_MESH_ATTEMPTS 3        /* sends of a direct message, the last one by flood */
#define MC_GATE_MESH_BLOCKED_MAX 8
#define MC_GATE_MESH_MSGF_UNREAD  0x01 /* received and not yet read */
#define MC_GATE_MESH_MSGF_MENTION 0x02 /* names this node: "@[name]" */
#define MC_GATE_MESH_MSGF_CLI     0x04 /* 0.11: a command to a repeater or room, or its reply */
#define MC_GATE_MESH_MSGF_ROOM    0x08 /* 0.11: a post in a room (key: the room), peer: its author */
#define MC_GATE_MESH_CF_FAVOURITE 0x01 /* contact flags */
#define MC_GATE_MESH_CF_MUTED     0x80

typedef struct {
    mc_gate_mesh_message_t m;
    uint8_t hops;          /* received: hops it travelled, 0xFF unknown */
    int8_t snr_x4;         /* received: SNR in 1/4 dB */
    uint8_t repeats;       /* own channel message: times heard repeated */
    uint8_t attempt;       /* own direct message: sends so far */
    uint8_t flags;         /* MC_GATE_MESH_MSGF_* */
} mc_gate_mesh_message_ex_t;

typedef struct {
    char name[32];
    uint8_t pub[32];       /* full public key */
    uint8_t type;          /* 1 chat, 2 repeater, 3 room, 4 sensor */
    uint8_t flags;         /* MC_GATE_MESH_CF_* */
    uint8_t path_len;      /* hops of the known path, 0xFF unknown */
    uint8_t hash_size;     /* bytes per hop in path */
    uint8_t path[64];
    int32_t lat_e6, lon_e6; /* position from its advert, 0/0 none */
    uint32_t advert_time;  /* their clock */
    uint32_t heard;        /* our clock: last advert or path update, 0 unknown */
} mc_gate_mesh_contact_info_t;

typedef enum {
    MC_GATE_MESH_NOTIFY_ALL = 0,
    MC_GATE_MESH_NOTIFY_MENTIONS,
    MC_GATE_MESH_NOTIFY_NONE,
} mc_gate_mesh_notify_t;

#define MC_GATE_MESH_SCOPE_MAX 32 /* region name incl. NUL */

typedef struct {
    uint8_t notify;        /* mc_gate_mesh_notify_t */
    uint8_t keep_days;     /* messages older than this are deleted, 0 = kept */
    /* 0.21: flood scope of the channel: "" = the node's (prefs.scope), "*" = none,
     * else this region (letters, digits, - _ .) */
    char scope[MC_GATE_MESH_SCOPE_MAX];
} mc_gate_mesh_channel_prefs_t;

typedef struct {
    bool notify_new_contacts; /* notification when a node is heard for the first time */
    bool share_position;      /* 0.10: adverts carry the position below */
    int32_t lat_e6, lon_e6;   /* 0.10: own position in millionths of a degree, 0/0 none */
    uint16_t advert_hours;    /* 0.10: announce the node every so many hours, 0 = only by hand */
    char scope[32];           /* 0.11: flood scope (region), "" none; letters, digits, - _ . */
} mc_gate_mesh_prefs_t;

mc_err_t mc_gate_mesh_message_ex(mc_app_t *app, uint32_t index, mc_gate_mesh_message_ex_t *out);
mc_err_t mc_gate_mesh_mark_read(mc_app_t *app, uint32_t channel, const uint8_t key[MC_GATE_MESH_KEY_LEN]);
mc_err_t mc_gate_mesh_message_delete(mc_app_t *app, uint32_t seq);
/* Deletes the messages of a chat; MC_GATE_MESH_GONE: of all removed channels. */
mc_err_t mc_gate_mesh_chat_clear(mc_app_t *app, uint32_t channel, const uint8_t key[MC_GATE_MESH_KEY_LEN]);
/* Sends an own message again: a direct one with a new attempt (by flood
 * after a failure), a channel message as the same packet. */
mc_err_t mc_gate_mesh_resend(mc_app_t *app, uint32_t seq);
mc_err_t mc_gate_mesh_contact_info(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN],
                                   mc_gate_mesh_contact_info_t *out);
/* Sets favourite and muted; other flags stay. */
mc_err_t mc_gate_mesh_contact_set_flags(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], uint32_t flags);
/* Forgets the path: the next message goes by flood and finds a new one. */
mc_err_t mc_gate_mesh_reset_path(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN]);
mc_err_t mc_gate_mesh_channel_rename(mc_app_t *app, uint32_t slot, const char *name);
mc_err_t mc_gate_mesh_channel_prefs(mc_app_t *app, uint32_t slot, mc_gate_mesh_channel_prefs_t *out);
mc_err_t mc_gate_mesh_channel_set_prefs(mc_app_t *app, uint32_t slot, const mc_gate_mesh_channel_prefs_t *prefs);
/* Channel senders whose messages are dropped, by name. MC_ERR_FULL past
 * MC_GATE_MESH_BLOCKED_MAX. */
mc_err_t mc_gate_mesh_block(mc_app_t *app, const char *name, bool blocked);
/* Blocked name @p index; MC_ERR_NOT_FOUND past the end. */
mc_err_t mc_gate_mesh_blocked(mc_app_t *app, uint32_t index, char name[32]);
mc_err_t mc_gate_mesh_prefs(mc_app_t *app, mc_gate_mesh_prefs_t *out);
mc_err_t mc_gate_mesh_set_prefs(mc_app_t *app, const mc_gate_mesh_prefs_t *prefs);
/* Announces the node only to direct neighbours (zero hop). */
mc_err_t mc_gate_mesh_advert_local(mc_app_t *app);
/* The node's full public key, to share it. */
mc_err_t mc_gate_mesh_self_pub(mc_app_t *app, uint8_t out[32]);

/* ---- Mesh tools (gate ABI 0.10; WebAssembly apps since 0.21) --------------
 * Adding a contact, setting a path, ping and trace need LORA_TX, the result
 * LORA_RX. One ping or trace at a time: a new one replaces the last. */
#define MC_GATE_MESH_PROBE_HOPS 16

typedef enum {
    MC_GATE_MESH_PROBE_NONE = 0,
    MC_GATE_MESH_PROBE_PING,  /* a request by flood: finds the path, answers with the battery */
    MC_GATE_MESH_PROBE_TRACE, /* along the known path and back: the SNR at every hop */
} mc_gate_mesh_probe_kind_t;

typedef enum {
    MC_GATE_MESH_PROBE_IDLE = 0,
    MC_GATE_MESH_PROBE_WAITING,
    MC_GATE_MESH_PROBE_DONE,
    MC_GATE_MESH_PROBE_NO_ANSWER,
} mc_gate_mesh_probe_state_t;

typedef struct {
    uint8_t kind;          /* mc_gate_mesh_probe_kind_t */
    uint8_t state;         /* mc_gate_mesh_probe_state_t */
    uint8_t key[MC_GATE_MESH_KEY_LEN];
    uint32_t rtt_ms;       /* there and back */
    uint8_t out_hops;      /* ping: hops to the contact */
    uint8_t back_hops;     /* ping: hops of the answer */
    uint8_t n;             /* hops in hash[] (trace: there and back) */
    uint8_t hash[MC_GATE_MESH_PROBE_HOPS]; /* first byte of each repeater's key */
    int8_t snr_x4[MC_GATE_MESH_PROBE_HOPS + 1]; /* trace: SNR at each hop, the last one here (1/4 dB) */
    uint16_t battery_mv;   /* ping: the contact's battery, 0 unknown */
} mc_gate_mesh_probe_t;

/* Adds a contact by its full public key (from a link or QR code), or renames
 * a known one. @p type 1 chat, 2 repeater, 3 room, 4 sensor. */
mc_err_t mc_gate_mesh_contact_add(mc_app_t *app, const uint8_t pub[32], const char *name, uint32_t type);
/* Sets the path by hand: @p n one-byte repeater hashes, 0 = direct neighbour. */
mc_err_t mc_gate_mesh_set_path(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], const uint8_t *hashes,
                               uint32_t n);
mc_err_t mc_gate_mesh_ping(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN]);
/* Needs a known path of one-byte hashes with at least one repeater
 * (MC_ERR_INVALID_STATE otherwise). */
mc_err_t mc_gate_mesh_trace(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN]);
mc_err_t mc_gate_mesh_probe(mc_app_t *app, mc_gate_mesh_probe_t *out);

/* ---- Mesh servers (gate ABI 0.11; WebAssembly apps since 0.21) ------------
 * Login, requests and commands need LORA_TX, their result LORA_RX. One login
 * or request at a time: a new one replaces the last. Export and import need
 * LORA_TX and SD and use MC_GATE_MESH_EXPORT_FILE in the app's data folder. */
#define MC_GATE_MESH_READINGS_MAX 12
#define MC_GATE_MESH_PASSWORD_MAX 15
#define MC_GATE_MESH_EXPORT_FILE "meshcore-export.json"

typedef enum {
    MC_GATE_MESH_REMOTE_NONE = 0,
    MC_GATE_MESH_REMOTE_LOGIN,
    MC_GATE_MESH_REMOTE_STATUS,    /* statistics of a repeater or room */
    MC_GATE_MESH_REMOTE_TELEMETRY, /* sensors as Cayenne LPP */
    MC_GATE_MESH_REMOTE_REGIONS,   /* regions a repeater passes floods for; needs a known path */
    MC_GATE_MESH_REMOTE_ACCESS,    /* 0.21: access list of a repeater or room (admins only) */
    MC_GATE_MESH_REMOTE_NEIGHBOURS,/* 0.21: repeaters a repeater hears directly, newest first */
} mc_gate_mesh_remote_kind_t;

typedef enum {
    MC_GATE_MESH_REMOTE_IDLE = 0,
    MC_GATE_MESH_REMOTE_WAITING,
    MC_GATE_MESH_REMOTE_DONE,
    MC_GATE_MESH_REMOTE_DENIED,    /* login refused */
    MC_GATE_MESH_REMOTE_NO_ANSWER, /* also a wrong password: servers stay silent */
} mc_gate_mesh_remote_state_t;

/* A telemetry value as Cayenne LPP encodes it (raw integers, sign-extended):
 * 103 temperature 0.1 °C, 104 humidity 0.5 %, 115 pressure 0.1 hPa,
 * 116 voltage 0.01 V, 117 current 0.001 A, 136 GPS lat, lon 0.0001°, alt 0.01 m … */
typedef struct {
    uint8_t channel;       /* 1 = the node itself */
    uint8_t type;
    uint8_t n;             /* values in v[] */
    int32_t v[3];
} mc_gate_mesh_reading_t;

typedef struct {
    uint16_t battery_mv;
    uint16_t tx_queue;
    int16_t noise_floor;   /* dBm */
    int16_t last_rssi;     /* dBm */
    int16_t last_snr_x4;
    uint16_t err_events;
    uint32_t packets_recv, packets_sent;
    uint32_t air_secs;     /* time spent sending */
    uint32_t uptime_secs;
    uint32_t sent_flood, sent_direct, recv_flood, recv_direct;
    uint16_t direct_dups, flood_dups;
    uint32_t rx_air_secs;  /* repeater: time spent receiving */
    uint32_t recv_errors;  /* repeater */
    uint16_t posted, pushed; /* room: posts stored, posts delivered */
} mc_gate_mesh_status_t;

/* 0.21: an entry of an access list or a neighbour list. */
#define MC_GATE_MESH_PEERS_MAX 24
typedef struct {
    uint8_t key[MC_GATE_MESH_KEY_LEN]; /* first bytes of its public key */
    uint8_t permissions;   /* access list: 1 read only, 2 read/write, 3 admin */
    int8_t snr_x4;         /* neighbours: SNR it was last heard with, 1/4 dB */
    uint32_t heard_secs;   /* neighbours: seconds since it was last heard */
} mc_gate_mesh_peer_t;

typedef struct {
    uint8_t kind;          /* mc_gate_mesh_remote_kind_t */
    uint8_t state;         /* mc_gate_mesh_remote_state_t */
    uint8_t key[MC_GATE_MESH_KEY_LEN];
    uint32_t rtt_ms;
    bool admin;            /* login */
    uint8_t permissions;   /* login: 0 guest, 1 read only, 2 read/write, 3 admin */
    uint8_t fw_level;
    uint32_t their_time;   /* their clock in the answer, 0 unknown */
    mc_gate_mesh_status_t status;
    uint8_t n;             /* telemetry: values in readings[] */
    mc_gate_mesh_reading_t readings[MC_GATE_MESH_READINGS_MAX];
    char text[MC_GATE_MESH_TEXT_MAX + 1]; /* regions, separated by commas ("*": also unscoped) */
    /* 0.21: access list, neighbours */
    uint16_t total;        /* neighbours the repeater knows (may be more than came) */
    uint8_t n_peers;
    mc_gate_mesh_peer_t peers[MC_GATE_MESH_PEERS_MAX];
} mc_gate_mesh_remote_t;

typedef struct {
    bool admin;
    uint8_t permissions;
    uint32_t since;        /* seconds since 1970, 0 unknown */
} mc_gate_mesh_session_t;

typedef struct {
    bool identity;         /* the private key was taken over */
    uint16_t contacts;     /* added or updated */
    uint16_t channels;     /* added */
    uint16_t skipped;      /* no room left */
} mc_gate_mesh_import_t;

/* Logs in to a repeater, room or sensor; @p password "" for a guest. A room
 * then sends its posts since the last one (MC_GATE_MESH_MSGF_ROOM). */
mc_err_t mc_gate_mesh_login(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *password);
mc_err_t mc_gate_mesh_logout(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN]);
/* MC_ERR_NOT_FOUND if not logged in. */
mc_err_t mc_gate_mesh_session(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], mc_gate_mesh_session_t *out);
/* Status, telemetry, regions, access list or neighbours (mc_gate_mesh_remote_kind_t). */
mc_err_t mc_gate_mesh_request(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], uint32_t kind);
mc_err_t mc_gate_mesh_remote(mc_app_t *app, mc_gate_mesh_remote_t *out);
/* A command line for a repeater or room (admins); command and reply land in
 * the messages with MC_GATE_MESH_MSGF_CLI. */
mc_err_t mc_gate_mesh_command(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *text);
/* Writes identity (with the private key!) and configuration to the export
 * file; reads it back, merging contacts and channels. The file may also hold
 * only a private key as 128 hex digits (as the MeshCore app exports it). */
mc_err_t mc_gate_mesh_export(mc_app_t *app);
mc_err_t mc_gate_mesh_import(mc_app_t *app, mc_gate_mesh_import_t *out);

/* ---- Meshtastic (gate ABI 0.18, C apps only) --------------------------------
 * The Meshtastic node of the OS (service mc_mtastic). Reading needs LORA_RX;
 * sending, settings, channels and changing nodes need LORA_TX. Nodes are
 * named by their number ("!%08x"). The structures match the service's. */
#define MC_GATE_MT_BROADCAST 0xFFFFFFFFu
#define MC_GATE_MT_LONG_MAX 40
#define MC_GATE_MT_SHORT_MAX 5
#define MC_GATE_MT_CHANNEL_NAME_MAX 12
#define MC_GATE_MT_TEXT_MAX 200
#define MC_GATE_MT_CHANNELS 4
#define MC_GATE_MT_DIRECT 0xFF   /* message channel of a direct message */
#define MC_GATE_MT_GONE 0xFE     /* ... of a removed channel */
#define MC_GATE_MT_ROUTE_MAX 8
#define MC_GATE_MT_URL_MAX 200

/* presets (Meshtastic ModemPreset) */
#define MC_GATE_MT_LONG_FAST 0
#define MC_GATE_MT_LONG_SLOW 1
#define MC_GATE_MT_MEDIUM_SLOW 3
#define MC_GATE_MT_MEDIUM_FAST 4
#define MC_GATE_MT_SHORT_SLOW 5
#define MC_GATE_MT_SHORT_FAST 6
#define MC_GATE_MT_LONG_MODERATE 7
/* roles */
#define MC_GATE_MT_ROLE_CLIENT 0
#define MC_GATE_MT_ROLE_CLIENT_MUTE 1
/* node flags */
#define MC_GATE_MT_NF_FAVOURITE 0x01
#define MC_GATE_MT_NF_IGNORED 0x02
#define MC_GATE_MT_NF_MUTED 0x04
/* channel notifications */
#define MC_GATE_MT_NOTIFY_ALL 0
#define MC_GATE_MT_NOTIFY_MENTIONS 1
#define MC_GATE_MT_NOTIFY_NONE 2
/* message states and flags */
#define MC_GATE_MT_MSG_IN 0
#define MC_GATE_MT_MSG_SENT 1
#define MC_GATE_MT_MSG_DELIVERED 2  /* direct: acknowledged by the recipient */
#define MC_GATE_MT_MSG_HEARD 3      /* channel: someone passed it on */
#define MC_GATE_MT_MSG_FAILED 4
#define MC_GATE_MT_MSGF_UNREAD 0x01
#define MC_GATE_MT_MSGF_PKI 0x02
#define MC_GATE_MT_MSGF_MENTION 0x04
/* traceroute */
#define MC_GATE_MT_TRACE_IDLE 0
#define MC_GATE_MT_TRACE_WAITING 1
#define MC_GATE_MT_TRACE_DONE 2
#define MC_GATE_MT_TRACE_NO_ANSWER 3
#define MC_GATE_MT_SNR_UNKNOWN (-128)

typedef struct {
    uint32_t num;
    char long_name[MC_GATE_MT_LONG_MAX];
    char short_name[MC_GATE_MT_SHORT_MAX];
    uint16_t hw_model;            /* Meshtastic HardwareModel, 0 unknown */
    uint8_t role;
    uint8_t flags;                /* MC_GATE_MT_NF_* */
    bool has_key;                 /* direct messages possible */
    uint8_t pub[32];
    uint32_t heard;               /* seconds since 1970 */
    int8_t snr_x4;
    int16_t rssi;
    uint8_t hops;                 /* 0xFF unknown */
    bool has_pos;
    int32_t lat_e7, lon_e7;
    int32_t alt_m;
    uint32_t pos_time;
    uint8_t battery;              /* percent, 101 on power, 0 unknown */
    uint16_t voltage_mv;
    uint32_t uptime_s;
    uint8_t chan_util;
    uint8_t air_util_tx;
} mc_gate_mt_node_t;

typedef struct {
    char name[MC_GATE_MT_CHANNEL_NAME_MAX]; /* "" on slot 0: the preset's name */
    uint8_t psk[32];
    uint8_t psk_len;              /* 0, 1 (default key + n - 1), 16 or 32 */
    uint8_t notify;               /* MC_GATE_MT_NOTIFY_* */
} mc_gate_mt_channel_t;

typedef struct {
    char long_name[MC_GATE_MT_LONG_MAX];
    char short_name[MC_GATE_MT_SHORT_MAX];
    uint8_t preset;
    uint8_t role;
    uint8_t hop_limit;            /* 1..7 */
    int8_t tx_dbm;
    bool share_position;
    int32_t lat_e7, lon_e7;
    int32_t alt_m;
    uint8_t nodeinfo_hours;       /* 0 = only at start and by hand */
    bool notify_new_nodes;
} mc_gate_mt_prefs_t;

typedef struct {
    uint32_t seq;
    uint32_t id;
    uint32_t time;
    uint8_t channel;              /* slot, MC_GATE_MT_DIRECT or MC_GATE_MT_GONE */
    uint32_t peer;
    char peer_name[MC_GATE_MT_LONG_MAX];
    uint8_t state;
    uint8_t error;                /* failed: Meshtastic Routing.Error, 0 = no answer */
    uint8_t attempt;
    uint8_t hops;
    int8_t snr_x4;
    int16_t rssi;
    uint8_t flags;
    char text[MC_GATE_MT_TEXT_MAX + 1];
} mc_gate_mt_message_t;

typedef struct {
    uint8_t state;
    uint32_t target;
    uint32_t rtt_ms;
    uint8_t n_towards, n_back;
    uint32_t towards[MC_GATE_MT_ROUTE_MAX];
    int8_t snr_towards[MC_GATE_MT_ROUTE_MAX + 1];
    uint32_t back[MC_GATE_MT_ROUTE_MAX];
    int8_t snr_back[MC_GATE_MT_ROUTE_MAX + 1];
} mc_gate_mt_trace_t;

typedef struct {
    bool ready;
    uint32_t num;
    char long_name[MC_GATE_MT_LONG_MAX];
    char short_name[MC_GATE_MT_SHORT_MAX];
    uint8_t pub[32];
    uint32_t nodes;
    uint32_t nodes_online;        /* heard in the last 2 hours */
    uint32_t messages;
    uint32_t newest;              /* seq of the newest message */
    uint32_t freq_khz;
    uint8_t preset;
    uint32_t tx_air_ms_hour;      /* own airtime in the last hour */
    uint32_t duty_limit_ms;       /* allowed per hour */
    uint32_t relayed;
} mc_gate_mt_info_t;

/* MC_ERR_NOT_SUPPORTED if Meshtastic is not installed. */
mc_err_t mc_gate_mt_info(mc_app_t *app, mc_gate_mt_info_t *out);
mc_err_t mc_gate_mt_prefs(mc_app_t *app, mc_gate_mt_prefs_t *out);
mc_err_t mc_gate_mt_set_prefs(mc_app_t *app, const mc_gate_mt_prefs_t *prefs);
/* Node @p index, most recently heard first; MC_ERR_NOT_FOUND past the end. */
mc_err_t mc_gate_mt_node(mc_app_t *app, uint32_t index, mc_gate_mt_node_t *out);
mc_err_t mc_gate_mt_node_find(mc_app_t *app, uint32_t num, mc_gate_mt_node_t *out);
mc_err_t mc_gate_mt_node_set_flags(mc_app_t *app, uint32_t num, uint32_t flags);
mc_err_t mc_gate_mt_node_remove(mc_app_t *app, uint32_t num);
/* Asks a node for its NodeInfo (@p what 0) or position (1). */
mc_err_t mc_gate_mt_request(mc_app_t *app, uint32_t num, uint32_t what);
mc_err_t mc_gate_mt_traceroute(mc_app_t *app, uint32_t num);
mc_err_t mc_gate_mt_trace(mc_app_t *app, mc_gate_mt_trace_t *out);
/* Sends NodeInfo (and the position if shared) now. */
mc_err_t mc_gate_mt_announce(mc_app_t *app);
mc_err_t mc_gate_mt_channel(mc_app_t *app, uint32_t slot, mc_gate_mt_channel_t *out);
mc_err_t mc_gate_mt_channel_set(mc_app_t *app, uint32_t slot, const mc_gate_mt_channel_t *ch);
/* A new channel with a random key in the first free slot (MC_ERR_FULL if none). */
mc_err_t mc_gate_mt_channel_new(mc_app_t *app, const char *name, uint32_t *slot);
mc_err_t mc_gate_mt_channel_remove(mc_app_t *app, uint32_t slot);
/* The link to share a channel (https://meshtastic.org/e/#...). */
mc_err_t mc_gate_mt_channel_url(mc_app_t *app, uint32_t slot, char *out, size_t size);
/* Adds the channels of a link in free slots; @p added counts them. */
mc_err_t mc_gate_mt_channel_import(mc_app_t *app, const char *url, uint32_t *added);
mc_err_t mc_gate_mt_send_channel(mc_app_t *app, uint32_t slot, const char *text);
/* MC_ERR_NOT_FOUND while the node's key is unknown (its NodeInfo is asked for). */
mc_err_t mc_gate_mt_send_direct(mc_app_t *app, uint32_t num, const char *text);
/* Message @p index, 0 = newest. */
mc_err_t mc_gate_mt_message(mc_app_t *app, uint32_t index, mc_gate_mt_message_t *out);
mc_err_t mc_gate_mt_mark_read(mc_app_t *app, uint32_t channel, uint32_t peer);
mc_err_t mc_gate_mt_message_delete(mc_app_t *app, uint32_t seq);
mc_err_t mc_gate_mt_chat_clear(mc_app_t *app, uint32_t channel, uint32_t peer);
mc_err_t mc_gate_mt_resend(mc_app_t *app, uint32_t seq);

/* ---- Radio settings -------------------------------------------------------
 * Reading needs no capability, changing (for all apps) needs SYSTEM. Nodes
 * hear each other only with the same frequency, bandwidth and spreading
 * factor; the coding rate only affects sending. */
typedef struct {
    uint32_t freq_khz;     /* e.g. 869618 */
    uint16_t bw_x10;       /* bandwidth in 0.1 kHz, e.g. 625 */
    uint8_t sf;            /* 7..12 */
    uint8_t cr;            /* 5..8 for 4/5..4/8 */
    int8_t tx_dbm;         /* -9..22 */
    bool ready;            /* the radio runs (get only) */
    uint32_t rx, tx;       /* packets since boot (get only) */
    int16_t last_rssi;     /* dBm of the last packet (get only) */
    int8_t last_snr;       /* dB (get only) */
    bool managed;          /* another app (Meshtastic) sets the radio; set fails (get only, ABI 0.18) */
} mc_gate_radio_t;

mc_err_t mc_gate_radio_get(mc_app_t *app, mc_gate_radio_t *out);
mc_err_t mc_gate_radio_set(mc_app_t *app, const mc_gate_radio_t *cfg);

/* ---- NFC (gate ABI 0.19) ---------------------------------------------------
 * All calls need NFC. A scan keeps the tag it finds as the app's current
 * tag; the other reader calls work on it (MC_ERR_INVALID_STATE without one,
 * MC_ERR_IO if it left the field). Calls block while the reader talks to the
 * tag. NDEF messages are plain records without TLV (mc_ndef.h builds and
 * reads them). While an app emulates a tag, nobody can read tags. */
#define MC_GATE_NFC_NDEF_MAX 1024  /* largest NDEF message to read or write */
#define MC_GATE_NFC_EMU_MAX 491    /* largest NDEF message of an emulated tag */
#define MC_GATE_NFC_SCAN_MAX_MS 5000
#define MC_GATE_NFC_BLOCK_MAX 32    /* largest block of any tag */

typedef struct {
    uint8_t tech;        /* 1 NFC-A, 2 NFC-B, 3 FeliCa, 4 NFC-V (ISO 15693) */
    uint8_t family;      /* 0 other, 1 NTAG/Ultralight, 2 MIFARE Classic, 3 ISO-DEP, 4 ISO 15693, 5 FeliCa */
    uint8_t uid_len;
    uint8_t sak;         /* NFC-A */
    uint8_t uid[10];
    uint16_t atqa;       /* NFC-A */
    uint16_t block_size; /* bytes per block; 0: no block access */
    uint16_t blocks;
    uint16_t user_bytes; /* user memory (roughly the room for NDEF) */
    uint16_t reserved;
    char name[24];       /* "NTAG215", "MIFARE Classic 1K", ... */
} mc_gate_nfc_tag_t;

/* MIFARE Classic key; NULL in the calls is key A FF FF FF FF FF FF. */
typedef struct {
    uint8_t key[6];
    uint8_t key_b; /* 1: key B */
    uint8_t reserved;
} mc_gate_nfc_key_t;

typedef struct {
    uint8_t ready;      /* the device has NFC */
    uint8_t emu_state;  /* 0 off, 1 waiting for a reader, 2 a reader is reading */
    uint8_t emu_mine;   /* the calling app emulates */
    uint8_t reserved;
    uint32_t emu_reads; /* readers that picked the tag since the start */
} mc_gate_nfc_status_t;

mc_err_t mc_gate_nfc_status(mc_app_t *app, mc_gate_nfc_status_t *out);
/* Looks for a tag for up to timeout_ms (at most MC_GATE_NFC_SCAN_MAX_MS).
 * MC_ERR_NOT_FOUND if none came. */
mc_err_t mc_gate_nfc_scan(mc_app_t *app, uint32_t timeout_ms, mc_gate_nfc_tag_t *out);
/* NDEF message of the current tag. MC_ERR_NOT_FOUND: the tag holds none;
 * MC_ERR_BUF_TOO_SMALL: *len says how large it is. */
mc_err_t mc_gate_nfc_ndef_read(mc_app_t *app, uint8_t *buf, size_t size, size_t *len);
/* Writes an NDEF message (formats a blank NTAG/Ultralight). MC_ERR_FULL if
 * it does not fit on the tag. */
mc_err_t mc_gate_nfc_ndef_write(mc_app_t *app, const uint8_t *msg, size_t len);
/* One block (block_size bytes). Writing refuses blocks that could lock or
 * break the tag (UID, lock and configuration pages, sector trailers) with
 * MC_ERR_INVALID_ARG; a wrong MIFARE Classic key gives MC_ERR_DENIED. */
mc_err_t mc_gate_nfc_block_read(mc_app_t *app, uint32_t block, const mc_gate_nfc_key_t *key, uint8_t *buf,
                                size_t size, size_t *got);
mc_err_t mc_gate_nfc_block_write(mc_app_t *app, uint32_t block, const mc_gate_nfc_key_t *key, const uint8_t *data,
                                 size_t len);
/* Emulates an NTAG215 holding the NDEF message (a phone reads it as a tag)
 * until the app stops it or ends; a second call replaces the message.
 * MC_ERR_INVALID_STATE while another app emulates. */
mc_err_t mc_gate_nfc_emulate(mc_app_t *app, const uint8_t *ndef, size_t len);
mc_err_t mc_gate_nfc_emulate_stop(mc_app_t *app);

/* Power: battery and standby. Reading needs no capability. */
typedef struct {
    int16_t battery_percent; /* 0..100, -1 unknown */
    int16_t battery_mv;      /* -1 unknown */
    int8_t charging;         /* 1, 0, -1 unknown */
    uint32_t idle_s;         /* standby after this many seconds without touch, 0 = never */
} mc_power_info_t;

mc_err_t mc_gate_power_info(mc_app_t *app, mc_power_info_t *out);
/* Standby timeout in seconds (0 = never, at most a day). Needs SYSTEM. */
mc_err_t mc_gate_power_set_idle(mc_app_t *app, uint32_t seconds);
/* Goes to standby now. Needs SYSTEM. */
mc_err_t mc_gate_power_sleep(mc_app_t *app);
/* Switches the device off (gate ABI 0.13, C apps). Needs SYSTEM. Returns
 * MC_ERR_INVALID_STATE if USB power keeps it on. */
mc_err_t mc_gate_power_off(mc_app_t *app);

/* Sets the local time (gate ABI 0.22); the weekday is computed. The device
 * keeps it in its RTC. MC_ERR_INVALID_ARG for impossible dates or years
 * outside 2025..2099. Needs SYSTEM. */
mc_err_t mc_gate_time_set(mc_app_t *app, const mc_datetime_t *dt);

/* ---- Network (gate ABI 0.23) ------------------------------------------------
 * Reading the state is free; switching WLAN, scanning and choosing the
 * network need SYSTEM; downloads need NET. */
#define MC_GATE_NET_SSID_MAX 33
#define MC_GATE_NET_PASS_MAX 64

typedef enum {
    MC_GATE_NET_OFF = 0,
    MC_GATE_NET_IDLE,
    MC_GATE_NET_CONNECTING,
    MC_GATE_NET_CONNECTED,
    MC_GATE_NET_FAILED, /* wrong password or not reachable */
} mc_gate_net_state_t;

typedef struct {
    uint8_t state;   /* mc_gate_net_state_t */
    uint8_t enabled; /* WLAN switched on */
    int8_t rssi;     /* dBm while connected */
    uint8_t time_synced; /* the clock came from NTP */
    char ssid[MC_GATE_NET_SSID_MAX]; /* stored network, "" = none */
    char ip[16];
    uint8_t reserved[3];
} mc_gate_net_t;

typedef struct {
    char ssid[MC_GATE_NET_SSID_MAX];
    int8_t rssi;
    uint8_t secure;
    uint8_t reserved;
} mc_gate_net_ap_t;

mc_err_t mc_gate_net_info(mc_app_t *app, mc_gate_net_t *out);
mc_err_t mc_gate_net_set_enabled(mc_app_t *app, bool on);
/* Up to @p max networks, strongest first; *count gets how many. */
mc_err_t mc_gate_net_scan(mc_app_t *app, mc_gate_net_ap_t *out, uint32_t max, uint32_t *count);
/* Stores the network and joins it (returns at once; see mc_gate_net_info). */
mc_err_t mc_gate_net_connect(mc_app_t *app, const char *ssid, const char *password);
mc_err_t mc_gate_net_forget(mc_app_t *app);
/* GET @p url (https:// or http://) into @p buf; *len gets the size.
 * MC_ERR_INVALID_STATE without a connection, MC_ERR_FULL if it does not
 * fit, MC_ERR_NOT_FOUND for HTTP 404. Blocks until done. Needs NET. */
mc_err_t mc_gate_net_get(mc_app_t *app, const char *url, void *buf, size_t size, size_t *len);

/* ---- OS updates (gate ABI 0.23, SYSTEM) ------------------------------------ */
typedef enum {
    MC_GATE_OTA_IDLE = 0,
    MC_GATE_OTA_CHECKING,
    MC_GATE_OTA_UP_TO_DATE,
    MC_GATE_OTA_AVAILABLE,
    MC_GATE_OTA_DOWNLOADING,
    MC_GATE_OTA_READY,   /* starts with the restart */
    MC_GATE_OTA_FAILED,
} mc_gate_ota_state_t;

typedef struct {
    uint8_t state;       /* mc_gate_ota_state_t */
    uint8_t reserved[3];
    char current[16];
    char available[16];
    uint32_t size;       /* bytes of the new image */
    uint32_t done;       /* written so far */
    int32_t error;       /* mc_err_t of the last check or install */
} mc_gate_ota_t;

mc_err_t mc_gate_ota_info(mc_app_t *app, mc_gate_ota_t *out);
/* Loads the signed release description (blocks; needs the network). */
mc_err_t mc_gate_ota_check(mc_app_t *app);
/* Downloads, checks and activates the available version (blocks for minutes). */
mc_err_t mc_gate_ota_install(mc_app_t *app);
/* Restarts into the new version after MC_GATE_OTA_READY. */
mc_err_t mc_gate_ota_restart(mc_app_t *app);

/* Developer mode: unsigned apps from the microSD card load too. Switching it
 * reloads the apps on the card. Needs SYSTEM. */
mc_err_t mc_gate_devmode_get(mc_app_t *app, bool *on);
mc_err_t mc_gate_devmode_set(mc_app_t *app, bool on);

/* ---- App store --------------------------------------------------------
 * The catalog is a signed index.json on the microSD card (/sd/store/, later
 * downloaded). Installing checks hash and signature of the package and that
 * its app.json names the same id, version and capabilities as the catalog.
 * All calls need INSTALL and may take seconds (they read the card).
 */
typedef enum {
    MC_STORE_AVAILABLE = 0, /* not installed */
    MC_STORE_INSTALLED,     /* this version is installed */
    MC_STORE_UPDATE,        /* an older version is installed */
    MC_STORE_NEEDS_OS,      /* needs a newer OS */
} mc_store_state_t;

typedef struct {
    char id[MC_APP_ID_MAX];
    char name[32];
    char version[16];     /* in the catalog (for installed apps: installed) */
    char installed[16];   /* installed version, "" if none */
    char category[24];
    char description[200];
    mc_caps_t caps;
    mc_caps_t new_caps;   /* capabilities an update adds */
    uint32_t size_kib;
    uint8_t state;        /* mc_store_state_t */
    bool verified;        /* installed: signed by a trusted catalog key */
    bool is_lang;         /* a language pack (gate ABI 0.14), not an app */
    char lang[MC_GATE_LANG_CODE_MAX]; /* its language */
    bool is_keyboard;     /* a keyboard layout (gate ABI 0.15), not an app */
    char layout[MC_GATE_KBD_CODE_MAX]; /* its layout */
    bool has_prev;        /* gate ABI 0.21: the version before the last update is kept */
    char prev_version[16]; /* gate ABI 0.22: its version, "" if unknown */
} mc_store_entry_t;

typedef struct {
    char name[32];
    int64_t timestamp;    /* seconds since 1970 */
    uint32_t count;       /* entries */
} mc_store_info_t;

/* Reads the catalog from the card and checks its signature. MC_ERR_DENIED if
 * it is unsigned, signed by an unknown key or older than the last one. */
mc_err_t mc_gate_store_load(mc_app_t *app, mc_store_info_t *out);
/* Catalog entry @p i (0..count-1), with the state on this device. */
mc_err_t mc_gate_store_entry(mc_app_t *app, uint32_t i, mc_store_entry_t *out);
/* Installed app @p i, also those not in the catalog. MC_ERR_NOT_FOUND past the end. */
mc_err_t mc_gate_store_installed(mc_app_t *app, uint32_t i, mc_store_entry_t *out);
/* Installs or updates an app from the catalog. MC_ERR_INVALID_STATE while it runs. */
mc_err_t mc_gate_store_install(mc_app_t *app, const char *id);
/* Removes an installed app, with its data unless @p keep_data. */
mc_err_t mc_gate_store_remove(mc_app_t *app, const char *id, bool keep_data);
/* Gate ABI 0.21: puts the version before the last update back (has_prev);
 * the current one is kept instead, so it can be undone. MC_ERR_INVALID_STATE
 * while the app runs or without a previous version. */
mc_err_t mc_gate_store_rollback(mc_app_t *app, const char *id);
/* Gate ABI 0.23: loads the catalog from the network onto the card (only a
 * correctly signed, not older one replaces it); then mc_gate_store_load.
 * Installing downloads a missing package by itself. */
mc_err_t mc_gate_store_refresh(mc_app_t *app);

/* Notification in the status bar. Needs NOTIFY. */
mc_err_t mc_gate_notify_post(mc_app_t *app, const char *text);

/* Full E-paper refresh (with flashing) to clear ghosting. Needs EPD_REFRESH;
 * normal refreshes are chosen by the OS. */
mc_err_t mc_gate_display_full_refresh(mc_app_t *app);

/* Refresh mode of the E-paper (gate ABI 0.16, C apps): partial refreshes of
 * the changed rectangle (default), of the whole frame, or full refreshes
 * only, for panels where partial refreshes go wrong. Stored by the OS. */
typedef enum {
    MC_GATE_DISPLAY_WINDOW = 0,
    MC_GATE_DISPLAY_FRAME = 1,
    MC_GATE_DISPLAY_FULL = 2,
} mc_gate_display_mode_t;

typedef struct {
    uint32_t mode;               /* mc_gate_display_mode_t */
    uint32_t partial_limit;      /* a full refresh follows after this many partial ones */
    uint32_t partial_since_full; /* partial refreshes since the last full one */
    uint32_t refreshes;          /* all refreshes since boot (counts up when one is done) */
    uint32_t crisp;              /* gate ABI 0.22: 1 = text without gray edges (a test) */
} mc_gate_display_t;

/* Display state (gate ABI 0.16, C apps). Free. */
mc_err_t mc_gate_display_info(mc_app_t *app, mc_gate_display_t *out);
/* Sets the refresh mode (gate ABI 0.16, C apps). Needs SYSTEM. */
mc_err_t mc_gate_display_set_mode(mc_app_t *app, uint32_t mode);
/* Crisp text (gate ABI 0.22), a test for the real panel: smoothed edges of
 * text become black or white, so partial refreshes show no dot pattern.
 * Stored. Needs SYSTEM. */
mc_err_t mc_gate_display_set_crisp(mc_app_t *app, bool on);

/* ---- User interface ----------------------------------------------------
 * An app describes its page as a tree of widgets; the OS draws it and decides
 * how the E-paper refreshes. Only the foreground app is visible; changes of
 * background apps take effect when they come to the front. Widgets are
 * addressed by ids; MC_UI_ROOT is the page itself. Calls return
 * MC_ERR_NOT_SUPPORTED when there is no display or the app was not started
 * by the shell (apps must cope with that).
 */
typedef int32_t mc_ui_id_t;
#define MC_UI_ROOT 0
#define MC_UI_WAIT_FOREVER UINT32_MAX

typedef enum {
    MC_UI_TEXT = 1,   /* wrapped text */
    MC_UI_HEADING,    /* large text */
    MC_UI_BUTTON,     /* sends MC_UI_EV_CLICK */
    MC_UI_SWITCH,     /* text with on/off switch, value 0/1, sends MC_UI_EV_CHANGE */
    MC_UI_LIST,       /* container for MC_UI_LIST_ITEM */
    MC_UI_LIST_ITEM,  /* only inside a list, sends MC_UI_EV_CLICK */
    MC_UI_PROGRESS,   /* bar, value 0..100 */
    MC_UI_SLIDER,     /* slider, value 0..100, sends MC_UI_EV_CHANGE when released */
    MC_UI_BIG,        /* very large text, e.g. a clock */
    MC_UI_INPUT,      /* one-line text input with the OS keyboard; text = placeholder,
                         sends MC_UI_EV_CHANGE (value = length) when the user confirms */
    MC_UI_PAGE,       /* text that fills the rest of the page, for reading: shows as much of
                         its text as fits, ui_get_value = bytes shown; ui_set_value = text
                         size (0 normal, 1 large; clears the text, set it again); a tap
                         sends MC_UI_EV_CLICK with value = x position in percent (0..100) */
    /* since gate ABI 0.10 */
    MC_UI_CARD,       /* paper card with a black outline: holds other widgets (no cards) */
    MC_UI_BUBBLE,     /* chat bubble: value 0 = received (left, gray), 1 = own (right,
                         black); text after a '\n' is the small caption below it; a tap
                         sends MC_UI_EV_CLICK */
    MC_UI_CHOICE,     /* one of several: text = options separated by '|', value = the
                         chosen one (0..); a tap sends MC_UI_EV_CHANGE with its index */
    MC_UI_CHIPS,      /* round buttons that wrap: text = labels separated by '|'; a tap
                         sends MC_UI_EV_CLICK with value = index */
    MC_UI_DIVIDER,    /* line with a small centered text (may be empty) */
    MC_UI_IMAGE,      /* picture, centered: "moos" (built-in moss cushion, page width);
                         since 0.21 also "asset:NAME" (a .mci file of the package),
                         "file:NAME" (a .mci file in the app's data folder, needs SD) or
                         "" (empty, filled with mc_gate_ui_set_image) */
    MC_UI_QR,         /* QR code of the text (a link to share), 240 px square */
    /* since gate ABI 0.20 */
    MC_UI_TEXTAREA,   /* text input over several lines (up to MC_UI_TEXTAREA_MAX_CHARS; the
                         text wraps, longer texts scroll inside it); otherwise like
                         MC_UI_INPUT: text = placeholder, MC_UI_EV_CHANGE when confirmed */
    /* since gate ABI 0.21 */
    MC_UI_TABS,       /* tab bar, page width: text = tab names separated by '|', value = the
                         open tab (0..); a tap sends MC_UI_EV_CHANGE with its index (the app
                         then shows that tab's widgets below it) */
} mc_ui_kind_t;

/*
 * Since gate ABI 0.10 a list is a card: its items are rows with thin lines
 * between them. A row's text may have a second, smaller line after '\n';
 * ui_set_value on a row shows a count at its end (0 hides it).
 */

#define MC_UI_INPUT_MAX_CHARS 80 /* characters in an input */
/* Buffer for the text of an input: every character of the OS fonts takes at
 * most 3 bytes in UTF-8, plus the NUL. */
#define MC_UI_INPUT_BUF (MC_UI_INPUT_MAX_CHARS * 3 + 1)
#define MC_UI_TEXTAREA_MAX_CHARS 500 /* characters in a text area (gate ABI 0.20) */
#define MC_UI_TEXTAREA_BUF (MC_UI_TEXTAREA_MAX_CHARS * 3 + 1)

typedef enum {
    MC_UI_EV_CLICK = 1,   /* id = widget */
    MC_UI_EV_CHANGE,      /* id = widget, value = new value */
    MC_UI_EV_FOREGROUND,  /* the app is visible again */
    MC_UI_EV_BACKGROUND,  /* the user left the app; it may keep working (BACKGROUND) */
    MC_UI_EV_QUIT,        /* the app should end soon: return from its main function */
    MC_UI_EV_TAP,         /* 0.12: tap on the canvas, id = MC_UI_ROOT, value = x << 16 | y */
} mc_ui_event_kind_t;

typedef struct {
    mc_ui_event_kind_t kind;
    mc_ui_id_t id;
    int32_t value;
} mc_ui_event_t;

/* Adds a widget at the end of @p parent (MC_UI_ROOT or a list for list items). */
mc_err_t mc_gate_ui_add(mc_app_t *app, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text, mc_ui_id_t *out_id);
mc_err_t mc_gate_ui_set_text(mc_app_t *app, mc_ui_id_t id, const char *text);
/* Value of a switch (0/1), progress bar or slider (0..100). */
mc_err_t mc_gate_ui_set_value(mc_app_t *app, mc_ui_id_t id, int32_t value);
mc_err_t mc_gate_ui_get_value(mc_app_t *app, mc_ui_id_t id, int32_t *out);
/* Text of an input or a text widget, NUL-terminated UTF-8. MC_ERR_BUF_TOO_SMALL
 * if it does not fit (the start is copied anyway, cut between characters). */
mc_err_t mc_gate_ui_get_text(mc_app_t *app, mc_ui_id_t id, char *buf, size_t size);
/* Removes a widget and its children. */
mc_err_t mc_gate_ui_remove(mc_app_t *app, mc_ui_id_t id);
/* Round icon at the start of a row, button or switch: an MC_ICON_* symbol
 * (gray circle) or up to 2 letters (black circle, e.g. initials). NULL or
 * "" removes it. Gate ABI 0.10. */
mc_err_t mc_gate_ui_set_icon(mc_app_t *app, mc_ui_id_t id, const char *icon);

/* Pictures (gate ABI 0.21): pixels as on the canvas, 2 bits each
 * (MC_GATE_CANVAS_BLACK .. WHITE), the leftmost in the high bits, every row
 * starting on a new byte ((w + 3) / 4 bytes). A .mci file is the same with a
 * header: "MCI2", width and height (16 bit, little endian), then the rows.
 * At most MC_GATE_IMAGE_MAX_W x MC_GATE_IMAGE_MAX_H. */
#define MC_GATE_IMAGE_MAX_W 448 /* page width */
#define MC_GATE_IMAGE_MAX_H 800
#define MC_GATE_IMAGE_HEADER 8
/* Replaces the picture of an MC_UI_IMAGE. */
mc_err_t mc_gate_ui_set_image(mc_app_t *app, mc_ui_id_t id, int32_t w, int32_t h, const void *px, size_t len);
/* Waits for the next event. MC_ERR_TIMEOUT if none came in time. */
mc_err_t mc_gate_ui_next_event(mc_app_t *app, mc_ui_event_t *ev, uint32_t timeout_ms);

/* ---- Canvas (gate ABI 0.12) -------------------------------------------------
 * Needs CANVAS. Instead of its widget page the app shows a picture of its own
 * on the whole screen, MC_GATE_CANVAS_W x MC_GATE_CANVAS_H pixels in four
 * levels, without the status bar. A tap sends MC_UI_EV_TAP (value = x << 16 |
 * y); a long press always leads to the home screen (the app keeps running and
 * its canvas shows again when it comes to the front). Drawing changes the
 * canvas; the screen follows with mc_gate_canvas_flush, and the OS picks the
 * refresh (a large change gets a full refresh with clean greys). In standby
 * a shown canvas stays on the screen instead of the standby screen.
 */
#define MC_GATE_CANVAS_W 480
#define MC_GATE_CANVAS_H 800
#define MC_GATE_CANVAS_BLACK 0
#define MC_GATE_CANVAS_DARK  1
#define MC_GATE_CANVAS_LIGHT 2
#define MC_GATE_CANVAS_WHITE 3

/* Shows the canvas (on = true) or the widget page again. The canvas starts white. */
mc_err_t mc_gate_canvas_show(mc_app_t *app, bool on);
/* Copies w x h pixels to x/y: 2 bits each (MC_GATE_CANVAS_*), the leftmost in
 * the high bits, every row starting on a new byte ((w + 3) / 4 bytes). Parts
 * outside the canvas are cut off. */
mc_err_t mc_gate_canvas_draw(mc_app_t *app, int32_t x, int32_t y, int32_t w, int32_t h, const void *px, size_t len);
/* Fills a rectangle with one level. */
mc_err_t mc_gate_canvas_fill(mc_app_t *app, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t level);
/* Shows what was drawn since the last flush. */
mc_err_t mc_gate_canvas_flush(mc_app_t *app);
/* Page mode (gate ABI 0.17, C apps): while the canvas shows, large changes
 * refresh partially too, like turning the page of a book; every few pages
 * (and with the refresh mode "full only" always) the OS refreshes fully. */
mc_err_t mc_gate_canvas_pages(mc_app_t *app, bool on);

/* Memory within the quota from the manifest. NULL if the quota is used up. */
void *mc_gate_mem_alloc(mc_app_t *app, mc_gate_mem_t kind, size_t size);
void mc_gate_mem_free(mc_app_t *app, void *ptr);

#ifdef __cplusplus
}
#endif
