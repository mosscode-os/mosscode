/* Network service: stored network, state, downloads. The port does the
 * radio and HTTP; this part keeps the setting and checks the arguments. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc_fs.h"
#include "mc_log.h"
#include "mc_mutex.h"
#include "mc_settings.h"
#include "mc_tasks.h"
#include "net_port.h"

static const char *TAG = "mc_net";
#define OWNER "os.net"

static mc_mutex_t s_mutex;
static bool s_ready;
static bool s_on;
static mc_net_info_t s_info;
static char s_pass[MC_NET_PASS_MAX];
static mc_net_listener_t s_listener;
static void *s_listener_ctx;

static bool ssid_ok(const char *s)
{
    size_t n = s ? strnlen(s, MC_NET_SSID_MAX) : MC_NET_SSID_MAX;
    return n > 0 && n < MC_NET_SSID_MAX;
}

static bool pass_ok(const char *p)
{
    size_t n = p ? strnlen(p, MC_NET_PASS_MAX) : MC_NET_PASS_MAX;
    return n == 0 || (n >= 8 && n < MC_NET_PASS_MAX);
}

static void load(void)
{
    uint8_t on = 0;
    size_t len = sizeof(on);
    s_on = mc_settings_get(OWNER, "on", &on, &len) == MC_OK && len == 1 && on == 1;
    char ssid[MC_NET_SSID_MAX] = "";
    len = sizeof(ssid) - 1;
    if (mc_settings_get(OWNER, "ssid", ssid, &len) == MC_OK) {
        ssid[len < sizeof(ssid) ? len : sizeof(ssid) - 1] = '\0';
        if (ssid_ok(ssid)) {
            snprintf(s_info.ssid, sizeof(s_info.ssid), "%s", ssid);
        }
    }
    len = sizeof(s_pass) - 1;
    if (s_info.ssid[0] && mc_settings_get(OWNER, "pass", s_pass, &len) == MC_OK) {
        s_pass[len < sizeof(s_pass) ? len : sizeof(s_pass) - 1] = '\0';
    } else {
        s_pass[0] = '\0';
    }
}

mc_err_t mc_net_init(void)
{
    if (s_ready) {
        return MC_OK;
    }
    mc_mutex_init(&s_mutex);
    memset(&s_info, 0, sizeof(s_info));
    load();
    s_info.state = MC_NET_OFF;
    s_ready = true;
    if (s_on) {
        mc_err_t err = mc_net_port_start();
        if (err != MC_OK) {
            MC_LOGW(TAG, "WLAN not started: %s", mc_err_name(err));
            return err;
        }
        mc_mutex_lock(&s_mutex);
        s_info.state = MC_NET_IDLE;
        char ssid[MC_NET_SSID_MAX], pass[MC_NET_PASS_MAX];
        snprintf(ssid, sizeof(ssid), "%s", s_info.ssid);
        snprintf(pass, sizeof(pass), "%s", s_pass);
        mc_mutex_unlock(&s_mutex);
        if (ssid[0]) {
            mc_net_port_connect(ssid, pass);
        }
    }
    return MC_OK;
}

bool mc_net_enabled(void)
{
    if (!s_ready) {
        return false;
    }
    mc_mutex_lock(&s_mutex);
    bool on = s_on;
    mc_mutex_unlock(&s_mutex);
    return on;
}

mc_err_t mc_net_set_enabled(bool on)
{
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    uint8_t v = on ? 1 : 0;
    mc_err_t err = mc_settings_set(OWNER, "on", &v, 1);
    mc_mutex_lock(&s_mutex);
    bool was = s_on;
    s_on = on;
    char ssid[MC_NET_SSID_MAX], pass[MC_NET_PASS_MAX];
    snprintf(ssid, sizeof(ssid), "%s", s_info.ssid);
    snprintf(pass, sizeof(pass), "%s", s_pass);
    mc_mutex_unlock(&s_mutex);
    if (on && !was) {
        mc_err_t e = mc_net_port_start();
        if (e != MC_OK) {
            return e;
        }
        mc_net_port_event(MC_NET_IDLE, NULL, 0);
        if (ssid[0]) {
            mc_net_port_connect(ssid, pass);
        }
    } else if (!on && was) {
        mc_net_port_disconnect();
        mc_net_port_stop();
        mc_net_port_event(MC_NET_OFF, NULL, 0);
    }
    return err;
}

mc_err_t mc_net_info(mc_net_info_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        memset(out, 0, sizeof(*out));
        return MC_ERR_INVALID_STATE;
    }
    mc_mutex_lock(&s_mutex);
    *out = s_info;
    mc_mutex_unlock(&s_mutex);
    return MC_OK;
}

static int by_rssi(const void *a, const void *b)
{
    return ((const mc_net_ap_t *)b)->rssi - ((const mc_net_ap_t *)a)->rssi;
}

mc_err_t mc_net_scan(mc_net_ap_t *out, size_t max, size_t *count)
{
    if (!out || !count || !max) {
        return MC_ERR_INVALID_ARG;
    }
    *count = 0;
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    if (!mc_net_enabled()) {
        mc_err_t err = mc_net_set_enabled(true);
        if (err != MC_OK) {
            return err;
        }
    }
    mc_err_t err = mc_net_port_scan(out, max, count);
    if (err == MC_OK) {
        /* the same network from several access points: the strongest one */
        qsort(out, *count, sizeof(*out), by_rssi);
        size_t n = 0;
        for (size_t i = 0; i < *count; i++) {
            bool dup = !out[i].ssid[0];
            for (size_t j = 0; j < n && !dup; j++) {
                dup = strcmp(out[i].ssid, out[j].ssid) == 0;
            }
            if (!dup) {
                out[n++] = out[i];
            }
        }
        *count = n;
    }
    return err;
}

