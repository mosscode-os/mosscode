/*
 * Meshtastic client node. One task polls the radio, decodes what it hears,
 * answers (acknowledgements, NodeInfo, traceroute), passes packets of others
 * on (managed flooding as role CLIENT) and sends from a small queue with the
 * contention delays of the firmware. Everything else runs under one mutex.
 * Protocol details: docs/meshtastic.md.
 */
#include <stdio.h>
#include <string.h>

#include "mc_clock.h"
#include "mc_crypto.h"
#include "mc_fs.h"
#include "mc_lang.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_mtastic.h"
#include "mc_mutex.h"
#include "mc_notify.h"
#include "mc_radio.h"
#include "mc_settings.h"
#include "mc_tasks.h"
#include "mt_wire.h"
#include "mtastic_texts.h"

static const char *TAG = "mc_mtastic";
static const char *OWNER = "os.mtastic";

#define DIR "/sd/mtastic"
#define LOG_FILE DIR "/log.bin"
#define NODES_FILE DIR "/nodes.bin"

enum {
    LOOP_MS = 10,
    TXQ = 10,                 /* packets waiting to be sent */
    PENDING = 8,              /* own packets waiting for an acknowledgement */
    SEEN = 128,               /* (from, id) of packets heard lately */
    SEEN_MS = 10 * 60 * 1000, /* how long a packet counts as a duplicate */
    LOG_SAVE_IDLE_MS = 3000,
    NODES_SAVE_MS = 10 * 60 * 1000,
    TRACE_TIMEOUT_MS = 60 * 1000,
    INFO_REPLY_GAP_MS = 60 * 60 * 1000, /* NodeInfo to the same node at most this often */
    TELEMETRY_EVERY_MS = 60 * 60 * 1000,
    ONLINE_S = 2 * 60 * 60,
    START_ANNOUNCE_MS = 5000,
    ATTEMPTS = 3,             /* sends of a packet that waits for an acknowledgement (firmware: 1 + 2) */
    CW_MIN = 3,
    CW_MAX = 8,
    PROCESSING_MS = 4500,
};

#define STORE_MAGIC 0x4D544331u /* "MTC1" */

/* Region EU_868 (869.4-869.65 MHz, 10 % duty cycle, 27 dBm). */
#define REGION_EU_868 3
#define EU868_START_KHZ 869400u
#define EU868_END_KHZ 869650u
#define DUTY_PERCENT 10

typedef struct {
    uint8_t preset;
    uint16_t bw_x10;
    uint8_t sf, cr;
    const char *name;
} preset_t;

static const preset_t PRESETS[] = {
    {MC_MT_LONG_FAST, 2500, 11, 5, "LongFast"},     {MC_MT_LONG_SLOW, 1250, 12, 8, "LongSlow"},
    {MC_MT_LONG_MODERATE, 1250, 11, 8, "LongMod"},  {MC_MT_MEDIUM_SLOW, 2500, 10, 5, "MediumSlow"},
    {MC_MT_MEDIUM_FAST, 2500, 9, 5, "MediumFast"},  {MC_MT_SHORT_SLOW, 2500, 8, 5, "ShortSlow"},
    {MC_MT_SHORT_FAST, 2500, 7, 5, "ShortFast"},
};
#define PRESET_N (sizeof(PRESETS) / sizeof(PRESETS[0]))

typedef struct {
    uint32_t num;
    uint8_t secret[32];
} identity_t;

typedef struct {
    bool used;
    bool relay;
    uint8_t len;
    uint8_t data[MT_MAX_PACKET];
    int64_t due;
    uint32_t from, id;
} txq_t;

typedef struct {
    bool used;
    bool broadcast;
    uint8_t tries;   /* sends so far */
    uint8_t len;
    uint32_t id, to, seq; /* seq of the message in the log, 0 none */
    int64_t next;    /* when to send again or give up */
    uint8_t data[MT_MAX_PACKET];
} pending_t;

typedef struct {
    uint32_t from, id;
    int64_t at;
} seen_t;

typedef struct {
    uint8_t key[32];
    int key_len; /* -1: slot not used */
    uint8_t hash;
} chan_key_t;

static mc_mutex_t s_mx;
static bool s_inited, s_running, s_stop, s_erased;
static mc_mem_quota_t s_quota;
static char s_owner[MC_APP_ID_MAX];
static mc_mt_config_t s_cfg;
static mc_mt_listener_t s_listener;
static void *s_listener_ctx;

static identity_t s_id;
static uint8_t s_pub[32];
static mc_mt_prefs_t s_prefs;
static mc_mt_channel_t s_ch[MC_MT_CHANNELS];
static uint8_t s_ch_used; /* bit per slot */
static chan_key_t s_ck[MC_MT_CHANNELS];

static mc_mt_node_t *s_nodes; /* most recently heard first */
static size_t s_n_nodes;
static bool s_nodes_dirty;
static int64_t s_nodes_saved_at;
static int64_t *s_info_sent; /* per node: when we last sent it our NodeInfo (uptime ms) */

static mc_mt_message_t *s_log; /* ring */
static size_t s_log_n, s_log_head; /* head: index of the newest */
static uint32_t s_seq;
static bool s_log_dirty;
static int64_t s_log_changed;
static bool s_on_card; /* nodes and log hold what is on the card (loaded or merged) */

static txq_t *s_txq;
static pending_t *s_pend;
static seen_t s_seen[SEEN];
static size_t s_seen_next;
static mc_mt_trace_t s_trace;
static uint32_t s_trace_id;
static int64_t s_trace_at;

static uint32_t s_air_ms[60]; /* own airtime per minute of the last hour */
static int64_t s_air_minute;
static uint32_t s_relayed;
static int64_t s_last_announce, s_last_telemetry, s_started_at;
static bool s_announce_due;
static int64_t s_announce_at; /* when the due announcement goes out */
static uint32_t s_slot_ms; /* contention slot of the preset */

/* ---- small helpers -------------------------------------------------------------- */

static int64_t now_ms(void)
{
    return mc_clock_uptime_ms();
}

/* Seconds since 1970, or the uptime in seconds without a date. */
static uint32_t now_s(void)
{
    uint32_t e;
    return mc_clock_epoch(&e) == MC_OK ? e : (uint32_t)(now_ms() / 1000);
}

static uint32_t rand32(void)
{
    uint32_t v;
    mc_random(&v, sizeof(v));
    return v;
}

static uint32_t rand_below(uint32_t n)
{
    return n ? rand32() % n : 0;
}

static const preset_t *preset_of(uint8_t p)
{
    for (size_t i = 0; i < PRESET_N; i++) {
        if (PRESETS[i].preset == p) {
            return &PRESETS[i];
        }
    }
    return &PRESETS[0];
}

const char *mc_mt_preset_name(uint8_t preset)
{
    return preset_of(preset)->name;
}

static const char *channel_name(uint8_t slot)
{
    return s_ch[slot].name[0] ? s_ch[slot].name : (slot == 0 ? preset_of(s_prefs.preset)->name : "");
}

static void id_text(uint32_t num, char out[12])
{
    snprintf(out, 12, "!%08x", (unsigned)num);
}

/* ---- channels ---------------------------------------------------------------------- */

static void channel_keys(void)
{
    for (uint8_t i = 0; i < MC_MT_CHANNELS; i++) {
        chan_key_t *k = &s_ck[i];
        if (!(s_ch_used & (1u << i))) {
            k->key_len = -1;
            continue;
        }
        const mc_mt_channel_t *c = &s_ch[i];
        if (c->psk_len == 0 && i != 0) {
            k->key_len = mt_channel_key(s_ch[0].psk, s_ch[0].psk_len, k->key); /* secondary without key: the primary's */
        } else {
            k->key_len = mt_channel_key(c->psk, c->psk_len, k->key);
        }
        if (k->key_len < 0) {
            continue;
        }
        k->hash = mt_channel_hash(channel_name(i), k->key, (size_t)k->key_len);
    }
}

static void default_channels(void)
{
    memset(s_ch, 0, sizeof(s_ch));
    s_ch[0].psk[0] = 1; /* "AQ==": the default key */
    s_ch[0].psk_len = 1;
    s_ch_used = 1;
}

/* ---- radio --------------------------------------------------------------------------- */

static void radio_config(mc_radio_config_t *c)
{
    const preset_t *p = preset_of(s_prefs.preset);
    uint32_t bw_khz10 = p->bw_x10; /* 0.1 kHz */
    uint32_t span10 = (EU868_END_KHZ - EU868_START_KHZ) * 10u;
    uint32_t slots = span10 / bw_khz10;
    uint32_t slot = slots ? mt_djb2(channel_name(0)) % slots : 0;
    uint32_t freq10 = EU868_START_KHZ * 10u + bw_khz10 / 2u + slot * bw_khz10;
    *c = (mc_radio_config_t){
        .freq_khz = (freq10 + 5u) / 10u,
        .bw_x10 = p->bw_x10,
        .sf = p->sf,
        .cr = p->cr,
        .tx_dbm = s_prefs.tx_dbm,
        .sync_word = MC_RADIO_SYNC_MESHTASTIC,
        .preamble = 16,
    };
    /* contention slot as the firmware: 2.5 symbols + 7.6 ms propagation, turnaround and MAC */
    uint32_t sym_us10 = (uint32_t)(((uint64_t)10000000u << p->sf) / ((uint64_t)p->bw_x10 * 100u)); /* 0.1 µs */
    s_slot_ms = (uint32_t)(((uint64_t)sym_us10 * 25u / 10u + 76000u) / 10000u);
}

static mc_err_t apply_radio(void)
{
    mc_radio_config_t c;
    radio_config(&c);
    return mc_radio_use(&c);
}

/* Own airtime in the last hour. */
static uint32_t air_hour(void)
{
    int64_t minute = now_ms() / 60000;
    while (s_air_minute < minute) {
        s_air_minute++;
        s_air_ms[s_air_minute % 60] = 0;
    }
    uint32_t sum = 0;
    for (int i = 0; i < 60; i++) {
        sum += s_air_ms[i];
    }
    return sum;
}

static uint32_t duty_limit_ms(void)
{
    return 3600u * 1000u * DUTY_PERCENT / 100u;
}

/* ---- seen packets ---------------------------------------------------------------------- */

static bool seen_before(uint32_t from, uint32_t id)
{
    int64_t t = now_ms();
    for (size_t i = 0; i < SEEN; i++) {
        if (s_seen[i].id == id && s_seen[i].from == from && s_seen[i].at && t - s_seen[i].at < SEEN_MS) {
            return true;
        }
    }
    return false;
}

static void remember(uint32_t from, uint32_t id)
{
    s_seen[s_seen_next] = (seen_t){from, id, now_ms() ? now_ms() : 1};
    s_seen_next = (s_seen_next + 1) % SEEN;
}

