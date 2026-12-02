/*
 * NFC service (L3): the only owner of the NFC frontend (ST25R3916 on the
 * PaperMono, simulated tags on the PC).
 *
 * Reading: mc_nfc_scan() switches the field on, looks for a tag and keeps it
 * as the current tag of the calling app; the other reader calls work on that
 * tag. The field goes off after every call (power).
 *
 * Card emulation: the device acts as an NTAG215 with an NDEF message (e.g. a
 * link or a contact) until the app stops it or ends. A task of the service
 * answers the reader and keeps the device out of standby. Reading tags is
 * refused meanwhile.
 *
 * Every call may block (the reader talks to the tag); calls of different
 * apps are serialized.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_NFC_UID_MAX 10
#define MC_NFC_NAME_MAX 24
#define MC_NFC_NDEF_MAX 1024 /* largest NDEF message the service reads or writes */
#define MC_NFC_BLOCK_MAX 32  /* largest block of any supported tag */
#define MC_NFC_SCAN_MAX_MS 5000
#define MC_NFC_EMU_NDEF_MAX 491 /* NTAG215: 496 bytes NDEF area minus TLV */

typedef enum {
    MC_NFC_TECH_NONE = 0,
    MC_NFC_TECH_A, /* ISO 14443 A: NTAG, MIFARE */
    MC_NFC_TECH_B, /* ISO 14443 B */
    MC_NFC_TECH_F, /* FeliCa */
    MC_NFC_TECH_V, /* ISO 15693 */
} mc_nfc_tech_t;

typedef enum {
    MC_NFC_FAMILY_OTHER = 0,
    MC_NFC_FAMILY_ULTRALIGHT, /* NTAG21x, MIFARE Ultralight: 4-byte pages, NDEF type 2 */
    MC_NFC_FAMILY_CLASSIC,    /* MIFARE Classic: 16-byte blocks, sectors with keys */
    MC_NFC_FAMILY_ISO_DEP,    /* ISO 14443-4: DESFire, Plus, ST25TA (NDEF type 4) */
    MC_NFC_FAMILY_VICINITY,   /* ISO 15693: ICODE, ST25DV (NDEF type 5) */
    MC_NFC_FAMILY_FELICA,
} mc_nfc_family_t;

typedef struct {
    mc_nfc_tech_t tech;
    mc_nfc_family_t family;
    uint8_t uid[MC_NFC_UID_MAX];
    uint8_t uid_len;
    uint8_t sak;         /* NFC-A */
    uint16_t atqa;       /* NFC-A */
    uint16_t block_size; /* bytes per block, 0: not readable in blocks */
    uint16_t blocks;     /* blocks on the tag */
    uint16_t user_bytes; /* user memory */
    char name[MC_NFC_NAME_MAX]; /* "NTAG215", "MIFARE Classic 1K", ... */
} mc_nfc_tag_t;

/** MIFARE Classic key; NULL in the calls means key A FF FF FF FF FF FF. */
typedef struct {
    uint8_t bytes[6];
    bool key_b;
} mc_nfc_key_t;

typedef enum {
    MC_NFC_EMU_OFF = 0,
    MC_NFC_EMU_WAITING, /* no reader in range */
    MC_NFC_EMU_ACTIVE,  /* a reader talks to the emulated tag */
} mc_nfc_emu_state_t;

typedef struct {
    mc_nfc_emu_state_t state;
    uint32_t reads; /* how often a reader picked the tag since the start */
    char owner[MC_APP_ID_MAX];
} mc_nfc_emu_status_t;

