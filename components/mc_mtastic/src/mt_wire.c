#include <string.h>

#include "mc_crypto.h"
#include "mt_wire.h"

/* ---- header ---------------------------------------------------------------- */

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void mt_header_put(const mt_header_t *h, uint8_t out[MT_HEADER_LEN])
{
    put32(out, h->to);
    put32(out + 4, h->from);
    put32(out + 8, h->id);
    out[12] = h->flags;
    out[13] = h->channel;
    out[14] = h->next_hop;
    out[15] = h->relay_node;
}

void mt_header_get(const uint8_t in[MT_HEADER_LEN], mt_header_t *h)
{
    h->to = get32(in);
    h->from = get32(in + 4);
    h->id = get32(in + 8);
    h->flags = in[12];
    h->channel = in[13];
    h->next_hop = in[14];
    h->relay_node = in[15];
}

/* ---- protobuf writer ---------------------------------------------------------- */

static void put_byte(mt_pb_out_t *o, uint8_t b)
{
    if (o->len < o->size) {
        o->buf[o->len++] = b;
    } else {
        o->overflow = true;
    }
}

static void put_raw_varint(mt_pb_out_t *o, uint64_t v)
{
    do {
        uint8_t b = (uint8_t)(v & 0x7F);
        v >>= 7;
        put_byte(o, v ? (uint8_t)(b | 0x80) : b);
    } while (v);
}

static void put_tag(mt_pb_out_t *o, uint32_t field, uint8_t wire)
{
    put_raw_varint(o, (uint64_t)field << 3 | wire);
}

void mt_pb_varint(mt_pb_out_t *o, uint32_t field, uint64_t v)
{
    put_tag(o, field, 0);
    put_raw_varint(o, v);
}

void mt_pb_sint(mt_pb_out_t *o, uint32_t field, int32_t v)
{
    mt_pb_varint(o, field, (uint64_t)(int64_t)v); /* int32: sign-extended to 64 bits */
}

void mt_pb_fixed32(mt_pb_out_t *o, uint32_t field, uint32_t v)
{
    put_tag(o, field, 5);
    for (int i = 0; i < 4; i++) {
        put_byte(o, (uint8_t)(v >> (8 * i)));
    }
}

void mt_pb_float(mt_pb_out_t *o, uint32_t field, float v)
{
    uint32_t u;
    memcpy(&u, &v, 4);
    mt_pb_fixed32(o, field, u);
}

void mt_pb_bytes(mt_pb_out_t *o, uint32_t field, const void *data, size_t len)
{
    put_tag(o, field, 2);
    put_raw_varint(o, len);
    for (size_t i = 0; i < len; i++) {
        put_byte(o, ((const uint8_t *)data)[i]);
    }
}

void mt_pb_string(mt_pb_out_t *o, uint32_t field, const char *s)
{
    mt_pb_bytes(o, field, s, strlen(s));
}

/* ---- protobuf reader ------------------------------------------------------------ */

static bool get_varint(mt_pb_in_t *in, uint64_t *v)
{
    *v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (in->p >= in->end) {
            return false;
        }
        uint8_t b = *in->p++;
        *v |= (uint64_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) {
            return true;
        }
    }
    return false;
}

bool mt_pb_next(mt_pb_in_t *in, mt_pb_field_t *f)
{
    if (in->bad || in->p >= in->end) {
        return false;
    }
    uint64_t tag;
    if (!get_varint(in, &tag) || (tag >> 3) == 0 || (tag >> 3) > 0x1FFFFFFF) {
        in->bad = true;
        return false;
    }
    f->field = (uint32_t)(tag >> 3);
    f->wire = (uint8_t)(tag & 7);
    f->v = 0;
    f->data = NULL;
    f->len = 0;
    switch (f->wire) {
    case 0:
        if (!get_varint(in, &f->v)) {
            in->bad = true;
        }
        break;
    case 1:
    case 5: {
        size_t n = f->wire == 1 ? 8 : 4;
        if ((size_t)(in->end - in->p) < n) {
            in->bad = true;
            break;
        }
        for (size_t i = 0; i < n; i++) {
            f->v |= (uint64_t)in->p[i] << (8 * i);
        }
        in->p += n;
        break;
    }
    case 2: {
        uint64_t len;
        if (!get_varint(in, &len) || len > (uint64_t)(in->end - in->p)) {
            in->bad = true;
            break;
        }
        f->data = in->p;
        f->len = (size_t)len;
        in->p += len;
        break;
    }
    default:
        in->bad = true; /* groups are not used */
    }
    return !in->bad;
}

