/*
 * Meshtastic on the air, without state: packet header, the few protobuf
 * messages a client needs (our own small coder), channel keys and hashes,
 * channel (AES-CTR) and PKI (X25519 + AES-CCM) encryption, channel links.
 * Field numbers and layouts follow meshtastic/firmware and
 * meshtastic/protobufs (see docs/meshtastic.md).
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MT_HEADER_LEN 16
#define MT_MAX_PACKET 255
#define MT_MAX_PAYLOAD (MT_MAX_PACKET - MT_HEADER_LEN) /* 239: encrypted Data */
#define MT_PKI_OVERHEAD 12                             /* 8-byte tag + 4-byte extra nonce */
#define MT_DATA_PAYLOAD_MAX 233                        /* bytes of Data.payload */

/* header flags */
#define MT_FLAG_HOP_LIMIT 0x07
#define MT_FLAG_WANT_ACK 0x08
#define MT_FLAG_VIA_MQTT 0x10
#define MT_FLAG_HOP_START 0xE0
#define MT_FLAG_HOP_START_SHIFT 5

/* ports */
#define MT_PORT_TEXT 1
#define MT_PORT_POSITION 3
#define MT_PORT_NODEINFO 4
#define MT_PORT_ROUTING 5
#define MT_PORT_TELEMETRY 67
#define MT_PORT_TRACEROUTE 70

/* Routing.Error */
#define MT_ERR_NONE 0
#define MT_ERR_NO_ROUTE 1
#define MT_ERR_GOT_NAK 2
#define MT_ERR_TIMEOUT 3
#define MT_ERR_MAX_RETRANSMIT 5
#define MT_ERR_NO_CHANNEL 6
#define MT_ERR_TOO_LARGE 7
#define MT_ERR_NO_RESPONSE 8
#define MT_ERR_PKI_FAILED 34
#define MT_ERR_PKI_UNKNOWN_PUBKEY 35

#define MT_HW_PRIVATE 255 /* HardwareModel PRIVATE_HW */

typedef struct {
    uint32_t to, from, id;
    uint8_t flags;
    uint8_t channel;    /* channel hash, 0 for PKI */
    uint8_t next_hop;   /* last byte of the next hop's number, 0 none */
    uint8_t relay_node; /* last byte of the node that sent this copy */
} mt_header_t;

void mt_header_put(const mt_header_t *h, uint8_t out[MT_HEADER_LEN]);
void mt_header_get(const uint8_t in[MT_HEADER_LEN], mt_header_t *h);
static inline uint8_t mt_hop_limit(const mt_header_t *h) { return h->flags & MT_FLAG_HOP_LIMIT; }
static inline uint8_t mt_hop_start(const mt_header_t *h) { return (uint8_t)(h->flags >> MT_FLAG_HOP_START_SHIFT); }

/* ---- protobuf ---- */
typedef struct {
    uint8_t *buf;
    size_t size, len;
    bool overflow;
} mt_pb_out_t;

void mt_pb_varint(mt_pb_out_t *o, uint32_t field, uint64_t v);
void mt_pb_sint(mt_pb_out_t *o, uint32_t field, int32_t v); /* int32 as varint (negative: 10 bytes) */
void mt_pb_fixed32(mt_pb_out_t *o, uint32_t field, uint32_t v);
void mt_pb_float(mt_pb_out_t *o, uint32_t field, float v);
void mt_pb_bytes(mt_pb_out_t *o, uint32_t field, const void *data, size_t len);
void mt_pb_string(mt_pb_out_t *o, uint32_t field, const char *s);

typedef struct {
    const uint8_t *p, *end;
    bool bad;
} mt_pb_in_t;

typedef struct {
    uint32_t field;
    uint8_t wire;        /* 0 varint, 1 fixed64, 2 bytes, 5 fixed32 */
    uint64_t v;          /* varint or fixed */
    const uint8_t *data; /* bytes */
    size_t len;
} mt_pb_field_t;

/** Next field; false at the end or on a broken message (then in->bad). */
bool mt_pb_next(mt_pb_in_t *in, mt_pb_field_t *f);

/* Data (the decrypted payload of every packet) */
typedef struct {
    uint32_t portnum;
    const uint8_t *payload; /* points into the decoded buffer */
    size_t payload_len;
    bool want_response;
    uint32_t dest, source, request_id, reply_id, emoji;
    bool has_bitfield;
    uint32_t bitfield;
} mt_data_t;

#define MT_BITFIELD_OK_TO_MQTT 0x01

size_t mt_data_encode(const mt_data_t *d, uint8_t *out, size_t size); /* 0: does not fit */
bool mt_data_decode(const uint8_t *in, size_t len, mt_data_t *d);