typedef struct {
    void *ctx;
    /** Field on, looks for a tag for up to @p timeout_ms and selects it.
     *  MC_ERR_NOT_FOUND if none answered. */
    mc_err_t (*detect)(void *ctx, uint32_t timeout_ms, mc_nfc_tag_t *out);
    /** NDEF message (without TLV) of the selected tag. MC_ERR_NOT_FOUND: none on it. */
    mc_err_t (*ndef_read)(void *ctx, uint8_t *buf, size_t size, size_t *len);
    /** Writes an NDEF message, formatting the tag for NDEF if needed. */
    mc_err_t (*ndef_write)(void *ctx, const uint8_t *msg, size_t len);
    /** One block of block_size bytes; @p key for MIFARE Classic (never NULL there). */
    mc_err_t (*block_read)(void *ctx, uint16_t block, const mc_nfc_key_t *key, uint8_t *out);
    mc_err_t (*block_write)(void *ctx, uint16_t block, const mc_nfc_key_t *key, const uint8_t *data);
    /** Switches the field off. */
    void (*field_off)(void *ctx);
    /** Starts emulating an NTAG215 with @p mem (135 pages, the service keeps it). Optional. */
    mc_err_t (*emulate_start)(void *ctx, const uint8_t uid[7], uint8_t *mem, size_t size);
    /** Answers the reader for about @p ms; returns the mc_nfc_emu_state_t. */
    int (*emulate_run)(void *ctx, uint32_t ms);
    void (*emulate_stop)(void *ctx);
} mc_nfc_backend_t;

/** Plugs in the backend (NULL: no NFC). */
mc_err_t mc_nfc_init(const mc_nfc_backend_t *backend);
bool mc_nfc_ready(void);

/**
 * Looks for a tag for up to @p timeout_ms (at most MC_NFC_SCAN_MAX_MS) and
 * makes it the current tag of @p owner. MC_ERR_NOT_FOUND if none is there,
 * MC_ERR_INVALID_STATE while the device emulates a tag.
 */
mc_err_t mc_nfc_scan(const char *owner, uint32_t timeout_ms, mc_nfc_tag_t *out);

/* The following work on the current tag of @p owner (MC_ERR_INVALID_STATE
 * without one; MC_ERR_IO if it left the field). */

/** NDEF message of the tag. MC_ERR_NOT_FOUND if it holds none,
 *  MC_ERR_BUF_TOO_SMALL if it is larger than @p size (*len says how large). */
mc_err_t mc_nfc_ndef_read(const char *owner, uint8_t *buf, size_t size, size_t *len);
/** Writes an NDEF message (at most MC_NFC_NDEF_MAX bytes and the tag's memory). */
mc_err_t mc_nfc_ndef_write(const char *owner, const uint8_t *msg, size_t len);

/** Reads block @p block (block_size bytes). */
mc_err_t mc_nfc_block_read(const char *owner, uint16_t block, const mc_nfc_key_t *key, uint8_t *out, size_t size,
                           size_t *got);
/**
 * Writes block @p block (exactly block_size bytes). Blocks that could lock or
 * break the tag are refused with MC_ERR_INVALID_ARG: the UID, lock, capability
 * and configuration pages of NTAG/Ultralight, block 0 and the sector trailers
 * (keys, access bits) of MIFARE Classic.
 */
mc_err_t mc_nfc_block_write(const char *owner, uint16_t block, const mc_nfc_key_t *key, const uint8_t *data,
                            size_t len);
/** True if mc_nfc_block_write() refuses @p block of @p tag. */
bool mc_nfc_block_protected(const mc_nfc_tag_t *tag, uint16_t block);

/**
 * Emulates an NTAG215 holding @p ndef (at most MC_NFC_EMU_NDEF_MAX bytes)
 * for @p owner; a running emulation of the same owner gets the new message.
 * MC_ERR_INVALID_STATE while another app emulates, MC_ERR_NOT_SUPPORTED
 * without emulation in the backend.
 */
mc_err_t mc_nfc_emulate_start(const char *owner, const uint8_t *ndef, size_t len);
/** Stops the emulation of @p owner (NULL: of anyone). */
mc_err_t mc_nfc_emulate_stop(const char *owner);
void mc_nfc_emulate_status(mc_nfc_emu_status_t *out);

/** An app ended: drops its current tag and stops its emulation. */
void mc_nfc_release(const char *owner);

/** NTAG215 memory (540 bytes: UID, capability container, NDEF TLV, config)
 *  as the emulation uses it. */
#define MC_NFC_NTAG215_BYTES 540
mc_err_t mc_nfc_ntag215_image(const uint8_t uid[7], const uint8_t *ndef, size_t len, uint8_t *mem, size_t size);

#ifdef __cplusplus
}
#endif
