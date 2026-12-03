/*
 * Mesh service (L3): MeshCore on the radio service. Keeps the node's identity
 * (created once, stored), its name and contacts (stored), answers and sends
 * adverts, direct messages and channels (stored), and keeps the last
 * messages in RAM. Compatible with other MeshCore devices on the same radio
 * settings.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_MESH_NAME_MAX 32  /* incl. NUL */
#define MC_MESH_TEXT_MAX 160 /* bytes of a message, without NUL */
#define MC_MESH_KEY_LEN 6    /* public key prefix that names a contact */
#define MC_MESH_LOG_MAX 200  /* messages kept (on the microSD card if there is one) */
#define MC_MESH_CHANNELS 4   /* channel slots; slot 0 is the public channel */
#define MC_MESH_PSK_MAX 48   /* channel key as base64, incl. NUL */
#define MC_MESH_DIRECT 0xFF  /* mc_mesh_message_t.channel of a direct message */
#define MC_MESH_GONE 0xFE    /* ... of a message on a removed channel */
#define MC_MESH_BLOCKED_MAX 8 /* channel senders whose messages are dropped */
#define MC_MESH_ATTEMPTS 3   /* sends of a direct message before it fails (the last one by flood) */

/* mc_mesh_message_t.flags */
#define MC_MESH_MSGF_UNREAD  0x01 /* received and not yet shown */
#define MC_MESH_MSGF_MENTION 0x02 /* mentions this node: "@[name]" */
#define MC_MESH_MSGF_CLI     0x04 /* a command to a repeater or room, or its reply (remote admin) */
#define MC_MESH_MSGF_ROOM    0x08 /* a post in a room (key: the room): peer is its author */
#define MC_MESH_SCOPE_MAX    32   /* flood scope (region) name, incl. NUL */

/* Contact flags (as MeshCore): favourite, telemetry permissions, remote CLI;
 * MUTED is local to Mosscode. */
#define MC_MESH_CF_FAVOURITE 0x01
#define MC_MESH_CF_MUTED     0x80

typedef struct {
    char name[MC_MESH_NAME_MAX];
    uint8_t key[MC_MESH_KEY_LEN];
    uint8_t type;   /* 1 chat, 2 repeater, 3 room, 4 sensor */
    uint8_t hops;   /* 0xFF: no known path (flood) */
    uint32_t heard; /* their clock, seconds since 1970 */
} mc_mesh_contact_t;

/* Everything about a contact. */
typedef struct {
    char name[MC_MESH_NAME_MAX];
    uint8_t pub[32];      /* full public key */
    uint8_t type;
    uint8_t flags;        /* MC_MESH_CF_* */
    uint8_t path_len;     /* hops of the known path, 0xFF unknown */
    uint8_t hash_size;    /* bytes per hop in path */
    uint8_t path[64];
    int32_t lat_e6, lon_e6; /* position from its advert, 0/0 none */
    uint32_t advert_time; /* their clock */
    uint32_t heard;       /* our clock: last advert or path update */
} mc_mesh_contact_info_t;

/* Per channel: notifications, how long its messages stay, its flood scope. */
typedef enum { MC_MESH_NOTIFY_ALL = 0, MC_MESH_NOTIFY_MENTIONS, MC_MESH_NOTIFY_NONE } mc_mesh_notify_t;

typedef struct {
    uint8_t notify;        /* mc_mesh_notify_t */
    uint8_t keep_days;     /* 0 = keep */
    char scope[MC_MESH_SCOPE_MAX]; /* "" = the node's scope, "*" = none, else this region */
} mc_mesh_channel_prefs_t;

typedef struct {
    bool notify_new_contacts; /* notification when a node is heard for the first time */
    bool share_position;      /* adverts carry the position below */
    int32_t lat_e6, lon_e6;   /* own position (no GPS: entered by hand), 0/0 none */
    uint16_t advert_hours;    /* announce the node every so many hours, 0 = only by hand */
    /* Flood scope: floods carry the transport code of this region (key from
     * "#name", as MeshCore), so repeaters that filter by region pass them on.
     * "" = unscoped. A leading '#' is optional. */
    char scope[MC_MESH_SCOPE_MAX];
} mc_mesh_prefs_t;