/* User (NodeInfo) */
typedef struct {
    char id[12];        /* "!xxxxxxxx" */
    char long_name[40];
    char short_name[5];
    uint32_t hw_model;
    uint32_t role;
    bool has_key;
    uint8_t pub[32];
    bool licensed, unmessagable;
} mt_user_t;

size_t mt_user_encode(const mt_user_t *u, uint8_t *out, size_t size);
bool mt_user_decode(const uint8_t *in, size_t len, mt_user_t *u);

/* Position */
typedef struct {
    bool has_lat, has_lon, has_alt;
    int32_t lat_e7, lon_e7, alt_m;
    uint32_t time;
    uint32_t precision_bits;
} mt_position_t;

size_t mt_position_encode(const mt_position_t *p, uint8_t *out, size_t size);
bool mt_position_decode(const uint8_t *in, size_t len, mt_position_t *p);

/* Telemetry with DeviceMetrics */
typedef struct {
    uint32_t time;
    bool has_device;
    uint32_t battery_level; /* percent, 101 powered */
    float voltage, channel_utilization, air_util_tx;
    uint32_t uptime_seconds;
} mt_telemetry_t;

size_t mt_telemetry_encode(const mt_telemetry_t *t, uint8_t *out, size_t size);
bool mt_telemetry_decode(const uint8_t *in, size_t len, mt_telemetry_t *t);

/* RouteDiscovery (traceroute) */
#define MT_ROUTE_MAX 8
#define MT_SNR_UNKNOWN (-128)
typedef struct {
    uint8_t n_route, n_snr_towards, n_back, n_snr_back;
    uint32_t route[MT_ROUTE_MAX];
    int8_t snr_towards[MT_ROUTE_MAX + 1];
    uint32_t route_back[MT_ROUTE_MAX];
    int8_t snr_back[MT_ROUTE_MAX + 1];
} mt_route_t;

size_t mt_route_encode(const mt_route_t *r, uint8_t *out, size_t size);
bool mt_route_decode(const uint8_t *in, size_t len, mt_route_t *r);

/* Routing: an error (ACK = MT_ERR_NONE) or a route request/reply */
typedef struct {
    uint8_t kind; /* 0 error_reason, 1 route_request, 2 route_reply */
    uint32_t error;
    mt_route_t route;
} mt_routing_t;

size_t mt_routing_encode(const mt_routing_t *r, uint8_t *out, size_t size);
bool mt_routing_decode(const uint8_t *in, size_t len, mt_routing_t *r);

/* ---- channels ---- */
/** The key of a channel: a short PSK (1 byte) becomes the default key with
 *  its last byte raised by n - 1; 0 means no encryption. Returns the key
 *  length (0, 16 or 32), -1 for an invalid PSK. */
int mt_channel_key(const uint8_t *psk, size_t psk_len, uint8_t key[32]);
/** Channel hash: XOR of the name's bytes and the key's bytes. */
uint8_t mt_channel_hash(const char *name, const uint8_t *key, size_t key_len);
/** djb2 hash of a channel name (frequency slot). */
uint32_t mt_djb2(const char *s);

/* ---- encryption ---- */
/** AES-CTR with the channel key (same call encrypts and decrypts; key_len 0: copy). */
void mt_channel_crypt(const uint8_t *key, size_t key_len, uint32_t from, uint32_t id, const uint8_t *in,
                      uint8_t *out, size_t len);
/** PKI: the shared key of two nodes (SHA-256 of the X25519 secret). */
bool mt_pki_shared(const uint8_t secret[32], const uint8_t their_pub[32], uint8_t key[32]);
/** Encrypts @p len bytes to out (len + MT_PKI_OVERHEAD bytes). */
mc_err_t mt_pki_encrypt(const uint8_t key[32], uint32_t from, uint32_t id, uint32_t extra_nonce, const uint8_t *in,
                        size_t len, uint8_t *out);
/** Decrypts @p len bytes (incl. the overhead) to out (len - MT_PKI_OVERHEAD). */
mc_err_t mt_pki_decrypt(const uint8_t key[32], uint32_t from, uint32_t id, const uint8_t *in, size_t len,
                        uint8_t *out);

/* ---- channel links: https://meshtastic.org/e/#<base64url ChannelSet> ---- */
#define MT_LINK_CHANNELS 8
typedef struct {
    char name[12];
    uint8_t psk[32];
    uint8_t psk_len;
} mt_link_channel_t;

typedef struct {
    uint8_t n;
    mt_link_channel_t ch[MT_LINK_CHANNELS];
    bool has_lora;
    uint32_t preset, region, hop_limit;
    bool use_preset;
} mt_link_t;

size_t mt_link_encode(const mt_link_t *l, char *out, size_t size);
bool mt_link_decode(const char *url, mt_link_t *l);

#ifdef __cplusplus
}
#endif
