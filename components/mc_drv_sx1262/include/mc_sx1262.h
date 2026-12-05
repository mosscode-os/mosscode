/*
 * SX1262 LoRa radio (SPI, BUSY, DIO1 interrupt) through RadioLib. One radio
 * per device. Receives continuously; a packet or the end of a send raises
 * DIO1, the caller polls. Not yet checked on hardware.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int spi_host; /* spi_host_device_t */
    int pin_mosi, pin_miso, pin_sck, pin_nss, pin_busy, pin_dio1;
    /** Hardware reset, e.g. through an IO expander (level false: in reset). Optional. */
    void (*reset)(void *ctx, bool level);
    void *ctx;
    float tcxo_volts;       /* TCXO on DIO3; 0 for a crystal. Tried 0 too if the first fails. */
    bool dio2_rf_switch;    /* DIO2 drives the antenna switch */
    bool regulator_ldo;     /* LDO instead of the DC-DC regulator (module without DC-DC inductor) */
    float current_limit_ma; /* PA over-current limit; 0 keeps RadioLib's 60 mA, too low for 22 dBm */
} mc_sx1262_config_t;

typedef struct {
    float freq_mhz;
    float bw_khz;
    uint8_t sf, cr; /* cr 5..8 for 4/5..4/8 */
    int8_t tx_dbm;
    uint8_t sync_word; /* 0x12 private (MeshCore), 0x2B Meshtastic */
    uint16_t preamble;
} mc_sx1262_lora_t;

/** Resets the chip, applies @p lora and starts receiving. Repeat to change the settings. */
mc_err_t mc_sx1262_start(const mc_sx1262_config_t *cfg, const mc_sx1262_lora_t *lora);
int mc_sx1262_recv(uint8_t *buf, int size, float *rssi, float *snr);
mc_err_t mc_sx1262_send(const uint8_t *data, int len);
bool mc_sx1262_send_done(void);
/** True while a preamble or header has been seen and the packet is not in yet. */
bool mc_sx1262_receiving(void);

#ifdef __cplusplus
}
#endif