/* ---- nodes -------------------------------------------------------------------------------- */

static int node_index(uint32_t num)
{
    for (size_t i = 0; i < s_n_nodes; i++) {
        if (s_nodes[i].num == num) {
            return (int)i;
        }
    }
    return -1;
}

/* Moves node @p i to the front (most recently heard). */
static mc_mt_node_t *node_touch(int i)
{
    if (i > 0) {
        mc_mt_node_t n = s_nodes[i];
        int64_t sent = s_info_sent[i];
        memmove(s_nodes + 1, s_nodes, (size_t)i * sizeof(*s_nodes));
        memmove(s_info_sent + 1, s_info_sent, (size_t)i * sizeof(*s_info_sent));
        s_nodes[0] = n;
        s_info_sent[0] = sent;
    }
    return &s_nodes[0];
}

static void notify_text(unsigned id, const char *arg)
{
    if (!s_owner[0]) {
        return;
    }
    char text[MC_MT_LONG_MAX + 64];
    const char *args[] = {arg};
    mc_text_fmtv(text, sizeof(text), mc_lang_text(&mtastic_texts, id), args, 1);
    mc_notify_post(s_owner, text);
}

/* The node @p num, added if new (the oldest non-favourite goes when full). */
static mc_mt_node_t *node_get(uint32_t num, bool *added)
{
    *added = false;
    int i = node_index(num);
    if (i >= 0) {
        return node_touch(i);
    }
    if (s_n_nodes == MC_MT_NODES_MAX) {
        int drop = -1;
        for (int k = (int)s_n_nodes - 1; k >= 0 && drop < 0; k--) {
            if (!(s_nodes[k].flags & MC_MT_NF_FAVOURITE)) {
                drop = k;
            }
        }
        if (drop < 0) {
            return NULL; /* all favourites */
        }
        memmove(s_nodes + drop, s_nodes + drop + 1, (s_n_nodes - (size_t)drop - 1) * sizeof(*s_nodes));
        memmove(s_info_sent + drop, s_info_sent + drop + 1, (s_n_nodes - (size_t)drop - 1) * sizeof(*s_info_sent));
        s_n_nodes--;
    }
    memmove(s_nodes + 1, s_nodes, s_n_nodes * sizeof(*s_nodes));
    memmove(s_info_sent + 1, s_info_sent, s_n_nodes * sizeof(*s_info_sent));
    s_n_nodes++;
    mc_mt_node_t *n = &s_nodes[0];
    memset(n, 0, sizeof(*n));
    s_info_sent[0] = 0;
    n->num = num;
    n->hops = 0xFF;
    char id[12];
    id_text(num, id);
    snprintf(n->long_name, sizeof(n->long_name), "Meshtastic %04x", (unsigned)(num & 0xFFFF));
    snprintf(n->short_name, sizeof(n->short_name), "%04x", (unsigned)(num & 0xFFFF));
    *added = true;
    s_nodes_dirty = true;
    return n;
}

static mc_mt_node_t *node_find_ptr(uint32_t num)
{
    int i = node_index(num);
    return i >= 0 ? &s_nodes[i] : NULL;
}

/* ---- message log ----------------------------------------------------------------------------- */

static mc_mt_message_t *log_at(size_t index)
{
    return index < s_log_n ? &s_log[(s_log_head + MC_MT_LOG_MAX - index) % MC_MT_LOG_MAX] : NULL;
}

static mc_mt_message_t *log_by_seq(uint32_t seq)
{
    for (size_t i = 0; i < s_log_n; i++) {
        mc_mt_message_t *m = log_at(i);
        if (m->seq == seq) {
            return m;
        }
    }
    return NULL;
}

static void log_changed(const mc_mt_message_t *m)
{
    s_log_dirty = true;
    s_log_changed = now_ms();
    if (s_listener && m) {
        s_listener(s_listener_ctx, m);
    }
}

static mc_mt_message_t *log_add(void)
{
    s_log_head = s_log_n ? (s_log_head + 1) % MC_MT_LOG_MAX : 0;
    if (s_log_n < MC_MT_LOG_MAX) {
        s_log_n++;
    }
    mc_mt_message_t *m = &s_log[s_log_head];
    memset(m, 0, sizeof(*m));
    m->seq = ++s_seq;
    m->time = now_s();
    m->hops = 0xFF;
    return m;
}

static void log_remove(size_t index)
{
    /* shift the older ones up by one */
    for (size_t i = index; i + 1 < s_log_n; i++) {
        *log_at(i) = *log_at(i + 1);
    }
    s_log_n--;
    if (s_log_n == 0) {
        s_log_head = 0;
    } else {
        /* the newest stays at head; the ring lost its oldest slot */
    }
}

/* ---- storage --------------------------------------------------------------------------------- */

typedef struct {
    uint32_t magic;
    uint16_t item_size;
    uint16_t count;
} file_head_t;

static void save_nodes(void)
{
    if (!mc_fs_mounted("sd")) {
        s_nodes_dirty = false; /* RAM only */
        return;
    }
    size_t size = sizeof(file_head_t) + s_n_nodes * sizeof(mc_mt_node_t);
    uint8_t *buf = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    if (!buf) {
        return;
    }
    file_head_t h = {STORE_MAGIC, sizeof(mc_mt_node_t), (uint16_t)s_n_nodes};
    memcpy(buf, &h, sizeof(h));
    memcpy(buf + sizeof(h), s_nodes, s_n_nodes * sizeof(mc_mt_node_t));
    mc_err_t err = mc_fs_mkdir(DIR);
    if (err == MC_OK) {
        err = mc_fs_write_file(NODES_FILE, buf, size);
    }
    if (err == MC_OK) {
        s_nodes_dirty = false;
    } else {
        MC_LOGW(TAG, "could not store the nodes: %s", mc_err_name(err));
    }
    s_nodes_saved_at = now_ms();
    mc_mem_free(&s_quota, buf);
}

static void load_nodes(void)
{
    s_n_nodes = 0;
    if (!mc_fs_mounted("sd")) {
        return;
    }
    s_on_card = true;
    size_t size = sizeof(file_head_t) + MC_MT_NODES_MAX * sizeof(mc_mt_node_t), len = 0;
    uint8_t *buf = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    if (!buf) {
        return;
    }
    file_head_t h;
    if (mc_fs_read_file(NODES_FILE, buf, size, &len) == MC_OK && len >= sizeof(h)) {
        memcpy(&h, buf, sizeof(h));
        if (h.magic == STORE_MAGIC && h.item_size == sizeof(mc_mt_node_t) && h.count <= MC_MT_NODES_MAX &&
            len == sizeof(h) + h.count * sizeof(mc_mt_node_t)) {
            memcpy(s_nodes, buf + sizeof(h), h.count * sizeof(mc_mt_node_t));
            s_n_nodes = h.count;
            for (size_t i = 0; i < s_n_nodes; i++) {
                s_nodes[i].long_name[MC_MT_LONG_MAX - 1] = '\0';
                s_nodes[i].short_name[MC_MT_SHORT_MAX - 1] = '\0';
            }
        } else {
            MC_LOGW(TAG, "stored nodes are of another version, starting empty");
        }
    }
    mc_mem_free(&s_quota, buf);
}

static void save_log(void)
{
    if (!mc_fs_mounted("sd")) {
        s_log_dirty = false;
        return;
    }
    size_t size = sizeof(file_head_t) + s_log_n * sizeof(mc_mt_message_t);
    uint8_t *buf = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    if (!buf) {
        return;
    }
    file_head_t h = {STORE_MAGIC, sizeof(mc_mt_message_t), (uint16_t)s_log_n};
    memcpy(buf, &h, sizeof(h));
    for (size_t i = 0; i < s_log_n; i++) { /* oldest first */
        memcpy(buf + sizeof(h) + i * sizeof(mc_mt_message_t), log_at(s_log_n - 1 - i), sizeof(mc_mt_message_t));
    }
    mc_err_t err = mc_fs_mkdir(DIR);
    if (err == MC_OK) {
        err = mc_fs_write_file(LOG_FILE, buf, size);
    }
    if (err == MC_OK) {
        s_log_dirty = false;
    } else {
        MC_LOGW(TAG, "could not store the messages: %s", mc_err_name(err));
        s_log_changed = now_ms(); /* try again later */
    }
    mc_mem_free(&s_quota, buf);
}

static void load_log(void)
{
    s_log_n = s_log_head = 0;
    s_seq = 0;
    if (!mc_fs_mounted("sd")) {
        return;
    }
    s_on_card = true;
    size_t size = sizeof(file_head_t) + MC_MT_LOG_MAX * sizeof(mc_mt_message_t), len = 0;
    uint8_t *buf = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    if (!buf) {
        return;
    }
    file_head_t h;
    if (mc_fs_read_file(LOG_FILE, buf, size, &len) == MC_OK && len >= sizeof(h)) {
        memcpy(&h, buf, sizeof(h));
        if (h.magic == STORE_MAGIC && h.item_size == sizeof(mc_mt_message_t) && h.count <= MC_MT_LOG_MAX &&
            len == sizeof(h) + h.count * sizeof(mc_mt_message_t)) {
            for (size_t i = 0; i < h.count; i++) {
                s_log_head = s_log_n ? (s_log_head + 1) % MC_MT_LOG_MAX : 0;
                s_log_n++;
                mc_mt_message_t *m = &s_log[s_log_head];
                memcpy(m, buf + sizeof(h) + i * sizeof(mc_mt_message_t), sizeof(*m));
                m->text[MC_MT_TEXT_MAX] = '\0';
                m->peer_name[MC_MT_LONG_MAX - 1] = '\0';
                if (m->state == MC_MT_MSG_SENT) {
                    m->state = MC_MT_MSG_FAILED; /* the retries ended with the restart */
                }
                if (m->seq > s_seq) {
                    s_seq = m->seq;
                }
            }
        } else {
            MC_LOGW(TAG, "stored messages are of another version, starting empty");
        }
    }
    mc_mem_free(&s_quota, buf);
}

/* Reads a stored file of @p item_size records into a new buffer; the count or -1. */
static int read_store(const char *path, size_t item_size, size_t max, uint8_t **out)
{
    size_t size = sizeof(file_head_t) + max * item_size, len = 0;
    uint8_t *buf = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    file_head_t h;
    *out = buf;
    if (!buf || mc_fs_read_file(path, buf, size, &len) != MC_OK || len < sizeof(h)) {
        return -1;
    }
    memcpy(&h, buf, sizeof(h));
    if (h.magic != STORE_MAGIC || h.item_size != item_size || h.count > max || len != sizeof(h) + h.count * item_size) {
        return -1;
    }
    return h.count;
}

/* A card after a start without one: stored nodes and messages join those
 * since then (these win), then all are written back. Under s_mx. */
