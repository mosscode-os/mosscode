/*
 * Meshtastic: the wire format against vectors from the firmware's own tests
 * (a real captured PKI packet), and the service against a second node
 * simulated here with the same wire functions.
 */
#include <pthread.h>
#include <stdlib.h>

#include "mc_crypto.h"
#include "mc_fs.h"
#include "mc_mesh.h"
#include "mc_mtastic.h"
#include "mc_radio.h"
#include "mc_tasks.h"
#include "mc_test.h"
#include "mt_wire.h"

static void unhex(const char *h, uint8_t *out, size_t n)
{
    CHECK(mc_hex_decode(h, out, n) == MC_OK);
}

/* ---- wire -------------------------------------------------------------------- */

static void wire_pki_vector(void)
{
    /* firmware test/test_crypto: test_PKC */
    uint8_t their_pub[32], secret[32], radio[38], key[32], plain[22];
    unhex("db18fc50eea47f00251cb784819a3cf5fc361882597f589f0d7ff820e8064457", their_pub, 32);
    unhex("a00330633e63522f8a4d81ec6d9d1e6617f6c8ffd3a4c698229537d44e522277", secret, 32);
    unhex("8c646d7a2909000062d6b2136b00000040df24abfcc30a17a3d9046726099e796a1c036a792b", radio, 38);
    mt_header_t h;
    mt_header_get(radio, &h);
    CHECK_EQ(h.to, 0x7a6d648c);
    CHECK_EQ(h.from, 0x929);
    CHECK_EQ(h.id, 0x13b2d662);
    CHECK_EQ(mt_hop_limit(&h), 3);
    CHECK_EQ(mt_hop_start(&h), 3);
    CHECK(h.flags & MT_FLAG_WANT_ACK);
    CHECK_EQ(h.channel, 0);
    CHECK(mt_pki_shared(secret, their_pub, key));
    uint8_t want_key[8];
    unhex("777b1545c9d6f9a2", want_key, 8);
    CHECK(memcmp(key, want_key, 8) == 0);
    CHECK_EQ(mt_pki_decrypt(key, h.from, h.id, radio + 16, 22, plain), MC_OK);
    uint8_t want[10];
    unhex("08011204746573744800", want, 10);
    CHECK(memcmp(plain, want, 10) == 0);
    mt_data_t d;
    CHECK(mt_data_decode(plain, 10, &d));
    CHECK_EQ(d.portnum, MT_PORT_TEXT);
    CHECK(d.payload_len == 4 && memcmp(d.payload, "test", 4) == 0);
    CHECK(d.has_bitfield && d.bitfield == 0);
    /* and back: our encoding of the same Data is byte for byte the firmware's */
    uint8_t enc[16];
    CHECK_EQ(mt_data_encode(&d, enc, sizeof(enc)), 10);
    CHECK(memcmp(enc, want, 10) == 0);
    /* a broken tag */
    radio[16 + 12] ^= 1;
    CHECK(mt_pki_decrypt(key, h.from, h.id, radio + 16, 22, plain) != MC_OK);
    /* round trip with a random extra nonce */
    uint8_t ct[40], pt[40];
    CHECK_EQ(mt_pki_encrypt(key, 0x929, 77, 0xA1B2C3D4, want, 10, ct), MC_OK);
    CHECK_EQ(mt_pki_decrypt(key, 0x929, 77, ct, 22, pt), MC_OK);
    CHECK(memcmp(pt, want, 10) == 0);

    /* test_DH25519, last vector: the PKI key is SHA-256 of the X25519 secret */
    unhex("f7e13a1a067d2f4e1061bf9936fde5be6b0c2494a8f809cbac7f290ef719e91c", their_pub, 32);
    unhex("10300724f3bea134eb1575245ef26ff9b8ccd59849cd98ce1a59002fe1d5986c", secret, 32);
    uint8_t want32[32];
    unhex("24becd5dfed9e9289ba2e15b82b0d54f8e9aacb72f5e4248c58d8d74b451ce76", want32, 32);
    CHECK(mt_pki_shared(secret, their_pub, key));
    CHECK(memcmp(key, want32, 32) == 0);
}

