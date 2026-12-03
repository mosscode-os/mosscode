#pragma once

#include "mc_boot.h"

/**
 * Brings up the PaperMono hardware (I2C, IO expander, power IC, RTC, touch,
 * E-paper) and returns the board description for mc_boot(). Parts that do
 * not answer are left out (logged), so the OS still starts.
 */
const mc_board_t *mc_board_papermono_init(void);

/** Starts the task that notices a microSD card being taken out or put in; call after mc_boot(). */
void mc_board_papermono_start_sd_watch(void);

/** Starts the touch polling task; call after mc_boot(). */
void mc_board_papermono_start_touch(void);
