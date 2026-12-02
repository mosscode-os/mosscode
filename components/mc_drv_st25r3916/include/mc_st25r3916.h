/*
 * ST25R3916 NFC frontend (I2C, IRQ) through M5Unit-NFC (MIT, M5Stack's own
 * driver; not ST's RFAL). One chip per device. Reads and writes NFC-A
 * (NTAG/Ultralight, MIFARE Classic, ISO-DEP NDEF), NFC-V (ISO 15693) and
 * detects NFC-B and FeliCa; emulates an NTAG215. Not yet checked on hardware.
 */
#pragma once

#include "driver/i2c_master.h"
#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    i2c_master_bus_handle_t bus;
    uint8_t addr;
    int pin_irq; /* -1: poll the interrupt register */
} mc_st25r3916_config_t;

/* Same values as the NFC service's mc_nfc_tech_t and mc_nfc_family_t. */
typedef struct {
    uint8_t tech;   /* 1 A, 2 B, 3 F, 4 V */
    uint8_t family; /* 0 other, 1 Ultralight/NTAG, 2 Classic, 3 ISO-DEP, 4 ISO 15693, 5 FeliCa */
    uint8_t uid[10];
    uint8_t uid_len;
    uint8_t sak;
    uint16_t atqa;
    uint16_t block_size;
    uint16_t blocks;
    uint16_t user_bytes;
    char name[24];
} mc_st25r3916_tag_t;

/** Checks the chip and sets it up as a reader. Field stays off. */
mc_err_t mc_st25r3916_init(const mc_st25r3916_config_t *cfg);

/** Looks for a tag (NFC-A, NFC-V, NFC-B, FeliCa in turn) until one answers
 *  or @p timeout_ms passed. MC_ERR_NOT_FOUND if none did. */
mc_err_t mc_st25r3916_detect(uint32_t timeout_ms, mc_st25r3916_tag_t *out);
/** NDEF message (without TLV) of the detected tag. MC_ERR_NOT_FOUND if it has none. */
mc_err_t mc_st25r3916_ndef_read(uint8_t *buf, size_t size, size_t *len);
mc_err_t mc_st25r3916_ndef_write(const uint8_t *msg, size_t len);
/** Block access; key (6 bytes, A or B) only for MIFARE Classic. */
mc_err_t mc_st25r3916_block_read(uint16_t block, const uint8_t key[6], bool key_b, uint8_t *out);
mc_err_t mc_st25r3916_block_write(uint16_t block, const uint8_t key[6], bool key_b, const uint8_t *data);
void mc_st25r3916_field_off(void);

/** Emulates an NTAG215; @p mem (540 bytes) must stay valid until stop. */
mc_err_t mc_st25r3916_emulate_start(const uint8_t uid[7], uint8_t *mem, size_t size);
/** Answers the reader for about @p ms. Returns 0 off, 1 waiting, 2 a reader is active. */
int mc_st25r3916_emulate_run(uint32_t ms);
void mc_st25r3916_emulate_stop(void);

#ifdef __cplusplus
}
#endif