static mt_pb_in_t reader(const uint8_t *data, size_t len)
{
    return (mt_pb_in_t){.p = data, .end = data + len, .bad = false};
}

/* A string field into a buffer: cut at a character boundary if too long. */
static void get_string(const mt_pb_field_t *f, char *out, size_t size)
{
    size_t n = f->len < size - 1 ? f->len : size - 1;
    while (n > 0 && n < f->len && ((uint8_t)f->data[n] & 0xC0) == 0x80) {
        n--; /* do not split a UTF-8 character */
    }
    memcpy(out, f->data, n);
    out[n] = '\0';
    for (size_t i = 0; i < n; i++) {
        if ((uint8_t)out[i] < 0x20) {
            out[i] = ' '; /* no control characters on screen */
        }
    }
}

static size_t finish(const mt_pb_out_t *o)
{
    return o->overflow ? 0 : o->len;
}

/* ---- Data --------------------------------------------------------------------- */

size_t mt_data_encode(const mt_data_t *d, uint8_t *out, size_t size)
{
    mt_pb_out_t o = {.buf = out, .size = size};
    mt_pb_varint(&o, 1, d->portnum);
    if (d->payload_len) {
        mt_pb_bytes(&o, 2, d->payload, d->payload_len);
    }
    if (d->want_response) {
        mt_pb_varint(&o, 3, 1);
    }
    if (d->dest) {
        mt_pb_fixed32(&o, 4, d->dest);
    }
    if (d->source) {
        mt_pb_fixed32(&o, 5, d->source);
    }
    if (d->request_id) {
        mt_pb_fixed32(&o, 6, d->request_id);
    }
    if (d->reply_id) {
        mt_pb_fixed32(&o, 7, d->reply_id);
    }
    if (d->emoji) {
        mt_pb_fixed32(&o, 8, d->emoji);
    }
    if (d->has_bitfield) {
        mt_pb_varint(&o, 9, d->bitfield);
    }
    return finish(&o);
}

bool mt_data_decode(const uint8_t *in, size_t len, mt_data_t *d)
{
    memset(d, 0, sizeof(*d));
    mt_pb_in_t r = reader(in, len);
    mt_pb_field_t f;
    bool port = false;
    while (mt_pb_next(&r, &f)) {
        switch (f.field) {
        case 1:
            if (f.wire != 0) {
                return false;
            }
            d->portnum = (uint32_t)f.v;
            port = true;
            break;
        case 2:
            if (f.wire != 2) {
                return false;
            }
            d->payload = f.data;
            d->payload_len = f.len;
            break;
        case 3: d->want_response = f.v != 0; break;
        case 4: d->dest = (uint32_t)f.v; break;
        case 5: d->source = (uint32_t)f.v; break;
        case 6: d->request_id = (uint32_t)f.v; break;
        case 7: d->reply_id = (uint32_t)f.v; break;
        case 8: d->emoji = (uint32_t)f.v; break;
        case 9:
            d->has_bitfield = true;
            d->bitfield = (uint32_t)f.v;
            break;
        default: break; /* newer fields */
        }
    }
    /* A wrong key gives random bytes; most of them fail here. */
    return !r.bad && port && d->portnum > 0 && d->portnum < 1024;
}

/* ---- User ---------------------------------------------------------------------- */

size_t mt_user_encode(const mt_user_t *u, uint8_t *out, size_t size)
{
    mt_pb_out_t o = {.buf = out, .size = size};
    mt_pb_string(&o, 1, u->id);
    mt_pb_string(&o, 2, u->long_name);
    mt_pb_string(&o, 3, u->short_name);
    if (u->hw_model) {
        mt_pb_varint(&o, 5, u->hw_model);
    }
    if (u->licensed) {
        mt_pb_varint(&o, 6, 1);
    }
    if (u->role) {
        mt_pb_varint(&o, 7, u->role);
    }
    if (u->has_key) {
        mt_pb_bytes(&o, 8, u->pub, 32);
    }
    if (u->unmessagable) {
        mt_pb_varint(&o, 9, 1);
    }
    return finish(&o);
}