static void wire_ctr_vectors(void)
{
    /* firmware test_AES_CTR (RFC 3686) */
    uint8_t key[32], iv[16], out[16], want[16];
    unhex("776BEFF2851DB06F4C8A0542C8696F6C6A81AF1EEC96B4D37FC1D689E6C1C104", key, 32);
    unhex("00000060DB5672C97AA8F0B200000001", iv, 16);
    unhex("145AD01DBF824EC7560863DC71E3E0C0", want, 16);
    CHECK_EQ(mc_aes_ctr(key, 32, iv, (const uint8_t *)"Single block msg", out, 16), MC_OK);
    CHECK(memcmp(out, want, 16) == 0);
    unhex("AE6852F8121067CC4BF7A5765577F39E", key, 16);
    unhex("00000030000000000000000000000001", iv, 16);
    unhex("E4095D4FB7A7B3792D6175A3261311B8", want, 16);
    CHECK_EQ(mc_aes_ctr(key, 16, iv, (const uint8_t *)"Single block msg", out, 16), MC_OK);
    CHECK(memcmp(out, want, 16) == 0);
}

static void wire_channels(void)
{
    uint8_t psk = 1, key[32];
    CHECK_EQ(mt_channel_key(&psk, 1, key), 16);
    CHECK_EQ(key[0], 0xd4);
    CHECK_EQ(key[15], 0x01);
    CHECK_EQ(mt_channel_hash("LongFast", key, 16), 0x08);
    psk = 2;
    CHECK_EQ(mt_channel_key(&psk, 1, key), 16);
    CHECK_EQ(key[15], 0x02);
    psk = 0;
    CHECK_EQ(mt_channel_key(&psk, 1, key), 0);
    uint8_t shortkey[5] = {1, 2, 3, 4, 5};
    CHECK_EQ(mt_channel_key(shortkey, 5, key), 16); /* padded */
    CHECK_EQ(key[5], 0);
    CHECK_EQ(mt_djb2(""), 5381);
    CHECK_EQ(mt_djb2("a"), 5381u * 33u + 'a');

    /* encrypt and decrypt a Data with the default key */
    uint8_t plain[32], ct[32], back[32];
    mt_data_t d = {.portnum = 1, .payload = (const uint8_t *)"hallo", .payload_len = 5};
    size_t n = mt_data_encode(&d, plain, sizeof(plain));
    CHECK(n > 0);
    psk = 1;
    mt_channel_key(&psk, 1, key);
    mt_channel_crypt(key, 16, 0x1234, 99, plain, ct, n);
    CHECK(memcmp(plain, ct, n) != 0);
    mt_channel_crypt(key, 16, 0x1234, 99, ct, back, n);
    CHECK(memcmp(plain, back, n) == 0);
    /* a wrong key makes garbage that does not decode as Data (most of the time; this one does not) */
    mt_channel_crypt(key, 16, 0x1234, 98, ct, back, n);
    mt_data_t bad;
    CHECK(!mt_data_decode(back, n, &bad) || bad.portnum != 1 || bad.payload_len != 5 ||
          memcmp(bad.payload, "hallo", 5) != 0);
}