mc_err_t mc_net_connect(const char *ssid, const char *password)
{
    if (!ssid_ok(ssid) || !pass_ok(password ? password : "")) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    const char *pass = password ? password : "";
    mc_err_t err = mc_settings_set(OWNER, "ssid", ssid, strlen(ssid));
    if (err == MC_OK) {
        err = pass[0] ? mc_settings_set(OWNER, "pass", pass, strlen(pass)) : mc_settings_erase(OWNER, "pass");
        err = err == MC_ERR_NOT_FOUND ? MC_OK : err;
    }
    if (err != MC_OK) {
        return err;
    }
    mc_mutex_lock(&s_mutex);
    snprintf(s_info.ssid, sizeof(s_info.ssid), "%s", ssid);
    snprintf(s_pass, sizeof(s_pass), "%s", pass);
    mc_mutex_unlock(&s_mutex);
    if (!mc_net_enabled()) {
        return mc_net_set_enabled(true); /* joins the stored network */
    }
    mc_net_port_disconnect();
    return mc_net_port_connect(ssid, pass);
}

mc_err_t mc_net_forget(void)
{
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_net_port_disconnect();
    mc_settings_erase(OWNER, "ssid");
    mc_settings_erase(OWNER, "pass");
    mc_mutex_lock(&s_mutex);
    s_info.ssid[0] = '\0';
    memset(s_pass, 0, sizeof(s_pass));
    bool on = s_on;
    mc_mutex_unlock(&s_mutex);
    mc_net_port_event(on ? MC_NET_IDLE : MC_NET_OFF, NULL, 0);
    return MC_OK;
}

bool mc_net_wait_connected(uint32_t timeout_ms)
{
    for (uint32_t t = 0;; t += 100) {
        mc_net_info_t i;
        if (mc_net_info(&i) == MC_OK && i.state == MC_NET_CONNECTED) {
            return true;
        }
        if (t >= timeout_ms) {
            return false;
        }
        mc_tasks_sleep_ms(100);
    }
}