static void merge_card(void)
{
    uint8_t *buf = NULL;
    int n = read_store(NODES_FILE, sizeof(mc_mt_node_t), MC_MT_NODES_MAX, &buf);
    for (int i = 0; i < n && s_n_nodes < MC_MT_NODES_MAX; i++) {
        mc_mt_node_t node;
        memcpy(&node, buf + sizeof(file_head_t) + (size_t)i * sizeof(node), sizeof(node));
        if (node_index(node.num) < 0) { /* heard longer ago: after the ones heard since the start */
            node.long_name[MC_MT_LONG_MAX - 1] = '\0';
            node.short_name[MC_MT_SHORT_MAX - 1] = '\0';
            s_nodes[s_n_nodes++] = node;
        }
    }
    mc_mem_free(&s_quota, buf);
    n = read_store(LOG_FILE, sizeof(mc_mt_message_t), MC_MT_LOG_MAX, &buf);
    mc_mt_message_t *now = n > 0 ? mc_mem_alloc(&s_quota, MC_MEM_PSRAM, s_log_n * sizeof(*now) + 1) : NULL;
    if (now) {
        size_t have = s_log_n, take = MC_MT_LOG_MAX - have;
        if (take > (size_t)n) {
            take = (size_t)n;
        }
        for (size_t i = 0; i < have; i++) { /* oldest first */
            now[i] = *log_at(have - 1 - i);
        }
        s_log_n = s_log_head = 0;
        for (size_t i = (size_t)n - take; i < (size_t)n; i++) { /* the newest stored ones */
            s_log_head = s_log_n ? (s_log_head + 1) % MC_MT_LOG_MAX : 0;
            s_log_n++;
            mc_mt_message_t *m = &s_log[s_log_head];
            memcpy(m, buf + sizeof(file_head_t) + i * sizeof(*m), sizeof(*m));
            m->text[MC_MT_TEXT_MAX] = '\0';
            m->peer_name[MC_MT_LONG_MAX - 1] = '\0';
            m->seq = ++s_seq; /* the numbers since the start are taken */
            if (m->state == MC_MT_MSG_SENT) {
                m->state = MC_MT_MSG_FAILED;
            }
        }
        for (size_t i = 0; i < have; i++) {
            s_log_head = s_log_n ? (s_log_head + 1) % MC_MT_LOG_MAX : 0;
            s_log_n++;
            s_log[s_log_head] = now[i];
        }
        mc_mem_free(&s_quota, now);
    } else if (n > 0) {
        mc_mem_free(&s_quota, buf);
        return; /* out of memory: try with the next card change */
    }
    mc_mem_free(&s_quota, buf);
    s_on_card = true;
}

void mc_mt_sd_changed(bool present)
{
    if (!present || !s_inited) {
        return; /* without a card nodes and log stay in RAM */
    }
    mc_mutex_lock(&s_mx);
    if (!s_on_card) {
        merge_card();
    }
    s_log_dirty = s_nodes_dirty = true; /* write what came without the card */
    s_log_changed = s_nodes_saved_at = 0;
    mc_mutex_unlock(&s_mx);
}

static void save_channels(void)
{
    uint8_t blob[1 + sizeof(s_ch)];
    blob[0] = s_ch_used;
    memcpy(blob + 1, s_ch, sizeof(s_ch));
    mc_settings_set(OWNER, "channels", blob, sizeof(blob));
}

static void default_prefs(void)
{
    memset(&s_prefs, 0, sizeof(s_prefs));
    snprintf(s_prefs.long_name, sizeof(s_prefs.long_name), "Mosscode %04x", (unsigned)(s_id.num & 0xFFFF));
    snprintf(s_prefs.short_name, sizeof(s_prefs.short_name), "%04x", (unsigned)(s_id.num & 0xFFFF));
    s_prefs.preset = MC_MT_LONG_FAST;
    s_prefs.role = MC_MT_ROLE_CLIENT;
    s_prefs.hop_limit = 3;
    s_prefs.tx_dbm = 22;
    s_prefs.nodeinfo_hours = 3;
    s_prefs.notify_new_nodes = false;
}

static bool prefs_valid(const mc_mt_prefs_t *p)
{
    size_t ln = strnlen(p->long_name, MC_MT_LONG_MAX), sn = strnlen(p->short_name, MC_MT_SHORT_MAX);
    bool preset = false;
    for (size_t i = 0; i < PRESET_N; i++) {
        preset |= PRESETS[i].preset == p->preset;
    }
    return ln > 0 && ln < MC_MT_LONG_MAX && sn > 0 && sn < MC_MT_SHORT_MAX && preset &&
           p->role <= MC_MT_ROLE_CLIENT_MUTE && p->hop_limit >= 1 && p->hop_limit <= 7 && p->tx_dbm >= -9 &&
           p->tx_dbm <= 22 && p->lat_e7 >= -900000000 && p->lat_e7 <= 900000000 && p->lon_e7 >= -1800000000 &&
           p->lon_e7 <= 1800000000;
}

/* A new node: number (not reserved, last byte neither 0 nor 0xFF) and key pair. */
static mc_err_t new_identity(void)
{
    do {
        s_id.num = rand32();
    } while (s_id.num < 4 || s_id.num == MC_MT_BROADCAST || (s_id.num & 0xFF) == 0 || (s_id.num & 0xFF) == 0xFF);
    mc_random(s_id.secret, sizeof(s_id.secret));
    s_id.secret[0] &= 248; /* clamped as Curve25519 keys are stored */
    s_id.secret[31] = (uint8_t)((s_id.secret[31] & 127) | 64);
    mc_err_t err = mc_settings_set(OWNER, "node", &s_id, sizeof(s_id));
    if (err != MC_OK && err != MC_ERR_INVALID_STATE) { /* INVALID_STATE: no settings store (tests) */
        return err;
    }
    MC_LOGI(TAG, "new node !%08x", (unsigned)s_id.num);
    return MC_OK;
}

static mc_err_t load_state(void)
{
    size_t len = sizeof(s_id);
    if (mc_settings_get(OWNER, "node", &s_id, &len) != MC_OK || len != sizeof(s_id) || s_id.num < 4) {
        mc_err_t err = new_identity();
        if (err != MC_OK) {
            return err;
        }
    }
    mc_x25519_public(s_pub, s_id.secret);
    len = sizeof(s_prefs);
    if (mc_settings_get(OWNER, "prefs", &s_prefs, &len) != MC_OK || len != sizeof(s_prefs) || !prefs_valid(&s_prefs)) {
        default_prefs();
    }
    uint8_t blob[1 + sizeof(s_ch)];
    len = sizeof(blob);
    if (mc_settings_get(OWNER, "channels", blob, &len) == MC_OK && len == sizeof(blob) && (blob[0] & 1)) {
        s_ch_used = blob[0] & ((1u << MC_MT_CHANNELS) - 1);
        memcpy(s_ch, blob + 1, sizeof(s_ch));
        for (int i = 0; i < MC_MT_CHANNELS; i++) {
            s_ch[i].name[MC_MT_CHANNEL_NAME_MAX - 1] = '\0';
            if (s_ch[i].psk_len > 32) {
                s_ch[i].psk_len = 0;
            }
        }
    } else {
        default_channels();
    }
    channel_keys();
    load_nodes();
    load_log();
    return MC_OK;
}

/* ---- sending ----------------------------------------------------------------------------------- */

/* Contention delay of an own packet: a random number of slots (window by
 * channel use; we do not measure it and take the smallest). */
static uint32_t own_delay(void)
{
    return rand_below(1u << CW_MIN) * s_slot_ms;
}

/* Delay before passing a packet on, as the firmware for clients: after the
 * routers' window, and weaker signals (farther nodes) first. */
static uint32_t relay_delay(float snr)
{
    float s = snr < -20 ? -20 : snr > 10 ? 10 : snr;
    int cw = CW_MIN + (int)((s + 20) * (CW_MAX - CW_MIN) / 30);
    return (2u * CW_MAX + rand_below(1u << cw)) * s_slot_ms;
}

static txq_t *txq_add(const uint8_t *data, size_t len, uint32_t delay, bool relay, uint32_t from, uint32_t id)
{
    for (int i = 0; i < TXQ; i++) {
        if (!s_txq[i].used) {
            txq_t *t = &s_txq[i];
            t->used = true;
            t->relay = relay;
            t->len = (uint8_t)len;
            memcpy(t->data, data, len);
            t->due = now_ms() + delay;
            t->from = from;
            t->id = id;
            return t;
        }
    }
    return NULL;
}

static void txq_cancel_relay(uint32_t from, uint32_t id)
{
    for (int i = 0; i < TXQ; i++) {
        if (s_txq[i].used && s_txq[i].relay && s_txq[i].from == from && s_txq[i].id == id) {
            s_txq[i].used = false;
        }
    }
}

/* An own packet that needs no further sending (acknowledged): drop a queued retry. */
static void txq_cancel_own(uint32_t id)
{
    for (int i = 0; i < TXQ; i++) {
        if (s_txq[i].used && !s_txq[i].relay && s_txq[i].from == s_id.num && s_txq[i].id == id) {
            s_txq[i].used = false;
        }
    }
}

static uint32_t new_packet_id(void)
{
    uint32_t id;
    do {
        id = rand32();
    } while (id == 0);
    return id;
}

typedef struct {
    uint32_t to;
    uint8_t slot;     /* channel slot (when not PKI) */
    bool pki;
    bool want_ack;    /* wait for an acknowledgement and send again (broadcasts: someone passing it on) */
    bool hop_set;     /* hop_limit below, else the setting */
    uint8_t hop_limit;
    uint32_t seq;     /* message in the log that waits for the acknowledgement */
} send_opts_t;

/* Unicasts go with the node keys, except these (firmware Router::perhapsEncode). */
static bool uses_pki(uint32_t to, uint32_t port)
{
    return to != MC_MT_BROADCAST && port != MT_PORT_TRACEROUTE && port != MT_PORT_NODEINFO &&
           port != MT_PORT_ROUTING && port != MT_PORT_POSITION;
}