/* Requests to another node (repeater, room, sensor or chat): login, status,
 * telemetry, regions. One at a time; a new one replaces the last. */
#define MC_MESH_READINGS_MAX 12
#define MC_MESH_PASSWORD_MAX 15 /* bytes MeshCore sends of a password */
typedef enum {
    MC_MESH_REMOTE_NONE = 0,
    MC_MESH_REMOTE_LOGIN,     /* password, "" = guest (or known in its access list) */
    MC_MESH_REMOTE_STATUS,    /* statistics of a repeater or room */
    MC_MESH_REMOTE_TELEMETRY, /* sensors (Cayenne LPP) */
    MC_MESH_REMOTE_REGIONS,   /* regions a repeater passes floods for (needs a known path) */
    MC_MESH_REMOTE_ACCESS,    /* access list of a repeater or room (admins only) */
    MC_MESH_REMOTE_NEIGHBOURS,/* repeaters a repeater hears directly, newest first */
} mc_mesh_remote_kind_t;
typedef enum {
    MC_MESH_REMOTE_IDLE = 0,
    MC_MESH_REMOTE_WAITING,
    MC_MESH_REMOTE_DONE,
    MC_MESH_REMOTE_DENIED,    /* login: wrong password */
    MC_MESH_REMOTE_NO_ANSWER,
} mc_mesh_remote_state_t;

/* One value of a telemetry answer, as Cayenne LPP encodes it: v[] are the
 * raw integers (sign-extended), the scale depends on the type (e.g. 103
 * temperature 0.1 °C, 116 voltage 0.01 V, 136 GPS: lat, lon 0.0001°, alt 0.01 m). */
typedef struct {
    uint8_t channel;  /* 1 = the node itself */
    uint8_t type;     /* LPP type */
    uint8_t n;        /* values in v[] */
    int32_t v[3];
} mc_mesh_reading_t;

/* An entry of an access list or a neighbour list. */
#define MC_MESH_PEERS_MAX 24
typedef struct {
    uint8_t key[MC_MESH_KEY_LEN]; /* first bytes of its public key */
    uint8_t permissions;    /* access list: 1 read only, 2 read/write, 3 admin (as login) */
    int8_t snr_x4;          /* neighbours: SNR it was last heard with, 1/4 dB */
    uint32_t heard_secs;    /* neighbours: seconds since it was last heard */
} mc_mesh_peer_t;

/* Statistics of a repeater or room server (their RepeaterStats/ServerStats). */
typedef struct {
    uint16_t battery_mv;
    uint16_t tx_queue;
    int16_t noise_floor;     /* dBm */
    int16_t last_rssi;       /* dBm */
    int16_t last_snr_x4;
    uint16_t err_events;
    uint32_t packets_recv, packets_sent;
    uint32_t air_secs;       /* sending */
    uint32_t uptime_secs;
    uint32_t sent_flood, sent_direct, recv_flood, recv_direct;
    uint16_t direct_dups, flood_dups;
    uint32_t rx_air_secs;    /* repeater: receiving */
    uint32_t recv_errors;    /* repeater */
    uint16_t posted, pushed; /* room: posts stored, posts delivered */
} mc_mesh_status_t;

typedef struct {
    uint8_t kind;           /* mc_mesh_remote_kind_t */
    uint8_t state;          /* mc_mesh_remote_state_t */
    uint8_t key[MC_MESH_KEY_LEN];
    uint32_t rtt_ms;
    /* login */
    bool admin;
    uint8_t permissions;    /* MeshCore ACL: 0 guest, 1 read only, 2 read/write, 3 admin */
    uint8_t fw_level;
    uint32_t their_time;    /* their clock in the answer, 0 unknown */
    /* status */
    mc_mesh_status_t status;
    /* telemetry */
    uint8_t n;
    mc_mesh_reading_t readings[MC_MESH_READINGS_MAX];
    /* regions: names separated by commas ("*" = also unscoped floods) */
    char text[MC_MESH_TEXT_MAX + 1];
    /* access list, neighbours */
    uint16_t total;         /* neighbours it knows (may be more than came) */
    uint8_t n_peers;
    mc_mesh_peer_t peers[MC_MESH_PEERS_MAX];
} mc_mesh_remote_t;

