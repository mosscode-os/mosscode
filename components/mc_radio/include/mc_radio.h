/*
 * Radio service (L3): the only owner of the LoRa radio (SX1262 on the
 * PaperMono, UDP between simulators on the PC). Keeps the radio settings
 * (stored; defaults as MeshCore EU/UK narrow) and hands packets between the
 * backend and its one user, the mesh service.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_RADIO_MAX_PACKET 255
#define MC_RADIO_SYNC_PRIVATE 0x12    /* LoRa sync word of MeshCore (0 means this too) */
#define MC_RADIO_SYNC_MESHTASTIC 0x2B

typedef struct {
    uint32_t freq_khz;  /* e.g. 869618 */
    uint16_t bw_x10;    /* bandwidth in 0.1 kHz, e.g. 625 = 62.5 kHz */
    uint8_t sf;         /* spreading factor 7..12 */
    uint8_t cr;         /* coding rate 4/5..4/8 as 5..8 */
    int8_t tx_dbm;      /* transmit power */
    uint8_t sync_word;  /* LoRa sync word, 0 = MC_RADIO_SYNC_PRIVATE */
    uint16_t preamble;  /* symbols */
} mc_radio_config_t;

typedef struct {
    void *ctx;
    /** Applies the settings and starts receiving. */
    mc_err_t (*start)(void *ctx, const mc_radio_config_t *cfg);
    /** A received packet: its length (> 0), or 0 if none is waiting. */
    int (*recv)(void *ctx, uint8_t *buf, int size, float *rssi, float *snr);
    /** Starts sending; send_done() tells when it is out. */
    mc_err_t (*send)(void *ctx, const uint8_t *data, int len);
    bool (*send_done)(void *ctx);
    /** True while a packet is coming in (do not start sending). Optional. */
    bool (*receiving)(void *ctx);
} mc_radio_backend_t;

typedef struct {
    uint32_t rx;
    uint32_t tx;
    float last_rssi;
    float last_snr;
} mc_radio_stats_t;

/** Plugs in the backend (NULL: no radio) and starts it with the stored settings. */
mc_err_t mc_radio_init(const mc_radio_backend_t *backend);
bool mc_radio_ready(void);

void mc_radio_default_config(mc_radio_config_t *out);
void mc_radio_get_config(mc_radio_config_t *out);
/** Stores new settings and restarts the radio with them.
 *  MC_ERR_INVALID_STATE while another service manages the radio (mc_radio_use). */
mc_err_t mc_radio_set_config(const mc_radio_config_t *cfg);
/** Runs the radio with @p cfg without storing it (a service with settings of
 *  its own: Meshtastic); NULL goes back to the stored settings. */
mc_err_t mc_radio_use(const mc_radio_config_t *cfg);
/** True while the radio runs with settings given to mc_radio_use(). */
bool mc_radio_managed(void);

int mc_radio_recv(uint8_t *buf, int size);
mc_err_t mc_radio_send(const uint8_t *data, int len);
bool mc_radio_send_done(void);
bool mc_radio_receiving(void);

/** Time on air of a packet of @p len bytes with the current settings. */
uint32_t mc_radio_airtime_ms(int len);
/** The same for given settings (for tests and the settings page). */
uint32_t mc_radio_airtime_ms_for(const mc_radio_config_t *cfg, int len);

void mc_radio_get_stats(mc_radio_stats_t *out);

#ifdef __cplusplus
}
#endif
