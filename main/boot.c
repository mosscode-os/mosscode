#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_clock.h"
#include "app_hello.h"
#include "app_meshcore.h"
#include "app_notes.h"
#include "app_settings.h"
#include "app_store.h"
#include "mc_alarm.h"
#include "mc_boot.h"
#include "mc_clock.h"
#include "mc_crash.h"
#include "mc_display.h"
#include "mc_frontlight.h"
#include "mc_fs.h"
#include "mc_gate_os.h"
#include "mc_log.h"
#include "mc_mesh.h"
#include "mc_notify.h"
#include "mc_pkg.h"
#include "mc_settings.h"
#include "mc_shell.h"
#include "mc_wasm.h"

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

/* Files of apps (mc_fs knows the folders; the gate's area values match). */
static mc_err_t fs_read(const char *app_id, mc_fs_area_t area, const char *name, uint32_t offset, void *buf,
                        size_t size, size_t *got)
{
    return mc_fs_app_read(app_id, (int)area, name, offset, buf, size, got);
}

static mc_err_t fs_size(const char *app_id, mc_fs_area_t area, const char *name, uint32_t *size)
{
    return mc_fs_app_size(app_id, (int)area, name, size);
}

static mc_err_t fs_list(const char *app_id, mc_fs_area_t area, uint32_t index, char *name, size_t name_size,
                        uint32_t *size)
{
    return mc_fs_app_list(app_id, (int)area, index, name, name_size, size);
}

/* Alarms (the gate type has the same fields as the service's). */
static mc_err_t alarm_get(int index, mc_gate_alarm_t *out)
{
    mc_alarm_t a;
    mc_err_t err = mc_alarm_get(index, &a);
    if (err == MC_OK) {
        *out = (mc_gate_alarm_t){.used = a.used, .on = a.on, .hour = a.hour, .minute = a.minute, .days = a.days};
    }
    return err;
}

static mc_err_t alarm_set(int index, const mc_gate_alarm_t *in)
{
    mc_alarm_t a = {.used = in->used, .on = in->on, .hour = in->hour, .minute = in->minute, .days = in->days};
    return mc_alarm_set(index, &a);
}

static mc_err_t timer_stop(void)
{
    mc_alarm_timer_stop();
    return MC_OK;
}

static mc_err_t timer_left(uint32_t *seconds)
{
    *seconds = mc_alarm_timer_left_s();
    return MC_OK;
}

/* Mesh (gate types have the same fields as the service's). */
static mc_err_t mesh_info(mc_gate_mesh_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->ready = mc_mesh_ready();
    if (!out->ready) {
        return MC_OK;
    }
    mc_mesh_get_name(out->name, sizeof(out->name));
    mc_mesh_self_key(out->key);
    out->contacts = (uint32_t)mc_mesh_contact_count();
    out->messages = (uint32_t)mc_mesh_message_count();
    mc_mesh_message_t m;
    if (mc_mesh_message_get(0, &m) == MC_OK) {
        out->newest = m.seq;
    }
    return MC_OK;
}

static mc_err_t mesh_contact(uint32_t index, mc_gate_mesh_contact_t *out)
{
    mc_mesh_contact_t c;
    mc_err_t err = mc_mesh_contact_get(index, &c);
    if (err == MC_OK) {
        memset(out, 0, sizeof(*out));
        memcpy(out->name, c.name, sizeof(out->name));
        memcpy(out->key, c.key, sizeof(out->key));
        out->type = c.type;
        out->hops = c.hops;
        out->heard = c.heard;
    }
    return err;
}

static void gate_message(const mc_mesh_message_t *m, mc_gate_mesh_message_t *out)
{
    memset(out, 0, sizeof(*out));
    out->seq = m->seq;
    out->time = m->time;
    out->channel = m->channel;
    memcpy(out->key, m->key, sizeof(out->key));
    memcpy(out->peer, m->peer, sizeof(out->peer));
    out->state = m->state;
    memcpy(out->text, m->text, sizeof(out->text));
}