static void wire_messages(void)
{
    uint8_t buf[200];
    mt_user_t u = {.id = "!12345678", .long_name = "Moos Funker", .short_name = "MF", .hw_model = 255, .role = 0,
                   .has_key = true};
    memset(u.pub, 7, 32);
    size_t n = mt_user_encode(&u, buf, sizeof(buf));
    mt_user_t v;
    CHECK(n > 0 && mt_user_decode(buf, n, &v));
    CHECK_STR(v.long_name, "Moos Funker");
    CHECK_STR(v.short_name, "MF");
    CHECK_EQ(v.hw_model, 255);
    CHECK(v.has_key && v.pub[31] == 7);

    mt_position_t p = {.has_lat = true, .has_lon = true, .has_alt = true, .lat_e7 = 525200000, .lon_e7 = -134050000,
                       .alt_m = -12, .time = 1790000000, .precision_bits = 32};
    n = mt_position_encode(&p, buf, sizeof(buf));
    mt_position_t q;
    CHECK(n > 0 && mt_position_decode(buf, n, &q));
    CHECK_EQ(q.lat_e7, 525200000);
    CHECK_EQ(q.lon_e7, -134050000);
    CHECK_EQ(q.alt_m, -12);
    CHECK_EQ(q.time, 1790000000);

    mt_telemetry_t t = {.time = 5, .battery_level = 87, .voltage = 3.95f, .uptime_seconds = 3600};
    n = mt_telemetry_encode(&t, buf, sizeof(buf));
    mt_telemetry_t s;
    CHECK(n > 0 && mt_telemetry_decode(buf, n, &s));
    CHECK(s.has_device && s.battery_level == 87 && s.uptime_seconds == 3600);
    CHECK(s.voltage > 3.94f && s.voltage < 3.96f);

    mt_route_t r = {.n_route = 2, .route = {0x11, 0x22}, .n_snr_towards = 3, .snr_towards = {40, -8, MT_SNR_UNKNOWN}};
    mt_routing_t rr = {.kind = 2, .route = r};
    n = mt_routing_encode(&rr, buf, sizeof(buf));
    mt_routing_t rq;
    CHECK(n > 0 && mt_routing_decode(buf, n, &rq));
    CHECK_EQ(rq.kind, 2);
    CHECK_EQ(rq.route.n_route, 2);
    CHECK_EQ(rq.route.route[1], 0x22);
    CHECK_EQ(rq.route.n_snr_towards, 3);
    CHECK_EQ(rq.route.snr_towards[1], -8);
    CHECK_EQ(rq.route.snr_towards[2], MT_SNR_UNKNOWN);
    mt_routing_t ack = {.kind = 0, .error = 0};
    n = mt_routing_encode(&ack, buf, sizeof(buf));
    CHECK(n == 2 && buf[0] == 0x18 && buf[1] == 0x00);

    /* broken protobuf */
    uint8_t broken[] = {0x12, 0x40, 0x01};
    mt_data_t d;
    CHECK(!mt_data_decode(broken, sizeof(broken), &d));
}

static void wire_links(void)
{
    mt_link_t l;
    CHECK(mt_link_decode("https://meshtastic.org/e/#CgMSAQESBggBQANIAQ", &l));
    CHECK_EQ(l.n, 1);
    CHECK(l.ch[0].psk_len == 1 && l.ch[0].psk[0] == 1);
    CHECK_STR(l.ch[0].name, "");
    CHECK(l.has_lora && l.use_preset && l.hop_limit == 3);
    CHECK(!mt_link_decode("https://example.org/e/#CgMSAQESBggBQANIAQ", &l));
    CHECK(!mt_link_decode("https://meshtastic.org/e/#Cg!!", &l));

    mt_link_t m = {.n = 2, .has_lora = true, .use_preset = true, .preset = 0, .region = 3, .hop_limit = 3};
    snprintf(m.ch[0].name, sizeof(m.ch[0].name), "Moos");
    m.ch[0].psk_len = 32;
    for (int i = 0; i < 32; i++) {
        m.ch[0].psk[i] = (uint8_t)(i * 7);
    }
    snprintf(m.ch[1].name, sizeof(m.ch[1].name), "Flechte");
    m.ch[1].psk_len = 1;
    m.ch[1].psk[0] = 1;
    char url[MC_MT_URL_MAX];
    CHECK(mt_link_encode(&m, url, sizeof(url)) > 0);
    CHECK(strncmp(url, "https://meshtastic.org/e/#", 26) == 0);
    CHECK(strchr(url, '=') == NULL && strchr(url, '+') == NULL && strchr(url, '/') == url + 6);
    CHECK(mt_link_decode(url, &l));
    CHECK_EQ(l.n, 2);
    CHECK_STR(l.ch[0].name, "Moos");
    CHECK(l.ch[0].psk_len == 32 && memcmp(l.ch[0].psk, m.ch[0].psk, 32) == 0);
    CHECK_STR(l.ch[1].name, "Flechte");
    CHECK_EQ(l.region, 3);
    char small[20];
    CHECK_EQ(mt_link_encode(&m, small, sizeof(small)), 0);
}

void test_mtastic_wire(void)
{
    wire_pki_vector();
    wire_ctr_vectors();
    wire_channels();
    wire_messages();
    wire_links();
}

/* ---- the service against a node simulated here -------------------------------- */

typedef struct {
    uint8_t data[MT_MAX_PACKET];
    int len;
} air_t;

