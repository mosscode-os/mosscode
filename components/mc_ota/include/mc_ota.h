/*
 * OS updates over the network (L3), A/B slots with rollback.
 *
 * A release has os.json and os.json.sig next to the firmware image:
 *   {"version": "0.38.0", "abi": "0.23", "file": "mosscode-0.38.0.bin",
 *    "size": 1234567, "sha256": "<64 hex digits>"}
 * os.json.sig is an Ed25519 signature (hex) over the SHA-256 of os.json,
 * made with a trusted catalog key (spore os-manifest). The image is written
 * into the other slot while its SHA-256 is computed; only if it matches the
 * signed one does the device boot it. The new OS confirms itself after a
 * good start (mc_ota_confirm); a crash before that boots the old slot again.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_OTA_URL_DEFAULT "https://github.com/mosscode-os/mosscode/releases/latest/download/os.json"
#define MC_OTA_VERSION_MAX 16
#define MC_OTA_IMAGE_MAX (4u * 1024u * 1024u) /* one slot */

typedef enum {
    MC_OTA_IDLE = 0,
    MC_OTA_CHECKING,
    MC_OTA_UP_TO_DATE,
    MC_OTA_AVAILABLE,   /* a newer, correctly signed version */
    MC_OTA_DOWNLOADING,
    MC_OTA_READY,       /* written and checked; starts with the restart */
    MC_OTA_FAILED,      /* error says why */
} mc_ota_state_t;

typedef struct {
    mc_ota_state_t state;
    char current[MC_OTA_VERSION_MAX];
    char available[MC_OTA_VERSION_MAX];
    uint32_t size;  /* bytes of the image */
    uint32_t done;  /* bytes written so far */
    mc_err_t error; /* of the last check or install */
} mc_ota_info_t;

/** @p keys: trusted Ed25519 keys (the catalog keys); @p version: this OS. */
mc_err_t mc_ota_init(const uint8_t (*keys)[32], size_t key_count, const char *version);

/** Where os.json comes from (stored; NULL or "" = the official release). */
mc_err_t mc_ota_set_url(const char *url);
void mc_ota_url(char *out, size_t size);

/** Loads and checks os.json (blocks; needs the network). */
mc_err_t mc_ota_check(void);

/** Downloads, checks and activates the available version (blocks for minutes). */
mc_err_t mc_ota_install(void);

mc_err_t mc_ota_info(mc_ota_info_t *out);

/** Restarts into the new version (after MC_OTA_READY). */
mc_err_t mc_ota_restart(void);

/** The running OS started well: keep it (else the next reset goes back). */
void mc_ota_confirm(void);

/* Ports: the other slot on the device, a file on the host. */
mc_err_t mc_ota_port_begin(uint32_t size);
mc_err_t mc_ota_port_write(const void *data, size_t len);
mc_err_t mc_ota_port_end(bool commit); /* commit: make it the next boot */
mc_err_t mc_ota_port_restart(void);
void mc_ota_port_confirm(void);

#ifdef __cplusplus
}
#endif