static mc_err_t mesh_message(uint32_t index, mc_gate_mesh_message_t *out)
{
    mc_mesh_message_t m;
    mc_err_t err = mc_mesh_message_get(index, &m);
    if (err == MC_OK) {
        gate_message(&m, out);
    }
    return err;
}

static mc_err_t mesh_message_ex(uint32_t index, mc_gate_mesh_message_ex_t *out)
{
    mc_mesh_message_t m;
    mc_err_t err = mc_mesh_message_get(index, &m);
    if (err == MC_OK) {
        gate_message(&m, &out->m);
        out->hops = m.hops;
        out->snr_x4 = m.snr_x4;
        out->repeats = m.repeats;
        out->attempt = m.attempt;
        out->flags = m.flags;
    }
    return err;
}

static mc_err_t mesh_contact_info(const uint8_t key[MC_GATE_MESH_KEY_LEN], mc_gate_mesh_contact_info_t *out)
{
    mc_mesh_contact_info_t c;
    mc_err_t err = mc_mesh_contact_info(key, &c);
    if (err == MC_OK) {
        memset(out, 0, sizeof(*out));
        memcpy(out->name, c.name, sizeof(out->name));
        memcpy(out->pub, c.pub, sizeof(out->pub));
        out->type = c.type;
        out->flags = c.flags;
        out->path_len = c.path_len;
        out->hash_size = c.hash_size;
        memcpy(out->path, c.path, sizeof(out->path));
        out->lat_e6 = c.lat_e6;
        out->lon_e6 = c.lon_e6;
        out->advert_time = c.advert_time;
        out->heard = c.heard;
    }
    return err;
}

static mc_err_t mesh_channel_prefs(uint8_t slot, mc_gate_mesh_channel_prefs_t *out)
{
    mc_mesh_channel_prefs_t p;
    mc_err_t err = mc_mesh_channel_prefs(slot, &p);
    if (err == MC_OK) {
        *out = (mc_gate_mesh_channel_prefs_t){.notify = p.notify, .keep_days = p.keep_days};
    }
    return err;
}

static mc_err_t mesh_channel_set_prefs(uint8_t slot, const mc_gate_mesh_channel_prefs_t *in)
{
    mc_mesh_channel_prefs_t p = {.notify = in->notify, .keep_days = in->keep_days};
    return mc_mesh_channel_set_prefs(slot, &p);
}

static mc_err_t mesh_blocked(uint32_t index, char name[32])
{
    return mc_mesh_blocked(index, name);
}

