#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const mc_app_manifest_t app_nfc_manifest;

/** NFC: reads cards and tags (type, UID, NDEF content, memory), writes
 *  texts, links and contacts, and emulates a tag that a phone reads. */
mc_err_t app_nfc_main(mc_app_t *app);

#ifdef __cplusplus
}
#endif
