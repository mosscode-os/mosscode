#include <stdlib.h>

#include "app_hello.h"
#include "mc_boot.h"
#include "lvgl.h"
#include "mc_display.h"
#include "mc_gate_os.h"
#include "mc_log.h"
#include "mc_settings.h"
#include "mc_tasks.h"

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

/* Placeholder until the notify service with status bar exists (wave 2). */
static mc_err_t notify_post(const char *app_id, const char *text)
{
    MC_LOGI("notify", "[%s] %s", app_id, text);
    return MC_OK;
}

static void hello_task(void *arg)
{
    mc_app_t *app = arg;
    mc_err_t err = app_hello_main(app);
    if (err != MC_OK) {
        MC_LOGW(TAG, "%s ended with %s", mc_gate_app_id(app), mc_err_name(err));
    }
    mc_gate_app_close(app);
}

static void start_builtin(const mc_app_manifest_t *m, void (*fn)(void *))
{
    mc_app_t *app = NULL;
    mc_err_t err = mc_gate_app_open(m, &app);
    if (err != MC_OK) {
        MC_LOGE(TAG, "cannot open %s: %s", m->id, mc_err_name(err));
        return;
    }
    mc_task_params_t p = {
        .owner = m->id,
        .name = m->name,
        .fn = fn,
        .arg = app,
        .stack_bytes = m->stack_kib * 1024u,
        .priority = 5,
    };
    err = mc_tasks_start(&p);
    if (err != MC_OK) {
        mc_gate_app_close(app);
    }
}

/* Boot screen until the shell exists (wave 2): black status bar with the OS
 * name and version on a white page. */
static void show_boot_screen(void)
{
    mc_display_ui_lock();
    lv_obj_t *bar = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, MC_DISPLAY_W, 48);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text_fmt(title, "Mosscode %s", os_version());
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 16, 0);
    mc_display_ui_unlock();

    mc_display_ui_render_now();
}

void mc_boot(const mc_display_panel_t *panel)
{
    MC_LOGI(TAG, "Mosscode %s, gate ABI %d.%d", os_version(), MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR);

    mc_err_t err = mc_settings_init();
    if (err != MC_OK) {
        MC_LOGE(TAG, "settings unavailable: %s", mc_err_name(err));
    }

    if (panel) {
        err = mc_display_init(panel);
        if (err == MC_OK) {
            show_boot_screen();
        } else {
            MC_LOGE(TAG, "display unavailable: %s", mc_err_name(err));
        }
    } else {
        MC_LOGI(TAG, "no display panel yet");
    }

    static const mc_gate_ops_t ops = {
        .kv_get = mc_settings_get,
        .kv_set = mc_settings_set,
        .time_now_ms = time_now_ms,
        .notify_post = notify_post,
    };
    if (mc_gate_init(&ops) != MC_OK) {
        abort();
    }

    start_builtin(&app_hello_manifest, hello_task);
}
