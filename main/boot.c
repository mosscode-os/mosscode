#include <stdlib.h>

#include "app_hello.h"
#include "mc_boot.h"
#include "mc_display.h"
#include "mc_gate_os.h"
#include "mc_log.h"
#include "mc_notify.h"
#include "mc_settings.h"
#include "mc_shell.h"

#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#include "esp_timer.h"
#else
#include <time.h>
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

static int64_t time_now_ms(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time() / 1000;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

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

static const mc_shell_app_t s_builtin_apps[] = {
    {.manifest = &app_hello_manifest, .main = app_hello_main},
};

void mc_boot(const mc_display_panel_t *panel)
{
    MC_LOGI(TAG, "Mosscode %s, gate ABI %d.%d", os_version(), MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR);

    mc_err_t err = mc_settings_init();
    if (err != MC_OK) {
        MC_LOGE(TAG, "settings unavailable: %s", mc_err_name(err));
    }

    if (panel) {
        err = mc_display_init(panel);
        if (err != MC_OK) {
            MC_LOGE(TAG, "display unavailable: %s", mc_err_name(err));
        }
    } else {
        MC_LOGI(TAG, "no display panel yet");
    }

    static const mc_gate_ops_t ops = {
        .kv_get = mc_settings_get,
        .kv_set = mc_settings_set,
        .time_now_ms = time_now_ms,
        .notify_post = mc_notify_post,
        .display_full_refresh = display_full_refresh,
    };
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

    /* Greeting app runs once at every start. */
    mc_shell_launch(app_hello_manifest.id);
}