/* A login that succeeded (until logout or a new identity). */
typedef struct {
    bool admin;
    uint8_t permissions;
    uint32_t since;         /* our clock, seconds since 1970 (0 unknown) */
} mc_mesh_session_t;

/* What an import took over. */
typedef struct {
    bool identity;          /* the private key: this node is now the exported one */
    uint16_t contacts;      /* added or updated */
    uint16_t channels;      /* added */
    uint16_t skipped;       /* contacts or channels without room */
} mc_mesh_import_t;

/* Ping (path discovery by flood, answered with the path both ways) and
 * trace (along the known path and back, every hop adds its SNR). */
#define MC_MESH_PROBE_HOPS 16
typedef enum { MC_MESH_PROBE_NONE = 0, MC_MESH_PROBE_PING, MC_MESH_PROBE_TRACE } mc_mesh_probe_kind_t;
typedef enum { MC_MESH_PROBE_IDLE = 0, MC_MESH_PROBE_WAITING, MC_MESH_PROBE_DONE, MC_MESH_PROBE_NO_ANSWER } mc_mesh_probe_state_t;

typedef struct {
    uint8_t kind;           /* mc_mesh_probe_kind_t */
    uint8_t state;          /* mc_mesh_probe_state_t */
    uint8_t key[MC_MESH_KEY_LEN];
    uint32_t rtt_ms;        /* from sending to the answer */
    uint8_t out_hops;       /* ping: hops there, 0xFF unknown */
    uint8_t back_hops;      /* ping: hops back */
    uint8_t n;              /* entries in hash[] */
    uint8_t hash[MC_MESH_PROBE_HOPS];      /* ping: the path there; trace: the path traced */
    int8_t snr_x4[MC_MESH_PROBE_HOPS + 1]; /* trace: SNR at each hop (1/4 dB), the last one here */
    uint16_t battery_mv;    /* ping: from the answer, 0 unknown */
} mc_mesh_probe_t;

typedef enum {
    MC_MESH_MSG_IN = 0,     /* received */
    MC_MESH_MSG_SENT,       /* sent, no confirmation yet */
    MC_MESH_MSG_DELIVERED,  /* the recipient confirmed it */
    MC_MESH_MSG_FAILED,     /* no confirmation in time */
} mc_mesh_msg_state_t;

typedef struct {
    uint32_t seq;           /* grows with every message */
    uint32_t time;          /* seconds since 1970 (sender's clock for received ones) */
    uint8_t channel;        /* channel slot, or MC_MESH_DIRECT */
    uint8_t key[MC_MESH_KEY_LEN]; /* contact of a direct message */
    char peer[MC_MESH_NAME_MAX];  /* contact name; channel: the sender's name */
    uint8_t state;          /* mc_mesh_msg_state_t */
    char text[MC_MESH_TEXT_MAX + 1];
    uint8_t hops;           /* received: hops it travelled, 0xFF unknown */
    int8_t snr_x4;          /* received: SNR in 1/4 dB */
    uint8_t repeats;        /* own channel messages: times heard repeated by others */
    uint8_t attempt;        /* own direct messages: sends so far */
    uint8_t flags;          /* MC_MESH_MSGF_* */
} mc_mesh_message_t;

typedef struct {
    char name[MC_MESH_NAME_MAX];
    char psk[MC_MESH_PSK_MAX]; /* the key to share, base64 */
} mc_mesh_channel_t;

typedef void (*mc_mesh_listener_t)(void *ctx, const mc_mesh_message_t *msg);

typedef struct {
    const char *owner_app;    /* notifications in its name, NULL: none */
    const char *default_name; /* until the user names the node */
    uint16_t (*battery_mv)(void); /* optional: sent in answers to a ping */
} mc_mesh_config_t;