static pthread_mutex_t s_air = PTHREAD_MUTEX_INITIALIZER;
static air_t s_in[8], s_out[32];
static int s_n_in, s_n_out;
static mc_radio_config_t s_radio_cfg;
static int s_starts;

static mc_err_t f_start(void *ctx, const mc_radio_config_t *cfg)
{
    (void)ctx;
    pthread_mutex_lock(&s_air);
    s_radio_cfg = *cfg;
    s_starts++;
    pthread_mutex_unlock(&s_air);
    return MC_OK;
}

static int f_recv(void *ctx, uint8_t *buf, int size, float *rssi, float *snr)
{
    (void)ctx;
    pthread_mutex_lock(&s_air);
    int n = 0;
    if (s_n_in) {
        n = s_in[0].len < size ? s_in[0].len : size;
        memcpy(buf, s_in[0].data, (size_t)n);
        memmove(s_in, s_in + 1, (size_t)(s_n_in - 1) * sizeof(air_t));
        s_n_in--;
        *rssi = -90;
        *snr = -20; /* weak: passed on soon */
    }
    pthread_mutex_unlock(&s_air);
    return n;
}

static mc_err_t f_send(void *ctx, const uint8_t *data, int len)
{
    (void)ctx;
    pthread_mutex_lock(&s_air);
    if (s_n_out < 32) {
        memcpy(s_out[s_n_out].data, data, (size_t)len);
        s_out[s_n_out++].len = len;
    }
    pthread_mutex_unlock(&s_air);
    return MC_OK;
}

static bool f_done(void *ctx)
{
    (void)ctx;
    return true;
}

static void air_put(const uint8_t *data, size_t len)
{
    pthread_mutex_lock(&s_air);
    if (s_n_in < 8) {
        memcpy(s_in[s_n_in].data, data, len);
        s_in[s_n_in++].len = (int)len;
    }
    pthread_mutex_unlock(&s_air);
}

/* Waits for the next packet the node sends; false after 3 s. */
static bool air_take(air_t *out)
{
    for (int i = 0; i < 300; i++) {
        pthread_mutex_lock(&s_air);
        bool have = s_n_out > 0;
        if (have) {
            *out = s_out[0];
            memmove(s_out, s_out + 1, (size_t)(s_n_out - 1) * sizeof(air_t));
            s_n_out--;
        }
        pthread_mutex_unlock(&s_air);
        if (have) {
            return true;
        }
        mc_tasks_sleep_ms(10);
    }
    return false;
}

static void air_clear(void)
{
    mc_tasks_sleep_ms(300);
    pthread_mutex_lock(&s_air);
    s_n_out = 0;
    pthread_mutex_unlock(&s_air);
}

/* The other node, "B". */
#define B_NUM 0x1234abcdu
static uint8_t s_b_secret[32], s_b_pub[32], s_key[32];
static uint32_t s_b_id = 1000;

/* A packet from B on the default channel (or PKI to @p to with @p pki). */
static void b_send(uint32_t to, const mt_data_t *d, bool want_ack, bool pki, uint8_t hop_limit, uint32_t *id_out)
{
    uint8_t plain[MT_MAX_PAYLOAD], pkt[MT_MAX_PACKET];
    size_t n = mt_data_encode(d, plain, sizeof(plain));
    mt_header_t h = {.to = to, .from = B_NUM, .id = ++s_b_id,
                     .flags = (uint8_t)(hop_limit | (want_ack ? MT_FLAG_WANT_ACK : 0) | 3 << 5), .channel = 0x08};
    size_t len;
    if (pki) {
        mc_mt_info_t info;
        mc_mt_info(&info);
        uint8_t key[32];
        CHECK(mt_pki_shared(s_b_secret, info.pub, key));
        h.channel = 0;
        mt_pki_encrypt(key, h.from, h.id, 0x55667788, plain, n, pkt + MT_HEADER_LEN);
        len = MT_HEADER_LEN + n + MT_PKI_OVERHEAD;
    } else {
        mt_channel_crypt(s_key, 16, h.from, h.id, plain, pkt + MT_HEADER_LEN, n);
        len = MT_HEADER_LEN + n;
    }
    mt_header_put(&h, pkt);
    air_put(pkt, len);
    if (id_out) {
        *id_out = h.id;
    }
}