/* Encodes, encrypts and queues a packet; *id_out gets its id. */
static mc_err_t send_data(const send_opts_t *o, const mt_data_t *d, uint32_t *id_out)
{
    uint8_t plain[MT_MAX_PAYLOAD], pkt[MT_MAX_PACKET];
    mt_data_t dd = *d;
    dd.has_bitfield = true; /* the firmware always sends it (OK_TO_MQTT off) */
    size_t n = mt_data_encode(&dd, plain, o->pki ? MT_MAX_PAYLOAD - MT_PKI_OVERHEAD : MT_MAX_PAYLOAD);
    if (!n) {
        return MC_ERR_INVALID_ARG; /* too long */
    }
    uint8_t hop = o->hop_set ? o->hop_limit : s_prefs.hop_limit;
    bool broadcast = o->to == MC_MT_BROADCAST;
    mt_header_t h = {
        .to = o->to,
        .from = s_id.num,
        .id = new_packet_id(),
        /* never want_ack on a broadcast over the air: there someone passing it on is the acknowledgement */
        .flags = (uint8_t)((hop & MT_FLAG_HOP_LIMIT) | (o->want_ack && !broadcast ? MT_FLAG_WANT_ACK : 0) |
                           ((hop & 7) << MT_FLAG_HOP_START_SHIFT)),
        .channel = 0,
        .next_hop = 0,
        .relay_node = (uint8_t)(s_id.num & 0xFF),
    };
    size_t len;
    if (o->pki) {
        mc_mt_node_t *node = node_find_ptr(o->to);
        uint8_t key[32];
        if (!node || !node->has_key || !mt_pki_shared(s_id.secret, node->pub, key)) {
            return MC_ERR_NOT_FOUND;
        }
        mt_pki_encrypt(key, h.from, h.id, rand32(), plain, n, pkt + MT_HEADER_LEN);
        memset(key, 0, sizeof(key));
        len = MT_HEADER_LEN + n + MT_PKI_OVERHEAD;
    } else {
        const chan_key_t *k = &s_ck[o->slot];
        if (o->slot >= MC_MT_CHANNELS || k->key_len < 0) {
            return MC_ERR_NOT_FOUND;
        }
        h.channel = k->hash;
        mt_channel_crypt(k->key, (size_t)k->key_len, h.from, h.id, plain, pkt + MT_HEADER_LEN, n);
        len = MT_HEADER_LEN + n;
    }
    mt_header_put(&h, pkt);
    if (o->want_ack) {
        pending_t *p = NULL;
        for (int i = 0; i < PENDING && !p; i++) {
            p = s_pend[i].used ? NULL : &s_pend[i];
        }
        if (!p) {
            return MC_ERR_FULL;
        }
        *p = (pending_t){.used = true, .broadcast = broadcast, .tries = 0, .len = (uint8_t)len,
                         .id = h.id, .to = o->to, .seq = o->seq, .next = 0};
        memcpy(p->data, pkt, len);
        /* sent from the queue by the retry logic */
        if (!txq_add(pkt, len, own_delay(), false, h.from, h.id)) {
            p->used = false;
            return MC_ERR_FULL;
        }
        p->tries = 1;
        p->next = -1; /* set when it is out */
    } else if (!txq_add(pkt, len, own_delay(), false, h.from, h.id)) {
        return MC_ERR_FULL;
    }
    remember(h.from, h.id);
    if (id_out) {
        *id_out = h.id;
    }
    return MC_OK;
}

/* Time to wait for an acknowledgement (firmware getRetransmissionMsec). */
static uint32_t ack_wait_ms(size_t len)
{
    mc_radio_config_t c;
    radio_config(&c);
    uint32_t air = mc_radio_airtime_ms_for(&c, (int)len);
    return 2u * air + ((1u << CW_MIN) + 2u * CW_MAX + (1u << ((CW_MAX + CW_MIN) / 2))) * s_slot_ms + PROCESSING_MS;
}

/* Hops for an answer (firmware getHopLimitForResponse). */
static uint8_t response_hops(const mt_header_t *h)
{
    if (mt_hop_start(h) && mt_hop_limit(h) <= mt_hop_start(h)) {
        uint8_t used = (uint8_t)(mt_hop_start(h) - mt_hop_limit(h));
        if (used > s_prefs.hop_limit) {
            return used;
        }
        if (used + 2 < s_prefs.hop_limit) {
            return (uint8_t)(used + 2);
        }
    } else if (mt_hop_start(h) == 0 && (h->flags & MT_FLAG_HOP_LIMIT) == 0) {
        return 0; /* they wanted no hops */
    }
    return s_prefs.hop_limit;
}

static void own_user(mt_user_t *u)
{
    memset(u, 0, sizeof(*u));
    id_text(s_id.num, u->id);
    snprintf(u->long_name, sizeof(u->long_name), "%s", s_prefs.long_name);
    snprintf(u->short_name, sizeof(u->short_name), "%s", s_prefs.short_name);
    u->hw_model = MT_HW_PRIVATE;
    u->role = s_prefs.role;
    u->has_key = true;
    memcpy(u->pub, s_pub, 32);
}

/* An answer goes back the way the question came (header @p q), NULL: not an answer. */
static void reply_opts(send_opts_t *o, mt_data_t *d, const mt_header_t *q)
{
    if (q) {
        d->request_id = q->id;
        o->hop_set = true;
        o->hop_limit = response_hops(q);
    }
}

static mc_err_t send_nodeinfo(uint32_t to, bool want_response, uint8_t slot, const mt_header_t *q)
{
    mt_user_t u;
    own_user(&u);
    uint8_t buf[120];
    size_t n = mt_user_encode(&u, buf, sizeof(buf));
    mt_data_t d = {.portnum = MT_PORT_NODEINFO, .payload = buf, .payload_len = n, .want_response = want_response};
    send_opts_t o = {.to = to, .slot = slot};
    reply_opts(&o, &d, q);
    return send_data(&o, &d, NULL);
}

static bool have_position(void)
{
    return s_prefs.share_position && (s_prefs.lat_e7 || s_prefs.lon_e7);
}

static mc_err_t send_position(uint32_t to, bool want_response, uint8_t slot, const mt_header_t *q)
{
    mt_position_t p = {0};
    if (have_position()) {
        p.has_lat = p.has_lon = true;
        p.lat_e7 = s_prefs.lat_e7;
        p.lon_e7 = s_prefs.lon_e7;
        p.has_alt = s_prefs.alt_m != 0;
        p.alt_m = s_prefs.alt_m;
        p.precision_bits = 32;
        uint32_t e;
        if (mc_clock_epoch(&e) == MC_OK) {
            p.time = e;
        }
    }
    uint8_t buf[60];
    size_t n = mt_position_encode(&p, buf, sizeof(buf));
    mt_data_t d = {.portnum = MT_PORT_POSITION, .payload = buf, .payload_len = n, .want_response = want_response};
    send_opts_t o = {.to = to, .slot = slot};
    reply_opts(&o, &d, q);
    return send_data(&o, &d, NULL);
}

static mc_err_t send_telemetry(uint32_t to, uint8_t slot, const mt_header_t *q)
{
    mt_telemetry_t t = {0};
    t.battery_level = s_cfg.battery_percent ? s_cfg.battery_percent() : 0;
    t.voltage = s_cfg.battery_mv ? s_cfg.battery_mv() / 1000.0f : 0;
    t.air_util_tx = (float)air_hour() * 100.0f / (3600.0f * 1000.0f);
    t.uptime_seconds = (uint32_t)((now_ms() - s_started_at) / 1000);
    uint32_t e;
    if (mc_clock_epoch(&e) == MC_OK) {
        t.time = e;
    }
    uint8_t buf[64];
    size_t n = mt_telemetry_encode(&t, buf, sizeof(buf));
    mt_data_t d = {.portnum = MT_PORT_TELEMETRY, .payload = buf, .payload_len = n};
    send_opts_t o = {.to = to, .slot = slot, .pki = uses_pki(to, MT_PORT_TELEMETRY)};
    reply_opts(&o, &d, q);
    return send_data(&o, &d, NULL);
}

/* Acknowledgement (or refusal) of a packet that wanted one: always over the
 * channel, never with the node keys; @p zero_hop for an answer heard directly. */
static void send_ack(const mt_header_t *h, uint8_t slot, uint32_t error, bool zero_hop)
{
    mt_routing_t r = {.kind = 0, .error = error};
    uint8_t buf[16];
    size_t n = mt_routing_encode(&r, buf, sizeof(buf));
    mt_data_t d = {.portnum = MT_PORT_ROUTING, .payload = buf, .payload_len = n};
    send_opts_t o = {.to = h->from, .slot = slot};
    reply_opts(&o, &d, h);
    if (zero_hop) {
        o.hop_limit = 0;
    }
    send_data(&o, &d, NULL);
}

static void announce(void)
{
    send_nodeinfo(MC_MT_BROADCAST, false, 0, NULL);
    if (have_position()) {
        send_position(MC_MT_BROADCAST, false, 0, NULL);
    }
    if (s_cfg.battery_percent) {
        send_telemetry(MC_MT_BROADCAST, 0, NULL);
        s_last_telemetry = now_ms();
    }
    s_last_announce = now_ms();
    s_announce_due = false;
}

/* ---- receiving ---------------------------------------------------------------------------------- */

static bool contains_ci(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (!n) {
        return false;
    }
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && ((hay[i] | 0x20) == (needle[i] | 0x20))) {
            i++;
        }
        if (i == n) {
            return true;
        }
    }
    return false;
}

static bool wants_notification(const mc_mt_message_t *m, const mc_mt_node_t *from)
{
    if (!s_owner[0] || m->state != MC_MT_MSG_IN) {
        return false;
    }
    if (m->channel == MC_MT_DIRECT) {
        return !(from && (from->flags & MC_MT_NF_MUTED));
    }
    if (m->channel >= MC_MT_CHANNELS) {
        return false;
    }
    switch (s_ch[m->channel].notify) {
    case MC_MT_NOTIFY_ALL: return true;
    case MC_MT_NOTIFY_MENTIONS: return (m->flags & MC_MT_MSGF_MENTION) != 0;
    default: return false;
    }
}

/* Copies a text payload as valid UTF-8 without control characters. */
static void copy_text(char *out, const uint8_t *in, size_t len)
{
    size_t o = 0;
    for (size_t i = 0; i < len && o < MC_MT_TEXT_MAX;) {
        uint8_t c = in[i];
        size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        bool ok = n > 0 && i + n <= len && o + n <= MC_MT_TEXT_MAX;
        for (size_t k = 1; ok && k < n; k++) {
            ok = (in[i + k] & 0xC0) == 0x80;
        }
        if (!ok) {
            if (n == 0 || i + n > len || o + n > MC_MT_TEXT_MAX) {
                i++;
                continue;
            }
            i++;
            continue;
        }
        if (n == 1 && c < 0x20) {
            out[o++] = c == '\n' ? '\n' : ' ';
        } else {
            memcpy(out + o, in + i, n);
            o += n;
        }
        i += n;
    }
    out[o] = '\0';
}