/** Loads or creates the identity and starts the mesh task (needs the radio). */
mc_err_t mc_mesh_init(const mc_mesh_config_t *cfg);
/** The node runs (sends and receives). False before init and while stopped. */
bool mc_mesh_ready(void);
/** Stops the node (its app was removed): stores what is pending, then the
 *  mesh task ends and the radio is left alone. Nothing is sent any more. */
mc_err_t mc_mesh_stop(void);
/** Starts a stopped node again as it was; if its stored state was erased
 *  meanwhile, as a new node (new identity, no contacts, own channels or
 *  messages). MC_ERR_NOT_SUPPORTED before mc_mesh_init(). */
mc_err_t mc_mesh_restart(void);
/** Erases the stored state (identity, contacts, channels, settings, stored
 *  messages). Only while stopped: MC_ERR_INVALID_STATE otherwise. */
mc_err_t mc_mesh_erase_data(void);

mc_err_t mc_mesh_get_name(char *buf, size_t size);
mc_err_t mc_mesh_set_name(const char *name);
/** First bytes of the node's public key (as others see it). */
void mc_mesh_self_key(uint8_t out[MC_MESH_KEY_LEN]);
/** The node's full public key (to share it); zeros without a node. */
void mc_mesh_self_pub(uint8_t out[32]);

/** Announces the node to everyone in reach (flood). */
mc_err_t mc_mesh_advert(void);

size_t mc_mesh_contact_count(void);
mc_err_t mc_mesh_contact_get(size_t index, mc_mesh_contact_t *out);
/** Forgets a contact (it comes back with its next advert). */
mc_err_t mc_mesh_contact_remove(const uint8_t key[MC_MESH_KEY_LEN]);
mc_err_t mc_mesh_contact_info(const uint8_t key[MC_MESH_KEY_LEN], mc_mesh_contact_info_t *out);
/** Sets favourite and muted (other flags stay). */
mc_err_t mc_mesh_contact_set_flags(const uint8_t key[MC_MESH_KEY_LEN], uint8_t flags);
/** Forgets the path: the next message goes by flood and finds a new one. */
mc_err_t mc_mesh_reset_path(const uint8_t key[MC_MESH_KEY_LEN]);
/** Adds a contact by its public key (as a shared link carries it), or renames
 *  a known one. MC_ERR_FULL if the contact list is full. */
mc_err_t mc_mesh_contact_add(const uint8_t pub[32], const char *name, uint8_t type);
/** Sets the path to a contact by hand: @p n repeater hashes of one byte
 *  (0 = a direct neighbour). */
mc_err_t mc_mesh_set_path(const uint8_t key[MC_MESH_KEY_LEN], const uint8_t *hashes, uint8_t n);
/** Starts a ping or a trace (one at a time; a new one replaces the old).
 *  Trace needs a known path with repeaters, or a repeater or room as contact:
 *  MC_ERR_INVALID_STATE otherwise. */
mc_err_t mc_mesh_ping(const uint8_t key[MC_MESH_KEY_LEN]);
mc_err_t mc_mesh_trace(const uint8_t key[MC_MESH_KEY_LEN]);
/** State and result of the last ping or trace. */
mc_err_t mc_mesh_probe(mc_mesh_probe_t *out);

/** Channel in @p slot; MC_ERR_NOT_FOUND if the slot is free. */
mc_err_t mc_mesh_channel_get(uint8_t slot, mc_mesh_channel_t *out);
/** Adds a channel (see Node::channelAdd for @p psk) and stores it. */
mc_err_t mc_mesh_channel_add(const char *name, const char *psk, uint8_t *slot);
/** Removes a channel (not the public one); its messages are marked MC_MESH_GONE. */
mc_err_t mc_mesh_channel_remove(uint8_t slot);
mc_err_t mc_mesh_channel_rename(uint8_t slot, const char *name);
mc_err_t mc_mesh_channel_prefs(uint8_t slot, mc_mesh_channel_prefs_t *out);
mc_err_t mc_mesh_channel_set_prefs(uint8_t slot, const mc_mesh_channel_prefs_t *prefs);

