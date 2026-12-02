#include <string.h>

#include "mc_lock.h"
#include "mc_log.h"
#include "mc_radio.h"
#include "mc_settings.h"

static const char *TAG = "mc_radio";
static const char *OWNER = "os.radio";

static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_radio_backend_t s_backend;
static mc_radio_config_t s_cfg;    /* in use */
static mc_radio_config_t s_stored; /* MeshCore's, stored */
static bool s_managed;             /* s_cfg came from mc_radio_use() */
static mc_radio_stats_t s_stats;
static bool s_ready;

void mc_radio_default_config(mc_radio_config_t *out)
{
    /* MeshCore's EU/UK (narrow) preset; its preamble for SF <= 8 is 32. */
    *out = (mc_radio_config_t){
        .freq_khz = 869618, .bw_x10 = 625, .sf = 8, .cr = 5, .tx_dbm = 22,
        .sync_word = MC_RADIO_SYNC_PRIVATE, .preamble = 32,
    };
}

static bool config_valid(const mc_radio_config_t *c)
{
    return c && c->freq_khz >= 150000 && c->freq_khz <= 960000 && c->bw_x10 >= 78 && c->bw_x10 <= 5000 &&
           c->sf >= 7 && c->sf <= 12 && c->cr >= 5 && c->cr <= 8 && c->tx_dbm >= -9 && c->tx_dbm <= 22 &&
           c->preamble >= 6 && c->preamble <= 64;
}

uint32_t mc_radio_airtime_ms_for(const mc_radio_config_t *c, int len)
{
    /* Semtech AN1200.13: explicit header, CRC on. */
    uint64_t bw_hz = (uint64_t)c->bw_x10 * 100u;
    uint64_t tsym_us = ((uint64_t)1000000u << c->sf) / bw_hz;
    int de = tsym_us > 16000 ? 1 : 0; /* low data rate optimisation */
    int num = 8 * len - 4 * c->sf + 28 + 16;
    int den = 4 * (c->sf - 2 * de);
    int blocks = num > 0 ? (num + den - 1) / den : 0;
    uint64_t payload_sym = 8u + (uint64_t)blocks * (uint64_t)c->cr;
    uint64_t total_us = ((uint64_t)c->preamble * 4u + 17u) * tsym_us / 4u + payload_sym * tsym_us;
    return (uint32_t)((total_us + 999u) / 1000u);
}

uint32_t mc_radio_airtime_ms(int len)
{
    mc_radio_config_t c;
    mc_radio_get_config(&c);
    return mc_radio_airtime_ms_for(&c, len);
}

void mc_radio_get_config(mc_radio_config_t *out)
{
    mc_lock(&s_lock);
    *out = s_cfg;
    mc_unlock(&s_lock);
}

static mc_err_t start_locked_copy(void)
{
    mc_radio_backend_t b;
    mc_radio_config_t c;
    mc_lock(&s_lock);
    b = s_backend;
    c = s_cfg;
    mc_unlock(&s_lock);
    if (!b.start) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = b.start(b.ctx, &c);
    if (err == MC_OK) {
        MC_LOGI(TAG, "%u.%03u MHz, %u.%u kHz, SF%u, CR 4/%u, %d dBm, sync 0x%02x", (unsigned)(c.freq_khz / 1000),
                (unsigned)(c.freq_khz % 1000), (unsigned)(c.bw_x10 / 10), (unsigned)(c.bw_x10 % 10), c.sf, c.cr,
                c.tx_dbm, c.sync_word ? c.sync_word : MC_RADIO_SYNC_PRIVATE);
    } else {
        MC_LOGE(TAG, "radio does not start: %s", mc_err_name(err));
    }
    return err;
}

mc_err_t mc_radio_set_config(const mc_radio_config_t *cfg)
{
    if (!config_valid(cfg)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_lock(&s_lock);
    bool managed = s_managed;
    if (!managed) {
        s_cfg = *cfg;
        s_stored = *cfg;
    }
    mc_unlock(&s_lock);
    if (managed) {
        return MC_ERR_INVALID_STATE;
    }
    mc_err_t err = mc_settings_set(OWNER, "config", cfg, sizeof(*cfg));
    if (err != MC_OK && err != MC_ERR_INVALID_STATE) {
        return err;
    }
    return s_ready ? start_locked_copy() : MC_OK;
}

mc_err_t mc_radio_use(const mc_radio_config_t *cfg)
{
    if (cfg && !config_valid(cfg)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_lock(&s_lock);
    s_managed = cfg != NULL;
    s_cfg = cfg ? *cfg : s_stored;
    mc_unlock(&s_lock);
    return s_ready ? start_locked_copy() : MC_OK;
}

bool mc_radio_managed(void)
{
    mc_lock(&s_lock);
    bool m = s_managed;
    mc_unlock(&s_lock);
    return m;
}

mc_err_t mc_radio_init(const mc_radio_backend_t *backend)
{
    mc_radio_config_t c;
    size_t len = sizeof(c);
    if (mc_settings_get(OWNER, "config", &c, &len) != MC_OK || len != sizeof(c) || !config_valid(&c)) {
        mc_radio_default_config(&c);
    }
    mc_lock(&s_lock);
    s_cfg = c;
    s_stored = c;
    s_managed = false;
    if (backend) {
        s_backend = *backend;
    }
    mc_unlock(&s_lock);
    if (!backend) {
        return MC_OK; /* no radio in this build */
    }
    mc_err_t err = start_locked_copy();
    s_ready = err == MC_OK;
    return err;
}

bool mc_radio_ready(void)
{
    return s_ready;
}

int mc_radio_recv(uint8_t *buf, int size)
{
    if (!s_ready || !buf || size <= 0) {
        return 0;
    }
    float rssi = 0, snr = 0;
    int n = s_backend.recv(s_backend.ctx, buf, size, &rssi, &snr);
    if (n > 0) {
        mc_lock(&s_lock);
        s_stats.rx++;
        s_stats.last_rssi = rssi;
        s_stats.last_snr = snr;
        mc_unlock(&s_lock);
    }
    return n > 0 ? n : 0;
}

mc_err_t mc_radio_send(const uint8_t *data, int len)
{
    if (!s_ready) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (!data || len <= 0 || len > MC_RADIO_MAX_PACKET) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = s_backend.send(s_backend.ctx, data, len);
    if (err == MC_OK) {
        mc_lock(&s_lock);
        s_stats.tx++;
        mc_unlock(&s_lock);
    }
    return err;
}

bool mc_radio_send_done(void)
{
    return s_ready && s_backend.send_done(s_backend.ctx);
}

bool mc_radio_receiving(void)
{
    return s_ready && s_backend.receiving && s_backend.receiving(s_backend.ctx);
}

void mc_radio_get_stats(mc_radio_stats_t *out)
{
    mc_lock(&s_lock);
    *out = s_stats;
    mc_unlock(&s_lock);
}
