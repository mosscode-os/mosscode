#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc_gate_os.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_mem.h"

struct mc_app {
    bool used;
    const mc_app_manifest_t *manifest;
    mc_mem_quota_t quota;
    uint32_t denied;
    void *writers[MC_GATE_FS_WRITERS]; /* open file writers (gate ABI 0.17), used only by the app's task */
};

static const char *TAG = "mc_gate";

static const mc_gate_op_info_t s_ops_info[MC_OP_COUNT_] = {
    [MC_OP_KV_GET] = {"kv_get", 0},
    [MC_OP_KV_SET] = {"kv_set", 0},
    [MC_OP_TIME_NOW] = {"time_now_ms", 0},
    [MC_OP_NOTIFY_POST] = {"notify_post", MC_CAP_NOTIFY},
    [MC_OP_MEM_ALLOC] = {"mem_alloc", 0},
    [MC_OP_MEM_FREE] = {"mem_free", 0},
    [MC_OP_DISPLAY_FULL_REFRESH] = {"display_full_refresh", MC_CAP_EPD_REFRESH},
    [MC_OP_UI_ADD] = {"ui_add", 0},
    [MC_OP_UI_SET_TEXT] = {"ui_set_text", 0},
    [MC_OP_UI_SET_VALUE] = {"ui_set_value", 0},
    [MC_OP_UI_GET_VALUE] = {"ui_get_value", 0},
    [MC_OP_UI_REMOVE] = {"ui_remove", 0},
    [MC_OP_UI_NEXT_EVENT] = {"ui_next_event", 0},
    [MC_OP_TIME_LOCAL] = {"time_local", 0},
    [MC_OP_FRONTLIGHT_SET] = {"frontlight_set", MC_CAP_FRONTLIGHT},
    [MC_OP_FRONTLIGHT_GET] = {"frontlight_get", MC_CAP_FRONTLIGHT},
    [MC_OP_SYSINFO] = {"sysinfo", MC_CAP_SYSTEM},
    [MC_OP_UI_GET_TEXT] = {"ui_get_text", 0},
    [MC_OP_DEVMODE_GET] = {"devmode_get", MC_CAP_SYSTEM},
    [MC_OP_DEVMODE_SET] = {"devmode_set", MC_CAP_SYSTEM},
    [MC_OP_STORE_LOAD] = {"store_load", MC_CAP_INSTALL},
    [MC_OP_STORE_ENTRY] = {"store_entry", MC_CAP_INSTALL},
    [MC_OP_STORE_INSTALLED] = {"store_installed", MC_CAP_INSTALL},
    [MC_OP_STORE_INSTALL] = {"store_install", MC_CAP_INSTALL},
    [MC_OP_STORE_REMOVE] = {"store_remove", MC_CAP_INSTALL},
    [MC_OP_POWER_INFO] = {"power_info", 0},
    [MC_OP_POWER_SET_IDLE] = {"power_set_idle", MC_CAP_SYSTEM},
    [MC_OP_POWER_SLEEP] = {"power_sleep", MC_CAP_SYSTEM},
    [MC_OP_FS_READ] = {"fs_read", MC_CAP_SD},
    [MC_OP_FS_SIZE] = {"fs_size", MC_CAP_SD},
    [MC_OP_FS_LIST] = {"fs_list", MC_CAP_SD},
    [MC_OP_FS_WRITE] = {"fs_write", MC_CAP_SD},
    [MC_OP_FS_REMOVE] = {"fs_remove", MC_CAP_SD},
    [MC_OP_ALARM_GET] = {"alarm_get", MC_CAP_NOTIFY},
    [MC_OP_ALARM_SET] = {"alarm_set", MC_CAP_NOTIFY},
    [MC_OP_TIMER_START] = {"timer_start", MC_CAP_NOTIFY},
    [MC_OP_TIMER_STOP] = {"timer_stop", MC_CAP_NOTIFY},
    [MC_OP_TIMER_LEFT] = {"timer_left", MC_CAP_NOTIFY},
    [MC_OP_MESH_INFO] = {"mesh_info", MC_CAP_LORA_RX},
    [MC_OP_MESH_CONTACT] = {"mesh_contact", MC_CAP_LORA_RX},
    [MC_OP_MESH_MESSAGE] = {"mesh_message", MC_CAP_LORA_RX},
    [MC_OP_MESH_SEND] = {"mesh_send", MC_CAP_LORA_TX},
    [MC_OP_MESH_SEND_CHANNEL] = {"mesh_send_channel", MC_CAP_LORA_TX},
    [MC_OP_MESH_ADVERT] = {"mesh_advert", MC_CAP_LORA_TX},
    [MC_OP_MESH_SET_NAME] = {"mesh_set_name", MC_CAP_LORA_TX},
    [MC_OP_MESH_CONTACT_REMOVE] = {"mesh_contact_remove", MC_CAP_LORA_TX},
    [MC_OP_MESH_CHANNEL] = {"mesh_channel", MC_CAP_LORA_RX},
    [MC_OP_MESH_CHANNEL_ADD] = {"mesh_channel_add", MC_CAP_LORA_TX},
    [MC_OP_MESH_CHANNEL_REMOVE] = {"mesh_channel_remove", MC_CAP_LORA_TX},
    [MC_OP_RADIO_GET] = {"radio_get", 0},
    [MC_OP_RADIO_SET] = {"radio_set", MC_CAP_SYSTEM},
    [MC_OP_MESH_MESSAGE_EX] = {"mesh_message_ex", MC_CAP_LORA_RX},
    [MC_OP_MESH_MARK_READ] = {"mesh_mark_read", MC_CAP_LORA_RX},
    [MC_OP_MESH_MESSAGE_DELETE] = {"mesh_message_delete", MC_CAP_LORA_TX},
    [MC_OP_MESH_CHAT_CLEAR] = {"mesh_chat_clear", MC_CAP_LORA_TX},
    [MC_OP_MESH_RESEND] = {"mesh_resend", MC_CAP_LORA_TX},
    [MC_OP_MESH_CONTACT_INFO] = {"mesh_contact_info", MC_CAP_LORA_RX},
    [MC_OP_MESH_CONTACT_SET_FLAGS] = {"mesh_contact_set_flags", MC_CAP_LORA_TX},
    [MC_OP_MESH_RESET_PATH] = {"mesh_reset_path", MC_CAP_LORA_TX},
    [MC_OP_MESH_CHANNEL_RENAME] = {"mesh_channel_rename", MC_CAP_LORA_TX},
    [MC_OP_MESH_CHANNEL_PREFS] = {"mesh_channel_prefs", MC_CAP_LORA_RX},
    [MC_OP_MESH_CHANNEL_SET_PREFS] = {"mesh_channel_set_prefs", MC_CAP_LORA_TX},
    [MC_OP_MESH_BLOCK] = {"mesh_block", MC_CAP_LORA_TX},
    [MC_OP_MESH_BLOCKED] = {"mesh_blocked", MC_CAP_LORA_RX},
    [MC_OP_MESH_PREFS] = {"mesh_prefs", MC_CAP_LORA_RX},
    [MC_OP_MESH_SET_PREFS] = {"mesh_set_prefs", MC_CAP_LORA_TX},
    [MC_OP_MESH_ADVERT_LOCAL] = {"mesh_advert_local", MC_CAP_LORA_TX},
    [MC_OP_TIME_FROM_EPOCH] = {"time_from_epoch", 0},
    [MC_OP_MESH_SELF_PUB] = {"mesh_self_pub", MC_CAP_LORA_RX},
    [MC_OP_UI_SET_ICON] = {"ui_set_icon", 0},
    [MC_OP_MESH_CONTACT_ADD] = {"mesh_contact_add", MC_CAP_LORA_TX},
    [MC_OP_MESH_SET_PATH] = {"mesh_set_path", MC_CAP_LORA_TX},
    [MC_OP_MESH_PING] = {"mesh_ping", MC_CAP_LORA_TX},
    [MC_OP_MESH_TRACE] = {"mesh_trace", MC_CAP_LORA_TX},
    [MC_OP_MESH_PROBE] = {"mesh_probe", MC_CAP_LORA_RX},
    [MC_OP_MESH_LOGIN] = {"mesh_login", MC_CAP_LORA_TX},
    [MC_OP_MESH_LOGOUT] = {"mesh_logout", MC_CAP_LORA_TX},
    [MC_OP_MESH_SESSION] = {"mesh_session", MC_CAP_LORA_RX},
    [MC_OP_MESH_REQUEST] = {"mesh_request", MC_CAP_LORA_TX},
    [MC_OP_MESH_REMOTE] = {"mesh_remote", MC_CAP_LORA_RX},
    [MC_OP_MESH_COMMAND] = {"mesh_command", MC_CAP_LORA_TX},
    [MC_OP_MESH_EXPORT] = {"mesh_export", MC_CAP_LORA_TX | MC_CAP_SD},
    [MC_OP_MESH_IMPORT] = {"mesh_import", MC_CAP_LORA_TX | MC_CAP_SD},
    [MC_OP_ASSET_READ] = {"asset_read", 0},
    [MC_OP_ASSET_SIZE] = {"asset_size", 0},
    [MC_OP_CANVAS_SHOW] = {"canvas_show", MC_CAP_CANVAS},
    [MC_OP_CANVAS_DRAW] = {"canvas_draw", MC_CAP_CANVAS},
    [MC_OP_CANVAS_FILL] = {"canvas_fill", MC_CAP_CANVAS},
    [MC_OP_CANVAS_FLUSH] = {"canvas_flush", MC_CAP_CANVAS},
    [MC_OP_POWER_OFF] = {"power_off", MC_CAP_SYSTEM},
    [MC_OP_LANG_GET] = {"lang_get", 0},
    [MC_OP_APP_TEXT] = {"app_text", 0},
    [MC_OP_TEXT] = {"text", 0},
    [MC_OP_LANG_INFO] = {"lang_info", 0},
    [MC_OP_LANG_SET] = {"lang_set", MC_CAP_SYSTEM},
    [MC_OP_KBD_INFO] = {"kbd_info", 0},
    [MC_OP_KBD_SET_ACTIVE] = {"kbd_set_active", MC_CAP_SYSTEM},
    [MC_OP_DISPLAY_INFO] = {"display_info", 0},
    [MC_OP_DISPLAY_SET_MODE] = {"display_set_mode", MC_CAP_SYSTEM},
    [MC_OP_FS_WRITER_OPEN] = {"fs_writer_open", MC_CAP_SD},
    [MC_OP_FS_WRITER_APPEND] = {"fs_writer_append", MC_CAP_SD},
    [MC_OP_FS_WRITER_CLOSE] = {"fs_writer_close", MC_CAP_SD},
    [MC_OP_CANVAS_PAGES] = {"canvas_pages", MC_CAP_CANVAS},
    [MC_OP_MT_INFO] = {"mt_info", MC_CAP_LORA_RX},
    [MC_OP_MT_PREFS] = {"mt_prefs", MC_CAP_LORA_RX},
    [MC_OP_MT_SET_PREFS] = {"mt_set_prefs", MC_CAP_LORA_TX},
    [MC_OP_MT_NODE] = {"mt_node", MC_CAP_LORA_RX},
    [MC_OP_MT_NODE_FIND] = {"mt_node_find", MC_CAP_LORA_RX},
    [MC_OP_MT_NODE_SET_FLAGS] = {"mt_node_set_flags", MC_CAP_LORA_TX},
    [MC_OP_MT_NODE_REMOVE] = {"mt_node_remove", MC_CAP_LORA_TX},
    [MC_OP_MT_REQUEST] = {"mt_request", MC_CAP_LORA_TX},
    [MC_OP_MT_TRACEROUTE] = {"mt_traceroute", MC_CAP_LORA_TX},
    [MC_OP_MT_TRACE] = {"mt_trace", MC_CAP_LORA_RX},
    [MC_OP_MT_ANNOUNCE] = {"mt_announce", MC_CAP_LORA_TX},
    [MC_OP_MT_CHANNEL] = {"mt_channel", MC_CAP_LORA_RX},
    [MC_OP_MT_CHANNEL_SET] = {"mt_channel_set", MC_CAP_LORA_TX},
    [MC_OP_MT_CHANNEL_REMOVE] = {"mt_channel_remove", MC_CAP_LORA_TX},
    [MC_OP_MT_CHANNEL_URL] = {"mt_channel_url", MC_CAP_LORA_RX},
    [MC_OP_MT_CHANNEL_IMPORT] = {"mt_channel_import", MC_CAP_LORA_TX},
    [MC_OP_MT_SEND_CHANNEL] = {"mt_send_channel", MC_CAP_LORA_TX},
    [MC_OP_MT_SEND_DIRECT] = {"mt_send_direct", MC_CAP_LORA_TX},
    [MC_OP_MT_MESSAGE] = {"mt_message", MC_CAP_LORA_RX},
    [MC_OP_MT_MARK_READ] = {"mt_mark_read", MC_CAP_LORA_RX},
    [MC_OP_MT_MESSAGE_DELETE] = {"mt_message_delete", MC_CAP_LORA_TX},
    [MC_OP_MT_CHAT_CLEAR] = {"mt_chat_clear", MC_CAP_LORA_TX},
    [MC_OP_MT_RESEND] = {"mt_resend", MC_CAP_LORA_TX},
    [MC_OP_MT_CHANNEL_NEW] = {"mt_channel_new", MC_CAP_LORA_TX},
    [MC_OP_NFC_STATUS] = {"nfc_status", MC_CAP_NFC},
    [MC_OP_NFC_SCAN] = {"nfc_scan", MC_CAP_NFC},
    [MC_OP_NFC_NDEF_READ] = {"nfc_ndef_read", MC_CAP_NFC},
    [MC_OP_NFC_NDEF_WRITE] = {"nfc_ndef_write", MC_CAP_NFC},
    [MC_OP_NFC_BLOCK_READ] = {"nfc_block_read", MC_CAP_NFC},
    [MC_OP_NFC_BLOCK_WRITE] = {"nfc_block_write", MC_CAP_NFC},
    [MC_OP_NFC_EMULATE] = {"nfc_emulate", MC_CAP_NFC},
    [MC_OP_NFC_EMULATE_STOP] = {"nfc_emulate_stop", MC_CAP_NFC},
    [MC_OP_UI_SET_IMAGE] = {"ui_set_image", 0},
    [MC_OP_STORE_ROLLBACK] = {"store_rollback", MC_CAP_INSTALL},
    [MC_OP_TIME_SET] = {"time_set", MC_CAP_SYSTEM},
    [MC_OP_TEXT_N] = {"text_n", 0},
    [MC_OP_APP_TEXT_N] = {"app_text_n", 0},
    [MC_OP_FS_USAGE] = {"fs_usage", MC_CAP_SD},
    [MC_OP_DISPLAY_SET_CRISP] = {"display_set_crisp", MC_CAP_SYSTEM},
    [MC_OP_NET_INFO] = {"net_info", 0},
    [MC_OP_NET_SET_ENABLED] = {"net_set_enabled", MC_CAP_SYSTEM},
    [MC_OP_NET_SCAN] = {"net_scan", MC_CAP_SYSTEM},
    [MC_OP_NET_CONNECT] = {"net_connect", MC_CAP_SYSTEM},
    [MC_OP_NET_FORGET] = {"net_forget", MC_CAP_SYSTEM},
    [MC_OP_NET_GET] = {"net_get", MC_CAP_NET},
    [MC_OP_OTA_INFO] = {"ota_info", MC_CAP_SYSTEM},
    [MC_OP_OTA_CHECK] = {"ota_check", MC_CAP_SYSTEM},
    [MC_OP_OTA_INSTALL] = {"ota_install", MC_CAP_SYSTEM},
    [MC_OP_OTA_RESTART] = {"ota_restart", MC_CAP_SYSTEM},
    [MC_OP_STORE_REFRESH] = {"store_refresh", MC_CAP_INSTALL},
};