static void on_text(const mt_header_t *h, uint8_t slot, bool pki, const mt_data_t *d, mc_mt_node_t *from,
                    uint8_t hops, float snr, float rssi)
{
    bool direct = h->to == s_id.num;
    if (!direct && h->to != MC_MT_BROADCAST) {
        return; /* someone else's */
    }
    if (from && (from->flags & MC_MT_NF_IGNORED)) {
        return;
    }
    mc_mt_message_t *m = log_add();
    m->id = h->id;
    m->channel = direct ? MC_MT_DIRECT : slot;
    m->peer = h->from;
    snprintf(m->peer_name, sizeof(m->peer_name), "%s", from ? from->long_name : "?");
    m->state = MC_MT_MSG_IN;
    m->hops = hops;
    m->snr_x4 = (int8_t)(snr * 4);
    m->rssi = (int16_t)rssi;
    m->flags = MC_MT_MSGF_UNREAD | (pki ? MC_MT_MSGF_PKI : 0);
    copy_text(m->text, d->payload, d->payload_len);
    char at[MC_MT_SHORT_MAX + 2];
    snprintf(at, sizeof(at), "@%s", s_prefs.short_name);
    if (contains_ci(m->text, at) || contains_ci(m->text, s_prefs.long_name)) {
        m->flags |= MC_MT_MSGF_MENTION;
    }
    if (wants_notification(m, from)) {
        char text[MC_MT_LONG_MAX + MC_MT_TEXT_MAX + 4];
        snprintf(text, sizeof(text), "%s: %s", from ? from->short_name : "?", m->text);
        mc_notify_post(s_owner, text);
    }
    log_changed(m);
}

/* An answer to one of our packets (a Routing acknowledgement or refusal, or
 * any reply with its id) ends its retries. */
static void on_answer(const mt_header_t *h, uint8_t slot, const mt_data_t *d)
{
    if (!d->request_id || h->to != s_id.num) {
        return;
    }
    mt_routing_t r = {0};
    if (d->portnum == MT_PORT_ROUTING && (!mt_routing_decode(d->payload, d->payload_len, &r) || r.kind != 0)) {
        return;
    }
    if (r.error == MT_ERR_PKI_UNKNOWN_PUBKEY) {
        send_nodeinfo(h->from, false, slot, NULL); /* they lack our key */
    }
    for (int i = 0; i < PENDING; i++) {
        pending_t *p = &s_pend[i];
        if (!p->used || p->id != d->request_id) {
            continue;
        }
        bool ok = r.error == MT_ERR_NONE;
        if (ok && !p->broadcast && h->from != p->to) {
            continue; /* someone else's acknowledgement: not delivered yet */
        }
        mc_mt_message_t *m = p->seq ? log_by_seq(p->seq) : NULL;
        if (m) {
            m->state = ok ? (p->broadcast ? MC_MT_MSG_HEARD : MC_MT_MSG_DELIVERED) : MC_MT_MSG_FAILED;
            m->error = (uint8_t)r.error;
            log_changed(m);
        }
        p->used = false;
        txq_cancel_own(p->id);
    }
}

/* Unknown hops (relays that did not add themselves) as broadcast numbers, as the firmware. */
static void unknown_hops(const mt_header_t *h, uint32_t *route, uint8_t *n, int8_t *snr, uint8_t *n_snr)
{
    if (mt_hop_start(h) && mt_hop_limit(h) <= mt_hop_start(h)) {
        int diff = (mt_hop_start(h) - mt_hop_limit(h)) - *n;
        for (int i = 0; i < diff && *n < MT_ROUTE_MAX; i++) {
            route[(*n)++] = MC_MT_BROADCAST;
        }
    }
    while (*n_snr < *n && *n_snr < MT_ROUTE_MAX + 1) {
        snr[(*n_snr)++] = MT_SNR_UNKNOWN;
    }
}

static void add_snr(int8_t *list, uint8_t *n, float snr)
{
    if (*n < MT_ROUTE_MAX + 1) {
        list[(*n)++] = (int8_t)(snr * 4);
    }
}

static void on_traceroute(const mt_header_t *h, uint8_t slot, const mt_data_t *d, float snr)
{
    mt_route_t r;
    if (h->to != s_id.num || !mt_route_decode(d->payload, d->payload_len, &r)) {
        return;
    }
    if (d->request_id == 0) {
        /* a request to us: answer with the route there and our SNR */
        unknown_hops(h, r.route, &r.n_route, r.snr_towards, &r.n_snr_towards);
        add_snr(r.snr_towards, &r.n_snr_towards, snr);
        uint8_t buf[120];
        size_t n = mt_route_encode(&r, buf, sizeof(buf));
        mt_data_t a = {.portnum = MT_PORT_TRACEROUTE, .payload = buf, .payload_len = n};
        send_opts_t o = {.to = h->from, .slot = slot, .want_ack = (h->flags & MT_FLAG_WANT_ACK) != 0};
        reply_opts(&o, &a, h);
        send_data(&o, &a, NULL);
    } else if (d->request_id == s_trace_id && s_trace.state == MC_MT_TRACE_WAITING) {
        unknown_hops(h, r.route_back, &r.n_back, r.snr_back, &r.n_snr_back);
        add_snr(r.snr_back, &r.n_snr_back, snr);
        s_trace.state = MC_MT_TRACE_DONE;
        s_trace.rtt_ms = (uint32_t)(now_ms() - s_trace_at);
        s_trace.n_towards = r.n_route < MC_MT_ROUTE_MAX ? r.n_route : MC_MT_ROUTE_MAX;
        s_trace.n_back = r.n_back < MC_MT_ROUTE_MAX ? r.n_back : MC_MT_ROUTE_MAX;
        memcpy(s_trace.towards, r.route, s_trace.n_towards * sizeof(uint32_t));
        memcpy(s_trace.back, r.route_back, s_trace.n_back * sizeof(uint32_t));
        for (int i = 0; i <= MC_MT_ROUTE_MAX; i++) {
            s_trace.snr_towards[i] = i < r.n_snr_towards ? r.snr_towards[i] : MT_SNR_UNKNOWN;
            s_trace.snr_back[i] = i < r.n_snr_back ? r.snr_back[i] : MT_SNR_UNKNOWN;
        }
    }
}

/* A traceroute passing through: add ourselves before passing it on (re-encrypted). */
static size_t trace_relay(uint8_t *pkt, size_t len, const mt_header_t *h, uint8_t slot, const mt_data_t *d,
                          float snr)
{
    mt_route_t r;
    if (!mt_route_decode(d->payload, d->payload_len, &r)) {
        return len;
    }
    if (d->request_id == 0) {
        unknown_hops(h, r.route, &r.n_route, r.snr_towards, &r.n_snr_towards);
        if (r.n_route < MT_ROUTE_MAX) {
            r.route[r.n_route++] = s_id.num;
        }
        add_snr(r.snr_towards, &r.n_snr_towards, snr);
    } else {
        unknown_hops(h, r.route_back, &r.n_back, r.snr_back, &r.n_snr_back);
        if (r.n_back < MT_ROUTE_MAX) {
            r.route_back[r.n_back++] = s_id.num;
        }
        add_snr(r.snr_back, &r.n_snr_back, snr);
    }
    uint8_t rb[120], plain[MT_MAX_PAYLOAD];
    mt_data_t nd = *d;
    nd.payload = rb;
    nd.payload_len = mt_route_encode(&r, rb, sizeof(rb));
    size_t n = mt_data_encode(&nd, plain, sizeof(plain));
    const chan_key_t *k = &s_ck[slot];
    if (!n || !nd.payload_len || k->key_len < 0) {
        return len;
    }
    mt_channel_crypt(k->key, (size_t)k->key_len, h->from, h->id, plain, pkt + MT_HEADER_LEN, n);
    return MT_HEADER_LEN + n;
}

static void on_nodeinfo(const mt_header_t *h, uint8_t slot, const mt_data_t *d, mc_mt_node_t *n, bool added)
{
    mt_user_t u;
    if (!n || !mt_user_decode(d->payload, d->payload_len, &u)) {
        return;
    }
    if (u.long_name[0]) {
        snprintf(n->long_name, sizeof(n->long_name), "%s", u.long_name);
    }
    if (u.short_name[0]) {
        snprintf(n->short_name, sizeof(n->short_name), "%s", u.short_name);
    }
    n->hw_model = (uint16_t)u.hw_model;
    n->role = (uint8_t)u.role;
    if (u.has_key) {
        if (!n->has_key) {
            n->has_key = true;
            memcpy(n->pub, u.pub, 32);
        } else if (memcmp(n->pub, u.pub, 32) != 0) {
            MC_LOGW(TAG, "!%08x announces another key; keeping the known one", (unsigned)n->num);
        }
    }
    s_nodes_dirty = true;
    if (added && s_prefs.notify_new_nodes) {
        notify_text(T_NEW_NODE, n->long_name);
    }
    int idx = node_index(n->num);
    if (d->want_response && h->to == s_id.num && idx >= 0 &&
        (!s_info_sent[idx] || now_ms() - s_info_sent[idx] > INFO_REPLY_GAP_MS)) {
        s_info_sent[idx] = now_ms();
        send_nodeinfo(h->from, false, slot, h);
    }
}

static void on_position(const mt_header_t *h, uint8_t slot, const mt_data_t *d, mc_mt_node_t *n)
{
    mt_position_t p;
    if (!n || !mt_position_decode(d->payload, d->payload_len, &p)) {
        return;
    }
    if (p.has_lat && p.has_lon && (p.lat_e7 || p.lon_e7)) {
        n->has_pos = true;
        n->lat_e7 = p.lat_e7;
        n->lon_e7 = p.lon_e7;
        n->alt_m = p.has_alt ? p.alt_m : 0;
        n->pos_time = p.time;
        s_nodes_dirty = true;
    }
    if (d->want_response && h->to == s_id.num && have_position()) {
        send_position(h->from, false, slot, h);
    }
}

static void on_telemetry(const mt_header_t *h, uint8_t slot, const mt_data_t *d, mc_mt_node_t *n)
{
    mt_telemetry_t t;
    if (!n || !mt_telemetry_decode(d->payload, d->payload_len, &t)) {
        return;
    }
    if (t.has_device) {
        n->battery = (uint8_t)(t.battery_level > 101 ? 101 : t.battery_level);
        n->voltage_mv = t.voltage > 0 && t.voltage < 60 ? (uint16_t)(t.voltage * 1000.0f + 0.5f) : 0;
        n->uptime_s = t.uptime_seconds;
        n->chan_util = (uint8_t)(t.channel_utilization > 100 ? 100 : t.channel_utilization < 0 ? 0 : t.channel_utilization);
        n->air_util_tx = (uint8_t)(t.air_util_tx > 100 ? 100 : t.air_util_tx < 0 ? 0 : t.air_util_tx);
        s_nodes_dirty = true;
    }
    if (d->want_response && h->to == s_id.num) {
        send_telemetry(h->from, slot, h);
    }
}

/* Tries the channels whose hash matches; true and the slot if one decodes. */
static bool decrypt_channel(const mt_header_t *h, const uint8_t *in, size_t len, uint8_t *plain, uint8_t *slot,
                            mt_data_t *d)
{
    for (uint8_t i = 0; i < MC_MT_CHANNELS; i++) {
        const chan_key_t *k = &s_ck[i];
        if (k->key_len < 0 || k->hash != h->channel) {
            continue;
        }
        mt_channel_crypt(k->key, (size_t)k->key_len, h->from, h->id, in, plain, len);
        if (mt_data_decode(plain, len, d)) {
            *slot = i;
            return true;
        }
    }
    return false;
}