/* Decodes a packet of the node (channel or PKI to B). */
static bool node_decode(const air_t *a, mt_header_t *h, uint8_t *plain, mt_data_t *d)
{
    mt_header_get(a->data, h);
    size_t n = (size_t)a->len - MT_HEADER_LEN;
    if (h->channel == 0 && h->to == B_NUM) {
        mc_mt_info_t info;
        mc_mt_info(&info);
        uint8_t key[32];
        return mt_pki_shared(s_b_secret, info.pub, key) &&
               mt_pki_decrypt(key, h->from, h->id, a->data + MT_HEADER_LEN, n, plain) == MC_OK &&
               mt_data_decode(plain, n - MT_PKI_OVERHEAD, d);
    }
    mt_channel_crypt(s_key, 16, h->from, h->id, a->data + MT_HEADER_LEN, plain, n);
    return mt_data_decode(plain, n, d);
}

/* Next own packet of the node with port @p port (others and relayed ones are skipped). */
static bool take_port(uint32_t port, mt_header_t *h, uint8_t *plain, mt_data_t *d)
{
    air_t a;
    mc_mt_info_t info;
    mc_mt_info(&info);
    while (air_take(&a)) {
        if (node_decode(&a, h, plain, d) && d->portnum == port && h->from == info.num) {
            return true;
        }
    }
    return false;
}

static bool wait_state(uint32_t seq, uint8_t state)
{
    for (int i = 0; i < 300; i++) {
        mc_mt_message_t m;
        for (size_t k = 0; mc_mt_message_get(k, &m) == MC_OK; k++) {
            if (m.seq == seq && m.state == state) {
                return true;
            }
        }
        mc_tasks_sleep_ms(10);
    }
    return false;
}

