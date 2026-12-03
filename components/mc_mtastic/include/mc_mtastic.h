/*
 * Meshtastic service (L3): a Meshtastic client node on the radio service, our
 * own implementation of the on-air protocol (no port of the firmware). Keeps
 * the node (number, X25519 key pair, names: stored), its channels and the
 * nodes it hears (stored), sends and receives channel messages and direct
 * messages (PKI with acknowledgement), positions, device telemetry and
 * traceroutes, and passes packets of others on as role CLIENT (managed
 * flooding). Messages are kept in RAM and on the microSD card.
 *
 * Only one mesh runs on the radio: while this service runs, it sets the radio
 * (mc_radio_use) to its preset (EU 868 MHz, LongFast by default).
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_MT_BROADCAST 0xFFFFFFFFu
#define MC_MT_LONG_MAX 40    /* long name incl. NUL (Meshtastic: 39 bytes) */
#define MC_MT_SHORT_MAX 5    /* short name incl. NUL (up to 4 bytes) */
#define MC_MT_CHANNEL_NAME_MAX 12 /* incl. NUL (Meshtastic: 11 bytes) */
#define MC_MT_TEXT_MAX 200   /* bytes of a message, without NUL */
#define MC_MT_CHANNELS 4     /* slot 0 is the primary channel */
#define MC_MT_NODES_MAX 80   /* nodes kept; the oldest non-favourite goes */
#define MC_MT_LOG_MAX 200    /* messages kept */
#define MC_MT_DIRECT 0xFF    /* mc_mt_message_t.channel of a direct message */
#define MC_MT_GONE 0xFE      /* ... of a message on a removed channel */
#define MC_MT_ROUTE_MAX 8    /* hops in a traceroute */
#define MC_MT_URL_MAX 200    /* channel link incl. NUL */

/* Modem presets (as Meshtastic's Config.LoRaConfig.ModemPreset). */
typedef enum {
    MC_MT_LONG_FAST = 0,
    MC_MT_LONG_SLOW = 1,
    MC_MT_MEDIUM_SLOW = 3,
    MC_MT_MEDIUM_FAST = 4,
    MC_MT_SHORT_SLOW = 5,
    MC_MT_SHORT_FAST = 6,
    MC_MT_LONG_MODERATE = 7,
} mc_mt_preset_t;

/* Roles (Config.DeviceConfig.Role) this node can take. */
typedef enum { MC_MT_ROLE_CLIENT = 0, MC_MT_ROLE_CLIENT_MUTE = 1 } mc_mt_role_t;

/* Node flags (local). */
#define MC_MT_NF_FAVOURITE 0x01
#define MC_MT_NF_IGNORED   0x02 /* its messages are dropped */
#define MC_MT_NF_MUTED     0x04 /* no notifications for its direct messages */

typedef struct {
    uint32_t num;                 /* node number; its id is "!%08x" */
    char long_name[MC_MT_LONG_MAX];
    char short_name[MC_MT_SHORT_MAX];
    uint16_t hw_model;            /* Meshtastic HardwareModel, 0 unknown */
    uint8_t role;                 /* their Config.DeviceConfig.Role */
    uint8_t flags;                /* MC_MT_NF_* */
    bool has_key;                 /* its public key is known: direct messages use PKI */
    uint8_t pub[32];
    uint32_t heard;               /* our clock, seconds since 1970 (or uptime seconds without a date) */
    int8_t snr_x4;                /* of the last packet heard directly or relayed */
    int16_t rssi;
    uint8_t hops;                 /* hops away, 0xFF unknown */
    bool has_pos;
    int32_t lat_e7, lon_e7;       /* position, 1e-7 degrees */
    int32_t alt_m;
    uint32_t pos_time;            /* their clock, 0 unknown */
    uint8_t battery;              /* percent, 101 = on power, 0 unknown */
    uint16_t voltage_mv;          /* 0 unknown */
    uint32_t uptime_s;            /* 0 unknown */
    uint8_t chan_util;            /* percent of air time used (as they measure), 0 unknown */
    uint8_t air_util_tx;          /* percent of the hour they sent */
} mc_mt_node_t;

typedef struct {
    char name[MC_MT_CHANNEL_NAME_MAX]; /* "" on slot 0: the preset name ("LongFast") */
    uint8_t psk[32];
    uint8_t psk_len;              /* 0 none, 1 short form (default key + n - 1), 16 or 32 */
    uint8_t notify;               /* mc_mt_notify_t */
} mc_mt_channel_t;