static void handle_rx(uint8_t *pkt, size_t len, float rssi, float snr)
{
    if (len < MT_HEADER_LEN) {
        return;
    }
    mt_header_t h;
    mt_header_get(pkt, &h);
    if (h.from == s_id.num) {
        /* our own packet passed on by someone: for a channel message that is the acknowledgement */
        for (int i = 0; i < PENDING; i++) {
            pending_t *p = &s_pend[i];
            if (p->used && p->id == h.id && p->broadcast) {
                mc_mt_message_t *m = p->seq ? log_by_seq(p->seq) : NULL;
                if (m && m->state == MC_MT_MSG_SENT) {
                    m->state = MC_MT_MSG_HEARD;
                    log_changed(m);
                }
                p->used = false;
                txq_cancel_own(p->id);
            }
        }
        return;
    }
    if (h.from == 0 || h.from == MC_MT_BROADCAST || h.id == 0) {
        return; /* the firmware neither counts nor relays packets without an id */
    }
    if (seen_before(h.from, h.id)) {
        txq_cancel_relay(h.from, h.id); /* someone else passed it on already */
        return;
    }
    remember(h.from, h.id);

    const uint8_t *body = pkt + MT_HEADER_LEN;
    size_t blen = len - MT_HEADER_LEN;
    uint8_t plain[MT_MAX_PAYLOAD];
    mt_data_t d;
    uint8_t slot = 0;
    bool pki = false, decoded = false;
    mc_mt_node_t *from = node_find_ptr(h.from);
    if (h.to == s_id.num && h.channel == 0 && blen > MT_PKI_OVERHEAD && from && from->has_key) {
        uint8_t key[32];
        if (mt_pki_shared(s_id.secret, from->pub, key) &&
            mt_pki_decrypt(key, h.from, h.id, body, blen, plain) == MC_OK &&
            mt_data_decode(plain, blen - MT_PKI_OVERHEAD, &d)) {
            decoded = pki = true;
        }
        memset(key, 0, sizeof(key));
    }
    if (!decoded) {
        decoded = decrypt_channel(&h, body, blen, plain, &slot, &d);
    }
    uint8_t hops = mt_hop_start(&h) && mt_hop_limit(&h) <= mt_hop_start(&h)
                       ? (uint8_t)(mt_hop_start(&h) - mt_hop_limit(&h)) : 0xFF;
    bool added = false;
    if (decoded) {
        from = node_get(h.from, &added);
        if (from) {
            from->heard = now_s();
            from->snr_x4 = (int8_t)(snr * 4);
            from->rssi = (int16_t)rssi;
            from->hops = hops;
        }
        switch (d.portnum) {
        case MT_PORT_TEXT: on_text(&h, slot, pki, &d, from, hops, snr, rssi); break;
        case MT_PORT_NODEINFO: on_nodeinfo(&h, slot, &d, from, added); break;
        case MT_PORT_POSITION: on_position(&h, slot, &d, from); break;
        case MT_PORT_TELEMETRY: on_telemetry(&h, slot, &d, from); break;
        case MT_PORT_ROUTING: break;
        case MT_PORT_TRACEROUTE: on_traceroute(&h, slot, &d, snr); break;
        default: break;
        }
        on_answer(&h, slot, &d);
        if (added && d.portnum != MT_PORT_NODEINFO && from &&
            !(d.portnum == MT_PORT_TELEMETRY && d.request_id)) {
            /* a node we do not know yet: tell it who we are and ask the same */
            s_info_sent[0] = now_ms();
            send_nodeinfo(h.from, true, pki ? 0 : slot, NULL);
        }
        if (h.to == s_id.num && (h.flags & MT_FLAG_WANT_ACK)) {
            if (!d.request_id && !d.reply_id) {
                send_ack(&h, pki ? 0 : slot, MT_ERR_NONE, false);
            } else if (hops == 0) {
                send_ack(&h, pki ? 0 : slot, MT_ERR_NONE, true); /* an answer heard directly */
            }
        }
    } else if (h.to == s_id.num && (h.flags & MT_FLAG_WANT_ACK)) {
        /* to us, but we cannot read it: a key we do not have (theirs, or the channel's) */
        bool pki_try = h.channel == 0 && (!from || !from->has_key);
        send_ack(&h, 0, pki_try ? MT_ERR_PKI_UNKNOWN_PUBKEY : MT_ERR_NO_CHANNEL, false);
    }

    /* pass it on (managed flooding): not ours, hops left, and not meant for another relay */
    if (s_prefs.role == MC_MT_ROLE_CLIENT && h.to != s_id.num && mt_hop_limit(&h) > 0 &&
        (h.next_hop == 0 || h.next_hop == (uint8_t)(s_id.num & 0xFF)) && air_hour() < duty_limit_ms() * 9 / 10) {
        uint8_t out[MT_MAX_PACKET];
        size_t olen = len;
        memcpy(out, pkt, len);
        if (decoded && !pki && d.portnum == MT_PORT_TRACEROUTE) {
            olen = trace_relay(out, len, &h, slot, &d, snr);
        }
        mt_header_t r = h;
        r.flags = (uint8_t)((h.flags & ~MT_FLAG_HOP_LIMIT) | (mt_hop_limit(&h) - 1));
        r.relay_node = (uint8_t)(s_id.num & 0xFF);
        mt_header_put(&r, out);
        if (txq_add(out, olen, relay_delay(snr), true, h.from, h.id)) {
            s_relayed++;
        }
    }
}

/* ---- the task ---------------------------------------------------------------------------------- */

static void retries(void)
{
    int64_t t = now_ms();
    for (int i = 0; i < PENDING; i++) {
        pending_t *p = &s_pend[i];
        if (!p->used || p->next < 0 || t < p->next) {
            continue;
        }
        int max = ATTEMPTS;
        mc_mt_message_t *m = p->seq ? log_by_seq(p->seq) : NULL;
        if (p->tries >= max) {
            if (m && m->state == MC_MT_MSG_SENT) {
                /* a channel message nobody passed on is just "sent"; a direct one failed */
                m->state = p->broadcast ? MC_MT_MSG_SENT : MC_MT_MSG_FAILED;
                m->error = p->broadcast ? 0 : MT_ERR_MAX_RETRANSMIT;
                if (!p->broadcast) {
                    log_changed(m);
                }
            }
            p->used = false;
            continue;
        }
        if (txq_add(p->data, p->len, own_delay(), false, s_id.num, p->id)) {
            p->tries++;
            p->next = -1;
            if (m) {
                m->attempt = p->tries;
                log_changed(m);
            }
        }
    }
}

/* Sends the next due packet if the air is free. */
static void transmit(void)
{
    if (!mc_radio_send_done() || mc_radio_receiving()) {
        return;
    }
    int64_t t = now_ms();
    txq_t *best = NULL;
    for (int i = 0; i < TXQ; i++) {
        if (s_txq[i].used && s_txq[i].due <= t && (!best || s_txq[i].due < best->due)) {
            best = &s_txq[i];
        }
    }
    if (!best) {
        return;
    }
    mc_radio_config_t c;
    radio_config(&c);
    uint32_t air = mc_radio_airtime_ms_for(&c, best->len);
    if (air_hour() + air > duty_limit_ms()) {
        if (best->relay) {
            best->used = false; /* over the duty cycle: no relaying */
        } else {
            best->due = t + 5000; /* wait for air time */
        }
        return;
    }
    mc_err_t err = mc_radio_send(best->data, best->len);
    if (err != MC_OK) {
        best->due = t + 500;
        return;
    }
    s_air_ms[s_air_minute % 60] += air;
    for (int i = 0; i < PENDING; i++) {
        pending_t *p = &s_pend[i];
        if (p->used && p->next < 0 && p->id == best->id && best->from == s_id.num) {
            p->next = t + air + ack_wait_ms(best->len);
        }
    }
    best->used = false;
}

static void periodic(void)
{
    int64_t t = now_ms();
    if (s_announce_due && t >= s_announce_at) {
        announce();
    }
    if (s_prefs.nodeinfo_hours && t - s_last_announce >= (int64_t)s_prefs.nodeinfo_hours * 3600 * 1000) {
        announce();
    }
    if (s_cfg.battery_percent && t - s_last_telemetry >= TELEMETRY_EVERY_MS) {
        s_last_telemetry = t;
        if (t - s_started_at > START_ANNOUNCE_MS) {
            send_telemetry(MC_MT_BROADCAST, 0, NULL);
        }
    }
    if (s_trace.state == MC_MT_TRACE_WAITING && t - s_trace_at > TRACE_TIMEOUT_MS) {
        s_trace.state = MC_MT_TRACE_NO_ANSWER;
    }
    if (s_log_dirty && t - s_log_changed >= LOG_SAVE_IDLE_MS) {
        save_log();
    }
    if (s_nodes_dirty && t - s_nodes_saved_at >= NODES_SAVE_MS) {
        save_nodes();
    }
}

static void mt_task(void *arg)
{
    (void)arg;
    uint8_t buf[MC_RADIO_MAX_PACKET];
    for (;;) {
        mc_mutex_lock(&s_mx);
        if (s_stop) {
            break;
        }
        int n;
        while ((n = mc_radio_recv(buf, sizeof(buf))) > 0) {
            mc_radio_stats_t st;
            mc_radio_get_stats(&st);
            handle_rx(buf, (size_t)n, st.last_rssi, st.last_snr);
        }
        retries();
        transmit();
        periodic();
        mc_mutex_unlock(&s_mx);
        mc_tasks_sleep_ms(LOOP_MS);
    }
    /* stopped (lock held): keep what is not stored yet */
    if (s_log_dirty) {
        save_log();
    }
    if (s_nodes_dirty) {
        save_nodes();
    }
    s_running = false;
    mc_mutex_unlock(&s_mx);
}

static mc_err_t start(void)
{
    mc_err_t err = apply_radio();
    if (err != MC_OK) {
        return err;
    }
    memset(s_txq, 0, TXQ * sizeof(*s_txq));
    memset(s_pend, 0, PENDING * sizeof(*s_pend));
    memset(s_seen, 0, sizeof(s_seen));
    memset(&s_trace, 0, sizeof(s_trace));
    s_started_at = s_last_announce = s_last_telemetry = now_ms();
    s_announce_due = true;
    s_announce_at = s_started_at + START_ANNOUNCE_MS;
    s_stop = false;
    s_running = true;
    mc_task_params_t p = {"os", "mtastic", mt_task, NULL, 8192, 5};
    err = mc_tasks_start(&p);
    if (err != MC_OK) {
        s_running = false;
        mc_radio_use(NULL);
        return err;
    }
    MC_LOGI(TAG, "node !%08x on %s", (unsigned)s_id.num, preset_of(s_prefs.preset)->name);
    return MC_OK;
}

