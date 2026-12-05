/* Ports of the network service: device (ESP-IDF) and host. */
#pragma once

#include "mc_net.h"

mc_err_t mc_net_port_start(void);
void mc_net_port_stop(void);
mc_err_t mc_net_port_scan(mc_net_ap_t *out, size_t max, size_t *count);
mc_err_t mc_net_port_connect(const char *ssid, const char *password);
void mc_net_port_disconnect(void);
mc_err_t mc_net_port_get(const char *url, uint32_t max, mc_net_sink_t sink, void *ctx, int *status);
/** Called by the port when the link changes (ip only when connected). */
void mc_net_port_event(mc_net_state_t state, const char *ip, int8_t rssi);
/** Called by the port when NTP set the clock. */
void mc_net_port_time_synced(void);

