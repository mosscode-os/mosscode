#pragma once

#include "mc_display.h"
#include "mc_alarm.h"
#include "mc_frontlight.h"
#include "mc_power.h"
#include "mc_nfc.h"
#include "mc_radio.h"

/** Hardware the boot plugs into the services; NULL entries = not present.
 *  The microSD card is mounted by the board before mc_boot() (mc_fs). */
typedef struct {
    const mc_display_panel_t *panel;
    const mc_frontlight_backend_t *frontlight;
    const mc_power_backend_t *power; /* sleep and battery */
    const mc_alarm_backend_t *alarm; /* buzzer */
    const mc_radio_backend_t *radio; /* LoRa */
    const mc_nfc_backend_t *nfc;     /* NFC reader and card emulation */
    /* Ed25519 keys of the trusted app catalogs (32 bytes each). */
    const uint8_t (*catalog_keys)[32];
    size_t catalog_key_count;
} mc_board_t;

/**
 * Starts the OS: services, gate, shell with the built-in apps. Returns after
 * they are started. @p board may be NULL (device before wave 1).
 */
void mc_boot(const mc_board_t *board);

/**
 * The board mounted (or unmounted) the microSD card while the OS runs: apps,
 * language and keyboard packs on the card are scanned again (running apps
 * stay), and the mesh services merge their stored messages. Call from a task
 * that may block for seconds, not under other locks.
 */
void mc_boot_sd_changed(bool present);