bool mt_user_decode(const uint8_t *in, size_t len, mt_user_t *u)
{
    memset(u, 0, sizeof(*u));
    mt_pb_in_t r = reader(in, len);
    mt_pb_field_t f;
    while (mt_pb_next(&r, &f)) {
        if (f.wire == 2 && f.field == 1) {
            get_string(&f, u->id, sizeof(u->id));
        } else if (f.wire == 2 && f.field == 2) {
            get_string(&f, u->long_name, sizeof(u->long_name));
        } else if (f.wire == 2 && f.field == 3) {
            get_string(&f, u->short_name, sizeof(u->short_name));
        } else if (f.wire == 0 && f.field == 5) {
            u->hw_model = (uint32_t)f.v;
        } else if (f.wire == 0 && f.field == 6) {
            u->licensed = f.v != 0;
        } else if (f.wire == 0 && f.field == 7) {
            u->role = (uint32_t)f.v;
        } else if (f.wire == 2 && f.field == 8 && f.len == 32) {
            u->has_key = true;
            memcpy(u->pub, f.data, 32);
        } else if (f.wire == 0 && f.field == 9) {
            u->unmessagable = f.v != 0;
        }
    }
    return !r.bad;
}

/* ---- Position -------------------------------------------------------------------- */

size_t mt_position_encode(const mt_position_t *p, uint8_t *out, size_t size)
{
    mt_pb_out_t o = {.buf = out, .size = size};
    if (p->has_lat) {
        mt_pb_fixed32(&o, 1, (uint32_t)p->lat_e7);
    }
    if (p->has_lon) {
        mt_pb_fixed32(&o, 2, (uint32_t)p->lon_e7);
    }
    if (p->has_alt) {
        mt_pb_sint(&o, 3, p->alt_m);
    }
    if (p->time) {
        mt_pb_fixed32(&o, 4, p->time);
    }
    if (p->has_lat || p->has_lon) {
        mt_pb_varint(&o, 5, 1); /* location_source LOC_MANUAL */
    }
    if (p->precision_bits) {
        mt_pb_varint(&o, 23, p->precision_bits);
    }
    return finish(&o);
}

bool mt_position_decode(const uint8_t *in, size_t len, mt_position_t *p)
{
    memset(p, 0, sizeof(*p));
    mt_pb_in_t r = reader(in, len);
    mt_pb_field_t f;
    while (mt_pb_next(&r, &f)) {
        if (f.field == 1 && f.wire == 5) {
            p->has_lat = true;
            p->lat_e7 = (int32_t)(uint32_t)f.v;
        } else if (f.field == 2 && f.wire == 5) {
            p->has_lon = true;
            p->lon_e7 = (int32_t)(uint32_t)f.v;
        } else if (f.field == 3 && f.wire == 0) {
            p->has_alt = true;
            p->alt_m = (int32_t)(int64_t)f.v;
        } else if (f.field == 4 && f.wire == 5) {
            p->time = (uint32_t)f.v;
        } else if (f.field == 23 && f.wire == 0) {
            p->precision_bits = (uint32_t)f.v;
        }
    }
    return !r.bad;
}

/* ---- Telemetry ----------------------------------------------------------------------- */

static float as_float(uint64_t v)
{
    uint32_t u = (uint32_t)v;
    float f;
    memcpy(&f, &u, 4);
    return f;
}

size_t mt_telemetry_encode(const mt_telemetry_t *t, uint8_t *out, size_t size)
{
    uint8_t dm[40];
    mt_pb_out_t d = {.buf = dm, .size = sizeof(dm)};
    if (t->battery_level) {
        mt_pb_varint(&d, 1, t->battery_level);
    }
    if (t->voltage > 0) {
        mt_pb_float(&d, 2, t->voltage);
    }
    mt_pb_float(&d, 3, t->channel_utilization);
    mt_pb_float(&d, 4, t->air_util_tx);
    mt_pb_varint(&d, 5, t->uptime_seconds);
    mt_pb_out_t o = {.buf = out, .size = size};
    if (t->time) {
        mt_pb_fixed32(&o, 1, t->time);
    }
    mt_pb_bytes(&o, 2, dm, finish(&d));
    return finish(&o);
}