static mc_lock_t s_lock = MC_LOCK_INIT;
static bool s_sealed;
static mc_gate_ops_t s_ops;
static mc_app_t s_apps[MC_GATE_MAX_APPS];

const mc_gate_op_info_t *mc_gate_op_info(mc_gate_op_t op)
{
    return (unsigned)op < MC_OP_COUNT_ ? &s_ops_info[op] : NULL;
}

mc_err_t mc_gate_init(const mc_gate_ops_t *ops)
{
    if (!ops) {
        return MC_ERR_INVALID_ARG;
    }
    mc_lock(&s_lock);
    bool was_sealed = s_sealed;
    if (!was_sealed) {
        s_ops = *ops;
        s_sealed = true;
    }
    mc_unlock(&s_lock);
    if (was_sealed) {
        MC_LOGE(TAG, "gate is already sealed");
        return MC_ERR_INVALID_STATE;
    }
    MC_LOGI(TAG, "gate sealed, ABI %d.%d", MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR);
    return MC_OK;
}

mc_err_t mc_gate_app_open(const mc_app_manifest_t *m, mc_app_t **out)
{
    if (!m || !out || !mc_app_id_valid(m->id) || (m->caps & ~MC_CAP_ALL)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_app_t *app = NULL;
    bool duplicate = false;
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_GATE_MAX_APPS; i++) {
        if (s_apps[i].used && strcmp(s_apps[i].manifest->id, m->id) == 0) {
            duplicate = true;
            break;
        }
    }
    for (size_t i = 0; !duplicate && i < MC_GATE_MAX_APPS; i++) {
        if (!s_apps[i].used) {
            app = &s_apps[i];
            app->used = true;
            break;
        }
    }
    mc_unlock(&s_lock);

    if (duplicate) {
        return MC_ERR_INVALID_STATE;
    }
    if (!app) {
        return MC_ERR_FULL;
    }
    app->manifest = m;
    app->denied = 0;
    memset(app->writers, 0, sizeof(app->writers));
    mc_mem_quota_init(&app->quota, m->id, (size_t)m->internal_kib * 1024u, (size_t)m->psram_kib * 1024u);
    *out = app;
    return MC_OK;
}