typedef enum { MC_MT_NOTIFY_ALL = 0, MC_MT_NOTIFY_MENTIONS, MC_MT_NOTIFY_NONE } mc_mt_notify_t;

typedef struct {
    char long_name[MC_MT_LONG_MAX];
    char short_name[MC_MT_SHORT_MAX];
    uint8_t preset;               /* mc_mt_preset_t */
    uint8_t role;                 /* mc_mt_role_t */
    uint8_t hop_limit;            /* 1..7, default 3 */
    int8_t tx_dbm;                /* default 22 */
    bool share_position;          /* NodeInfo goes with the position below */
    int32_t lat_e7, lon_e7;       /* own position (no GPS: entered by hand), 0/0 none */
    int32_t alt_m;
    uint8_t nodeinfo_hours;       /* announce every so many hours (default 3), 0 = only at start and by hand */
    bool notify_new_nodes;
} mc_mt_prefs_t;

typedef enum {
    MC_MT_MSG_IN = 0,             /* received */
    MC_MT_MSG_SENT,               /* sent, waiting for an acknowledgement */
    MC_MT_MSG_DELIVERED,          /* direct: the recipient acknowledged it */
    MC_MT_MSG_HEARD,              /* channel: someone passed it on (implicit acknowledgement) */
    MC_MT_MSG_FAILED,             /* no acknowledgement, or refused (error below) */
} mc_mt_msg_state_t;

/* mc_mt_message_t.flags */
#define MC_MT_MSGF_UNREAD  0x01
#define MC_MT_MSGF_PKI     0x02   /* direct message encrypted with the node keys */
#define MC_MT_MSGF_MENTION 0x04   /* mentions this node's short or long name */

typedef struct {
    uint32_t seq;                 /* grows with every message */
    uint32_t id;                  /* packet id */
    uint32_t time;                /* seconds since 1970 (our clock when it came in) */
    uint8_t channel;              /* channel slot, MC_MT_DIRECT or MC_MT_GONE */
    uint32_t peer;                /* node: sender (in) or recipient (direct, out) */
    char peer_name[MC_MT_LONG_MAX]; /* its long name when it came in ("!xxxxxxxx" if unknown) */
    uint8_t state;                /* mc_mt_msg_state_t */
    uint8_t error;                /* failed: Meshtastic Routing.Error, 0 = no answer */
    uint8_t attempt;              /* own: sends so far */
    uint8_t hops;                 /* received: hops it travelled, 0xFF unknown */
    int8_t snr_x4;
    int16_t rssi;
    uint8_t flags;                /* MC_MT_MSGF_* */
    char text[MC_MT_TEXT_MAX + 1];
} mc_mt_message_t;

/* Traceroute: one at a time. */
typedef enum { MC_MT_TRACE_IDLE = 0, MC_MT_TRACE_WAITING, MC_MT_TRACE_DONE, MC_MT_TRACE_NO_ANSWER } mc_mt_trace_state_t;
typedef struct {
    uint8_t state;
    uint32_t target;
    uint32_t rtt_ms;
    uint8_t n_towards, n_back;
    uint32_t towards[MC_MT_ROUTE_MAX]; /* nodes on the way there */
    int8_t snr_towards[MC_MT_ROUTE_MAX + 1]; /* SNR at each hop (1/4 dB), the last at the target; -128 unknown */
    uint32_t back[MC_MT_ROUTE_MAX];
    int8_t snr_back[MC_MT_ROUTE_MAX + 1];
} mc_mt_trace_t;

typedef struct {
    bool ready;
    uint32_t num;
    char long_name[MC_MT_LONG_MAX];
    char short_name[MC_MT_SHORT_MAX];
    uint8_t pub[32];
    uint32_t nodes;               /* known nodes (without this one) */
    uint32_t nodes_online;        /* heard in the last 2 hours */
    uint32_t messages;
    uint32_t newest;              /* seq of the newest message, 0 none */
    uint32_t freq_khz;            /* the radio now */
    uint8_t preset;
    uint32_t tx_air_ms_hour;      /* own airtime in the last hour */
    uint32_t duty_limit_ms;       /* allowed per hour (EU 868: 10 %) */
    uint32_t relayed;             /* packets passed on since start */
} mc_mt_info_t;