/* ---- API --------------------------------------------------------------------------------------- */

mc_err_t mc_mt_init(const mc_mt_config_t *cfg)
{
    if (s_inited) {
        return MC_ERR_INVALID_STATE;
    }
    if (!mc_radio_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mem_quota_init(&s_quota, OWNER, 0, 256 * 1024);
    s_nodes = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, MC_MT_NODES_MAX * sizeof(*s_nodes));
    s_info_sent = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, MC_MT_NODES_MAX * sizeof(*s_info_sent));
    s_log = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, MC_MT_LOG_MAX * sizeof(*s_log));
    s_txq = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, TXQ * sizeof(*s_txq));
    s_pend = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, PENDING * sizeof(*s_pend));
    if (!s_nodes || !s_info_sent || !s_log || !s_txq || !s_pend) {
        mc_mem_free(&s_quota, s_nodes);
        mc_mem_free(&s_quota, s_info_sent);
        mc_mem_free(&s_quota, s_log);
        mc_mem_free(&s_quota, s_txq);
        mc_mem_free(&s_quota, s_pend);
        s_nodes = NULL;
        s_info_sent = NULL;
        s_log = NULL;
        s_txq = NULL;
        s_pend = NULL;
        return MC_ERR_NO_MEM;
    }
    memset(s_info_sent, 0, MC_MT_NODES_MAX * sizeof(*s_info_sent));
    mc_mutex_init(&s_mx);
    if (cfg) {
        s_cfg = *cfg;
        snprintf(s_owner, sizeof(s_owner), "%s", cfg->owner_app ? cfg->owner_app : "");
    }
    mc_err_t err = load_state();
    if (err != MC_OK) {
        return err;
    }
    s_inited = true;
    mc_mutex_lock(&s_mx);
    err = start();
    mc_mutex_unlock(&s_mx);
    return err;
}

bool mc_mt_ready(void)
{
    if (!s_inited) {
        return false;
    }
    mc_mutex_lock(&s_mx);
    bool r = s_running && !s_stop;
    mc_mutex_unlock(&s_mx);
    return r;
}

mc_err_t mc_mt_stop(void)
{
    if (!s_inited) {
        return MC_OK;
    }
    mc_mutex_lock(&s_mx);
    bool running = s_running;
    s_stop = true;
    mc_mutex_unlock(&s_mx);
    for (int i = 0; running && i < 300; i++) {
        mc_mutex_lock(&s_mx);
        running = s_running;
        mc_mutex_unlock(&s_mx);
        if (running) {
            mc_tasks_sleep_ms(10);
        }
    }
    if (running) {
        return MC_ERR_TIMEOUT;
    }
    mc_radio_use(NULL); /* the radio back to MeshCore's settings */
    MC_LOGI(TAG, "stopped");
    return MC_OK;
}

mc_err_t mc_mt_restart(void)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = MC_OK;
    if (!s_running) {
        if (s_erased) {
            memset(&s_id, 0, sizeof(s_id));
            err = load_state(); /* a new node */
            s_erased = false;
        }
        if (err == MC_OK) {
            err = start();
        }
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

mc_err_t mc_mt_erase_data(void)
{
    if (!s_inited) {
        return mc_settings_erase_owner(OWNER);
    }
    mc_mutex_lock(&s_mx);
    bool running = s_running;
    mc_mutex_unlock(&s_mx);
    if (running) {
        return MC_ERR_INVALID_STATE;
    }
    mc_err_t err = mc_settings_erase_owner(OWNER);
    if (err != MC_OK && err != MC_ERR_NOT_FOUND) {
        return err;
    }
    if (mc_fs_mounted("sd")) {
        mc_fs_remove(LOG_FILE);
        mc_fs_remove(NODES_FILE);
    }
    s_erased = true;
    MC_LOGI(TAG, "stored state erased");
    return MC_OK;
}

void mc_mt_info(mc_mt_info_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_inited) {
        return;
    }
    mc_mutex_lock(&s_mx);
    out->ready = s_running && !s_stop;
    out->num = s_id.num;
    snprintf(out->long_name, sizeof(out->long_name), "%s", s_prefs.long_name);
    snprintf(out->short_name, sizeof(out->short_name), "%s", s_prefs.short_name);
    memcpy(out->pub, s_pub, 32);
    out->nodes = (uint32_t)s_n_nodes;
    uint32_t t = now_s();
    for (size_t i = 0; i < s_n_nodes; i++) {
        out->nodes_online += s_nodes[i].heard && t - s_nodes[i].heard < ONLINE_S;
    }
    out->messages = (uint32_t)s_log_n;
    out->newest = s_log_n ? log_at(0)->seq : 0;
    mc_radio_config_t c;
    radio_config(&c);
    out->freq_khz = c.freq_khz;
    out->preset = s_prefs.preset;
    out->tx_air_ms_hour = air_hour();
    out->duty_limit_ms = duty_limit_ms();
    out->relayed = s_relayed;
    mc_mutex_unlock(&s_mx);
}

void mc_mt_get_prefs(mc_mt_prefs_t *out)
{
    if (!s_inited) {
        memset(out, 0, sizeof(*out));
        return;
    }
    mc_mutex_lock(&s_mx);
    *out = s_prefs;
    mc_mutex_unlock(&s_mx);
}

mc_err_t mc_mt_set_prefs(const mc_mt_prefs_t *prefs)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mt_prefs_t p = *prefs;
    p.long_name[MC_MT_LONG_MAX - 1] = '\0';
    p.short_name[MC_MT_SHORT_MAX - 1] = '\0';
    if (!prefs_valid(&p)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    bool radio = p.preset != s_prefs.preset || p.tx_dbm != s_prefs.tx_dbm;
    bool names = strcmp(p.long_name, s_prefs.long_name) != 0 || strcmp(p.short_name, s_prefs.short_name) != 0 ||
                 p.role != s_prefs.role;
    bool pos = p.share_position != s_prefs.share_position || p.lat_e7 != s_prefs.lat_e7 ||
               p.lon_e7 != s_prefs.lon_e7;
    s_prefs = p;
    mc_err_t err = mc_settings_set(OWNER, "prefs", &s_prefs, sizeof(s_prefs));
    if (radio) {
        channel_keys(); /* the primary channel's default name is the preset's */
        if (s_running) {
            apply_radio();
        }
    }
    if ((radio || names || pos) && s_running) {
        s_announce_due = true;
        s_announce_at = now_ms() + 1000; /* in a second, once the radio has settled */
    }
    mc_mutex_unlock(&s_mx);
    return err == MC_ERR_INVALID_STATE ? MC_OK : err;
}

size_t mc_mt_node_count(void)
{
    if (!s_inited) {
        return 0;
    }
    mc_mutex_lock(&s_mx);
    size_t n = s_n_nodes;
    mc_mutex_unlock(&s_mx);
    return n;
}

mc_err_t mc_mt_node_get(size_t index, mc_mt_node_t *out)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = index < s_n_nodes ? MC_OK : MC_ERR_NOT_FOUND;
    if (err == MC_OK) {
        *out = s_nodes[index];
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

mc_err_t mc_mt_node_find(uint32_t num, mc_mt_node_t *out)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_mt_node_t *n = node_find_ptr(num);
    if (n && out) {
        *out = *n;
    }
    mc_mutex_unlock(&s_mx);
    return n ? MC_OK : MC_ERR_NOT_FOUND;
}

mc_err_t mc_mt_node_set_flags(uint32_t num, uint8_t flags)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_mt_node_t *n = node_find_ptr(num);
    if (n) {
        n->flags = flags & (MC_MT_NF_FAVOURITE | MC_MT_NF_IGNORED | MC_MT_NF_MUTED);
        s_nodes_dirty = true;
        s_nodes_saved_at = 0; /* store soon */
    }
    mc_mutex_unlock(&s_mx);
    return n ? MC_OK : MC_ERR_NOT_FOUND;
}

mc_err_t mc_mt_node_remove(uint32_t num)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    int i = node_index(num);
    if (i >= 0) {
        memmove(s_nodes + i, s_nodes + i + 1, (s_n_nodes - (size_t)i - 1) * sizeof(*s_nodes));
        memmove(s_info_sent + i, s_info_sent + i + 1, (s_n_nodes - (size_t)i - 1) * sizeof(*s_info_sent));
        s_n_nodes--;
        s_nodes_dirty = true;
        s_nodes_saved_at = 0;
    }
    mc_mutex_unlock(&s_mx);
    return i >= 0 ? MC_OK : MC_ERR_NOT_FOUND;
}

static mc_err_t running_locked(void)
{
    return s_running && !s_stop ? MC_OK : MC_ERR_INVALID_STATE;
}