void mc_gate_app_close(mc_app_t *app)
{
    if (!app || !app->used) {
        return;
    }
    if (s_ops.app_closed) {
        s_ops.app_closed(app->manifest->id);
    }
    if (s_ops.nfc_release) {
        s_ops.nfc_release(app->manifest->id);
    }
    for (size_t i = 0; i < MC_GATE_FS_WRITERS; i++) {
        if (app->writers[i] && s_ops.fs_writer_close) {
            s_ops.fs_writer_close(app->writers[i], false); /* never finished: thrown away */
        }
        app->writers[i] = NULL;
    }
    size_t leaked = mc_mem_release_all(&app->quota);
    if (leaked) {
        MC_LOGW(TAG, "%s: released %u blocks the app did not free", app->manifest->id, (unsigned)leaked);
    }
    mc_lock(&s_lock);
    app->used = false;
    app->manifest = NULL;
    mc_unlock(&s_lock);
}

const char *mc_gate_app_id(const mc_app_t *app)
{
    return app && app->used ? app->manifest->id : NULL;
}

uint32_t mc_gate_app_denied(const mc_app_t *app)
{
    return app ? __atomic_load_n(&app->denied, __ATOMIC_RELAXED) : 0;
}

size_t mc_gate_app_mem_used(const mc_app_t *app, mc_gate_mem_t kind)
{
    if (!app || !app->used) {
        return 0;
    }
    return app->quota.used[kind == MC_GATE_MEM_PSRAM ? MC_MEM_PSRAM : MC_MEM_INTERNAL];
}

/* Common entry check of every app call. */
static mc_err_t enter(mc_app_t *app, mc_gate_op_t op)
{
    if (!s_sealed) {
        return MC_ERR_INVALID_STATE;
    }
    if (!app || !app->used) {
        return MC_ERR_INVALID_ARG;
    }
    mc_caps_t need = s_ops_info[op].required;
    mc_caps_t missing = need & ~app->manifest->caps;
    if (missing) {
        __atomic_add_fetch(&app->denied, 1, __ATOMIC_RELAXED);
        char names[96];
        mc_caps_format(missing, names, sizeof(names));
        MC_LOGW(TAG, "%s: %s denied, missing %s", app->manifest->id, s_ops_info[op].name, names);
        return MC_ERR_DENIED;
    }
    return MC_OK;
}

#define ENTER(app, op)                   \
    do {                                 \
        mc_err_t e_ = enter((app), (op)); \
        if (e_ != MC_OK) {               \
            return e_;                   \
        }                                \
    } while (0)

mc_err_t mc_gate_kv_get(mc_app_t *app, const char *key, void *buf, size_t *len)
{
    ENTER(app, MC_OP_KV_GET);
    if (!s_ops.kv_get) {
        return MC_ERR_NOT_SUPPORTED;
    }
    return s_ops.kv_get(app->manifest->id, key, buf, len);
}

mc_err_t mc_gate_kv_set(mc_app_t *app, const char *key, const void *buf, size_t len)
{
    ENTER(app, MC_OP_KV_SET);
    if (!s_ops.kv_set) {
        return MC_ERR_NOT_SUPPORTED;
    }
    return s_ops.kv_set(app->manifest->id, key, buf, len);
}

mc_err_t mc_gate_time_now_ms(mc_app_t *app, int64_t *out)
{
    ENTER(app, MC_OP_TIME_NOW);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ops.time_now_ms) {
        return MC_ERR_NOT_SUPPORTED;
    }
    *out = s_ops.time_now_ms();
    return MC_OK;
}

mc_err_t mc_gate_notify_post(mc_app_t *app, const char *text)
{
    ENTER(app, MC_OP_NOTIFY_POST);
    if (!text) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ops.notify_post) {
        return MC_ERR_NOT_SUPPORTED;
    }
    return s_ops.notify_post(app->manifest->id, text);
}

mc_err_t mc_gate_display_full_refresh(mc_app_t *app)
{
    ENTER(app, MC_OP_DISPLAY_FULL_REFRESH);
    if (!s_ops.display_full_refresh) {
        return MC_ERR_NOT_SUPPORTED;
    }
    return s_ops.display_full_refresh();
}