static mc_err_t mesh_prefs(mc_gate_mesh_prefs_t *out)
{
    if (!mc_mesh_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mesh_prefs_t p;
    mc_mesh_get_prefs(&p);
    *out = (mc_gate_mesh_prefs_t){.notify_new_contacts = p.notify_new_contacts};
    return MC_OK;
}

static mc_err_t mesh_set_prefs(const mc_gate_mesh_prefs_t *in)
{
    mc_mesh_prefs_t p = {.notify_new_contacts = in->notify_new_contacts};
    return mc_mesh_set_prefs(&p);
}

static mc_err_t mesh_self_pub(uint8_t out[32])
{
    if (!mc_mesh_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mesh_self_pub(out);
    return MC_OK;
}

static mc_err_t mesh_send_channel(uint32_t slot, const char *text)
{
    return mc_mesh_send_channel((uint8_t)slot, text);
}

static mc_err_t mesh_channel(uint32_t slot, mc_gate_mesh_channel_t *out)
{
    mc_mesh_channel_t c;
    mc_err_t err = mc_mesh_channel_get((uint8_t)slot, &c);
    if (err == MC_OK) {
        memset(out, 0, sizeof(*out));
        memcpy(out->name, c.name, sizeof(out->name));
        memcpy(out->psk, c.psk, sizeof(out->psk));
    }
    return err;
}

static mc_err_t mesh_channel_add(const char *name, const char *psk, uint32_t *slot)
{
    uint8_t s = 0;
    mc_err_t err = mc_mesh_channel_add(name, psk, &s);
    if (err == MC_OK && slot) {
        *slot = s;
    }
    return err;
}

static mc_err_t mesh_channel_remove(uint32_t slot)
{
    return mc_mesh_channel_remove((uint8_t)slot);
}

static mc_err_t radio_get(mc_gate_radio_t *out)
{
    mc_radio_config_t c;
    mc_radio_stats_t st;
    mc_radio_get_config(&c);
    mc_radio_get_stats(&st);
    *out = (mc_gate_radio_t){
        .freq_khz = c.freq_khz,
        .bw_x10 = c.bw_x10,
        .sf = c.sf,
        .cr = c.cr,
        .tx_dbm = c.tx_dbm,
        .ready = mc_radio_ready(),
        .rx = st.rx,
        .tx = st.tx,
        .last_rssi = (int16_t)st.last_rssi,
        .last_snr = (int8_t)st.last_snr,
    };
    return MC_OK;
}

static mc_err_t radio_set(const mc_gate_radio_t *in)
{
    mc_radio_config_t c = {
        .freq_khz = in->freq_khz,
        .bw_x10 = in->bw_x10,
        .sf = in->sf,
        .cr = in->cr,
        .tx_dbm = in->tx_dbm,
        .preamble = in->sf <= 8 ? 32 : 16, /* as MeshCore */
    };
    return mc_radio_set_config(&c);
}

static mc_err_t power_info(mc_power_info_t *out)
{
    mc_power_battery_t b;
    mc_power_battery(&b);
    out->battery_percent = (int16_t)b.percent;
    out->battery_mv = (int16_t)b.mv;
    out->charging = (int8_t)b.charging;
    out->idle_s = mc_power_idle_timeout_s();
    return MC_OK;
}

static mc_err_t devmode_get(bool *on)
{
    *on = mc_pkg_dev_mode();
    return MC_OK;
}

/* Package manager hooks: a package becomes a WebAssembly app in the shell. */
static mc_err_t pkg_add(const mc_app_manifest_t *m, uint32_t module_size, mc_pkg_load_t load)
{
    mc_wasm_app_t wa = {.manifest = m, .module_size = module_size, .load = load};
    mc_err_t err = mc_wasm_register(&wa);
    if (err != MC_OK) {
        return err;
    }
    mc_shell_app_t sa = {.manifest = m, .main = mc_wasm_app_main, .kill = mc_wasm_terminate};
    err = mc_shell_register(&sa);
    if (err != MC_OK) {
        mc_wasm_unregister(m->id);
    }
    return err;
}

static mc_err_t pkg_remove(const char *app_id)
{
    mc_err_t err = mc_shell_unregister(app_id);
    if (err == MC_OK || err == MC_ERR_NOT_FOUND) {
        mc_wasm_unregister(app_id);
    }
    return err == MC_ERR_NOT_FOUND ? MC_OK : err;
}

static const mc_shell_app_t s_builtin_apps[] = {
    {.manifest = &app_clock_manifest, .main = app_clock_main},
    {.manifest = &app_hello_manifest, .main = app_hello_main},
    {.manifest = &app_notes_manifest, .main = app_notes_main},
    {.manifest = &app_settings_manifest, .main = app_settings_main},
    {.manifest = &app_store_manifest, .main = app_store_main},
    {.manifest = &app_meshcore_manifest, .main = app_meshcore_main},
};

void mc_boot(const mc_board_t *board)
{
    mc_clock_init();
    MC_LOGI(TAG, "Mosscode %s, gate ABI %d.%d", os_version(), MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR);

    mc_err_t err = mc_settings_init();
    if (err != MC_OK) {
        MC_LOGE(TAG, "settings unavailable: %s", mc_err_name(err));
    }
    mc_crash_boot();

    if (board && board->panel) {
        err = mc_display_init(board->panel);
        if (err == MC_OK) {
            err = mc_display_refresh_start_task(); /* the UI keeps running while the panel refreshes */
        }
        if (err != MC_OK) {
            MC_LOGE(TAG, "display unavailable: %s", mc_err_name(err));
        }
    } else {
        MC_LOGI(TAG, "no display panel yet");
    }
    mc_frontlight_init(board ? board->frontlight : NULL);
    err = mc_alarm_init(board ? board->alarm : NULL, app_clock_manifest.id);
    if (err != MC_OK) {
        MC_LOGE(TAG, "alarms: %s", mc_err_name(err));
    }
    /* LoRa and MeshCore */
    err = mc_radio_init(board ? board->radio : NULL);
    if (err == MC_OK && mc_radio_ready()) {
        mc_mesh_config_t mc = {.owner_app = app_meshcore_manifest.id, .default_name = NULL};
        err = mc_mesh_init(&mc);
    }
    if (err != MC_OK) {
        MC_LOGE(TAG, "radio/mesh: %s", mc_err_name(err));
    }
    err = mc_power_init(board ? board->power : NULL);
    if (err != MC_OK) {
        MC_LOGE(TAG, "power service: %s", mc_err_name(err));
    }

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
        .devmode_get = devmode_get,
        .devmode_set = mc_pkg_set_dev_mode,
        .store_load = mc_pkg_store_load,
        .store_entry = mc_pkg_store_entry,
        .store_installed = mc_pkg_store_installed,
        .store_install = mc_pkg_store_install,
        .store_remove = mc_pkg_store_remove,
        .power_info = power_info,
        .power_set_idle = mc_power_set_idle_timeout_s,
        .power_sleep = mc_power_sleep_now,
        .fs_read = fs_read,
        .fs_size = fs_size,
        .fs_list = fs_list,
        .fs_write = mc_fs_app_write,
        .fs_remove = mc_fs_app_remove,
        .alarm_get = alarm_get,
        .alarm_set = alarm_set,
        .timer_start = mc_alarm_timer_start,
        .timer_stop = timer_stop,
        .timer_left = timer_left,
        .mesh_info = mesh_info,
        .mesh_contact = mesh_contact,
        .mesh_message = mesh_message,
        .mesh_send = mc_mesh_send,
        .mesh_send_channel = mesh_send_channel,
        .mesh_advert = mc_mesh_advert,
        .mesh_set_name = mc_mesh_set_name,
        .mesh_contact_remove = mc_mesh_contact_remove,
        .mesh_channel = mesh_channel,
        .mesh_channel_add = mesh_channel_add,
        .mesh_channel_remove = mesh_channel_remove,
        .mesh_message_ex = mesh_message_ex,
        .mesh_mark_read = mc_mesh_mark_read,
        .mesh_message_delete = mc_mesh_message_delete,
        .mesh_chat_clear = mc_mesh_chat_clear,
        .mesh_resend = mc_mesh_resend,
        .mesh_contact_info = mesh_contact_info,
        .mesh_contact_set_flags = mc_mesh_contact_set_flags,
        .mesh_reset_path = mc_mesh_reset_path,
        .mesh_channel_rename = mc_mesh_channel_rename,
        .mesh_channel_prefs = mesh_channel_prefs,
        .mesh_channel_set_prefs = mesh_channel_set_prefs,
        .mesh_block = mc_mesh_block,
        .mesh_blocked = mesh_blocked,
        .mesh_prefs = mesh_prefs,
        .mesh_set_prefs = mesh_set_prefs,
        .mesh_advert_local = mc_mesh_advert_local,
        .mesh_self_pub = mesh_self_pub,
        .time_from_epoch = mc_clock_local,
        .radio_get = radio_get,
        .radio_set = radio_set,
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
    /* WebAssembly apps come from the microSD card (store or developer mode). */
    err = mc_wasm_init();
    if (err != MC_OK) {
        MC_LOGE(TAG, "WebAssembly runtime unavailable: %s", mc_err_name(err));
    } else {
        /* Apps on the microSD card (needs the runtime). */
        mc_pkg_config_t pc = {
            .keys = board ? board->catalog_keys : NULL,
            .key_count = board ? board->catalog_key_count : 0,
            .hooks = {.add = pkg_add, .remove = pkg_remove},
        };
        err = mc_pkg_init(&pc);
        if (err == MC_OK) {
            err = mc_pkg_scan();
        }
        if (err != MC_OK) {
            MC_LOGE(TAG, "apps on the card unavailable: %s", mc_err_name(err));
        }
    }

    if (mc_display_ready()) {
        mc_shell_ui_start();
        mc_display_ui_render_now();
    }
}