/** Channel senders whose messages are dropped (by name). */
mc_err_t mc_mesh_block(const char *name, bool blocked);
/** Blocked name @p index; MC_ERR_NOT_FOUND past the end. */
mc_err_t mc_mesh_blocked(size_t index, char out[MC_MESH_NAME_MAX]);

void mc_mesh_get_prefs(mc_mesh_prefs_t *out);
mc_err_t mc_mesh_set_prefs(const mc_mesh_prefs_t *prefs);

/** Announces the node only to direct neighbours (zero hop). */
mc_err_t mc_mesh_advert_local(void);

mc_err_t mc_mesh_send(const uint8_t key[MC_MESH_KEY_LEN], const char *text);
mc_err_t mc_mesh_send_channel(uint8_t slot, const char *text);

size_t mc_mesh_message_count(void);
/** Message @p index, 0 = newest. */
mc_err_t mc_mesh_message_get(size_t index, mc_mesh_message_t *out);
/** Marks the messages of a chat as read: a channel slot, or MC_MESH_DIRECT and @p key. */
mc_err_t mc_mesh_mark_read(uint8_t channel, const uint8_t key[MC_MESH_KEY_LEN]);
mc_err_t mc_mesh_message_delete(uint32_t seq);
/** Deletes the messages of a chat (see mc_mesh_mark_read); MC_MESH_GONE: of removed channels. */
mc_err_t mc_mesh_chat_clear(uint8_t channel, const uint8_t key[MC_MESH_KEY_LEN]);
/** Sends an own message again (a direct one with a new attempt, by flood after a failure). */
mc_err_t mc_mesh_resend(uint32_t seq);

/** Logs in to a repeater or room (@p password "" for a guest); the answer
 *  comes as MC_MESH_REMOTE_LOGIN in mc_mesh_remote(). After a login to a
 *  room, it sends the posts since the last one (MC_MESH_MSGF_ROOM). */
mc_err_t mc_mesh_login(const uint8_t key[MC_MESH_KEY_LEN], const char *password);
/** Forgets a login (MeshCore has no logout message). */
mc_err_t mc_mesh_logout(const uint8_t key[MC_MESH_KEY_LEN]);
/** MC_ERR_NOT_FOUND if not logged in to @p key. */
mc_err_t mc_mesh_session(const uint8_t key[MC_MESH_KEY_LEN], mc_mesh_session_t *out);
/** Asks for status, telemetry, regions, the access list or the neighbours
 *  (mc_mesh_remote_kind_t). Regions need a known path: MC_ERR_INVALID_STATE
 *  without. The access list is only given to admins (no answer otherwise). */
mc_err_t mc_mesh_request(const uint8_t key[MC_MESH_KEY_LEN], uint8_t kind);
/** State and answer of the last login or request. */
mc_err_t mc_mesh_remote(mc_mesh_remote_t *out);
/** Sends a command line to a repeater or room (admins only, they answer as
 *  text). Command and reply land in the log with MC_MESH_MSGF_CLI. */
mc_err_t mc_mesh_command(const uint8_t key[MC_MESH_KEY_LEN], const char *text);

/** Writes the node's identity (private key!) and configuration as JSON to
 *  @p buf: name, position, scope, settings, own channels, contacts, blocked.
 *  MC_ERR_BUF_TOO_SMALL if it does not fit. */
mc_err_t mc_mesh_export(char *buf, size_t size, size_t *len);
/** Takes over an export (merging contacts and channels), or just a private
 *  key as 128 hex digits (as the MeshCore app exports it). A new private key
 *  makes this node that one: logins end, the contacts stay. */
mc_err_t mc_mesh_import(const char *text, size_t len, mc_mesh_import_t *out);

/** Called from the mesh task for every new or changed message. */
void mc_mesh_set_listener(mc_mesh_listener_t listener, void *ctx);

/**
 * The microSD card came (or went). A card after a start without one: its
 * stored messages go before those since then, and all are written back.
 */
void mc_mesh_sd_changed(bool present);

#ifdef __cplusplus
}
#endif