bool mt_telemetry_decode(const uint8_t *in, size_t len, mt_telemetry_t *t)
{
    memset(t, 0, sizeof(*t));
    mt_pb_in_t r = reader(in, len);
    mt_pb_field_t f;
    while (mt_pb_next(&r, &f)) {
        if (f.field == 1 && f.wire == 5) {
            t->time = (uint32_t)f.v;
        } else if (f.field == 2 && f.wire == 2) {
            t->has_device = true;
            mt_pb_in_t d = reader(f.data, f.len);
            mt_pb_field_t g;
            while (mt_pb_next(&d, &g)) {
                if (g.field == 1 && g.wire == 0) {
                    t->battery_level = (uint32_t)g.v;
                } else if (g.field == 2 && g.wire == 5) {
                    t->voltage = as_float(g.v);
                } else if (g.field == 3 && g.wire == 5) {
                    t->channel_utilization = as_float(g.v);
                } else if (g.field == 4 && g.wire == 5) {
                    t->air_util_tx = as_float(g.v);
                } else if (g.field == 5 && g.wire == 0) {
                    t->uptime_seconds = (uint32_t)g.v;
                }
            }
            if (d.bad) {
                return false;
            }
        }
    }
    return !r.bad;
}

/* ---- RouteDiscovery and Routing ------------------------------------------------------- */

static void put_packed_fixed(mt_pb_out_t *o, uint32_t field, const uint32_t *v, uint8_t n)
{
    if (!n) {
        return;
    }
    put_tag(o, field, 2);
    put_raw_varint(o, (uint64_t)n * 4);
    for (uint8_t i = 0; i < n; i++) {
        for (int k = 0; k < 4; k++) {
            put_byte(o, (uint8_t)(v[i] >> (8 * k)));
        }
    }
}

static void put_packed_snr(mt_pb_out_t *o, uint32_t field, const int8_t *v, uint8_t n)
{
    if (!n) {
        return;
    }
    uint8_t tmp[(MT_ROUTE_MAX + 1) * 10];
    mt_pb_out_t t = {.buf = tmp, .size = sizeof(tmp)};
    for (uint8_t i = 0; i < n; i++) {
        put_raw_varint(&t, (uint64_t)(int64_t)v[i]);
    }
    mt_pb_bytes(o, field, tmp, t.len);
}

size_t mt_route_encode(const mt_route_t *r, uint8_t *out, size_t size)
{
    mt_pb_out_t o = {.buf = out, .size = size};
    put_packed_fixed(&o, 1, r->route, r->n_route);
    put_packed_snr(&o, 2, r->snr_towards, r->n_snr_towards);
    put_packed_fixed(&o, 3, r->route_back, r->n_back);
    put_packed_snr(&o, 4, r->snr_back, r->n_snr_back);
    return finish(&o);
}

static int8_t clamp_snr(int64_t v)
{
    return (int8_t)(v < -128 ? -128 : v > 127 ? 127 : v);
}

/* A repeated field, packed or not. */
static void get_repeated(const mt_pb_field_t *f, bool fixed, uint32_t *u, int8_t *s, uint8_t *n, uint8_t max)
{
    if (f->wire == 2) {
        mt_pb_in_t in = reader(f->data, f->len);
        while (in.p < in.end && *n < max) {
            uint64_t v = 0;
            if (fixed) {
                if (in.end - in.p < 4) {
                    break;
                }
                v = get32(in.p);
                in.p += 4;
            } else if (!get_varint(&in, &v)) {
                break;
            }
            if (u) {
                u[(*n)++] = (uint32_t)v;
            } else {
                s[(*n)++] = clamp_snr((int64_t)v);
            }
        }
    } else if (*n < max) {
        if (u) {
            u[(*n)++] = (uint32_t)f->v;
        } else {
            s[(*n)++] = clamp_snr((int64_t)(int32_t)(uint32_t)f->v);
        }
    }
}

bool mt_route_decode(const uint8_t *in, size_t len, mt_route_t *r)
{
    memset(r, 0, sizeof(*r));
    mt_pb_in_t rd = reader(in, len);
    mt_pb_field_t f;
    while (mt_pb_next(&rd, &f)) {
        switch (f.field) {
        case 1: get_repeated(&f, true, r->route, NULL, &r->n_route, MT_ROUTE_MAX); break;
        case 2: get_repeated(&f, false, NULL, r->snr_towards, &r->n_snr_towards, MT_ROUTE_MAX + 1); break;
        case 3: get_repeated(&f, true, r->route_back, NULL, &r->n_back, MT_ROUTE_MAX); break;
        case 4: get_repeated(&f, false, NULL, r->snr_back, &r->n_snr_back, MT_ROUTE_MAX + 1); break;
        default: break;
        }
    }
    return !rd.bad;
}

size_t mt_routing_encode(const mt_routing_t *r, uint8_t *out, size_t size)
{
    mt_pb_out_t o = {.buf = out, .size = size};
    if (r->kind == 0) {
        mt_pb_varint(&o, 3, r->error);
    } else {
        uint8_t rd[120];
        size_t n = mt_route_encode(&r->route, rd, sizeof(rd));
        mt_pb_bytes(&o, r->kind == 1 ? 1 : 2, rd, n);
    }
    return finish(&o);
}

