/* LoRa radio for the simulator: UDP multicast on this computer, so several
 * simulators hear each other. Airtime is simulated from the radio settings. */
#pragma once

#include "mc_radio.h"

/* Fills @p out; false if no socket could be opened. */
bool sim_radio_backend(mc_radio_backend_t *out);