mc_err_t mc_mt_request_info(uint32_t num)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = running_locked();
    if (err == MC_OK) {
        err = send_nodeinfo(num, true, 0, NULL);
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

mc_err_t mc_mt_request_position(uint32_t num)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = running_locked();
    if (err == MC_OK) {
        err = send_position(num, true, 0, NULL);
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

mc_err_t mc_mt_traceroute(uint32_t num)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (num == MC_MT_BROADCAST || num < 4) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = running_locked();
    if (err == MC_OK) {
        mt_route_t r = {0};
        uint8_t buf[8];
        size_t n = mt_route_encode(&r, buf, sizeof(buf));
        mt_data_t d = {.portnum = MT_PORT_TRACEROUTE, .payload = buf, .payload_len = n, .want_response = true};
        send_opts_t o = {.to = num, .slot = 0, .want_ack = true};
        uint32_t id;
        err = send_data(&o, &d, &id);
        if (err == MC_OK) {
            memset(&s_trace, 0, sizeof(s_trace));
            s_trace.state = MC_MT_TRACE_WAITING;
            s_trace.target = num;
            s_trace_id = id;
            s_trace_at = now_ms();
        }
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

void mc_mt_trace(mc_mt_trace_t *out)
{
    if (!s_inited) {
        memset(out, 0, sizeof(*out));
        return;
    }
    mc_mutex_lock(&s_mx);
    *out = s_trace;
    mc_mutex_unlock(&s_mx);
}

mc_err_t mc_mt_announce(void)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = running_locked();
    if (err == MC_OK) {
        announce();
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

mc_err_t mc_mt_channel_get(uint8_t slot, mc_mt_channel_t *out)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (slot >= MC_MT_CHANNELS) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    bool used = (s_ch_used & (1u << slot)) != 0;
    if (used) {
        *out = s_ch[slot];
    }
    mc_mutex_unlock(&s_mx);
    return used ? MC_OK : MC_ERR_NOT_FOUND;
}

static bool channel_valid(uint8_t slot, const mc_mt_channel_t *c)
{
    size_t n = strnlen(c->name, MC_MT_CHANNEL_NAME_MAX);
    bool psk = c->psk_len == 0 || c->psk_len == 1 || c->psk_len == 16 || c->psk_len == 32;
    return n < MC_MT_CHANNEL_NAME_MAX && psk && c->notify <= MC_MT_NOTIFY_NONE && (slot == 0 || n > 0);
}

mc_err_t mc_mt_channel_set(uint8_t slot, const mc_mt_channel_t *ch)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (slot >= MC_MT_CHANNELS || !ch || !channel_valid(slot, ch)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    bool name_changed = slot == 0 && strcmp(s_ch[0].name, ch->name) != 0;
    s_ch[slot] = *ch;
    s_ch_used |= (uint8_t)(1u << slot);
    channel_keys();
    save_channels();
    if (name_changed && s_running) {
        apply_radio(); /* the frequency slot follows the primary channel's name */
    }
    mc_mutex_unlock(&s_mx);
    return MC_OK;
}

mc_err_t mc_mt_channel_new(const char *name, uint8_t *slot)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mt_channel_t c = {0};
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= sizeof(c.name)) {
        return MC_ERR_INVALID_ARG;
    }
    memcpy(c.name, name, n);
    mc_random(c.psk, 32);
    c.psk_len = 32;
    mc_mutex_lock(&s_mx);
    uint8_t s = 1;
    while (s < MC_MT_CHANNELS && (s_ch_used & (1u << s))) {
        s++;
    }
    if (s < MC_MT_CHANNELS) {
        s_ch[s] = c;
        s_ch_used |= (uint8_t)(1u << s);
        channel_keys();
        save_channels();
    }
    mc_mutex_unlock(&s_mx);
    memset(&c, 0, sizeof(c));
    if (s == MC_MT_CHANNELS) {
        return MC_ERR_FULL;
    }
    if (slot) {
        *slot = s;
    }
    return MC_OK;
}

mc_err_t mc_mt_channel_remove(uint8_t slot)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (slot == 0 || slot >= MC_MT_CHANNELS) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    bool used = (s_ch_used & (1u << slot)) != 0;
    if (used) {
        s_ch_used &= (uint8_t)~(1u << slot);
        memset(&s_ch[slot], 0, sizeof(s_ch[slot]));
        channel_keys();
        save_channels();
        for (size_t i = 0; i < s_log_n; i++) {
            mc_mt_message_t *m = log_at(i);
            if (m->channel == slot) {
                m->channel = MC_MT_GONE;
            }
        }
        log_changed(NULL);
    }
    mc_mutex_unlock(&s_mx);
    return used ? MC_OK : MC_ERR_NOT_FOUND;
}

mc_err_t mc_mt_channel_url(uint8_t slot, char *out, size_t size)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (slot >= MC_MT_CHANNELS || !out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = MC_ERR_NOT_FOUND;
    if (s_ch_used & (1u << slot)) {
        mt_link_t l = {.n = 1, .has_lora = true, .use_preset = true, .preset = s_prefs.preset,
                       .region = REGION_EU_868, .hop_limit = s_prefs.hop_limit};
        snprintf(l.ch[0].name, sizeof(l.ch[0].name), "%s", s_ch[slot].name);
        memcpy(l.ch[0].psk, s_ch[slot].psk, s_ch[slot].psk_len);
        l.ch[0].psk_len = s_ch[slot].psk_len;
        err = mt_link_encode(&l, out, size) ? MC_OK : MC_ERR_BUF_TOO_SMALL;
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

mc_err_t mc_mt_channel_import(const char *url, uint8_t *added)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mt_link_t l;
    if (added) {
        *added = 0;
    }
    if (!url || !mt_link_decode(url, &l)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = MC_OK;
    uint8_t n = 0;
    for (uint8_t i = 0; i < l.n; i++) {
        mc_mt_channel_t c = {0};
        snprintf(c.name, sizeof(c.name), "%s", l.ch[i].name);
        memcpy(c.psk, l.ch[i].psk, l.ch[i].psk_len);
        c.psk_len = l.ch[i].psk_len;
        if (!c.name[0]) {
            continue; /* the default channel: everyone has it */
        }
        bool known = false;
        for (uint8_t s = 0; s < MC_MT_CHANNELS; s++) {
            known |= (s_ch_used & (1u << s)) && strcmp(s_ch[s].name, c.name) == 0 &&
                     s_ch[s].psk_len == c.psk_len && memcmp(s_ch[s].psk, c.psk, c.psk_len) == 0;
        }
        if (known) {
            continue;
        }
        if (c.psk_len != 0 && c.psk_len != 1 && c.psk_len != 16 && c.psk_len != 32) {
            err = MC_ERR_INVALID_ARG;
            continue;
        }
        uint8_t slot = 1;
        while (slot < MC_MT_CHANNELS && (s_ch_used & (1u << slot))) {
            slot++;
        }
        if (slot == MC_MT_CHANNELS) {
            err = MC_ERR_FULL;
            break;
        }
        s_ch[slot] = c;
        s_ch_used |= (uint8_t)(1u << slot);
        n++;
    }
    if (n) {
        channel_keys();
        save_channels();
    }
    mc_mutex_unlock(&s_mx);
    if (added) {
        *added = n;
    }
    return n ? MC_OK : err;
}

static bool text_ok(const char *text)
{
    size_t n = text ? strlen(text) : 0;
    return n > 0 && n <= MC_MT_TEXT_MAX;
}

static mc_err_t send_text(uint32_t to, uint8_t slot, const char *text, uint32_t reuse_seq)
{
    mc_err_t err = running_locked();
    if (err != MC_OK) {
        return err;
    }
    bool direct = to != MC_MT_BROADCAST;
    mc_mt_node_t *node = direct ? node_find_ptr(to) : NULL;
    bool pki = direct;
    if (direct && (!node || !node->has_key)) {
        /* direct messages need its key (the firmware drops others): ask for it */
        send_nodeinfo(to, true, 0, NULL);
        return MC_ERR_NOT_FOUND;
    }
    mc_mt_message_t *m = reuse_seq ? log_by_seq(reuse_seq) : log_add();
    if (!m) {
        return MC_ERR_NOT_FOUND;
    }
    if (!reuse_seq) {
        m->channel = direct ? MC_MT_DIRECT : slot;
        m->peer = direct ? to : s_id.num;
        snprintf(m->peer_name, sizeof(m->peer_name), "%s", node ? node->long_name : "");
        snprintf(m->text, sizeof(m->text), "%s", text);
    }
    m->state = MC_MT_MSG_SENT;
    m->error = 0;
    m->attempt = 1;
    m->flags = pki ? MC_MT_MSGF_PKI : 0;
    mt_data_t d = {.portnum = MT_PORT_TEXT, .payload = (const uint8_t *)m->text, .payload_len = strlen(m->text),
                   .has_bitfield = true, .bitfield = 0};
    send_opts_t o = {.to = to, .slot = direct ? 0 : slot, .pki = pki, .want_ack = true, .seq = m->seq};
    err = send_data(&o, &d, &m->id);
    if (err != MC_OK) {
        m->state = MC_MT_MSG_FAILED;
    }
    log_changed(m);
    return err;
}

mc_err_t mc_mt_send_channel(uint8_t slot, const char *text)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (slot >= MC_MT_CHANNELS || !text_ok(text)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = (s_ch_used & (1u << slot)) ? send_text(MC_MT_BROADCAST, slot, text, 0) : MC_ERR_NOT_FOUND;
    mc_mutex_unlock(&s_mx);
    return err;
}

mc_err_t mc_mt_send_direct(uint32_t num, const char *text)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (num == MC_MT_BROADCAST || num < 4 || !text_ok(text)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = num == s_id.num ? MC_ERR_INVALID_ARG : send_text(num, 0, text, 0);
    mc_mutex_unlock(&s_mx);
    return err;
}

size_t mc_mt_message_count(void)
{
    if (!s_inited) {
        return 0;
    }
    mc_mutex_lock(&s_mx);
    size_t n = s_log_n;
    mc_mutex_unlock(&s_mx);
    return n;
}

mc_err_t mc_mt_message_get(size_t index, mc_mt_message_t *out)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_mt_message_t *m = log_at(index);
    if (m) {
        *out = *m;
    }
    mc_mutex_unlock(&s_mx);
    return m ? MC_OK : MC_ERR_NOT_FOUND;
}

static bool in_chat(const mc_mt_message_t *m, uint8_t channel, uint32_t peer)
{
    return m->channel == channel && (channel != MC_MT_DIRECT || m->peer == peer);
}

mc_err_t mc_mt_mark_read(uint8_t channel, uint32_t peer)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    bool changed = false;
    for (size_t i = 0; i < s_log_n; i++) {
        mc_mt_message_t *m = log_at(i);
        if (in_chat(m, channel, peer) && (m->flags & MC_MT_MSGF_UNREAD)) {
            m->flags &= (uint8_t)~MC_MT_MSGF_UNREAD;
            changed = true;
        }
    }
    if (changed) {
        log_changed(NULL);
    }
    mc_mutex_unlock(&s_mx);
    return MC_OK;
}

mc_err_t mc_mt_message_delete(uint32_t seq)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_err_t err = MC_ERR_NOT_FOUND;
    for (size_t i = 0; i < s_log_n; i++) {
        if (log_at(i)->seq == seq) {
            log_remove(i);
            log_changed(NULL);
            err = MC_OK;
            break;
        }
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

mc_err_t mc_mt_chat_clear(uint8_t channel, uint32_t peer)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    for (size_t i = s_log_n; i-- > 0;) {
        if (in_chat(log_at(i), channel, peer)) {
            log_remove(i);
        }
    }
    log_changed(NULL);
    mc_mutex_unlock(&s_mx);
    return MC_OK;
}

mc_err_t mc_mt_resend(uint32_t seq)
{
    if (!s_inited) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mx);
    mc_mt_message_t *m = log_by_seq(seq);
    mc_err_t err = MC_ERR_NOT_FOUND;
    if (m && m->state != MC_MT_MSG_IN) {
        if (m->channel == MC_MT_DIRECT) {
            err = send_text(m->peer, 0, m->text, seq);
        } else if (m->channel < MC_MT_CHANNELS) {
            err = send_text(MC_MT_BROADCAST, m->channel, m->text, seq);
        } else {
            err = MC_ERR_INVALID_STATE;
        }
    }
    mc_mutex_unlock(&s_mx);
    return err;
}

void mc_mt_set_listener(mc_mt_listener_t listener, void *ctx)
{
    if (s_inited) {
        mc_mutex_lock(&s_mx);
    }
    s_listener = listener;
    s_listener_ctx = ctx;
    if (s_inited) {
        mc_mutex_unlock(&s_mx);
    }
}