bool mt_routing_decode(const uint8_t *in, size_t len, mt_routing_t *r)
{
    memset(r, 0, sizeof(*r));
    mt_pb_in_t rd = reader(in, len);
    mt_pb_field_t f;
    while (mt_pb_next(&rd, &f)) {
        if (f.field == 3 && f.wire == 0) {
            r->kind = 0;
            r->error = (uint32_t)f.v;
        } else if ((f.field == 1 || f.field == 2) && f.wire == 2) {
            r->kind = (uint8_t)f.field;
            if (!mt_route_decode(f.data, f.len, &r->route)) {
                return false;
            }
        }
    }
    return !rd.bad;
}

/* ---- channels ---------------------------------------------------------------------------- */

static const uint8_t DEFAULT_PSK[16] = {0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59,
                                        0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01};

int mt_channel_key(const uint8_t *psk, size_t psk_len, uint8_t key[32])
{
    memset(key, 0, 32);
    if (psk_len > 32) {
        return -1;
    }
    if (psk_len == 0) {
        return 0;
    }
    if (psk_len == 1) {
        if (psk[0] == 0) {
            return 0; /* no encryption */
        }
        memcpy(key, DEFAULT_PSK, sizeof(DEFAULT_PSK));
        key[15] = (uint8_t)(key[15] + psk[0] - 1);
        return 16;
    }
    memcpy(key, psk, psk_len);
    return psk_len <= 16 ? 16 : 32; /* short keys are padded with zeros, as the firmware does */
}

static uint8_t xor_hash(const uint8_t *p, size_t len)
{
    uint8_t h = 0;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
    }
    return h;
}

uint8_t mt_channel_hash(const char *name, const uint8_t *key, size_t key_len)
{
    return (uint8_t)(xor_hash((const uint8_t *)name, strlen(name)) ^ xor_hash(key, key_len));
}

uint32_t mt_djb2(const char *s)
{
    uint32_t h = 5381;
    for (; *s; s++) {
        h = (h << 5) + h + (uint8_t)*s;
    }
    return h;
}

/* ---- encryption ---------------------------------------------------------------------------- */

/* CryptoEngine::initNonce: packet id as u64, sender as u32, the extra nonce (if
 * not 0) over bytes 4..7. */
static void init_nonce(uint8_t nonce[16], uint32_t from, uint32_t id, uint32_t extra)
{
    memset(nonce, 0, 16);
    put32(nonce, id); /* the upper half of the 64-bit id stays 0 */
    put32(nonce + 8, from);
    if (extra) {
        put32(nonce + 4, extra);
    }
}

void mt_channel_crypt(const uint8_t *key, size_t key_len, uint32_t from, uint32_t id, const uint8_t *in,
                      uint8_t *out, size_t len)
{
    if (key_len == 0) {
        memmove(out, in, len);
        return;
    }
    uint8_t nonce[16];
    init_nonce(nonce, from, id, 0);
    mc_aes_ctr(key, key_len, nonce, in, out, len);
}

bool mt_pki_shared(const uint8_t secret[32], const uint8_t their_pub[32], uint8_t key[32])
{
    uint8_t shared[32];
    bool ok = mc_x25519(shared, secret, their_pub);
    mc_sha256(shared, sizeof(shared), key);
    memset(shared, 0, sizeof(shared));
    return ok;
}

mc_err_t mt_pki_encrypt(const uint8_t key[32], uint32_t from, uint32_t id, uint32_t extra_nonce, const uint8_t *in,
                        size_t len, uint8_t *out)
{
    uint8_t nonce[16];
    init_nonce(nonce, from, id, extra_nonce);
    mc_err_t err = mc_aes_ccm_encrypt(key, 32, nonce, 13, NULL, 0, in, out, len, out + len, 8);
    put32(out + len + 8, extra_nonce);
    return err;
}

mc_err_t mt_pki_decrypt(const uint8_t key[32], uint32_t from, uint32_t id, const uint8_t *in, size_t len,
                        uint8_t *out)
{
    if (len <= MT_PKI_OVERHEAD) {
        return MC_ERR_INVALID_ARG;
    }
    size_t n = len - MT_PKI_OVERHEAD;
    uint8_t nonce[16];
    init_nonce(nonce, from, id, get32(in + n + 8));
    return mc_aes_ccm_decrypt(key, 32, nonce, 13, NULL, 0, in, out, n, in + n, 8);
}

