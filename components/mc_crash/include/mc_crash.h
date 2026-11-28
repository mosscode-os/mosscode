/*
 * Crash book (L3). Stored in the settings, so it survives reboots:
 *   - boot counter
 *   - per app the boots of its last two crashes
 * An app is in safe mode when it crashed twice within the last three boots
 * (this boot included); in safe mode it may not run in the background.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_CRASH_SAFE_CRASHES 2
#define MC_CRASH_SAFE_BOOTS   3

/** Counts this boot. Call once per boot, after mc_settings_init(). */
mc_err_t mc_crash_boot(void);

/** Number of this boot (1 = first), 0 before mc_crash_boot(). */
uint32_t mc_crash_boot_number(void);

/** Notes a crash of @p app_id in this boot. */
mc_err_t mc_crash_record(const char *app_id);

/** True if the app crashed MC_CRASH_SAFE_CRASHES times within MC_CRASH_SAFE_BOOTS boots. */
bool mc_crash_safe_mode(const char *app_id);

/** Forgets the crashes of an app (e.g. after an update). */
mc_err_t mc_crash_clear(const char *app_id);

#ifdef __cplusplus
}
#endif
