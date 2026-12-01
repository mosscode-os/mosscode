#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const mc_app_manifest_t app_reader_manifest;

/** Reader: EPUB and plain-text books from the card's books folder, set with
 *  the FreeInkBook engine and shown page by page on the canvas. */
mc_err_t app_reader_main(mc_app_t *app);

#ifdef __cplusplus
}
#endif
