/*
 * Network service (L3): WLAN (one stored network), HTTP(S) downloads and
 * the time from NTP. Device: ESP-IDF Wi-Fi, esp_http_client with the
 * certificate bundle, SNTP. Host: simulated networks and libcurl.
 *
 * WLAN is off until switched on; the network and its password are stored
 * (owner "os.net") and joined again after the start. Downloads need a
 * connection (MC_ERR_INVALID_STATE without one); integrity comes from the
 * signatures of what is downloaded, not from the transport.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_NET_SSID_MAX 33  /* 32 bytes + NUL */
#define MC_NET_PASS_MAX 64  /* WPA2: 8..63 characters, "" = open network */
#define MC_NET_SCAN_MAX 12
#define MC_NET_URL_MAX 256
#define MC_NET_IP_MAX 16

typedef enum {
    MC_NET_OFF = 0,     /* switched off */
    MC_NET_IDLE,        /* on, no network chosen or not in range */
    MC_NET_CONNECTING,
    MC_NET_CONNECTED,
    MC_NET_FAILED,      /* wrong password or not reachable; tries again later */
} mc_net_state_t;

typedef struct {
    char ssid[MC_NET_SSID_MAX];
    int8_t rssi;    /* dBm */
    bool secure;    /* needs a password */
} mc_net_ap_t;

typedef struct {
    mc_net_state_t state;
    char ssid[MC_NET_SSID_MAX]; /* stored network, "" = none */
    char ip[MC_NET_IP_MAX];     /* while connected */
    int8_t rssi;
    bool time_synced;           /* the clock came from NTP since the start */
} mc_net_info_t;

/** Loads the stored setting; joins the stored network if WLAN is on. */
mc_err_t mc_net_init(void);

mc_err_t mc_net_set_enabled(bool on);
bool mc_net_enabled(void);
mc_err_t mc_net_info(mc_net_info_t *out);

/** Networks in range, strongest first (switches WLAN on for the scan). */
mc_err_t mc_net_scan(mc_net_ap_t *out, size_t max, size_t *count);

/** Stores the network and joins it (returns at once; see mc_net_info). */
mc_err_t mc_net_connect(const char *ssid, const char *password);

/** Leaves and forgets the stored network. */
mc_err_t mc_net_forget(void);

/** Waits up to @p timeout_ms for a connection. */
bool mc_net_wait_connected(uint32_t timeout_ms);

/** Receives the body of a download piece by piece; an error stops it. */
typedef mc_err_t (*mc_net_sink_t)(void *ctx, const void *data, size_t len);

/**
 * GET @p url (https://, http://; the host also file://). @p max limits the
 * body (MC_ERR_FULL past it); *status gets the HTTP status (200 ...).
 * Anything but 200 is MC_ERR_NOT_FOUND (404) or MC_ERR_IO.
 */
mc_err_t mc_net_get(const char *url, uint32_t max, mc_net_sink_t sink, void *ctx, int *status);

/** GET into a buffer; *len gets the size. MC_ERR_FULL if it does not fit. */
mc_err_t mc_net_get_buf(const char *url, void *buf, size_t size, size_t *len);

/** GET into a file (OS path); the old file is replaced only when all came. */
mc_err_t mc_net_get_file(const char *url, const char *path, uint32_t max);

/** Listener for state changes (one, on the network task). */
typedef void (*mc_net_listener_t)(void *ctx, mc_net_state_t state);
void mc_net_set_listener(mc_net_listener_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
