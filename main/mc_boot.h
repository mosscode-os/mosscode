#pragma once

#include "mc_display.h"

/**
 * Starts the OS: services, gate, built-in apps. Returns after they are started.
 * @p panel is the display panel, or NULL while there is none (device before wave 1).
 */
void mc_boot(const mc_display_panel_t *panel);
