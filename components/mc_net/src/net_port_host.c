/* Network on the host: a few simulated networks (for the simulator and the
 * tests) and downloads with libcurl (https, http, file). */
#include <curl/curl.h>
#include <stdio.h>
#include <string.h>

#include "net_port.h"

/* Moos-WLAN (password "moosmoos") and an open café network. */
static const struct {
    const char *ssid, *pass;
    int8_t rssi;
} NETS[] = {{"Moos-WLAN", "moosmoos", -48}, {"Funkhaus", "kurzwelle", -67}, {"Café Flechte", "", -79}};
#define NETS_N (sizeof(NETS) / sizeof(NETS[0]))

static bool s_started;

mc_err_t mc_net_port_start(void)
{
    if (!s_started) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        s_started = true;
    }
    return MC_OK;
}

void mc_net_port_stop(void)
{
}

mc_err_t mc_net_port_scan(mc_net_ap_t *out, size_t max, size_t *count)
{
    size_t n = 0;
    for (size_t i = 0; i < NETS_N && n < max; i++, n++) {
        snprintf(out[n].ssid, sizeof(out[n].ssid), "%s", NETS[i].ssid);
        out[n].rssi = NETS[i].rssi;
        out[n].secure = NETS[i].pass[0] != '\0';
    }
    *count = n;
    return MC_OK;
}

mc_err_t mc_net_port_connect(const char *ssid, const char *password)
{
    mc_net_port_event(MC_NET_CONNECTING, NULL, 0);
    for (size_t i = 0; i < NETS_N; i++) {
        if (strcmp(ssid, NETS[i].ssid) == 0) {
            bool ok = strcmp(password, NETS[i].pass) == 0;
            mc_net_port_event(ok ? MC_NET_CONNECTED : MC_NET_FAILED, ok ? "192.168.4.23" : NULL, NETS[i].rssi);
            if (ok) {
                mc_net_port_time_synced(); /* the host clock is the PC's */
            }
            return MC_OK;
        }
    }
    mc_net_port_event(MC_NET_FAILED, NULL, 0); /* not in range */
    return MC_OK;
}

void mc_net_port_disconnect(void)
{
}

typedef struct {
    mc_net_sink_t sink;
    void *ctx;
    uint32_t max, got;
    mc_err_t err;
} req_t;

static size_t on_data(char *data, size_t size, size_t n, void *arg)
{
    req_t *r = arg;
    size_t len = size * n;
    if (r->err != MC_OK) {
        return 0;
    }
    if (len > r->max - r->got) {
        r->err = MC_ERR_FULL;
        return 0;
    }
    r->got += (uint32_t)len;
    r->err = r->sink(r->ctx, data, len);
    return r->err == MC_OK ? len : 0;
}

mc_err_t mc_net_port_get(const char *url, uint32_t max, mc_net_sink_t sink, void *ctx, int *status)
{
    mc_net_port_start();
    CURL *c = curl_easy_init();
    if (!c) {
        return MC_ERR_NO_MEM;
    }
    req_t r = {sink, ctx, max, 0, MC_OK};
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L); /* GitHub release links redirect */
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https,file");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &r);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 300L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "Mosscode");
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    CURLcode rc = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    if (strncmp(url, "file://", 7) == 0) {
        code = rc == CURLE_OK ? 200 : rc == CURLE_FILE_COULDNT_READ_FILE ? 404 : 0;
    }
    *status = (int)code;
    if (r.err != MC_OK) {
        return r.err;
    }
    if (rc == CURLE_FILE_COULDNT_READ_FILE) {
        return MC_OK; /* status 404 says it */
    }
    return rc == CURLE_OK ? MC_OK : MC_ERR_IO;
}