/* ---- channel links ---------------------------------------------------------------------------- */

static const char B64URL[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static int b64_val(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '-' || c == '+') {
        return 62;
    }
    if (c == '_' || c == '/') {
        return 63;
    }
    return -1;
}

#define LINK_PREFIX "https://meshtastic.org/e/#"

size_t mt_link_encode(const mt_link_t *l, char *out, size_t size)
{
    uint8_t pb[MT_LINK_CHANNELS * 52 + 32], ch[52];
    mt_pb_out_t o = {.buf = pb, .size = sizeof(pb)};
    for (uint8_t i = 0; i < l->n && i < MT_LINK_CHANNELS; i++) {
        mt_pb_out_t c = {.buf = ch, .size = sizeof(ch)};
        mt_pb_bytes(&c, 2, l->ch[i].psk, l->ch[i].psk_len);
        if (l->ch[i].name[0]) {
            mt_pb_string(&c, 3, l->ch[i].name);
        }
        mt_pb_bytes(&o, 1, ch, finish(&c));
    }
    if (l->has_lora) {
        uint8_t lc[24];
        mt_pb_out_t c = {.buf = lc, .size = sizeof(lc)};
        mt_pb_varint(&c, 1, l->use_preset);
        if (l->preset) {
            mt_pb_varint(&c, 2, l->preset);
        }
        if (l->region) {
            mt_pb_varint(&c, 7, l->region);
        }
        mt_pb_varint(&c, 8, l->hop_limit);
        mt_pb_varint(&c, 9, 1); /* tx_enabled */
        mt_pb_bytes(&o, 2, lc, finish(&c));
    }
    size_t n = finish(&o), p = strlen(LINK_PREFIX);
    if (o.overflow || size < p + (n * 4 + 2) / 3 + 1) {
        return 0;
    }
    memcpy(out, LINK_PREFIX, p);
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        acc = acc << 8 | pb[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out[p++] = B64URL[(acc >> bits) & 63];
        }
    }
    if (bits) {
        out[p++] = B64URL[(acc << (6 - bits)) & 63];
    }
    out[p] = '\0';
    return p;
}

bool mt_link_decode(const char *url, mt_link_t *l)
{
    memset(l, 0, sizeof(*l));
    const char *hash = strchr(url, '#');
    if (!hash || (!strstr(url, "meshtastic.org/e/") && !strstr(url, "meshtastic.org/E/"))) {
        return false;
    }
    uint8_t pb[MT_LINK_CHANNELS * 60 + 64];
    size_t n = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (const char *c = hash + 1; *c && *c != '=' && *c != ' ' && *c != '\n' && *c != '\r'; c++) {
        int v = b64_val(*c);
        if (v < 0) {
            return false;
        }
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n == sizeof(pb)) {
                return false;
            }
            pb[n++] = (uint8_t)(acc >> bits);
        }
    }
    mt_pb_in_t r = reader(pb, n);
    mt_pb_field_t f;
    while (mt_pb_next(&r, &f)) {
        if (f.field == 1 && f.wire == 2 && l->n < MT_LINK_CHANNELS) {
            mt_link_channel_t *ch = &l->ch[l->n];
            mt_pb_in_t c = reader(f.data, f.len);
            mt_pb_field_t g;
            while (mt_pb_next(&c, &g)) {
                if (g.field == 2 && g.wire == 2 && g.len <= 32) {
                    memcpy(ch->psk, g.data, g.len);
                    ch->psk_len = (uint8_t)g.len;
                } else if (g.field == 3 && g.wire == 2) {
                    get_string(&g, ch->name, sizeof(ch->name));
                }
            }
            if (c.bad) {
                return false;
            }
            l->n++;
        } else if (f.field == 2 && f.wire == 2) {
            l->has_lora = true;
            mt_pb_in_t c = reader(f.data, f.len);
            mt_pb_field_t g;
            while (mt_pb_next(&c, &g)) {
                if (g.wire != 0) {
                    continue;
                }
                switch (g.field) {
                case 1: l->use_preset = g.v != 0; break;
                case 2: l->preset = (uint32_t)g.v; break;
                case 7: l->region = (uint32_t)g.v; break;
                case 8: l->hop_limit = (uint32_t)g.v; break;
                default: break;
                }
            }
        }
    }
    return !r.bad && l->n > 0;
}