typedef void (*mc_mt_listener_t)(void *ctx, const mc_mt_message_t *msg);

typedef struct {
    const char *owner_app;        /* notifications in its name, NULL: none */
    uint8_t (*battery_percent)(void); /* optional: own telemetry; 0 unknown, 101 on power */
    uint16_t (*battery_mv)(void);     /* optional */
} mc_mt_config_t;

/** Loads or creates the node and starts it (needs the radio); sets the radio. */
mc_err_t mc_mt_init(const mc_mt_config_t *cfg);
bool mc_mt_ready(void);
/** Stops the node (its app was removed): stores what is pending, gives the
 *  radio back to its stored settings. */
mc_err_t mc_mt_stop(void);
/** Starts a stopped node again (a new one if its data was erased). */
mc_err_t mc_mt_restart(void);
/** Erases the stored state; only while stopped. */
mc_err_t mc_mt_erase_data(void);

void mc_mt_info(mc_mt_info_t *out);
void mc_mt_get_prefs(mc_mt_prefs_t *out);
/** Stores the settings; a new preset or names take effect at once (NodeInfo is sent again). */
mc_err_t mc_mt_set_prefs(const mc_mt_prefs_t *prefs);
/** Display name of a preset ("LongFast"); also the default name of the primary channel. */
const char *mc_mt_preset_name(uint8_t preset);

size_t mc_mt_node_count(void);
/** Node @p index, most recently heard first. */
mc_err_t mc_mt_node_get(size_t index, mc_mt_node_t *out);
mc_err_t mc_mt_node_find(uint32_t num, mc_mt_node_t *out);
mc_err_t mc_mt_node_set_flags(uint32_t num, uint8_t flags);
mc_err_t mc_mt_node_remove(uint32_t num);
/** Asks a node for its NodeInfo (also sends ours) or its position. */
mc_err_t mc_mt_request_info(uint32_t num);
mc_err_t mc_mt_request_position(uint32_t num);
/** Starts a traceroute to @p num. */
mc_err_t mc_mt_traceroute(uint32_t num);
void mc_mt_trace(mc_mt_trace_t *out);
/** Announces this node now (NodeInfo, and the position if shared). */
mc_err_t mc_mt_announce(void);

/** MC_ERR_NOT_FOUND for a free slot. */
mc_err_t mc_mt_channel_get(uint8_t slot, mc_mt_channel_t *out);
/** Sets slot 1..3 (or 0, the primary). @p psk_len 0, 1, 16 or 32. */
mc_err_t mc_mt_channel_set(uint8_t slot, const mc_mt_channel_t *ch);
/** A new secondary channel in the first free slot, with a random 256-bit key.
 *  MC_ERR_FULL if all slots are taken. */
mc_err_t mc_mt_channel_new(const char *name, uint8_t *slot);
/** Removes a secondary channel; its messages become MC_MT_GONE. */
mc_err_t mc_mt_channel_remove(uint8_t slot);
/** The link to share a channel: https://meshtastic.org/e/#... (with the radio preset). */
mc_err_t mc_mt_channel_url(uint8_t slot, char *out, size_t size);
/** Adds the channels of a link (meshtastic.org/e/#...) in free slots;
 *  @p added counts them. The radio settings of the link are not taken over. */
mc_err_t mc_mt_channel_import(const char *url, uint8_t *added);

mc_err_t mc_mt_send_channel(uint8_t slot, const char *text);
/** Direct message (PKI if the key is known, else over the primary channel). */
mc_err_t mc_mt_send_direct(uint32_t num, const char *text);

size_t mc_mt_message_count(void);
/** Message @p index, 0 = newest. */
mc_err_t mc_mt_message_get(size_t index, mc_mt_message_t *out);
/** Marks the messages of a chat as read: a channel slot, or MC_MT_DIRECT and @p peer. */
mc_err_t mc_mt_mark_read(uint8_t channel, uint32_t peer);
mc_err_t mc_mt_message_delete(uint32_t seq);
mc_err_t mc_mt_chat_clear(uint8_t channel, uint32_t peer);
/** Sends an own message again. */
mc_err_t mc_mt_resend(uint32_t seq);

void mc_mt_set_listener(mc_mt_listener_t listener, void *ctx);

/** The microSD card came (or went); see mc_mesh_sd_changed(). */
void mc_mt_sd_changed(bool present);

#ifdef __cplusplus
}
#endif
