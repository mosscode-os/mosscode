#pragma once

#include "mc_display.h"
#include "mc_frontlight.h"

/** Hardware the boot plugs into the services; NULL entries = not present. */
typedef struct {
    const mc_display_panel_t *panel;
    const mc_frontlight_backend_t *frontlight;
} mc_board_t;

/**
 * Starts the OS: services, gate, shell with the built-in apps. Returns after
 * they are started. @p board may be NULL (device before wave 1).
 */
void mc_boot(const mc_board_t *board);