mc_err_t mc_gate_time_local(mc_app_t *app, mc_datetime_t *out)
{
    ENTER(app, MC_OP_TIME_LOCAL);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.time_local ? s_ops.time_local(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_frontlight_set(mc_app_t *app, bool on, int level)
{
    ENTER(app, MC_OP_FRONTLIGHT_SET);
    return s_ops.frontlight_set ? s_ops.frontlight_set(on, level) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_frontlight_get(mc_app_t *app, bool *on, int *level)
{
    ENTER(app, MC_OP_FRONTLIGHT_GET);
    if (!on || !level) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.frontlight_get ? s_ops.frontlight_get(on, level) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_sysinfo(mc_app_t *app, mc_sysinfo_t *out)
{
    ENTER(app, MC_OP_SYSINFO);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.sysinfo ? s_ops.sysinfo(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_devmode_get(mc_app_t *app, bool *on)
{
    ENTER(app, MC_OP_DEVMODE_GET);
    if (!on) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.devmode_get ? s_ops.devmode_get(on) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_devmode_set(mc_app_t *app, bool on)
{
    ENTER(app, MC_OP_DEVMODE_SET);
    return s_ops.devmode_set ? s_ops.devmode_set(on) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_info(mc_app_t *app, mc_gate_mesh_info_t *out)
{
    ENTER(app, MC_OP_MESH_INFO);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_info ? s_ops.mesh_info(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_contact(mc_app_t *app, uint32_t index, mc_gate_mesh_contact_t *out)
{
    ENTER(app, MC_OP_MESH_CONTACT);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_contact ? s_ops.mesh_contact(index, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_message(mc_app_t *app, uint32_t index, mc_gate_mesh_message_t *out)
{
    ENTER(app, MC_OP_MESH_MESSAGE);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_message ? s_ops.mesh_message(index, out) : MC_ERR_NOT_SUPPORTED;
}

static bool mesh_text_ok(const char *text)
{
    size_t n = text ? strlen(text) : 0;
    return n > 0 && n <= MC_GATE_MESH_TEXT_MAX;
}

mc_err_t mc_gate_mesh_send(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *text)
{
    ENTER(app, MC_OP_MESH_SEND);
    if (!key || !mesh_text_ok(text)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_send ? s_ops.mesh_send(key, text) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_send_channel(mc_app_t *app, uint32_t slot, const char *text)
{
    ENTER(app, MC_OP_MESH_SEND_CHANNEL);
    if (slot >= MC_GATE_MESH_CHANNELS || !mesh_text_ok(text)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_send_channel ? s_ops.mesh_send_channel(slot, text) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_contact_remove(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN])
{
    ENTER(app, MC_OP_MESH_CONTACT_REMOVE);
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_contact_remove ? s_ops.mesh_contact_remove(key) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_channel(mc_app_t *app, uint32_t slot, mc_gate_mesh_channel_t *out)
{
    ENTER(app, MC_OP_MESH_CHANNEL);
    if (!out || slot >= MC_GATE_MESH_CHANNELS) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_channel ? s_ops.mesh_channel(slot, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_channel_add(mc_app_t *app, const char *name, const char *psk, uint32_t *slot)
{
    ENTER(app, MC_OP_MESH_CHANNEL_ADD);
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= 32 || (psk && strlen(psk) >= 48)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_channel_add ? s_ops.mesh_channel_add(name, psk, slot) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_channel_remove(mc_app_t *app, uint32_t slot)
{
    ENTER(app, MC_OP_MESH_CHANNEL_REMOVE);
    if (slot == 0 || slot >= MC_GATE_MESH_CHANNELS) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_channel_remove ? s_ops.mesh_channel_remove(slot) : MC_ERR_NOT_SUPPORTED;
}

/* A chat: a channel slot, or a direct chat with a key. */
static bool chat_ok(uint32_t channel, const uint8_t *key)
{
    return channel < MC_GATE_MESH_CHANNELS || channel == MC_GATE_MESH_GONE || (channel == MC_GATE_MESH_DIRECT && key);
}

mc_err_t mc_gate_mesh_message_ex(mc_app_t *app, uint32_t index, mc_gate_mesh_message_ex_t *out)
{
    ENTER(app, MC_OP_MESH_MESSAGE_EX);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_message_ex ? s_ops.mesh_message_ex(index, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_mark_read(mc_app_t *app, uint32_t channel, const uint8_t key[MC_GATE_MESH_KEY_LEN])
{
    ENTER(app, MC_OP_MESH_MARK_READ);
    if (!chat_ok(channel, key)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_mark_read ? s_ops.mesh_mark_read((uint8_t)channel, key) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_message_delete(mc_app_t *app, uint32_t seq)
{
    ENTER(app, MC_OP_MESH_MESSAGE_DELETE);
    return s_ops.mesh_message_delete ? s_ops.mesh_message_delete(seq) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_chat_clear(mc_app_t *app, uint32_t channel, const uint8_t key[MC_GATE_MESH_KEY_LEN])
{
    ENTER(app, MC_OP_MESH_CHAT_CLEAR);
    if (!chat_ok(channel, key)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_chat_clear ? s_ops.mesh_chat_clear((uint8_t)channel, key) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_resend(mc_app_t *app, uint32_t seq)
{
    ENTER(app, MC_OP_MESH_RESEND);
    return s_ops.mesh_resend ? s_ops.mesh_resend(seq) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_contact_info(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN],
                                   mc_gate_mesh_contact_info_t *out)
{
    ENTER(app, MC_OP_MESH_CONTACT_INFO);
    if (!key || !out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_contact_info ? s_ops.mesh_contact_info(key, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_contact_set_flags(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], uint32_t flags)
{
    ENTER(app, MC_OP_MESH_CONTACT_SET_FLAGS);
    if (!key || (flags & ~(uint32_t)(MC_GATE_MESH_CF_FAVOURITE | MC_GATE_MESH_CF_MUTED))) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_contact_set_flags ? s_ops.mesh_contact_set_flags(key, (uint8_t)flags) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_reset_path(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN])
{
    ENTER(app, MC_OP_MESH_RESET_PATH);
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_reset_path ? s_ops.mesh_reset_path(key) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_channel_rename(mc_app_t *app, uint32_t slot, const char *name)
{
    ENTER(app, MC_OP_MESH_CHANNEL_RENAME);
    size_t n = name ? strlen(name) : 0;
    if (slot == 0 || slot >= MC_GATE_MESH_CHANNELS || n == 0 || n >= 32) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_channel_rename ? s_ops.mesh_channel_rename((uint8_t)slot, name) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_channel_prefs(mc_app_t *app, uint32_t slot, mc_gate_mesh_channel_prefs_t *out)
{
    ENTER(app, MC_OP_MESH_CHANNEL_PREFS);
    if (slot >= MC_GATE_MESH_CHANNELS || !out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_channel_prefs ? s_ops.mesh_channel_prefs((uint8_t)slot, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_channel_set_prefs(mc_app_t *app, uint32_t slot, const mc_gate_mesh_channel_prefs_t *prefs)
{
    ENTER(app, MC_OP_MESH_CHANNEL_SET_PREFS);
    if (slot >= MC_GATE_MESH_CHANNELS || !prefs || prefs->notify > MC_GATE_MESH_NOTIFY_NONE) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_channel_set_prefs ? s_ops.mesh_channel_set_prefs((uint8_t)slot, prefs) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_block(mc_app_t *app, const char *name, bool blocked)
{
    ENTER(app, MC_OP_MESH_BLOCK);
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= 32) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_block ? s_ops.mesh_block(name, blocked) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_blocked(mc_app_t *app, uint32_t index, char name[32])
{
    ENTER(app, MC_OP_MESH_BLOCKED);
    if (!name) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_blocked ? s_ops.mesh_blocked(index, name) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_prefs(mc_app_t *app, mc_gate_mesh_prefs_t *out)
{
    ENTER(app, MC_OP_MESH_PREFS);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_prefs ? s_ops.mesh_prefs(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_set_prefs(mc_app_t *app, const mc_gate_mesh_prefs_t *prefs)
{
    ENTER(app, MC_OP_MESH_SET_PREFS);
    if (!prefs) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_set_prefs ? s_ops.mesh_set_prefs(prefs) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_advert_local(mc_app_t *app)
{
    ENTER(app, MC_OP_MESH_ADVERT_LOCAL);
    return s_ops.mesh_advert_local ? s_ops.mesh_advert_local() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_self_pub(mc_app_t *app, uint8_t out[32])
{
    ENTER(app, MC_OP_MESH_SELF_PUB);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_self_pub ? s_ops.mesh_self_pub(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_contact_add(mc_app_t *app, const uint8_t pub[32], const char *name, uint32_t type)
{
    ENTER(app, MC_OP_MESH_CONTACT_ADD);
    size_t n = name ? strlen(name) : 0;
    if (!pub || n == 0 || n >= 32 || type < 1 || type > 4) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_contact_add ? s_ops.mesh_contact_add(pub, name, (uint8_t)type) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_set_path(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], const uint8_t *hashes,
                               uint32_t n)
{
    ENTER(app, MC_OP_MESH_SET_PATH);
    if (!key || n > MC_GATE_MESH_PROBE_HOPS || (n && !hashes)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_set_path ? s_ops.mesh_set_path(key, hashes, (uint8_t)n) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_ping(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN])
{
    ENTER(app, MC_OP_MESH_PING);
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_ping ? s_ops.mesh_ping(key) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_trace(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN])
{
    ENTER(app, MC_OP_MESH_TRACE);
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_trace ? s_ops.mesh_trace(key) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_probe(mc_app_t *app, mc_gate_mesh_probe_t *out)
{
    ENTER(app, MC_OP_MESH_PROBE);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_probe ? s_ops.mesh_probe(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_login(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *password)
{
    ENTER(app, MC_OP_MESH_LOGIN);
    if (!key || (password && strlen(password) > MC_GATE_MESH_PASSWORD_MAX)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_login ? s_ops.mesh_login(key, password ? password : "") : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_logout(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN])
{
    ENTER(app, MC_OP_MESH_LOGOUT);
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_logout ? s_ops.mesh_logout(key) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_session(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], mc_gate_mesh_session_t *out)
{
    ENTER(app, MC_OP_MESH_SESSION);
    if (!key || !out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_session ? s_ops.mesh_session(key, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_request(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], uint32_t kind)
{
    ENTER(app, MC_OP_MESH_REQUEST);
    if (!key || kind < MC_GATE_MESH_REMOTE_STATUS || kind > MC_GATE_MESH_REMOTE_NEIGHBOURS) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_request ? s_ops.mesh_request(key, (uint8_t)kind) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_remote(mc_app_t *app, mc_gate_mesh_remote_t *out)
{
    ENTER(app, MC_OP_MESH_REMOTE);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_remote ? s_ops.mesh_remote(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_command(mc_app_t *app, const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *text)
{
    ENTER(app, MC_OP_MESH_COMMAND);
    if (!key || !text) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_command ? s_ops.mesh_command(key, text) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_export(mc_app_t *app)
{
    ENTER(app, MC_OP_MESH_EXPORT);
    return s_ops.mesh_export ? s_ops.mesh_export(app->manifest->id) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_import(mc_app_t *app, mc_gate_mesh_import_t *out)
{
    ENTER(app, MC_OP_MESH_IMPORT);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_import ? s_ops.mesh_import(app->manifest->id, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_time_from_epoch(mc_app_t *app, uint32_t epoch, mc_datetime_t *out)
{
    ENTER(app, MC_OP_TIME_FROM_EPOCH);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.time_from_epoch ? s_ops.time_from_epoch(epoch, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_radio_get(mc_app_t *app, mc_gate_radio_t *out)
{
    ENTER(app, MC_OP_RADIO_GET);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.radio_get ? s_ops.radio_get(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_radio_set(mc_app_t *app, const mc_gate_radio_t *cfg)
{
    ENTER(app, MC_OP_RADIO_SET);
    if (!cfg) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.radio_set ? s_ops.radio_set(cfg) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_advert(mc_app_t *app)
{
    ENTER(app, MC_OP_MESH_ADVERT);
    return s_ops.mesh_advert ? s_ops.mesh_advert() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_mesh_set_name(mc_app_t *app, const char *name)
{
    ENTER(app, MC_OP_MESH_SET_NAME);
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= 32) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.mesh_set_name ? s_ops.mesh_set_name(name) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_alarm_get(mc_app_t *app, int index, mc_gate_alarm_t *out)
{
    ENTER(app, MC_OP_ALARM_GET);
    if (index < 0 || index >= MC_GATE_ALARM_MAX || !out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.alarm_get ? s_ops.alarm_get(index, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_alarm_set(mc_app_t *app, int index, const mc_gate_alarm_t *alarm)
{
    ENTER(app, MC_OP_ALARM_SET);
    if (index < 0 || index >= MC_GATE_ALARM_MAX || !alarm || (alarm->used && (alarm->hour > 23 || alarm->minute > 59))) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.alarm_set ? s_ops.alarm_set(index, alarm) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_timer_start(mc_app_t *app, uint32_t seconds)
{
    ENTER(app, MC_OP_TIMER_START);
    if (seconds == 0 || seconds > 24u * 3600u) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.timer_start ? s_ops.timer_start(seconds) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_timer_stop(mc_app_t *app)
{
    ENTER(app, MC_OP_TIMER_STOP);
    return s_ops.timer_stop ? s_ops.timer_stop() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_timer_left(mc_app_t *app, uint32_t *seconds)
{
    ENTER(app, MC_OP_TIMER_LEFT);
    if (!seconds) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.timer_left ? s_ops.timer_left(seconds) : MC_ERR_NOT_SUPPORTED;
}

static bool area_ok(mc_fs_area_t area)
{
    return area == MC_FS_AREA_DATA || area == MC_FS_AREA_BOOKS;
}

mc_err_t mc_gate_fs_read(mc_app_t *app, mc_fs_area_t area, const char *name, uint32_t offset, void *buf,
                         size_t size, size_t *got)
{
    ENTER(app, MC_OP_FS_READ);
    if (!area_ok(area) || !name || (!buf && size) || !got) {
        return MC_ERR_INVALID_ARG;
    }
    *got = 0;
    return s_ops.fs_read ? s_ops.fs_read(app->manifest->id, area, name, offset, buf, size, got) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_fs_size(mc_app_t *app, mc_fs_area_t area, const char *name, uint32_t *size)
{
    ENTER(app, MC_OP_FS_SIZE);
    if (!area_ok(area) || !name || !size) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.fs_size ? s_ops.fs_size(app->manifest->id, area, name, size) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_fs_list(mc_app_t *app, mc_fs_area_t area, uint32_t index, char *name, size_t name_size,
                         uint32_t *size)
{
    ENTER(app, MC_OP_FS_LIST);
    if (!area_ok(area) || !name || !name_size) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.fs_list ? s_ops.fs_list(app->manifest->id, area, index, name, name_size, size)
                         : MC_ERR_NOT_SUPPORTED;
}

static uint64_t data_quota(const mc_app_t *app)
{
    return (uint64_t)app->manifest->data_kib * 1024u;
}

mc_err_t mc_gate_fs_write(mc_app_t *app, const char *name, const void *data, size_t len)
{
    ENTER(app, MC_OP_FS_WRITE);
    if (!name || (!data && len)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.fs_write ? s_ops.fs_write(app->manifest->id, name, data, len, data_quota(app)) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_fs_usage(mc_app_t *app, mc_gate_fs_usage_t *out)
{
    ENTER(app, MC_OP_FS_USAGE);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    uint64_t bytes = 0;
    mc_err_t err = s_ops.fs_usage ? s_ops.fs_usage(app->manifest->id, &bytes) : MC_ERR_NOT_SUPPORTED;
    if (err == MC_OK) {
        uint64_t kib = (bytes + 1023) / 1024;
        out->used_kib = kib > UINT32_MAX ? UINT32_MAX : (uint32_t)kib;
        out->quota_kib = app->manifest->data_kib;
    }
    return err;
}

mc_err_t mc_gate_fs_remove(mc_app_t *app, const char *name)
{
    ENTER(app, MC_OP_FS_REMOVE);
    if (!name) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.fs_remove ? s_ops.fs_remove(app->manifest->id, name) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_fs_writer_open(mc_app_t *app, const char *name, uint32_t *handle)
{
    ENTER(app, MC_OP_FS_WRITER_OPEN);
    if (!name || !handle) {
        return MC_ERR_INVALID_ARG;
    }
    *handle = 0;
    if (!s_ops.fs_writer_open || !s_ops.fs_writer_append || !s_ops.fs_writer_close) {
        return MC_ERR_NOT_SUPPORTED;
    }
    size_t slot = 0;
    while (slot < MC_GATE_FS_WRITERS && app->writers[slot]) {
        slot++;
    }
    if (slot == MC_GATE_FS_WRITERS) {
        return MC_ERR_FULL;
    }
    mc_err_t err = s_ops.fs_writer_open(app->manifest->id, name, data_quota(app), &app->writers[slot]);
    if (err == MC_OK) {
        *handle = (uint32_t)slot + 1;
    } else {
        app->writers[slot] = NULL;
    }
    return err;
}

/* The writer behind @p handle, or NULL. */
static void *writer_of(mc_app_t *app, uint32_t handle)
{
    return handle >= 1 && handle <= MC_GATE_FS_WRITERS ? app->writers[handle - 1] : NULL;
}

mc_err_t mc_gate_fs_writer_append(mc_app_t *app, uint32_t handle, const void *data, size_t len)
{
    ENTER(app, MC_OP_FS_WRITER_APPEND);
    void *w = writer_of(app, handle);
    if (!w || (!data && len)) {
        return MC_ERR_INVALID_ARG;
    }
    return len ? s_ops.fs_writer_append(w, data, len) : MC_OK;
}

mc_err_t mc_gate_fs_writer_close(mc_app_t *app, uint32_t handle, bool commit)
{
    ENTER(app, MC_OP_FS_WRITER_CLOSE);
    void *w = writer_of(app, handle);
    if (!w) {
        return MC_ERR_INVALID_ARG;
    }
    app->writers[handle - 1] = NULL;
    return s_ops.fs_writer_close(w, commit);
}

mc_err_t mc_gate_asset_read(mc_app_t *app, const char *name, uint32_t offset, void *buf, size_t size, size_t *got)
{
    ENTER(app, MC_OP_ASSET_READ);
    if (!name || (!buf && size) || !got) {
        return MC_ERR_INVALID_ARG;
    }
    *got = 0;
    return s_ops.asset_read ? s_ops.asset_read(app->manifest->id, name, offset, buf, size, got) : MC_ERR_NOT_FOUND;
}

mc_err_t mc_gate_asset_size(mc_app_t *app, const char *name, uint32_t *size)
{
    ENTER(app, MC_OP_ASSET_SIZE);
    if (!name || !size) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.asset_size ? s_ops.asset_size(app->manifest->id, name, size) : MC_ERR_NOT_FOUND;
}

mc_err_t mc_gate_power_info(mc_app_t *app, mc_power_info_t *out)
{
    ENTER(app, MC_OP_POWER_INFO);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.power_info ? s_ops.power_info(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_power_set_idle(mc_app_t *app, uint32_t seconds)
{
    ENTER(app, MC_OP_POWER_SET_IDLE);
    if (seconds > 24u * 3600u) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.power_set_idle ? s_ops.power_set_idle(seconds) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_power_sleep(mc_app_t *app)
{
    ENTER(app, MC_OP_POWER_SLEEP);
    return s_ops.power_sleep ? s_ops.power_sleep() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_power_off(mc_app_t *app)
{
    ENTER(app, MC_OP_POWER_OFF);
    return s_ops.power_off ? s_ops.power_off() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_lang_get(mc_app_t *app, char *buf, size_t size)
{
    ENTER(app, MC_OP_LANG_GET);
    if (!buf || !size) {
        return MC_ERR_INVALID_ARG;
    }
    buf[0] = '\0';
    return s_ops.lang_get ? s_ops.lang_get(buf, size) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_app_text(mc_app_t *app, const char *key, char *buf, size_t size)
{
    ENTER(app, MC_OP_APP_TEXT);
    if (!key || !buf || !size) {
        return MC_ERR_INVALID_ARG;
    }
    buf[0] = '\0';
    mc_err_t err = s_ops.app_text ? s_ops.app_text(app->manifest->id, key, buf, size) : MC_ERR_NOT_FOUND;
    if (err == MC_ERR_NOT_FOUND) {
        mc_text_copy(buf, size, key); /* something to show */
    }
    return err;
}

const char *mc_gate_text(mc_app_t *app, const mc_text_table_t *table, unsigned id)
{
    if (enter(app, MC_OP_TEXT) != MC_OK || !table || id >= table->count) {
        return "";
    }
    return s_ops.text ? s_ops.text(table, id) : table->de[id];
}

const char *mc_gate_text_n(mc_app_t *app, const mc_text_table_t *table, unsigned id_one, unsigned id_other,
                           uint32_t n)
{
    if (enter(app, MC_OP_TEXT_N) != MC_OK || !table || id_one >= table->count || id_other >= table->count) {
        return "";
    }
    if (s_ops.text_n) {
        return s_ops.text_n(table, id_one, id_other, n);
    }
    return table->de[n == 1 ? id_one : id_other];
}

mc_err_t mc_gate_app_text_n(mc_app_t *app, const char *key, uint32_t n, char *buf, size_t size)
{
    ENTER(app, MC_OP_APP_TEXT_N);
    if (!key || !buf || !size) {
        return MC_ERR_INVALID_ARG;
    }
    buf[0] = '\0';
    char name[MC_GATE_TEXT_KEY_MAX + 8];
    size_t len = strnlen(key, MC_GATE_TEXT_KEY_MAX + 1);
    if (len == 0 || len > MC_GATE_TEXT_KEY_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    const char *form = s_ops.plural_name ? s_ops.plural_name(n) : n == 1 ? "one" : "other";
    mc_err_t err = MC_ERR_NOT_FOUND;
    for (int pass = 0; pass < 2 && err == MC_ERR_NOT_FOUND; pass++) {
        snprintf(name, sizeof(name), "%s.%s", key, pass == 0 ? form : "other");
        err = s_ops.app_text ? s_ops.app_text(app->manifest->id, name, buf, size) : MC_ERR_NOT_FOUND;
        if (strcmp(form, "other") == 0) {
            break;
        }
    }
    if (err == MC_ERR_NOT_FOUND) {
        mc_text_copy(buf, size, name); /* something to show */
    }
    return err;
}

mc_err_t mc_gate_time_set(mc_app_t *app, const mc_datetime_t *dt)
{
    ENTER(app, MC_OP_TIME_SET);
    if (!dt) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.time_set ? s_ops.time_set(dt) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_lang_info(mc_app_t *app, uint32_t index, mc_gate_lang_t *out)
{
    ENTER(app, MC_OP_LANG_INFO);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    return s_ops.lang_info ? s_ops.lang_info(index, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_lang_set(mc_app_t *app, const char *code)
{
    ENTER(app, MC_OP_LANG_SET);
    if (!code) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.lang_set ? s_ops.lang_set(code) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_kbd_info(mc_app_t *app, uint32_t index, mc_gate_kbd_t *out)
{
    ENTER(app, MC_OP_KBD_INFO);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    return s_ops.kbd_info ? s_ops.kbd_info(index, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_kbd_set_active(mc_app_t *app, const char *code, bool on)
{
    ENTER(app, MC_OP_KBD_SET_ACTIVE);
    if (!code) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.kbd_set_active ? s_ops.kbd_set_active(code, on) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_display_info(mc_app_t *app, mc_gate_display_t *out)
{
    ENTER(app, MC_OP_DISPLAY_INFO);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    return s_ops.display_info ? s_ops.display_info(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_net_info(mc_app_t *app, mc_gate_net_t *out)
{
    ENTER(app, MC_OP_NET_INFO);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    return s_ops.net_info ? s_ops.net_info(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_net_set_enabled(mc_app_t *app, bool on)
{
    ENTER(app, MC_OP_NET_SET_ENABLED);
    return s_ops.net_set_enabled ? s_ops.net_set_enabled(on) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_net_scan(mc_app_t *app, mc_gate_net_ap_t *out, uint32_t max, uint32_t *count)
{
    ENTER(app, MC_OP_NET_SCAN);
    if (!out || !count || !max) {
        return MC_ERR_INVALID_ARG;
    }
    *count = 0;
    return s_ops.net_scan ? s_ops.net_scan(out, max, count) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_net_connect(mc_app_t *app, const char *ssid, const char *password)
{
    ENTER(app, MC_OP_NET_CONNECT);
    if (!ssid || strnlen(ssid, MC_GATE_NET_SSID_MAX) >= MC_GATE_NET_SSID_MAX ||
        (password && strnlen(password, MC_GATE_NET_PASS_MAX) >= MC_GATE_NET_PASS_MAX)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.net_connect ? s_ops.net_connect(ssid, password ? password : "") : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_net_forget(mc_app_t *app)
{
    ENTER(app, MC_OP_NET_FORGET);
    return s_ops.net_forget ? s_ops.net_forget() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_net_get(mc_app_t *app, const char *url, void *buf, size_t size, size_t *len)
{
    ENTER(app, MC_OP_NET_GET);
    if (!url || !buf || !len) {
        return MC_ERR_INVALID_ARG;
    }
    *len = 0;
    if (strncmp(url, "https://", 8) != 0 && strncmp(url, "http://", 7) != 0) {
        return MC_ERR_INVALID_ARG; /* never local files */
    }
    return s_ops.net_get ? s_ops.net_get(url, buf, size, len) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ota_info(mc_app_t *app, mc_gate_ota_t *out)
{
    ENTER(app, MC_OP_OTA_INFO);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    return s_ops.ota_info ? s_ops.ota_info(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ota_check(mc_app_t *app)
{
    ENTER(app, MC_OP_OTA_CHECK);
    return s_ops.ota_check ? s_ops.ota_check() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ota_install(mc_app_t *app)
{
    ENTER(app, MC_OP_OTA_INSTALL);
    return s_ops.ota_install ? s_ops.ota_install() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ota_restart(mc_app_t *app)
{
    ENTER(app, MC_OP_OTA_RESTART);
    return s_ops.ota_restart ? s_ops.ota_restart() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_store_refresh(mc_app_t *app)
{
    ENTER(app, MC_OP_STORE_REFRESH);
    return s_ops.store_refresh ? s_ops.store_refresh() : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_display_set_crisp(mc_app_t *app, bool on)
{
    ENTER(app, MC_OP_DISPLAY_SET_CRISP);
    return s_ops.display_set_crisp ? s_ops.display_set_crisp(on) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_display_set_mode(mc_app_t *app, uint32_t mode)
{
    ENTER(app, MC_OP_DISPLAY_SET_MODE);
    if (mode > MC_GATE_DISPLAY_FULL) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.display_set_mode ? s_ops.display_set_mode(mode) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_store_load(mc_app_t *app, mc_store_info_t *out)
{
    ENTER(app, MC_OP_STORE_LOAD);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.store_load ? s_ops.store_load(out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_store_entry(mc_app_t *app, uint32_t i, mc_store_entry_t *out)
{
    ENTER(app, MC_OP_STORE_ENTRY);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.store_entry ? s_ops.store_entry(i, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_store_installed(mc_app_t *app, uint32_t i, mc_store_entry_t *out)
{
    ENTER(app, MC_OP_STORE_INSTALLED);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.store_installed ? s_ops.store_installed(i, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_store_install(mc_app_t *app, const char *id)
{
    ENTER(app, MC_OP_STORE_INSTALL);
    if (!mc_app_id_valid(id)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.store_install ? s_ops.store_install(id) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_store_remove(mc_app_t *app, const char *id, bool keep_data)
{
    ENTER(app, MC_OP_STORE_REMOVE);
    if (!mc_app_id_valid(id)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.store_remove ? s_ops.store_remove(id, keep_data) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_store_rollback(mc_app_t *app, const char *id)
{
    ENTER(app, MC_OP_STORE_ROLLBACK);
    if (!mc_app_id_valid(id)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.store_rollback ? s_ops.store_rollback(id) : MC_ERR_NOT_SUPPORTED;
}

static bool image_size_ok(int32_t w, int32_t h, size_t len)
{
    return w > 0 && h > 0 && w <= MC_GATE_IMAGE_MAX_W && h <= MC_GATE_IMAGE_MAX_H &&
           len >= (size_t)((w + 3) / 4) * (size_t)h;
}

/* A .mci picture of the package ("asset:") or the data folder ("file:"),
 * read whole into a buffer the caller frees. */
static mc_err_t image_load(mc_app_t *app, const char *src, uint8_t **out, int32_t *w, int32_t *h)
{
    bool asset = strncmp(src, "asset:", 6) == 0;
    const char *name = src + (asset ? 6 : 5);
    uint32_t size = 0;
    mc_err_t err = asset ? mc_gate_asset_size(app, name, &size) : mc_gate_fs_size(app, MC_FS_AREA_DATA, name, &size);
    if (err != MC_OK) {
        return err;
    }
    if (size < MC_GATE_IMAGE_HEADER || size > MC_GATE_IMAGE_HEADER + (MC_GATE_IMAGE_MAX_W / 4) * MC_GATE_IMAGE_MAX_H) {
        return MC_ERR_INVALID_ARG;
    }
    uint8_t *buf = malloc(size);
    if (!buf) {
        return MC_ERR_NO_MEM;
    }
    size_t got = 0;
    err = asset ? mc_gate_asset_read(app, name, 0, buf, size, &got)
                : mc_gate_fs_read(app, MC_FS_AREA_DATA, name, 0, buf, size, &got);
    if (err == MC_OK && got != size) {
        err = MC_ERR_IO;
    }
    if (err == MC_OK) {
        *w = buf[4] | buf[5] << 8;
        *h = buf[6] | buf[7] << 8;
        if (memcmp(buf, "MCI2", 4) != 0 || !image_size_ok(*w, *h, size - MC_GATE_IMAGE_HEADER)) {
            err = MC_ERR_INVALID_ARG;
        }
    }
    if (err != MC_OK) {
        free(buf);
        return err;
    }
    *out = buf;
    return MC_OK;
}

mc_err_t mc_gate_ui_add(mc_app_t *app, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text, mc_ui_id_t *out_id)
{
    ENTER(app, MC_OP_UI_ADD);
    if (!s_ops.ui_add) {
        return MC_ERR_NOT_SUPPORTED;
    }
    uint8_t *img = NULL;
    int32_t iw = 0, ih = 0;
    if (kind == MC_UI_IMAGE && text && (strncmp(text, "asset:", 6) == 0 || strncmp(text, "file:", 5) == 0)) {
        if (!s_ops.ui_set_image) {
            return MC_ERR_NOT_SUPPORTED;
        }
        mc_err_t err = image_load(app, text, &img, &iw, &ih);
        if (err != MC_OK) {
            return err;
        }
        text = "";
    }
    mc_ui_id_t id = 0;
    mc_err_t err = s_ops.ui_add(app->manifest->id, parent, kind, text, &id);
    if (err == MC_OK && img) {
        err = s_ops.ui_set_image(app->manifest->id, id, iw, ih, img + MC_GATE_IMAGE_HEADER);
        if (err != MC_OK && s_ops.ui_remove) {
            s_ops.ui_remove(app->manifest->id, id);
        }
    }
    free(img);
    if (err == MC_OK && out_id) {
        *out_id = id;
    }
    return err;
}

mc_err_t mc_gate_ui_set_image(mc_app_t *app, mc_ui_id_t id, int32_t w, int32_t h, const void *px, size_t len)
{
    ENTER(app, MC_OP_UI_SET_IMAGE);
    if (!px || !image_size_ok(w, h, len)) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.ui_set_image ? s_ops.ui_set_image(app->manifest->id, id, w, h, px) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ui_set_text(mc_app_t *app, mc_ui_id_t id, const char *text)
{
    ENTER(app, MC_OP_UI_SET_TEXT);
    if (!text) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.ui_set_text ? s_ops.ui_set_text(app->manifest->id, id, text) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ui_set_icon(mc_app_t *app, mc_ui_id_t id, const char *icon)
{
    ENTER(app, MC_OP_UI_SET_ICON);
    if (icon && strlen(icon) > 8) { /* a symbol or two letters */
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.ui_set_icon ? s_ops.ui_set_icon(app->manifest->id, id, icon ? icon : "") : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ui_set_value(mc_app_t *app, mc_ui_id_t id, int32_t value)
{
    ENTER(app, MC_OP_UI_SET_VALUE);
    return s_ops.ui_set_value ? s_ops.ui_set_value(app->manifest->id, id, value) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ui_get_value(mc_app_t *app, mc_ui_id_t id, int32_t *out)
{
    ENTER(app, MC_OP_UI_GET_VALUE);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.ui_get_value ? s_ops.ui_get_value(app->manifest->id, id, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ui_get_text(mc_app_t *app, mc_ui_id_t id, char *buf, size_t size)
{
    ENTER(app, MC_OP_UI_GET_TEXT);
    if (!buf || size == 0) {
        return MC_ERR_INVALID_ARG;
    }
    buf[0] = '\0';
    return s_ops.ui_get_text ? s_ops.ui_get_text(app->manifest->id, id, buf, size) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ui_remove(mc_app_t *app, mc_ui_id_t id)
{
    ENTER(app, MC_OP_UI_REMOVE);
    return s_ops.ui_remove ? s_ops.ui_remove(app->manifest->id, id) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_ui_next_event(mc_app_t *app, mc_ui_event_t *ev, uint32_t timeout_ms)
{
    ENTER(app, MC_OP_UI_NEXT_EVENT);
    if (!ev) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.ui_next_event ? s_ops.ui_next_event(app->manifest->id, ev, timeout_ms) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_canvas_show(mc_app_t *app, bool on)
{
    ENTER(app, MC_OP_CANVAS_SHOW);
    return s_ops.canvas_show ? s_ops.canvas_show(app->manifest->id, on) : MC_ERR_NOT_SUPPORTED;
}

/* Cuts [x, x + w) x [y, y + h) down to the canvas; false if nothing is left.
 * @p dx/@p dy receive how far the start moved (into the source). */
static bool canvas_clip(int32_t *x, int32_t *y, int32_t *w, int32_t *h, int32_t *dx, int32_t *dy)
{
    int64_t x0 = *x, y0 = *y, x1 = x0 + *w, y1 = y0 + *h;
    int64_t cx0 = x0 < 0 ? 0 : x0, cy0 = y0 < 0 ? 0 : y0;
    int64_t cx1 = x1 > MC_GATE_CANVAS_W ? MC_GATE_CANVAS_W : x1;
    int64_t cy1 = y1 > MC_GATE_CANVAS_H ? MC_GATE_CANVAS_H : y1;
    if (cx0 >= cx1 || cy0 >= cy1) {
        return false;
    }
    *dx = (int32_t)(cx0 - x0);
    *dy = (int32_t)(cy0 - y0);
    *x = (int32_t)cx0;
    *y = (int32_t)cy0;
    *w = (int32_t)(cx1 - cx0);
    *h = (int32_t)(cy1 - cy0);
    return true;
}

mc_err_t mc_gate_canvas_draw(mc_app_t *app, int32_t x, int32_t y, int32_t w, int32_t h, const void *px, size_t len)
{
    ENTER(app, MC_OP_CANVAS_DRAW);
    /* At most one canvas in each direction: keeps the size math small. */
    if (w < 0 || h < 0 || w > MC_GATE_CANVAS_H || h > MC_GATE_CANVAS_H || (!px && w && h)) {
        return MC_ERR_INVALID_ARG;
    }
    uint32_t stride = ((uint32_t)w + 3u) / 4u;
    if (len < (size_t)stride * (size_t)h) {
        return MC_ERR_INVALID_ARG;
    }
    int32_t dx = 0, dy = 0;
    if (!canvas_clip(&x, &y, &w, &h, &dx, &dy)) {
        return MC_OK;
    }
    return s_ops.canvas_draw ? s_ops.canvas_draw(app->manifest->id, x, y, w, h, px, stride, dx, dy)
                             : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_canvas_fill(mc_app_t *app, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t level)
{
    ENTER(app, MC_OP_CANVAS_FILL);
    if (w < 0 || h < 0 || level > MC_GATE_CANVAS_WHITE) {
        return MC_ERR_INVALID_ARG;
    }
    int32_t dx = 0, dy = 0;
    if (!canvas_clip(&x, &y, &w, &h, &dx, &dy)) {
        return MC_OK;
    }
    return s_ops.canvas_fill ? s_ops.canvas_fill(app->manifest->id, x, y, w, h, (uint8_t)level)
                             : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_canvas_flush(mc_app_t *app)
{
    ENTER(app, MC_OP_CANVAS_FLUSH);
    return s_ops.canvas_flush ? s_ops.canvas_flush(app->manifest->id) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_canvas_pages(mc_app_t *app, bool on)
{
    ENTER(app, MC_OP_CANVAS_PAGES);
    return s_ops.canvas_pages ? s_ops.canvas_pages(app->manifest->id, on) : MC_ERR_NOT_SUPPORTED;
}

void *mc_gate_mem_alloc(mc_app_t *app, mc_gate_mem_t kind, size_t size)
{
    if (enter(app, MC_OP_MEM_ALLOC) != MC_OK) {
        return NULL;
    }
    return mc_mem_alloc(&app->quota, kind == MC_GATE_MEM_PSRAM ? MC_MEM_PSRAM : MC_MEM_INTERNAL, size);
}

void mc_gate_mem_free(mc_app_t *app, void *ptr)
{
    if (enter(app, MC_OP_MEM_FREE) != MC_OK) {
        return;
    }
    mc_mem_free(&app->quota, ptr);
}

/* ---- Meshtastic (gate ABI 0.18) ---------------------------------------------- */

#define MT_CALL(op, fn, ...) (s_ops.fn ? s_ops.fn(__VA_ARGS__) : MC_ERR_NOT_SUPPORTED)

static bool mt_text_ok(const char *text)
{
    size_t n = text ? strlen(text) : 0;
    return n > 0 && n <= MC_GATE_MT_TEXT_MAX;
}

mc_err_t mc_gate_mt_info(mc_app_t *app, mc_gate_mt_info_t *out)
{
    ENTER(app, MC_OP_MT_INFO);
    return out ? MT_CALL(op, mt_info, out) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_prefs(mc_app_t *app, mc_gate_mt_prefs_t *out)
{
    ENTER(app, MC_OP_MT_PREFS);
    return out ? MT_CALL(op, mt_prefs, out) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_set_prefs(mc_app_t *app, const mc_gate_mt_prefs_t *prefs)
{
    ENTER(app, MC_OP_MT_SET_PREFS);
    return prefs ? MT_CALL(op, mt_set_prefs, prefs) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_node(mc_app_t *app, uint32_t index, mc_gate_mt_node_t *out)
{
    ENTER(app, MC_OP_MT_NODE);
    return out ? MT_CALL(op, mt_node, index, out) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_node_find(mc_app_t *app, uint32_t num, mc_gate_mt_node_t *out)
{
    ENTER(app, MC_OP_MT_NODE_FIND);
    return out ? MT_CALL(op, mt_node_find, num, out) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_node_set_flags(mc_app_t *app, uint32_t num, uint32_t flags)
{
    ENTER(app, MC_OP_MT_NODE_SET_FLAGS);
    return MT_CALL(op, mt_node_set_flags, num, (uint8_t)(flags & 0xFF));
}

mc_err_t mc_gate_mt_node_remove(mc_app_t *app, uint32_t num)
{
    ENTER(app, MC_OP_MT_NODE_REMOVE);
    return MT_CALL(op, mt_node_remove, num);
}

mc_err_t mc_gate_mt_request(mc_app_t *app, uint32_t num, uint32_t what)
{
    ENTER(app, MC_OP_MT_REQUEST);
    return what <= 1 ? MT_CALL(op, mt_request, num, what) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_traceroute(mc_app_t *app, uint32_t num)
{
    ENTER(app, MC_OP_MT_TRACEROUTE);
    return MT_CALL(op, mt_traceroute, num);
}

mc_err_t mc_gate_mt_trace(mc_app_t *app, mc_gate_mt_trace_t *out)
{
    ENTER(app, MC_OP_MT_TRACE);
    return out ? MT_CALL(op, mt_trace, out) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_announce(mc_app_t *app)
{
    ENTER(app, MC_OP_MT_ANNOUNCE);
    return MT_CALL(op, mt_announce);
}

mc_err_t mc_gate_mt_channel(mc_app_t *app, uint32_t slot, mc_gate_mt_channel_t *out)
{
    ENTER(app, MC_OP_MT_CHANNEL);
    return out && slot < MC_GATE_MT_CHANNELS ? MT_CALL(op, mt_channel, (uint8_t)slot, out) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_channel_set(mc_app_t *app, uint32_t slot, const mc_gate_mt_channel_t *ch)
{
    ENTER(app, MC_OP_MT_CHANNEL_SET);
    return ch && slot < MC_GATE_MT_CHANNELS ? MT_CALL(op, mt_channel_set, (uint8_t)slot, ch) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_channel_new(mc_app_t *app, const char *name, uint32_t *slot)
{
    ENTER(app, MC_OP_MT_CHANNEL_NEW);
    size_t n = name ? strlen(name) : 0;
    return n > 0 && n < MC_GATE_MT_CHANNEL_NAME_MAX ? MT_CALL(op, mt_channel_new, name, slot) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_channel_remove(mc_app_t *app, uint32_t slot)
{
    ENTER(app, MC_OP_MT_CHANNEL_REMOVE);
    return slot < MC_GATE_MT_CHANNELS ? MT_CALL(op, mt_channel_remove, (uint8_t)slot) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_channel_url(mc_app_t *app, uint32_t slot, char *out, size_t size)
{
    ENTER(app, MC_OP_MT_CHANNEL_URL);
    return out && size && slot < MC_GATE_MT_CHANNELS ? MT_CALL(op, mt_channel_url, (uint8_t)slot, out, size)
                                                     : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_channel_import(mc_app_t *app, const char *url, uint32_t *added)
{
    ENTER(app, MC_OP_MT_CHANNEL_IMPORT);
    if (added) {
        *added = 0;
    }
    return url && strlen(url) < 512 ? MT_CALL(op, mt_channel_import, url, added) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_send_channel(mc_app_t *app, uint32_t slot, const char *text)
{
    ENTER(app, MC_OP_MT_SEND_CHANNEL);
    return slot < MC_GATE_MT_CHANNELS && mt_text_ok(text) ? MT_CALL(op, mt_send_channel, (uint8_t)slot, text)
                                                          : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_send_direct(mc_app_t *app, uint32_t num, const char *text)
{
    ENTER(app, MC_OP_MT_SEND_DIRECT);
    return mt_text_ok(text) ? MT_CALL(op, mt_send_direct, num, text) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_message(mc_app_t *app, uint32_t index, mc_gate_mt_message_t *out)
{
    ENTER(app, MC_OP_MT_MESSAGE);
    return out ? MT_CALL(op, mt_message, index, out) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_mark_read(mc_app_t *app, uint32_t channel, uint32_t peer)
{
    ENTER(app, MC_OP_MT_MARK_READ);
    return channel <= 0xFF ? MT_CALL(op, mt_mark_read, (uint8_t)channel, peer) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_message_delete(mc_app_t *app, uint32_t seq)
{
    ENTER(app, MC_OP_MT_MESSAGE_DELETE);
    return MT_CALL(op, mt_message_delete, seq);
}

mc_err_t mc_gate_mt_chat_clear(mc_app_t *app, uint32_t channel, uint32_t peer)
{
    ENTER(app, MC_OP_MT_CHAT_CLEAR);
    return channel <= 0xFF ? MT_CALL(op, mt_chat_clear, (uint8_t)channel, peer) : MC_ERR_INVALID_ARG;
}

mc_err_t mc_gate_mt_resend(mc_app_t *app, uint32_t seq)
{
    ENTER(app, MC_OP_MT_RESEND);
    return MT_CALL(op, mt_resend, seq);
}

/* ---- NFC (gate ABI 0.19) ------------------------------------------------- */

mc_err_t mc_gate_nfc_status(mc_app_t *app, mc_gate_nfc_status_t *out)
{
    ENTER(app, MC_OP_NFC_STATUS);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    return s_ops.nfc_status ? s_ops.nfc_status(app->manifest->id, out) : MC_OK; /* ready = 0 */
}

mc_err_t mc_gate_nfc_scan(mc_app_t *app, uint32_t timeout_ms, mc_gate_nfc_tag_t *out)
{
    ENTER(app, MC_OP_NFC_SCAN);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (timeout_ms > MC_GATE_NFC_SCAN_MAX_MS) {
        timeout_ms = MC_GATE_NFC_SCAN_MAX_MS;
    }
    return s_ops.nfc_scan ? s_ops.nfc_scan(app->manifest->id, timeout_ms, out) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_nfc_ndef_read(mc_app_t *app, uint8_t *buf, size_t size, size_t *len)
{
    ENTER(app, MC_OP_NFC_NDEF_READ);
    if ((!buf && size) || !len) {
        return MC_ERR_INVALID_ARG;
    }
    *len = 0;
    return s_ops.nfc_ndef_read ? s_ops.nfc_ndef_read(app->manifest->id, buf, size, len) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_nfc_ndef_write(mc_app_t *app, const uint8_t *msg, size_t len)
{
    ENTER(app, MC_OP_NFC_NDEF_WRITE);
    if (!msg || len == 0 || len > MC_GATE_NFC_NDEF_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.nfc_ndef_write ? s_ops.nfc_ndef_write(app->manifest->id, msg, len) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_nfc_block_read(mc_app_t *app, uint32_t block, const mc_gate_nfc_key_t *key, uint8_t *buf,
                                size_t size, size_t *got)
{
    ENTER(app, MC_OP_NFC_BLOCK_READ);
    if (!buf || !got || block > UINT16_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    *got = 0;
    return s_ops.nfc_block_read ? s_ops.nfc_block_read(app->manifest->id, block, key, buf, size, got)
                                : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_nfc_block_write(mc_app_t *app, uint32_t block, const mc_gate_nfc_key_t *key, const uint8_t *data,
                                 size_t len)
{
    ENTER(app, MC_OP_NFC_BLOCK_WRITE);
    if (!data || block > UINT16_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.nfc_block_write ? s_ops.nfc_block_write(app->manifest->id, block, key, data, len)
                                 : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_nfc_emulate(mc_app_t *app, const uint8_t *ndef, size_t len)
{
    ENTER(app, MC_OP_NFC_EMULATE);
    if (!ndef || len == 0 || len > MC_GATE_NFC_EMU_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    return s_ops.nfc_emulate ? s_ops.nfc_emulate(app->manifest->id, ndef, len) : MC_ERR_NOT_SUPPORTED;
}

mc_err_t mc_gate_nfc_emulate_stop(mc_app_t *app)
{
    ENTER(app, MC_OP_NFC_EMULATE_STOP);
    return s_ops.nfc_emulate_stop ? s_ops.nfc_emulate_stop(app->manifest->id) : MC_ERR_NOT_SUPPORTED;
}
