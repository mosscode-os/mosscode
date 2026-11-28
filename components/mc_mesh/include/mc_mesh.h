/*
 * Mesh service (L3): MeshCore on the radio service. Keeps the node's identity
 * (created once, stored), its name and contacts (stored), answers and sends
 * adverts, direct messages and the public channel, and keeps the last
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
#define MC_MESH_LOG_MAX 40   /* messages kept */

typedef struct {
    char name[MC_MESH_NAME_MAX];
    uint8_t key[MC_MESH_KEY_LEN];
    uint8_t type;   /* 1 chat, 2 repeater, 3 room, 4 sensor */
    uint8_t hops;   /* 0xFF: no known path (flood) */
    uint32_t heard; /* their clock, seconds since 1970 */
} mc_mesh_contact_t;

typedef enum {
    MC_MESH_MSG_IN = 0,     /* received */
    MC_MESH_MSG_SENT,       /* sent, no confirmation yet */
    MC_MESH_MSG_DELIVERED,  /* the recipient confirmed it */
    MC_MESH_MSG_FAILED,     /* no confirmation in time */
} mc_mesh_msg_state_t;

typedef struct {
    uint32_t seq;           /* grows with every message */
    uint32_t time;          /* seconds since 1970 (sender's clock for received ones) */
    bool channel;           /* public channel instead of a direct message */
    uint8_t key[MC_MESH_KEY_LEN]; /* contact of a direct message */
    char peer[MC_MESH_NAME_MAX];  /* contact name; channel: the sender's name */
    uint8_t state;          /* mc_mesh_msg_state_t */
    char text[MC_MESH_TEXT_MAX + 1];
} mc_mesh_message_t;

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

/** Announces the node to everyone in reach (flood). */
mc_err_t mc_mesh_advert(void);

size_t mc_mesh_contact_count(void);
mc_err_t mc_mesh_contact_get(size_t index, mc_mesh_contact_t *out);

mc_err_t mc_mesh_send(const uint8_t key[MC_MESH_KEY_LEN], const char *text);
mc_err_t mc_mesh_send_public(const char *text);

size_t mc_mesh_message_count(void);
/** Message @p index, 0 = newest. */
mc_err_t mc_mesh_message_get(size_t index, mc_mesh_message_t *out);

/** Called from the mesh task for every new or changed message. */
void mc_mesh_set_listener(mc_mesh_listener_t listener, void *ctx);

#ifdef __cplusplus
}
#endif
