/* NFC for the simulator: a few simulated tags, one of them in the field at a
 * time (key 'n' in the window, or the demo), and card emulation that a
 * simulated phone reads. */
#pragma once

#include "mc_nfc.h"

enum {
    SIM_NFC_NONE = -1,
    SIM_NFC_NTAG215 = 0, /* NDEF: a text and a link */
    SIM_NFC_CLASSIC_1K,  /* MIFARE Classic 1K, default keys, sector 15 with key A 4D 4F 53 53 43 44 */
    SIM_NFC_ICODE_SLIX,  /* ISO 15693, formatted for NDEF, empty */
    SIM_NFC_COUNT,
};

void sim_nfc_backend(mc_nfc_backend_t *out);
/** Puts tag @p which in the field (SIM_NFC_NONE: takes it away). Any thread. */
void sim_nfc_place(int which);
int sim_nfc_placed(void);
/** The next tag in the field, after the last none. */
void sim_nfc_next(void);
/** A simulated phone reads the emulated tag. Returns its NDEF message length
 *  (copied to @p buf), or -1 if nothing is emulated. */
int sim_nfc_phone_read(uint8_t *buf, size_t size);
/** NDEF message on a simulated tag (for the demo): length, or -1 without one. */
int sim_nfc_tag_ndef(int which, uint8_t *buf, size_t size);