void mc_net_set_listener(mc_net_listener_t cb, void *ctx)
{
    mc_mutex_lock(&s_mutex);
    s_listener = cb;
    s_listener_ctx = ctx;
    mc_mutex_unlock(&s_mutex);
}

void mc_net_port_event(mc_net_state_t state, const char *ip, int8_t rssi)
{
    mc_mutex_lock(&s_mutex);
    bool changed = s_info.state != state;
    s_info.state = state;
    snprintf(s_info.ip, sizeof(s_info.ip), "%s", state == MC_NET_CONNECTED && ip ? ip : "");
    s_info.rssi = state == MC_NET_CONNECTED ? rssi : 0;
    mc_net_listener_t cb = s_listener;
    void *ctx = s_listener_ctx;
    mc_mutex_unlock(&s_mutex);
    if (changed) {
        MC_LOGI(TAG, "state %d%s%s", (int)state, ip ? " " : "", ip ? ip : "");
        if (cb) {
            cb(ctx, state);
        }
    }
}

void mc_net_port_time_synced(void)
{
    mc_mutex_lock(&s_mutex);
    s_info.time_synced = true;
    mc_mutex_unlock(&s_mutex);
}

/* ---- downloads ------------------------------------------------------------- */

static bool url_ok(const char *url)
{
    if (!url || strnlen(url, MC_NET_URL_MAX) >= MC_NET_URL_MAX) {
        return false;
    }
    if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7) && strncmp(url, "file://", 7)) {
        return false;
    }
    for (const char *c = url; *c; c++) {
        if ((unsigned char)*c <= ' ' || *c == 0x7F) {
            return false; /* no spaces or control characters (header injection) */
        }
    }
    return true;
}

mc_err_t mc_net_get(const char *url, uint32_t max, mc_net_sink_t sink, void *ctx, int *status)
{
    int st = 0;
    if (status) {
        *status = 0;
    }
    if (!url_ok(url) || !sink) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    bool local = strncmp(url, "file://", 7) == 0;
    if (!local) {
        mc_net_info_t i;
        mc_net_info(&i);
        if (i.state != MC_NET_CONNECTED) {
            return MC_ERR_INVALID_STATE;
        }
    }
    mc_err_t err = mc_net_port_get(url, max, sink, ctx, &st);
    if (status) {
        *status = st;
    }
    if (err == MC_OK && st != 200) {
        err = st == 404 ? MC_ERR_NOT_FOUND : MC_ERR_IO;
    }
    if (err != MC_OK) {
        MC_LOGW(TAG, "GET %s: %s (HTTP %d)", url, mc_err_name(err), st);
    }
    return err;
}

typedef struct {
    uint8_t *buf;
    size_t size, len;
} buf_sink_t;

static mc_err_t to_buf(void *ctx, const void *data, size_t len)
{
    buf_sink_t *b = ctx;
    if (len > b->size - b->len) {
        return MC_ERR_FULL;
    }
    memcpy(b->buf + b->len, data, len);
    b->len += len;
    return MC_OK;
}

mc_err_t mc_net_get_buf(const char *url, void *buf, size_t size, size_t *len)
{
    if (!buf || !len) {
        return MC_ERR_INVALID_ARG;
    }
    buf_sink_t b = {buf, size, 0};
    mc_err_t err = mc_net_get(url, size > UINT32_MAX ? UINT32_MAX : (uint32_t)size, to_buf, &b, NULL);
    *len = b.len;
    return err;
}

static mc_err_t to_file(void *ctx, const void *data, size_t len)
{
    return mc_fs_writer_append(ctx, data, len);
}

mc_err_t mc_net_get_file(const char *url, const char *path, uint32_t max)
{
    mc_fs_writer_t *w = NULL;
    mc_err_t err = mc_fs_writer_open(path, &w);
    if (err != MC_OK) {
        return err;
    }
    err = mc_net_get(url, max, to_file, w, NULL);
    if (err == MC_OK) {
        return mc_fs_writer_commit(w);
    }
    mc_fs_writer_abort(w);
    return err;
}
