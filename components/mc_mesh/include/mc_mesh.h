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

/* Per channel: notifications and how long its messages stay. */
typedef enum { MC_MESH_NOTIFY_ALL = 0, MC_MESH_NOTIFY_MENTIONS, MC_MESH_NOTIFY_NONE } mc_mesh_notify_t;

typedef struct {
    uint8_t notify;        /* mc_mesh_notify_t */
    uint8_t keep_days;     /* 0 = keep */
} mc_mesh_channel_prefs_t;

typedef struct {
    bool notify_new_contacts; /* notification when a node is heard for the first time */
} mc_mesh_prefs_t;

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
} mc_mesh_config_t;

/** Loads or creates the identity and starts the mesh task (needs the radio). */
mc_err_t mc_mesh_init(const mc_mesh_config_t *cfg);
bool mc_mesh_ready(void);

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

/** Called from the mesh task for every new or changed message. */
void mc_mesh_set_listener(mc_mesh_listener_t listener, void *ctx);

#ifdef __cplusplus
}
#endif
