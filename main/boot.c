#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_clock.h"
#include "app_hello.h"
#include "app_notes.h"
#include "app_settings.h"
#include "mc_boot.h"
#include "mc_clock.h"
#include "mc_display.h"
#include "mc_frontlight.h"
#include "mc_gate_os.h"
#include "mc_log.h"
#include "mc_notify.h"
#include "mc_settings.h"
#include "mc_shell.h"

#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#endif

static const char *TAG = "boot";

static const char *os_version(void)
{
#ifdef ESP_PLATFORM
    return esp_app_get_description()->version;
#else
    return MC_OS_VERSION;
#endif
}

/* ---- glue between gate ops and services ---------------------------------- */

static mc_err_t display_full_refresh(void)
{
    if (!mc_display_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_display_ui_lock();
    mc_err_t err = mc_display_flush(true, NULL);
    mc_display_ui_unlock();
    return err;
}

static mc_err_t frontlight_get(bool *on, int *level)
{
    mc_frontlight_get(on, level);
    return MC_OK;
}

static mc_err_t sysinfo(mc_sysinfo_t *out)
{
    memset(out, 0, sizeof(*out));
    snprintf(out->os_version, sizeof(out->os_version), "%s", os_version());
    out->abi_major = MC_GATE_ABI_MAJOR;
    out->abi_minor = MC_GATE_ABI_MINOR;
    out->uptime_s = (uint32_t)(mc_clock_uptime_ms() / 1000);
    out->apps_registered = (uint32_t)mc_shell_app_count();
    out->apps_running = (uint32_t)mc_shell_running_count();
    out->notifications = (uint32_t)mc_notify_count();
    return MC_OK;
}

static const mc_shell_app_t s_builtin_apps[] = {
    {.manifest = &app_clock_manifest, .main = app_clock_main},
    {.manifest = &app_hello_manifest, .main = app_hello_main},
    {.manifest = &app_notes_manifest, .main = app_notes_main},
    {.manifest = &app_settings_manifest, .main = app_settings_main},
};

void mc_boot(const mc_board_t *board)
{
    mc_clock_init();
    MC_LOGI(TAG, "Mosscode %s, gate ABI %d.%d", os_version(), MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR);

    mc_err_t err = mc_settings_init();
    if (err != MC_OK) {
        MC_LOGE(TAG, "settings unavailable: %s", mc_err_name(err));
    }

    if (board && board->panel) {
        err = mc_display_init(board->panel);
        if (err != MC_OK) {
            MC_LOGE(TAG, "display unavailable: %s", mc_err_name(err));
        }
    } else {
        MC_LOGI(TAG, "no display panel yet");
    }
    mc_frontlight_init(board ? board->frontlight : NULL);

    mc_gate_ops_t ops = {
        .kv_get = mc_settings_get,
        .kv_set = mc_settings_set,
        .time_now_ms = mc_clock_uptime_ms,
        .notify_post = mc_notify_post,
        .display_full_refresh = display_full_refresh,
        .time_local = mc_clock_now,
        .frontlight_set = mc_frontlight_set,
        .frontlight_get = frontlight_get,
        .sysinfo = sysinfo,
    };
    mc_shell_fill_gate_ops(&ops); /* UI ops: callbacks of the shell (L5) */
    if (mc_gate_init(&ops) != MC_OK) {
        abort();
    }

    for (size_t i = 0; i < sizeof(s_builtin_apps) / sizeof(s_builtin_apps[0]); i++) {
        err = mc_shell_register(&s_builtin_apps[i]);
        if (err != MC_OK) {
            MC_LOGE(TAG, "cannot register %s: %s", s_builtin_apps[i].manifest->id, mc_err_name(err));
        }
    }
    if (mc_display_ready()) {
        mc_shell_ui_start();
        mc_display_ui_render_now();
    }
}