void test_mtastic_service(void)
{
    char sd[] = "/tmp/mc_mtastic_XXXXXX";
    CHECK(mkdtemp(sd) != NULL);
    mc_fs_unmount("sd");
    CHECK_EQ(mc_fs_mount("sd", sd), MC_OK);
    mc_mesh_stop(); /* MeshCore and Meshtastic never share the radio */
    static const mc_radio_backend_t fake = {NULL, f_start, f_recv, f_send, f_done, NULL};
    CHECK_EQ(mc_radio_init(&fake), MC_OK);
    uint8_t psk = 1;
    mt_channel_key(&psk, 1, s_key);
    mc_random(s_b_secret, 32);
    mc_x25519_public(s_b_pub, s_b_secret);

    mc_mt_config_t cfg = {0};
    CHECK_EQ(mc_mt_init(&cfg), MC_OK);
    CHECK(mc_mt_ready());
    CHECK(mc_radio_managed());
    CHECK_EQ(s_radio_cfg.freq_khz, 869525);
    CHECK_EQ(s_radio_cfg.sync_word, MC_RADIO_SYNC_MESHTASTIC);
    CHECK_EQ(s_radio_cfg.sf, 11);
    CHECK_EQ(s_radio_cfg.bw_x10, 2500);
    CHECK_EQ(s_radio_cfg.preamble, 16);
    mc_radio_config_t own = {.freq_khz = 869618, .bw_x10 = 625, .sf = 8, .cr = 5, .tx_dbm = 22, .preamble = 32};
    CHECK_EQ(mc_radio_set_config(&own), MC_ERR_INVALID_STATE); /* Meshtastic sets the radio */
    mc_mt_info_t info;
    mc_mt_info(&info);
    CHECK(info.ready && info.num >= 4 && info.preset == MC_MT_LONG_FAST);
    mc_mt_channel_t ch;
    CHECK_EQ(mc_mt_channel_get(0, &ch), MC_OK);
    CHECK(ch.psk_len == 1 && ch.psk[0] == 1);
    CHECK_EQ(mc_mt_channel_get(1, &ch), MC_ERR_NOT_FOUND);

    /* announcing: our NodeInfo on LongFast with the default key */
    air_clear();
    CHECK_EQ(mc_mt_announce(), MC_OK);
    mt_header_t h;
    mt_data_t d;
    uint8_t plain[MT_MAX_PAYLOAD];
    CHECK(take_port(MT_PORT_NODEINFO, &h, plain, &d));
    CHECK_EQ(h.from, info.num);
    CHECK_EQ(h.to, MC_MT_BROADCAST);
    CHECK_EQ(h.channel, 0x08);
    CHECK_EQ(mt_hop_limit(&h), 3);
    CHECK_EQ(mt_hop_start(&h), 3);
    CHECK_EQ(h.relay_node, info.num & 0xFF);
    mt_user_t u;
    CHECK(mt_user_decode(d.payload, d.payload_len, &u));
    CHECK_STR(u.long_name, info.long_name);
    CHECK(u.has_key && memcmp(u.pub, info.pub, 32) == 0);
    char id[12];
    snprintf(id, sizeof(id), "!%08x", (unsigned)info.num);
    CHECK_STR(u.id, id);

    /* B announces itself */
    mt_user_t bu = {.long_name = "Moos Bert", .short_name = "MB", .hw_model = 9, .has_key = true};
    snprintf(bu.id, sizeof(bu.id), "!%08x", B_NUM);
    memcpy(bu.pub, s_b_pub, 32);
    uint8_t ub[120];
    mt_data_t nd = {.portnum = MT_PORT_NODEINFO, .payload = ub, .payload_len = mt_user_encode(&bu, ub, sizeof(ub))};
    b_send(MC_MT_BROADCAST, &nd, false, false, 3, NULL);
    mc_mt_node_t node;
    for (int i = 0; i < 100 && mc_mt_node_find(B_NUM, &node) != MC_OK; i++) {
        mc_tasks_sleep_ms(10);
    }
    CHECK_EQ(mc_mt_node_find(B_NUM, &node), MC_OK);
    CHECK_STR(node.long_name, "Moos Bert");
    CHECK_STR(node.short_name, "MB");
    CHECK(node.has_key && memcmp(node.pub, s_b_pub, 32) == 0);
    CHECK_EQ(node.hops, 0);
    /* its broadcast is passed on: one hop less, we as the relay */
    air_t a;
    bool relayed = false;
    while (!relayed && air_take(&a)) {
        mt_header_get(a.data, &h);
        relayed = h.from == B_NUM && mt_hop_limit(&h) == 2 && h.relay_node == (info.num & 0xFF);
    }
    CHECK(relayed);

    /* a direct message from B with the node keys, wanting an acknowledgement */
    air_clear();
    mt_data_t td = {.portnum = MT_PORT_TEXT, .payload = (const uint8_t *)"Grüß dich", .payload_len = sizeof("Grüß dich") - 1,
                    .has_bitfield = true};
    uint32_t dm_id;
    b_send(info.num, &td, true, true, 3, &dm_id);
    CHECK(take_port(MT_PORT_ROUTING, &h, plain, &d));
    CHECK_EQ(h.to, B_NUM);
    CHECK_EQ(h.channel, 0x08); /* acknowledgements go over the channel */
    CHECK_EQ(d.request_id, dm_id);
    CHECK_EQ(mt_hop_limit(&h), 2); /* heard directly: 0 hops used + 2 */
    mc_mt_message_t m;
    CHECK_EQ(mc_mt_message_get(0, &m), MC_OK);
    CHECK_STR(m.text, "Grüß dich");
    CHECK_EQ(m.channel, MC_MT_DIRECT);
    CHECK_EQ(m.peer, B_NUM);
    CHECK(m.flags & MC_MT_MSGF_PKI);
    CHECK(m.flags & MC_MT_MSGF_UNREAD);
    CHECK_STR(m.peer_name, "Moos Bert");
    /* the same packet again (passed on by someone): no second message */
    size_t count = mc_mt_message_count();
    s_b_id--; /* the same id again */
    b_send(info.num, &td, true, true, 3, NULL);
    mc_tasks_sleep_ms(200);
    CHECK_EQ(mc_mt_message_count(), count);

    /* a channel message from B */
    mt_data_t cd = {.portnum = MT_PORT_TEXT, .payload = (const uint8_t *)"hallo alle", .payload_len = 10};
    b_send(MC_MT_BROADCAST, &cd, false, false, 3, NULL);
    for (int i = 0; i < 100 && mc_mt_message_count() < count + 1; i++) {
        mc_tasks_sleep_ms(10);
    }
    CHECK_EQ(mc_mt_message_get(0, &m), MC_OK);
    CHECK_STR(m.text, "hallo alle");
    CHECK_EQ(m.channel, 0);
    CHECK_EQ(mc_mt_mark_read(0, 0), MC_OK);
    CHECK_EQ(mc_mt_message_get(0, &m), MC_OK);
    CHECK(!(m.flags & MC_MT_MSGF_UNREAD));

    /* we write to B: PKI, and B acknowledges */
    air_clear();
    CHECK_EQ(mc_mt_send_direct(B_NUM, "Moin Bert"), MC_OK);
    CHECK_EQ(mc_mt_message_get(0, &m), MC_OK);
    CHECK_EQ(m.state, MC_MT_MSG_SENT);
    CHECK(take_port(MT_PORT_TEXT, &h, plain, &d));
    CHECK_EQ(h.channel, 0);
    CHECK(h.flags & MT_FLAG_WANT_ACK);
    CHECK(d.payload_len == 9 && memcmp(d.payload, "Moin Bert", 9) == 0);
    mt_routing_t ack = {.kind = 0, .error = 0};
    uint8_t ab[8];
    mt_data_t ad = {.portnum = MT_PORT_ROUTING, .payload = ab, .payload_len = mt_routing_encode(&ack, ab, sizeof(ab)),
                    .request_id = h.id};
    b_send(info.num, &ad, false, false, 3, NULL);
    CHECK(wait_state(m.seq, MC_MT_MSG_DELIVERED));
    /* to an unknown node: no key, so not sent (and its NodeInfo is asked for) */
    CHECK_EQ(mc_mt_send_direct(0x0BADF00D, "hallo?"), MC_ERR_NOT_FOUND);

    /* our channel message, passed on by someone: heard */
    air_clear();
    CHECK_EQ(mc_mt_send_channel(0, "Moin alle"), MC_OK);
    CHECK_EQ(mc_mt_message_get(0, &m), MC_OK);
    CHECK(take_port(MT_PORT_TEXT, &h, plain, &d));
    CHECK(!(h.flags & MT_FLAG_WANT_ACK)); /* never on a broadcast */
    CHECK_EQ(h.channel, 0x08);
    uint8_t copy[MT_MAX_PACKET];
    mt_header_t rh = h;
    rh.flags = (uint8_t)((h.flags & ~MT_FLAG_HOP_LIMIT) | 2);
    rh.relay_node = 0xCD;
    size_t plen = 0;
    {
        /* rebuild our packet as a relay would send it */
        uint8_t enc[MT_MAX_PAYLOAD];
        size_t n = mt_data_encode(&d, plain, sizeof(plain));
        mt_channel_crypt(s_key, 16, h.from, h.id, plain, enc, n);
        mt_header_put(&rh, copy);
        memcpy(copy + MT_HEADER_LEN, enc, n);
        plen = MT_HEADER_LEN + n;
    }
    air_put(copy, plen);
    CHECK(wait_state(m.seq, MC_MT_MSG_HEARD));

    /* traceroute to B over a relay C */
    air_clear();
    CHECK_EQ(mc_mt_traceroute(B_NUM), MC_OK);
    CHECK(take_port(MT_PORT_TRACEROUTE, &h, plain, &d));
    CHECK(d.want_response);
    CHECK_EQ(h.to, B_NUM);
    mt_route_t rt = {.n_route = 1, .route = {0xC0FFEE01}, .n_snr_towards = 2, .snr_towards = {20, 32},
                     .n_back = 1, .route_back = {0xC0FFEE01}, .n_snr_back = 1, .snr_back = {24}};
    uint8_t rb[64];
    mt_data_t rd = {.portnum = MT_PORT_TRACEROUTE, .payload = rb, .payload_len = mt_route_encode(&rt, rb, sizeof(rb)),
                    .request_id = h.id};
    b_send(info.num, &rd, false, false, 3, NULL);
    mc_mt_trace_t tr;
    for (int i = 0; i < 100; i++) {
        mc_mt_trace(&tr);
        if (tr.state != MC_MT_TRACE_WAITING) {
            break;
        }
        mc_tasks_sleep_ms(10);
    }
    CHECK_EQ(tr.state, MC_MT_TRACE_DONE);
    CHECK_EQ(tr.n_towards, 1);
    CHECK_EQ(tr.towards[0], 0xC0FFEE01);
    CHECK_EQ(tr.snr_towards[1], 32);
    CHECK_EQ(tr.n_back, 1);
    CHECK_EQ(tr.snr_back[1], -80); /* our SNR of the answer: -20 dB */

    /* a second channel, shared as a link and taken back in */
    mc_mt_channel_t moos = {.name = "Moos", .psk_len = 16};
    for (int i = 0; i < 16; i++) {
        moos.psk[i] = (uint8_t)(i + 1);
    }
    CHECK_EQ(mc_mt_channel_set(1, &moos), MC_OK);
    char url[MC_MT_URL_MAX];
    CHECK_EQ(mc_mt_channel_url(1, url, sizeof(url)), MC_OK);
    CHECK_EQ(mc_mt_channel_remove(1), MC_OK);
    CHECK_EQ(mc_mt_channel_remove(0), MC_ERR_INVALID_ARG);
    uint8_t added = 0;
    CHECK_EQ(mc_mt_channel_import(url, &added), MC_OK);
    CHECK_EQ(added, 1);
    CHECK_EQ(mc_mt_channel_get(1, &ch), MC_OK);
    CHECK_STR(ch.name, "Moos");
    CHECK(ch.psk_len == 16 && ch.psk[15] == 16);
    CHECK_EQ(mc_mt_channel_import(url, &added), MC_OK);
    CHECK_EQ(added, 0); /* already there */
    CHECK_EQ(mc_mt_channel_import("https://meshtastic.org/e/#CgMSAQESBggBQANIAQ", &added), MC_OK);
    CHECK_EQ(added, 0); /* the default channel: everyone has it */
    CHECK_EQ(mc_mt_channel_import("kein Link", &added), MC_ERR_INVALID_ARG);

    /* settings: another preset moves the radio */
    mc_mt_prefs_t pr;
    mc_mt_get_prefs(&pr);
    pr.preset = MC_MT_MEDIUM_FAST;
    snprintf(pr.long_name, sizeof(pr.long_name), "Moos Test");
    CHECK_EQ(mc_mt_set_prefs(&pr), MC_OK);
    CHECK_EQ(s_radio_cfg.sf, 9);
    CHECK_EQ(s_radio_cfg.freq_khz, 869525);
    pr.short_name[0] = '\0';
    CHECK_EQ(mc_mt_set_prefs(&pr), MC_ERR_INVALID_ARG);
    pr.short_name[0] = 'M';
    pr.preset = MC_MT_LONG_SLOW; /* 125 kHz: two slots in the band */
    CHECK_EQ(mc_mt_set_prefs(&pr), MC_OK);
    CHECK(s_radio_cfg.freq_khz == 869463 || s_radio_cfg.freq_khz == 869588);

    /* node flags and forgetting */
    CHECK_EQ(mc_mt_node_set_flags(B_NUM, MC_MT_NF_FAVOURITE), MC_OK);
    CHECK_EQ(mc_mt_node_find(B_NUM, &node), MC_OK);
    CHECK_EQ(node.flags, MC_MT_NF_FAVOURITE);

    /* stop: the radio goes back to MeshCore's settings; then start again with the data */
    uint32_t num = info.num;
    CHECK_EQ(mc_mt_stop(), MC_OK);
    CHECK(!mc_mt_ready());
    CHECK(!mc_radio_managed());
    CHECK_EQ(s_radio_cfg.sync_word, MC_RADIO_SYNC_PRIVATE);
    CHECK_EQ(mc_mt_restart(), MC_OK);
    mc_mt_info(&info);
    CHECK_EQ(info.num, num);
    CHECK_EQ(mc_mt_node_find(B_NUM, &node), MC_OK);
    CHECK_EQ(mc_mt_stop(), MC_OK);
    CHECK_EQ(mc_mt_erase_data(), MC_OK);
    CHECK_EQ(mc_mt_restart(), MC_OK);
    mc_mt_info(&info);
    CHECK(info.num != num);
    CHECK_EQ(info.nodes, 0);
    CHECK_EQ(info.messages, 0);
    CHECK_EQ(mc_mt_stop(), MC_OK);
    mc_fs_unmount("sd");
}
