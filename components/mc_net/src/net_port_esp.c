/* Network on the device: ESP-IDF Wi-Fi (station), SNTP and HTTP(S) with the
 * certificate bundle. Not yet checked on hardware. */
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mc_clock.h"
#include "mc_log.h"
#include "net_port.h"

static const char *TAG = "mc_net";

#define RETRY_MS_MAX 60000

static bool s_inited, s_started, s_want; /* s_want: a network is chosen */
static esp_netif_t *s_netif;
static uint32_t s_retry_ms;
static esp_timer_handle_t s_retry;

static void sntp_synced(struct timeval *tv)
{
    if (mc_clock_set_epoch((uint32_t)tv->tv_sec) == MC_OK) {
        mc_net_port_time_synced();
        MC_LOGI(TAG, "time from NTP");
    }
}

static void start_sntp(void)
{
    static bool started;
    if (started) {
        return;
    }
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    cfg.sync_cb = sntp_synced;
    if (esp_netif_sntp_init(&cfg) == ESP_OK) {
        started = true;
    }
}

static void retry_cb(void *arg)
{
    (void)arg;
    if (s_started && s_want) {
        esp_wifi_connect();
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        bool auth = d->reason == WIFI_REASON_AUTH_FAIL || d->reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                    d->reason == WIFI_REASON_HANDSHAKE_TIMEOUT || d->reason == WIFI_REASON_AUTH_EXPIRE;
        if (!s_want) {
            mc_net_port_event(MC_NET_IDLE, NULL, 0);
            return;
        }
        mc_net_port_event(auth ? MC_NET_FAILED : MC_NET_CONNECTING, NULL, 0);
        /* try again, waiting longer each time (not in range, router restarts) */
        s_retry_ms = s_retry_ms ? (s_retry_ms * 2 > RETRY_MS_MAX ? RETRY_MS_MAX : s_retry_ms * 2) : 2000;
        esp_timer_stop(s_retry);
        esp_timer_start_once(s_retry, (uint64_t)s_retry_ms * 1000u);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        char ip[MC_NET_IP_MAX];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        wifi_ap_record_t ap;
        int8_t rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
        s_retry_ms = 0;
        mc_net_port_event(MC_NET_CONNECTED, ip, rssi);
        start_sntp();
    }
}

static mc_err_t init_once(void)
{
    if (s_inited) {
        return MC_OK;
    }
    esp_err_t e = esp_netif_init();
    if (e == ESP_OK || e == ESP_ERR_INVALID_STATE) {
        e = esp_event_loop_create_default();
    }
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        return MC_ERR_IO;
    }
    s_netif = esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (!s_netif || esp_wifi_init(&cfg) != ESP_OK) {
        return MC_ERR_NO_MEM;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM); /* the service keeps the network itself */
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    const esp_timer_create_args_t t = {.callback = retry_cb, .name = "wifi_retry"};
    if (esp_timer_create(&t, &s_retry) != ESP_OK) {
        return MC_ERR_NO_MEM;
    }
    s_inited = true;
    return MC_OK;
}

mc_err_t mc_net_port_start(void)
{
    mc_err_t err = init_once();
    if (err != MC_OK || s_started) {
        return err;
    }
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK || esp_wifi_start() != ESP_OK) {
        return MC_ERR_IO;
    }
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM); /* modem sleep between beacons */
    s_started = true;
    return MC_OK;
}

void mc_net_port_stop(void)
{
    if (s_started) {
        s_want = false;
        esp_timer_stop(s_retry);
        esp_wifi_stop();
        s_started = false;
    }
}

mc_err_t mc_net_port_scan(mc_net_ap_t *out, size_t max, size_t *count)
{
    *count = 0;
    if (!s_started) {
        return MC_ERR_INVALID_STATE;
    }
    if (esp_wifi_scan_start(NULL, true) != ESP_OK) {
        return MC_ERR_IO;
    }
    uint16_t n = (uint16_t)(max > 32 ? 32 : max);
    wifi_ap_record_t recs[32];
    if (esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) {
        return MC_ERR_IO;
    }
    for (uint16_t i = 0; i < n; i++) {
        snprintf(out[i].ssid, sizeof(out[i].ssid), "%s", (const char *)recs[i].ssid);
        out[i].rssi = recs[i].rssi;
        out[i].secure = recs[i].authmode != WIFI_AUTH_OPEN;
    }
    *count = n;
    return MC_OK;
}

mc_err_t mc_net_port_connect(const char *ssid, const char *password)
{
    if (!s_started) {
        return MC_ERR_INVALID_STATE;
    }
    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, ssid, strnlen(ssid, sizeof(cfg.sta.ssid)));
    memcpy(cfg.sta.password, password, strnlen(password, sizeof(cfg.sta.password)));
    cfg.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) {
        return MC_ERR_INVALID_ARG;
    }
    s_want = true;
    s_retry_ms = 0;
    mc_net_port_event(MC_NET_CONNECTING, NULL, 0);
    return esp_wifi_connect() == ESP_OK ? MC_OK : MC_ERR_IO;
}

void mc_net_port_disconnect(void)
{
    s_want = false;
    if (s_started) {
        esp_timer_stop(s_retry);
        esp_wifi_disconnect();
    }
}

mc_err_t mc_net_port_get(const char *url, uint32_t max, mc_net_sink_t sink, void *ctx, int *status)
{
    *status = 0;
    if (strncmp(url, "file://", 7) == 0) {
        return MC_ERR_NOT_SUPPORTED;
    }
    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .max_redirection_count = 5,
        .user_agent = "Mosscode",
        .buffer_size = 2048,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return MC_ERR_NO_MEM;
    }
    mc_err_t err = MC_OK;
    for (int redirects = 0;; redirects++) {
        if (esp_http_client_open(c, 0) != ESP_OK) {
            err = MC_ERR_IO;
            break;
        }
        esp_http_client_fetch_headers(c);
        *status = esp_http_client_get_status_code(c);
        if ((*status == 301 || *status == 302 || *status == 303 || *status == 307 || *status == 308) &&
            redirects < 5) {
            esp_http_client_set_redirection(c); /* GitHub release links redirect */
            esp_http_client_close(c);
            continue;
        }
        break;
    }
    if (err == MC_OK && *status == 200) {
        enum { CHUNK = 2048 };
        uint8_t *buf = malloc(CHUNK);
        uint32_t got = 0;
        int n = 0;
        if (!buf) {
            err = MC_ERR_NO_MEM;
        }
        while (buf && (n = esp_http_client_read(c, (char *)buf, CHUNK)) > 0) {
            if ((uint32_t)n > max - got) {
                err = MC_ERR_FULL;
                break;
            }
            got += (uint32_t)n;
            if ((err = sink(ctx, buf, (size_t)n)) != MC_OK) {
                break;
            }
        }
        if (err == MC_OK && n < 0) {
            err = MC_ERR_IO;
        }
        free(buf);
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return err;
}
