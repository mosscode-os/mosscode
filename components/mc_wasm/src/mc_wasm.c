#include <stdio.h>
#include <string.h>

#include "mc_gate_os.h"
#include "mc_lock.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_wasm.h"
#include "wasm_export.h"

static const char *TAG = "mc_wasm";

/* Runtime memory (WAMR structures, module instances, linear memories). */
#define WASM_POOL_PSRAM (2u * 1024u * 1024u)
#define WASM_POOL_INTERNAL (64u * 1024u)
#define WASM_STACK_SIZE (8u * 1024u) /* operand stack of an app */

static mc_mem_quota_t s_quota;
static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_wasm_app_t s_apps[MC_WASM_MAX_APPS];
static bool s_ready;

/* Instances that run right now, for mc_wasm_terminate(). */
static struct {
    const char *id;
    wasm_module_inst_t inst;
} s_running[MC_WASM_MAX_APPS];

static void set_running(const char *id, wasm_module_inst_t inst)
{
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_WASM_MAX_APPS; i++) {
        if (inst ? !s_running[i].inst : s_running[i].id == id) {
            s_running[i].id = inst ? id : NULL;
            s_running[i].inst = inst;
            break;
        }
    }
    mc_unlock(&s_lock);
}

mc_err_t mc_wasm_terminate(const char *app_id)
{
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_lock(&s_lock);
    for (size_t i = 0; app_id && i < MC_WASM_MAX_APPS; i++) {
        if (s_running[i].inst && strcmp(s_running[i].id, app_id) == 0) {
            wasm_runtime_terminate(s_running[i].inst);
            err = MC_OK;
            break;
        }
    }
    mc_unlock(&s_lock);
    return err;
}

/* ---- memory for WAMR ----------------------------------------------------- */

static void *rt_malloc(unsigned int size)
{
    void *p = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    return p ? p : mc_mem_alloc(&s_quota, MC_MEM_INTERNAL, size);
}

static void *rt_realloc(void *ptr, unsigned int size)
{
    return mc_mem_realloc(&s_quota, MC_MEM_PSRAM, ptr, size);
}

static void rt_free(void *ptr)
{
    mc_mem_free(&s_quota, ptr);
}

/* ---- imports of the apps (module "env") ---------------------------------- */

static mc_app_t *app_of(wasm_exec_env_t env)
{
    return wasm_runtime_get_user_data(env);
}

/* Native address of @p size bytes at app offset @p off, or NULL if outside. */
static void *app_ptr(wasm_exec_env_t env, uint32_t off, uint32_t size)
{
    wasm_module_inst_t inst = wasm_runtime_get_module_inst(env);
    if (!wasm_runtime_validate_app_addr(inst, off, size)) {
        /* The check also raises an exception, which would end the app. A
         * bad pointer is answered with MC_ERR_INVALID_ARG instead. */
        wasm_runtime_clear_exception(inst);
        return NULL;
    }
    return wasm_runtime_addr_app_to_native(inst, off);
}

static void n_log(wasm_exec_env_t env, const char *text)
{
    MC_LOGI("wasm", "[%s] %s", mc_gate_app_id(app_of(env)), text);
}

static int32_t n_notify(wasm_exec_env_t env, const char *text)
{
    return mc_gate_notify_post(app_of(env), text);
}

static int32_t n_ui_add(wasm_exec_env_t env, int32_t parent, int32_t kind, const char *text, uint32_t out_off)
{
    void *out = NULL;
    if (out_off && !(out = app_ptr(env, out_off, sizeof(int32_t)))) {
        return MC_ERR_INVALID_ARG;
    }
    mc_ui_id_t id = 0;
    mc_err_t err = mc_gate_ui_add(app_of(env), parent, (mc_ui_kind_t)kind, text, &id);
    if (err == MC_OK && out) {
        memcpy(out, &id, sizeof(id)); /* app memory may be unaligned */
    }
    return err;
}

static int32_t n_ui_set_text(wasm_exec_env_t env, int32_t id, const char *text)
{
    return mc_gate_ui_set_text(app_of(env), id, text);
}

static int32_t n_ui_set_value(wasm_exec_env_t env, int32_t id, int32_t value)
{
    return mc_gate_ui_set_value(app_of(env), id, value);
}

static int32_t n_ui_get_value(wasm_exec_env_t env, int32_t id, uint32_t out_off)
{
    void *out = app_ptr(env, out_off, sizeof(int32_t));
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    int32_t v = 0;
    mc_err_t err = mc_gate_ui_get_value(app_of(env), id, &v);
    if (err == MC_OK) {
        memcpy(out, &v, sizeof(v));
    }
    return err;
}

static int32_t n_ui_get_text(wasm_exec_env_t env, int32_t id, char *buf, uint32_t size)
{
    return mc_gate_ui_get_text(app_of(env), id, buf, size);
}

static int32_t n_ui_set_icon(wasm_exec_env_t env, int32_t id, const char *icon)
{
    return mc_gate_ui_set_icon(app_of(env), id, icon);
}

static int32_t n_ui_remove(wasm_exec_env_t env, int32_t id)
{
    return mc_gate_ui_remove(app_of(env), id);
}

static int32_t n_ui_next_event(wasm_exec_env_t env, uint32_t ev_off, uint32_t timeout_ms)
{
    void *out = app_ptr(env, ev_off, 12);
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_ui_event_t ev;
    mc_err_t err = mc_gate_ui_next_event(app_of(env), &ev, timeout_ms);
    if (err == MC_OK) {
        int32_t v[3] = {(int32_t)ev.kind, ev.id, ev.value}; /* layout of mosscode.h */
        memcpy(out, v, sizeof(v));
    }
    return err;
}

static int32_t n_kv_get(wasm_exec_env_t env, const char *key, void *buf, uint32_t size)
{
    size_t len = size;
    mc_err_t err = mc_gate_kv_get(app_of(env), key, buf, &len);
    return err == MC_OK ? (int32_t)len : err;
}

static int32_t n_kv_set(wasm_exec_env_t env, const char *key, const void *buf, uint32_t size)
{
    return mc_gate_kv_set(app_of(env), key, buf, size);
}

static int64_t n_time_now_ms(wasm_exec_env_t env)
{
    int64_t ms = 0;
    mc_gate_time_now_ms(app_of(env), &ms);
    return ms;
}

static int32_t n_time_local(wasm_exec_env_t env, uint32_t out_off)
{
    void *out = app_ptr(env, out_off, sizeof(mc_datetime_t));
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_datetime_t dt;
    mc_err_t err = mc_gate_time_local(app_of(env), &dt);
    if (err == MC_OK) {
        memcpy(out, &dt, sizeof(dt)); /* same layout on wasm32 */
    }
    return err;
}

/* Files (SD). Read and list return the byte count or file size (>= 0) or an
 * error (< 0); files larger than 2 GiB are not supported. */
static int32_t n_fs_read(wasm_exec_env_t env, int32_t area, const char *name, uint32_t offset, void *buf,
                         uint32_t size)
{
    size_t got = 0;
    mc_err_t err = mc_gate_fs_read(app_of(env), (mc_fs_area_t)area, name, offset, buf, size, &got);
    return err == MC_OK ? (int32_t)got : err;
}

static int32_t n_fs_size(wasm_exec_env_t env, int32_t area, const char *name)
{
    uint32_t size = 0;
    mc_err_t err = mc_gate_fs_size(app_of(env), (mc_fs_area_t)area, name, &size);
    return err != MC_OK ? err : size > INT32_MAX ? MC_ERR_NOT_SUPPORTED : (int32_t)size;
}

static int32_t n_fs_list(wasm_exec_env_t env, int32_t area, uint32_t index, char *name, uint32_t name_size)
{
    uint32_t size = 0;
    mc_err_t err = mc_gate_fs_list(app_of(env), (mc_fs_area_t)area, index, name, name_size, &size);
    return err != MC_OK ? err : size > INT32_MAX ? MC_ERR_NOT_SUPPORTED : (int32_t)size;
}

static int32_t n_fs_write(wasm_exec_env_t env, const char *name, const void *data, uint32_t len)
{
    return mc_gate_fs_write(app_of(env), name, data, len);
}

static int32_t n_fs_remove(wasm_exec_env_t env, const char *name)
{
    return mc_gate_fs_remove(app_of(env), name);
}

/* ---- gate ABI 0.8: frontlight, system, power, alarms, mesh, radio --------
 * Structs are copied as they are: they hold no pointers, so the layout is the
 * same on wasm32 and on the host. The sizes are part of the ABI (mosscode.h
 * of the SDK checks the same numbers). */
_Static_assert(sizeof(mc_sysinfo_t) == 36, "ABI: mc_sysinfo_t");
_Static_assert(sizeof(mc_power_info_t) == 12, "ABI: mc_power_info_t");
_Static_assert(sizeof(mc_gate_alarm_t) == 5, "ABI: mc_alarm_t");
_Static_assert(sizeof(mc_gate_mesh_info_t) == 52, "ABI: mc_mesh_info_t");
_Static_assert(sizeof(mc_gate_mesh_contact_t) == 44, "ABI: mc_mesh_contact_t");
_Static_assert(sizeof(mc_gate_mesh_message_t) == 212, "ABI: mc_mesh_message_t");
_Static_assert(sizeof(mc_gate_mesh_channel_t) == 80, "ABI: mc_mesh_channel_t");
_Static_assert(sizeof(mc_gate_radio_t) == 24, "ABI: mc_radio_t");

/* An import that fills a struct of the app: checks the pointer, then calls the gate. */
#define OUT_IMPORT(fn, type, gate_call)                                     \
    static int32_t fn(wasm_exec_env_t env, uint32_t off)                    \
    {                                                                       \
        void *out = app_ptr(env, off, sizeof(type));                        \
        if (!out) {                                                         \
            return MC_ERR_INVALID_ARG;                                      \
        }                                                                   \
        type v;                                                             \
        memset(&v, 0, sizeof(v));                                           \
        mc_err_t err = gate_call(app_of(env), &v);                          \
        if (err == MC_OK) {                                                 \
            memcpy(out, &v, sizeof(v));                                     \
        }                                                                   \
        return err;                                                         \
    }
#define OUT_IMPORT_IDX(fn, type, gate_call)                                 \
    static int32_t fn(wasm_exec_env_t env, uint32_t index, uint32_t off)    \
    {                                                                       \
        void *out = app_ptr(env, off, sizeof(type));                        \
        if (!out) {                                                         \
            return MC_ERR_INVALID_ARG;                                      \
        }                                                                   \
        type v;                                                             \
        memset(&v, 0, sizeof(v));                                           \
        mc_err_t err = gate_call(app_of(env), index, &v);                   \
        if (err == MC_OK) {                                                 \
            memcpy(out, &v, sizeof(v));                                     \
        }                                                                   \
        return err;                                                         \
    }

OUT_IMPORT(n_sysinfo, mc_sysinfo_t, mc_gate_sysinfo)
OUT_IMPORT(n_power_info, mc_power_info_t, mc_gate_power_info)
OUT_IMPORT(n_mesh_info, mc_gate_mesh_info_t, mc_gate_mesh_info)
OUT_IMPORT(n_radio_get, mc_gate_radio_t, mc_gate_radio_get)
OUT_IMPORT_IDX(n_mesh_contact, mc_gate_mesh_contact_t, mc_gate_mesh_contact)
OUT_IMPORT_IDX(n_mesh_message, mc_gate_mesh_message_t, mc_gate_mesh_message)
OUT_IMPORT_IDX(n_mesh_channel, mc_gate_mesh_channel_t, mc_gate_mesh_channel)

static int32_t n_frontlight_set(wasm_exec_env_t env, int32_t on, int32_t level)
{
    return mc_gate_frontlight_set(app_of(env), on != 0, level);
}

/* Two int32 at @p off: on (0/1) and brightness. */
static int32_t n_frontlight_get(wasm_exec_env_t env, uint32_t off)
{
    void *out = app_ptr(env, off, 2 * sizeof(int32_t));
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    bool on = false;
    int level = 0;
    mc_err_t err = mc_gate_frontlight_get(app_of(env), &on, &level);
    if (err == MC_OK) {
        int32_t v[2] = {on ? 1 : 0, level};
        memcpy(out, v, sizeof(v));
    }
    return err;
}

static int32_t n_display_full_refresh(wasm_exec_env_t env)
{
    return mc_gate_display_full_refresh(app_of(env));
}

static int32_t n_alarm_get(wasm_exec_env_t env, int32_t index, uint32_t off)
{
    void *out = app_ptr(env, off, sizeof(mc_gate_alarm_t));
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_gate_alarm_t a;
    mc_err_t err = mc_gate_alarm_get(app_of(env), index, &a);
    if (err == MC_OK) {
        memcpy(out, &a, sizeof(a));
    }
    return err;
}

static int32_t n_alarm_set(wasm_exec_env_t env, int32_t index, uint32_t off)
{
    const void *in = app_ptr(env, off, sizeof(mc_gate_alarm_t));
    if (!in) {
        return MC_ERR_INVALID_ARG;
    }
    /* Read untrusted bool representations as bytes: loading an invalid C bool
     * is undefined even when the result is immediately normalized. */
    const uint8_t *bytes = in;
    mc_gate_alarm_t a = {0};
    a.used = bytes[offsetof(mc_gate_alarm_t, used)] != 0;
    a.on = bytes[offsetof(mc_gate_alarm_t, on)] != 0;
    a.hour = bytes[offsetof(mc_gate_alarm_t, hour)];
    a.minute = bytes[offsetof(mc_gate_alarm_t, minute)];
    a.days = bytes[offsetof(mc_gate_alarm_t, days)];
    return mc_gate_alarm_set(app_of(env), index, &a);
}

static int32_t n_timer_start(wasm_exec_env_t env, uint32_t seconds)
{
    return mc_gate_timer_start(app_of(env), seconds);
}

static int32_t n_timer_stop(wasm_exec_env_t env)
{
    return mc_gate_timer_stop(app_of(env));
}

/* Seconds left (>= 0) or an error. */
static int32_t n_timer_left(wasm_exec_env_t env)
{
    uint32_t left = 0;
    mc_err_t err = mc_gate_timer_left(app_of(env), &left);
    return err != MC_OK ? err : left > INT32_MAX ? INT32_MAX : (int32_t)left;
}

static const uint8_t *mesh_key(wasm_exec_env_t env, uint32_t off)
{
    return app_ptr(env, off, MC_GATE_MESH_KEY_LEN);
}

static int32_t n_mesh_send(wasm_exec_env_t env, uint32_t key_off, const char *text)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_send(app_of(env), key, text) : MC_ERR_INVALID_ARG;
}

static int32_t n_mesh_send_channel(wasm_exec_env_t env, uint32_t slot, const char *text)
{
    return mc_gate_mesh_send_channel(app_of(env), slot, text);
}

static int32_t n_mesh_advert(wasm_exec_env_t env)
{
    return mc_gate_mesh_advert(app_of(env));
}

static int32_t n_mesh_set_name(wasm_exec_env_t env, const char *name)
{
    return mc_gate_mesh_set_name(app_of(env), name);
}

static int32_t n_mesh_contact_remove(wasm_exec_env_t env, uint32_t key_off)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_contact_remove(app_of(env), key) : MC_ERR_INVALID_ARG;
}

/* @p psk "" for none; @p slot_off 0 if the slot is not wanted. */
static int32_t n_mesh_channel_add(wasm_exec_env_t env, const char *name, const char *psk, uint32_t slot_off)
{
    void *out = NULL;
    if (slot_off && !(out = app_ptr(env, slot_off, sizeof(uint32_t)))) {
        return MC_ERR_INVALID_ARG;
    }
    uint32_t slot = 0;
    mc_err_t err = mc_gate_mesh_channel_add(app_of(env), name, psk && psk[0] ? psk : NULL, &slot);
    if (err == MC_OK && out) {
        memcpy(out, &slot, sizeof(slot));
    }
    return err;
}

static int32_t n_mesh_channel_remove(wasm_exec_env_t env, uint32_t slot)
{
    return mc_gate_mesh_channel_remove(app_of(env), slot);
}

/* Files of the package (gate ABI 0.12): byte count or size (>= 0) or an error (< 0). */
static int32_t n_asset_read(wasm_exec_env_t env, const char *name, uint32_t offset, void *buf, uint32_t size)
{
    size_t got = 0;
    mc_err_t err = mc_gate_asset_read(app_of(env), name, offset, buf, size, &got);
    return err == MC_OK ? (int32_t)got : err;
}

static int32_t n_asset_size(wasm_exec_env_t env, const char *name)
{
    uint32_t size = 0;
    mc_err_t err = mc_gate_asset_size(app_of(env), name, &size);
    return err != MC_OK ? err : size > INT32_MAX ? MC_ERR_NOT_SUPPORTED : (int32_t)size;
}

/* Languages (gate ABI 0.14): length (>= 0) or an error (< 0). A missing text
 * still leaves the key in the buffer. */
static int32_t n_lang_get(wasm_exec_env_t env, char *buf, uint32_t size)
{
    mc_err_t err = mc_gate_lang_get(app_of(env), buf, size);
    return err == MC_OK ? (int32_t)strlen(buf) : err;
}

static int32_t n_text(wasm_exec_env_t env, const char *key, char *buf, uint32_t size)
{
    mc_err_t err = mc_gate_app_text(app_of(env), key, buf, size);
    return err == MC_OK ? (int32_t)strlen(buf) : err;
}

/* Canvas (gate ABI 0.12). */
static int32_t n_canvas_show(wasm_exec_env_t env, int32_t on)
{
    return mc_gate_canvas_show(app_of(env), on != 0);
}

static int32_t n_canvas_draw(wasm_exec_env_t env, int32_t x, int32_t y, int32_t w, int32_t h, const void *px,
                             uint32_t len)
{
    return mc_gate_canvas_draw(app_of(env), x, y, w, h, px, len);
}

/* gate ABI 0.21: the picture of an image widget (pixels as on the canvas) */
static int32_t n_ui_set_image(wasm_exec_env_t env, int32_t id, int32_t w, int32_t h, const void *px, uint32_t len)
{
    return mc_gate_ui_set_image(app_of(env), (mc_ui_id_t)id, w, h, px, len);
}

static int32_t n_canvas_fill(wasm_exec_env_t env, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t level)
{
    return mc_gate_canvas_fill(app_of(env), x, y, w, h, level);
}

static int32_t n_canvas_flush(wasm_exec_env_t env)
{
    return mc_gate_canvas_flush(app_of(env));
}

/* ---- gate ABI 0.19: NFC ---------------------------------------------------
 * Reading returns the byte count (>= 0) or an error (< 0). A key offset of 0
 * means no key (MIFARE Classic default key A). */
_Static_assert(sizeof(mc_gate_nfc_tag_t) == 48, "ABI: mc_nfc_tag_t");
_Static_assert(sizeof(mc_gate_nfc_status_t) == 8, "ABI: mc_nfc_status_t");
_Static_assert(sizeof(mc_gate_nfc_key_t) == 8, "ABI: mc_nfc_key_t");

OUT_IMPORT(n_nfc_status, mc_gate_nfc_status_t, mc_gate_nfc_status)

static int32_t n_nfc_scan(wasm_exec_env_t env, uint32_t timeout_ms, uint32_t off)
{
    void *out = app_ptr(env, off, sizeof(mc_gate_nfc_tag_t));
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_gate_nfc_tag_t tag;
    mc_err_t err = mc_gate_nfc_scan(app_of(env), timeout_ms, &tag);
    if (err == MC_OK) {
        memcpy(out, &tag, sizeof(tag));
    }
    return err;
}

static int32_t n_nfc_ndef_read(wasm_exec_env_t env, uint8_t *buf, uint32_t size)
{
    size_t len = 0;
    mc_err_t err = mc_gate_nfc_ndef_read(app_of(env), buf, size, &len);
    return err == MC_OK ? (int32_t)len : err;
}

static int32_t n_nfc_ndef_write(wasm_exec_env_t env, const uint8_t *msg, uint32_t len)
{
    return mc_gate_nfc_ndef_write(app_of(env), msg, len);
}

/* The key of the app, copied; NULL for offset 0 or a bad pointer (*bad). */
static const mc_gate_nfc_key_t *nfc_key(wasm_exec_env_t env, uint32_t off, mc_gate_nfc_key_t *copy, bool *bad)
{
    *bad = false;
    if (off == 0) {
        return NULL;
    }
    const void *k = app_ptr(env, off, sizeof(*copy));
    if (!k) {
        *bad = true;
        return NULL;
    }
    memcpy(copy, k, sizeof(*copy));
    return copy;
}

static int32_t n_nfc_block_read(wasm_exec_env_t env, uint32_t block, uint32_t key_off, uint8_t *buf, uint32_t size)
{
    mc_gate_nfc_key_t k;
    bool bad;
    const mc_gate_nfc_key_t *key = nfc_key(env, key_off, &k, &bad);
    if (bad) {
        return MC_ERR_INVALID_ARG;
    }
    size_t got = 0;
    mc_err_t err = mc_gate_nfc_block_read(app_of(env), block, key, buf, size, &got);
    return err == MC_OK ? (int32_t)got : err;
}

static int32_t n_nfc_block_write(wasm_exec_env_t env, uint32_t block, uint32_t key_off, const uint8_t *data,
                                 uint32_t len)
{
    mc_gate_nfc_key_t k;
    bool bad;
    const mc_gate_nfc_key_t *key = nfc_key(env, key_off, &k, &bad);
    if (bad) {
        return MC_ERR_INVALID_ARG;
    }
    return mc_gate_nfc_block_write(app_of(env), block, key, data, len);
}

static int32_t n_nfc_emulate(wasm_exec_env_t env, const uint8_t *ndef, uint32_t len)
{
    return mc_gate_nfc_emulate(app_of(env), ndef, len);
}

static int32_t n_nfc_emulate_stop(wasm_exec_env_t env)
{
    return mc_gate_nfc_emulate_stop(app_of(env));
}

/* ---- gate ABI 0.21: mesh details (0.9), tools (0.10), servers (0.11) ------
 * The C app functions of these versions, now also for WebAssembly apps. A key
 * offset of 0 means no key where the gate allows none (chats on a channel). */
_Static_assert(sizeof(mc_datetime_t) == 8, "ABI: mc_datetime_t");
_Static_assert(sizeof(mc_gate_mesh_message_ex_t) == 220, "ABI: mc_mesh_message_ex_t");
_Static_assert(sizeof(mc_gate_mesh_contact_info_t) == 148, "ABI: mc_mesh_contact_info_t");
_Static_assert(sizeof(mc_gate_mesh_channel_prefs_t) == 34, "ABI: mc_mesh_channel_prefs_t");
_Static_assert(sizeof(mc_gate_mesh_prefs_t) == 48, "ABI: mc_mesh_prefs_t");
_Static_assert(sizeof(mc_gate_mesh_probe_t) == 52, "ABI: mc_mesh_probe_t");
_Static_assert(sizeof(mc_gate_mesh_reading_t) == 16, "ABI: mc_mesh_reading_t");
_Static_assert(sizeof(mc_gate_mesh_status_t) == 60, "ABI: mc_mesh_status_t");
_Static_assert(sizeof(mc_gate_mesh_peer_t) == 12, "ABI: mc_mesh_peer_t");
_Static_assert(sizeof(mc_gate_mesh_remote_t) == 732, "ABI: mc_mesh_remote_t");
_Static_assert(sizeof(mc_gate_mesh_session_t) == 8, "ABI: mc_mesh_session_t");
_Static_assert(sizeof(mc_gate_mesh_import_t) == 8, "ABI: mc_mesh_import_t");

OUT_IMPORT_IDX(n_time_from_epoch, mc_datetime_t, mc_gate_time_from_epoch)
OUT_IMPORT_IDX(n_mesh_message_ex, mc_gate_mesh_message_ex_t, mc_gate_mesh_message_ex)
OUT_IMPORT_IDX(n_mesh_channel_prefs, mc_gate_mesh_channel_prefs_t, mc_gate_mesh_channel_prefs)
OUT_IMPORT(n_mesh_prefs, mc_gate_mesh_prefs_t, mc_gate_mesh_prefs)
OUT_IMPORT(n_mesh_probe, mc_gate_mesh_probe_t, mc_gate_mesh_probe)
OUT_IMPORT(n_mesh_remote, mc_gate_mesh_remote_t, mc_gate_mesh_remote)
OUT_IMPORT(n_mesh_import, mc_gate_mesh_import_t, mc_gate_mesh_import)

/* The key at @p off, NULL for offset 0; false for a bad pointer. */
static bool mesh_key_opt(wasm_exec_env_t env, uint32_t off, const uint8_t **key)
{
    *key = off ? mesh_key(env, off) : NULL;
    return !off || *key;
}

static int32_t n_mesh_mark_read(wasm_exec_env_t env, uint32_t channel, uint32_t key_off)
{
    const uint8_t *key;
    if (!mesh_key_opt(env, key_off, &key)) {
        return MC_ERR_INVALID_ARG;
    }
    return mc_gate_mesh_mark_read(app_of(env), channel, key);
}

static int32_t n_mesh_message_delete(wasm_exec_env_t env, uint32_t seq)
{
    return mc_gate_mesh_message_delete(app_of(env), seq);
}

static int32_t n_mesh_chat_clear(wasm_exec_env_t env, uint32_t channel, uint32_t key_off)
{
    const uint8_t *key;
    if (!mesh_key_opt(env, key_off, &key)) {
        return MC_ERR_INVALID_ARG;
    }
    return mc_gate_mesh_chat_clear(app_of(env), channel, key);
}

static int32_t n_mesh_resend(wasm_exec_env_t env, uint32_t seq)
{
    return mc_gate_mesh_resend(app_of(env), seq);
}

static int32_t n_mesh_contact_info(wasm_exec_env_t env, uint32_t key_off, uint32_t off)
{
    const uint8_t *key = mesh_key(env, key_off);
    void *out = app_ptr(env, off, sizeof(mc_gate_mesh_contact_info_t));
    if (!key || !out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_gate_mesh_contact_info_t v;
    memset(&v, 0, sizeof(v));
    mc_err_t err = mc_gate_mesh_contact_info(app_of(env), key, &v);
    if (err == MC_OK) {
        memcpy(out, &v, sizeof(v));
    }
    return err;
}

static int32_t n_mesh_contact_set_flags(wasm_exec_env_t env, uint32_t key_off, uint32_t flags)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_contact_set_flags(app_of(env), key, flags) : MC_ERR_INVALID_ARG;
}

static int32_t n_mesh_reset_path(wasm_exec_env_t env, uint32_t key_off)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_reset_path(app_of(env), key) : MC_ERR_INVALID_ARG;
}

static int32_t n_mesh_channel_rename(wasm_exec_env_t env, uint32_t slot, const char *name)
{
    return mc_gate_mesh_channel_rename(app_of(env), slot, name);
}

static int32_t n_mesh_channel_set_prefs(wasm_exec_env_t env, uint32_t slot, uint32_t off)
{
    const void *in = app_ptr(env, off, sizeof(mc_gate_mesh_channel_prefs_t));
    if (!in) {
        return MC_ERR_INVALID_ARG;
    }
    mc_gate_mesh_channel_prefs_t p; /* bytes only: a copy is safe */
    memcpy(&p, in, sizeof(p));
    return mc_gate_mesh_channel_set_prefs(app_of(env), slot, &p);
}

static int32_t n_mesh_block(wasm_exec_env_t env, const char *name, int32_t blocked)
{
    return mc_gate_mesh_block(app_of(env), name, blocked != 0);
}

/* @p off: 32 bytes for the name. */
static int32_t n_mesh_blocked(wasm_exec_env_t env, uint32_t index, uint32_t off)
{
    char name[32];
    void *out = app_ptr(env, off, sizeof(name));
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(name, 0, sizeof(name));
    mc_err_t err = mc_gate_mesh_blocked(app_of(env), index, name);
    if (err == MC_OK) {
        memcpy(out, name, sizeof(name));
    }
    return err;
}

static int32_t n_mesh_set_prefs(wasm_exec_env_t env, uint32_t off)
{
    const uint8_t *in = app_ptr(env, off, sizeof(mc_gate_mesh_prefs_t));
    if (!in) {
        return MC_ERR_INVALID_ARG;
    }
    /* Untrusted bools as bytes, as in n_alarm_set. */
    mc_gate_mesh_prefs_t p;
    memset(&p, 0, sizeof(p));
    p.notify_new_contacts = in[offsetof(mc_gate_mesh_prefs_t, notify_new_contacts)] != 0;
    p.share_position = in[offsetof(mc_gate_mesh_prefs_t, share_position)] != 0;
    memcpy(&p.lat_e6, in + offsetof(mc_gate_mesh_prefs_t, lat_e6), sizeof(p.lat_e6));
    memcpy(&p.lon_e6, in + offsetof(mc_gate_mesh_prefs_t, lon_e6), sizeof(p.lon_e6));
    memcpy(&p.advert_hours, in + offsetof(mc_gate_mesh_prefs_t, advert_hours), sizeof(p.advert_hours));
    memcpy(p.scope, in + offsetof(mc_gate_mesh_prefs_t, scope), sizeof(p.scope));
    return mc_gate_mesh_set_prefs(app_of(env), &p);
}

static int32_t n_mesh_advert_local(wasm_exec_env_t env)
{
    return mc_gate_mesh_advert_local(app_of(env));
}

/* @p off: 32 bytes for the key. */
static int32_t n_mesh_self_pub(wasm_exec_env_t env, uint32_t off)
{
    uint8_t pub[32];
    void *out = app_ptr(env, off, sizeof(pub));
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(pub, 0, sizeof(pub));
    mc_err_t err = mc_gate_mesh_self_pub(app_of(env), pub);
    if (err == MC_OK) {
        memcpy(out, pub, sizeof(pub));
    }
    return err;
}

static int32_t n_mesh_contact_add(wasm_exec_env_t env, uint32_t pub_off, const char *name, uint32_t type)
{
    const uint8_t *pub = app_ptr(env, pub_off, 32);
    return pub ? mc_gate_mesh_contact_add(app_of(env), pub, name, type) : MC_ERR_INVALID_ARG;
}

/* @p n one-byte hashes at @p hashes_off (no pointer needed for 0). */
static int32_t n_mesh_set_path(wasm_exec_env_t env, uint32_t key_off, uint32_t hashes_off, uint32_t n)
{
    const uint8_t *key = mesh_key(env, key_off);
    const uint8_t *hashes = n ? app_ptr(env, hashes_off, n) : NULL;
    if (!key || (n && !hashes)) {
        return MC_ERR_INVALID_ARG;
    }
    return mc_gate_mesh_set_path(app_of(env), key, hashes, n);
}

static int32_t n_mesh_ping(wasm_exec_env_t env, uint32_t key_off)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_ping(app_of(env), key) : MC_ERR_INVALID_ARG;
}

static int32_t n_mesh_trace(wasm_exec_env_t env, uint32_t key_off)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_trace(app_of(env), key) : MC_ERR_INVALID_ARG;
}

/* @p password "" for a guest. */
static int32_t n_mesh_login(wasm_exec_env_t env, uint32_t key_off, const char *password)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_login(app_of(env), key, password) : MC_ERR_INVALID_ARG;
}

static int32_t n_mesh_logout(wasm_exec_env_t env, uint32_t key_off)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_logout(app_of(env), key) : MC_ERR_INVALID_ARG;
}

static int32_t n_mesh_session(wasm_exec_env_t env, uint32_t key_off, uint32_t off)
{
    const uint8_t *key = mesh_key(env, key_off);
    void *out = app_ptr(env, off, sizeof(mc_gate_mesh_session_t));
    if (!key || !out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_gate_mesh_session_t v;
    memset(&v, 0, sizeof(v));
    mc_err_t err = mc_gate_mesh_session(app_of(env), key, &v);
    if (err == MC_OK) {
        memcpy(out, &v, sizeof(v));
    }
    return err;
}

static int32_t n_mesh_request(wasm_exec_env_t env, uint32_t key_off, uint32_t kind)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_request(app_of(env), key, kind) : MC_ERR_INVALID_ARG;
}

static int32_t n_mesh_command(wasm_exec_env_t env, uint32_t key_off, const char *text)
{
    const uint8_t *key = mesh_key(env, key_off);
    return key ? mc_gate_mesh_command(app_of(env), key, text) : MC_ERR_INVALID_ARG;
}

static int32_t n_mesh_export(wasm_exec_env_t env)
{
    return mc_gate_mesh_export(app_of(env));
}

/* Signatures: i = i32, I = i64, $ = string (checked), * ~ = buffer + length (checked). */
/* ---- gate ABI 0.22: system settings, store, languages, time --------------
 * For settings and store apps in WebAssembly; the gate checks SYSTEM and
 * INSTALL as for C apps. */
_Static_assert(sizeof(mc_store_entry_t) == 412, "ABI: mc_store_entry_t");
_Static_assert(sizeof(mc_store_info_t) == 48, "ABI: mc_store_info_t");
_Static_assert(sizeof(mc_gate_lang_t) == 40, "ABI: mc_lang_t");
_Static_assert(sizeof(mc_gate_kbd_t) == 50, "ABI: mc_kbd_t");
_Static_assert(sizeof(mc_gate_display_t) == 20, "ABI: mc_display_t");
_Static_assert(sizeof(mc_gate_fs_usage_t) == 8, "ABI: mc_fs_usage_t");

static int32_t n_time_set(wasm_exec_env_t env, uint32_t off)
{
    const void *in = app_ptr(env, off, sizeof(mc_datetime_t));
    if (!in) {
        return MC_ERR_INVALID_ARG;
    }
    mc_datetime_t dt;
    memcpy(&dt, in, sizeof(dt));
    return mc_gate_time_set(app_of(env), &dt);
}

static int32_t n_text_n(wasm_exec_env_t env, const char *key, uint32_t n, char *buf, uint32_t size)
{
    mc_err_t err = mc_gate_app_text_n(app_of(env), key, n, buf, size);
    return err == MC_OK ? (int32_t)strlen(buf) : err;
}

static int32_t n_power_set_idle(wasm_exec_env_t env, uint32_t seconds)
{
    return mc_gate_power_set_idle(app_of(env), seconds);
}

static int32_t n_power_sleep(wasm_exec_env_t env)
{
    return mc_gate_power_sleep(app_of(env));
}

static int32_t n_power_off(wasm_exec_env_t env)
{
    return mc_gate_power_off(app_of(env));
}

static int32_t n_radio_set(wasm_exec_env_t env, uint32_t off)
{
    const uint8_t *in = app_ptr(env, off, sizeof(mc_gate_radio_t));
    if (!in) {
        return MC_ERR_INVALID_ARG;
    }
    /* Only the settable fields; the bools are get-only and stay false. */
    mc_gate_radio_t r;
    memset(&r, 0, sizeof(r));
    memcpy(&r.freq_khz, in + offsetof(mc_gate_radio_t, freq_khz), sizeof(r.freq_khz));
    memcpy(&r.bw_x10, in + offsetof(mc_gate_radio_t, bw_x10), sizeof(r.bw_x10));
    r.sf = in[offsetof(mc_gate_radio_t, sf)];
    r.cr = in[offsetof(mc_gate_radio_t, cr)];
    memcpy(&r.tx_dbm, in + offsetof(mc_gate_radio_t, tx_dbm), sizeof(r.tx_dbm));
    return mc_gate_radio_set(app_of(env), &r);
}

/* 1 or 0 (>= 0), or an error (< 0). */
static int32_t n_devmode_get(wasm_exec_env_t env)
{
    bool on = false;
    mc_err_t err = mc_gate_devmode_get(app_of(env), &on);
    return err == MC_OK ? (on ? 1 : 0) : err;
}

static int32_t n_devmode_set(wasm_exec_env_t env, int32_t on)
{
    return mc_gate_devmode_set(app_of(env), on != 0);
}

OUT_IMPORT(n_store_load, mc_store_info_t, mc_gate_store_load)
OUT_IMPORT_IDX(n_store_entry, mc_store_entry_t, mc_gate_store_entry)
OUT_IMPORT_IDX(n_store_installed, mc_store_entry_t, mc_gate_store_installed)
OUT_IMPORT_IDX(n_lang_info, mc_gate_lang_t, mc_gate_lang_info)
OUT_IMPORT_IDX(n_kbd_info, mc_gate_kbd_t, mc_gate_kbd_info)
OUT_IMPORT(n_display_info, mc_gate_display_t, mc_gate_display_info)
OUT_IMPORT(n_fs_usage, mc_gate_fs_usage_t, mc_gate_fs_usage)

static int32_t n_store_install(wasm_exec_env_t env, const char *id)
{
    return mc_gate_store_install(app_of(env), id);
}

static int32_t n_store_remove(wasm_exec_env_t env, const char *id, int32_t keep_data)
{
    return mc_gate_store_remove(app_of(env), id, keep_data != 0);
}

static int32_t n_store_rollback(wasm_exec_env_t env, const char *id)
{
    return mc_gate_store_rollback(app_of(env), id);
}

static int32_t n_lang_set(wasm_exec_env_t env, const char *code)
{
    return mc_gate_lang_set(app_of(env), code);
}

static int32_t n_kbd_set_active(wasm_exec_env_t env, const char *code, int32_t on)
{
    return mc_gate_kbd_set_active(app_of(env), code, on != 0);
}

static int32_t n_display_set_mode(wasm_exec_env_t env, uint32_t mode)
{
    return mc_gate_display_set_mode(app_of(env), mode);
}

static int32_t n_display_set_crisp(wasm_exec_env_t env, int32_t on)
{
    return mc_gate_display_set_crisp(app_of(env), on != 0);
}

/* ---- gate ABI 0.23: network, OS updates, catalog download ------------------ */
_Static_assert(sizeof(mc_gate_net_t) == 56, "ABI: mc_net_t");
_Static_assert(sizeof(mc_gate_net_ap_t) == 36, "ABI: mc_net_ap_t");
_Static_assert(sizeof(mc_gate_ota_t) == 48, "ABI: mc_ota_t");

OUT_IMPORT(n_net_info, mc_gate_net_t, mc_gate_net_info)
OUT_IMPORT(n_ota_info, mc_gate_ota_t, mc_gate_ota_info)

static int32_t n_net_set_enabled(wasm_exec_env_t env, int32_t on)
{
    return mc_gate_net_set_enabled(app_of(env), on != 0);
}

/* Fills up to @p max networks at @p off; the count (>= 0) or an error. */
static int32_t n_net_scan(wasm_exec_env_t env, uint32_t off, uint32_t max)
{
    if (max == 0 || max > 32) {
        return MC_ERR_INVALID_ARG;
    }
    void *out = app_ptr(env, off, max * sizeof(mc_gate_net_ap_t));
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_gate_net_ap_t aps[32];
    uint32_t n = 0;
    mc_err_t err = mc_gate_net_scan(app_of(env), aps, max, &n);
    if (err == MC_OK) {
        memcpy(out, aps, n * sizeof(aps[0]));
    }
    return err == MC_OK ? (int32_t)n : err;
}

static int32_t n_net_connect(wasm_exec_env_t env, const char *ssid, const char *password)
{
    return mc_gate_net_connect(app_of(env), ssid, password);
}

static int32_t n_net_forget(wasm_exec_env_t env)
{
    return mc_gate_net_forget(app_of(env));
}

/* The length (>= 0) or an error. */
static int32_t n_net_get(wasm_exec_env_t env, const char *url, void *buf, uint32_t size)
{
    size_t len = 0;
    mc_err_t err = mc_gate_net_get(app_of(env), url, buf, size, &len);
    return err == MC_OK ? (int32_t)len : err;
}

static int32_t n_ota_check(wasm_exec_env_t env)
{
    return mc_gate_ota_check(app_of(env));
}

static int32_t n_ota_install(wasm_exec_env_t env)
{
    return mc_gate_ota_install(app_of(env));
}

static int32_t n_ota_restart(wasm_exec_env_t env)
{
    return mc_gate_ota_restart(app_of(env));
}

static int32_t n_store_refresh(wasm_exec_env_t env)
{
    return mc_gate_store_refresh(app_of(env));
}

static NativeSymbol s_natives[] = {
    {"mc_log", (void *)n_log, "($)", NULL},
    {"mc_notify", (void *)n_notify, "($)i", NULL},
    {"mc_ui_add", (void *)n_ui_add, "(ii$i)i", NULL},
    {"mc_ui_set_text", (void *)n_ui_set_text, "(i$)i", NULL},
    {"mc_ui_set_value", (void *)n_ui_set_value, "(ii)i", NULL},
    {"mc_ui_get_value", (void *)n_ui_get_value, "(ii)i", NULL},
    {"mc_ui_get_text", (void *)n_ui_get_text, "(i*~)i", NULL},
    {"mc_ui_remove", (void *)n_ui_remove, "(i)i", NULL},
    {"mc_ui_next_event", (void *)n_ui_next_event, "(ii)i", NULL},
    {"mc_ui_set_icon", (void *)n_ui_set_icon, "(i$)i", NULL},
    {"mc_kv_get", (void *)n_kv_get, "($*~)i", NULL},
    {"mc_kv_set", (void *)n_kv_set, "($*~)i", NULL},
    {"mc_time_now_ms", (void *)n_time_now_ms, "()I", NULL},
    {"mc_time_local", (void *)n_time_local, "(i)i", NULL},
    {"mc_fs_read", (void *)n_fs_read, "(i$i*~)i", NULL},
    {"mc_fs_size", (void *)n_fs_size, "(i$)i", NULL},
    {"mc_fs_list", (void *)n_fs_list, "(ii*~)i", NULL},
    {"mc_fs_write", (void *)n_fs_write, "($*~)i", NULL},
    {"mc_fs_remove", (void *)n_fs_remove, "($)i", NULL},
    {"mc_frontlight_set", (void *)n_frontlight_set, "(ii)i", NULL},
    {"mc_frontlight_get", (void *)n_frontlight_get, "(i)i", NULL},
    {"mc_sysinfo", (void *)n_sysinfo, "(i)i", NULL},
    {"mc_display_full_refresh", (void *)n_display_full_refresh, "()i", NULL},
    {"mc_power_info", (void *)n_power_info, "(i)i", NULL},
    {"mc_alarm_get", (void *)n_alarm_get, "(ii)i", NULL},
    {"mc_alarm_set", (void *)n_alarm_set, "(ii)i", NULL},
    {"mc_timer_start", (void *)n_timer_start, "(i)i", NULL},
    {"mc_timer_stop", (void *)n_timer_stop, "()i", NULL},
    {"mc_timer_left", (void *)n_timer_left, "()i", NULL},
    {"mc_mesh_info", (void *)n_mesh_info, "(i)i", NULL},
    {"mc_mesh_contact", (void *)n_mesh_contact, "(ii)i", NULL},
    {"mc_mesh_message", (void *)n_mesh_message, "(ii)i", NULL},
    {"mc_mesh_channel", (void *)n_mesh_channel, "(ii)i", NULL},
    {"mc_mesh_send", (void *)n_mesh_send, "(i$)i", NULL},
    {"mc_mesh_send_channel", (void *)n_mesh_send_channel, "(i$)i", NULL},
    {"mc_mesh_advert", (void *)n_mesh_advert, "()i", NULL},
    {"mc_mesh_set_name", (void *)n_mesh_set_name, "($)i", NULL},
    {"mc_mesh_contact_remove", (void *)n_mesh_contact_remove, "(i)i", NULL},
    {"mc_mesh_channel_add", (void *)n_mesh_channel_add, "($$i)i", NULL},
    {"mc_mesh_channel_remove", (void *)n_mesh_channel_remove, "(i)i", NULL},
    {"mc_radio_get", (void *)n_radio_get, "(i)i", NULL},
    {"mc_asset_read", (void *)n_asset_read, "($i*~)i", NULL},
    {"mc_asset_size", (void *)n_asset_size, "($)i", NULL},
    {"mc_canvas_show", (void *)n_canvas_show, "(i)i", NULL},
    {"mc_canvas_draw", (void *)n_canvas_draw, "(iiii*~)i", NULL},
    {"mc_ui_set_image", (void *)n_ui_set_image, "(iii*~)i", NULL},
    {"mc_canvas_fill", (void *)n_canvas_fill, "(iiiii)i", NULL},
    {"mc_canvas_flush", (void *)n_canvas_flush, "()i", NULL},
    {"mc_lang_get", (void *)n_lang_get, "(*~)i", NULL},
    {"mc_text", (void *)n_text, "($*~)i", NULL},
    {"mc_nfc_status", (void *)n_nfc_status, "(i)i", NULL},
    {"mc_nfc_scan", (void *)n_nfc_scan, "(ii)i", NULL},
    {"mc_nfc_ndef_read", (void *)n_nfc_ndef_read, "(*~)i", NULL},
    {"mc_nfc_ndef_write", (void *)n_nfc_ndef_write, "(*~)i", NULL},
    {"mc_nfc_block_read", (void *)n_nfc_block_read, "(ii*~)i", NULL},
    {"mc_nfc_block_write", (void *)n_nfc_block_write, "(ii*~)i", NULL},
    {"mc_nfc_emulate", (void *)n_nfc_emulate, "(*~)i", NULL},
    {"mc_nfc_emulate_stop", (void *)n_nfc_emulate_stop, "()i", NULL},
    {"mc_time_from_epoch", (void *)n_time_from_epoch, "(ii)i", NULL},
    {"mc_mesh_message_ex", (void *)n_mesh_message_ex, "(ii)i", NULL},
    {"mc_mesh_mark_read", (void *)n_mesh_mark_read, "(ii)i", NULL},
    {"mc_mesh_message_delete", (void *)n_mesh_message_delete, "(i)i", NULL},
    {"mc_mesh_chat_clear", (void *)n_mesh_chat_clear, "(ii)i", NULL},
    {"mc_mesh_resend", (void *)n_mesh_resend, "(i)i", NULL},
    {"mc_mesh_contact_info", (void *)n_mesh_contact_info, "(ii)i", NULL},
    {"mc_mesh_contact_set_flags", (void *)n_mesh_contact_set_flags, "(ii)i", NULL},
    {"mc_mesh_reset_path", (void *)n_mesh_reset_path, "(i)i", NULL},
    {"mc_mesh_channel_rename", (void *)n_mesh_channel_rename, "(i$)i", NULL},
    {"mc_mesh_channel_prefs", (void *)n_mesh_channel_prefs, "(ii)i", NULL},
    {"mc_mesh_channel_set_prefs", (void *)n_mesh_channel_set_prefs, "(ii)i", NULL},
    {"mc_mesh_block", (void *)n_mesh_block, "($i)i", NULL},
    {"mc_mesh_blocked", (void *)n_mesh_blocked, "(ii)i", NULL},
    {"mc_mesh_prefs", (void *)n_mesh_prefs, "(i)i", NULL},
    {"mc_mesh_set_prefs", (void *)n_mesh_set_prefs, "(i)i", NULL},
    {"mc_mesh_advert_local", (void *)n_mesh_advert_local, "()i", NULL},
    {"mc_mesh_self_pub", (void *)n_mesh_self_pub, "(i)i", NULL},
    {"mc_mesh_contact_add", (void *)n_mesh_contact_add, "(i$i)i", NULL},
    {"mc_mesh_set_path", (void *)n_mesh_set_path, "(iii)i", NULL},
    {"mc_mesh_ping", (void *)n_mesh_ping, "(i)i", NULL},
    {"mc_mesh_trace", (void *)n_mesh_trace, "(i)i", NULL},
    {"mc_mesh_probe", (void *)n_mesh_probe, "(i)i", NULL},
    {"mc_mesh_login", (void *)n_mesh_login, "(i$)i", NULL},
    {"mc_mesh_logout", (void *)n_mesh_logout, "(i)i", NULL},
    {"mc_mesh_session", (void *)n_mesh_session, "(ii)i", NULL},
    {"mc_mesh_request", (void *)n_mesh_request, "(ii)i", NULL},
    {"mc_mesh_remote", (void *)n_mesh_remote, "(i)i", NULL},
    {"mc_mesh_command", (void *)n_mesh_command, "(i$)i", NULL},
    {"mc_mesh_export", (void *)n_mesh_export, "()i", NULL},
    {"mc_mesh_import", (void *)n_mesh_import, "(i)i", NULL},
    {"mc_time_set", (void *)n_time_set, "(i)i", NULL},
    {"mc_text_n", (void *)n_text_n, "($i*~)i", NULL},
    {"mc_power_set_idle", (void *)n_power_set_idle, "(i)i", NULL},
    {"mc_power_sleep", (void *)n_power_sleep, "()i", NULL},
    {"mc_power_off", (void *)n_power_off, "()i", NULL},
    {"mc_radio_set", (void *)n_radio_set, "(i)i", NULL},
    {"mc_devmode_get", (void *)n_devmode_get, "()i", NULL},
    {"mc_devmode_set", (void *)n_devmode_set, "(i)i", NULL},
    {"mc_store_load", (void *)n_store_load, "(i)i", NULL},
    {"mc_store_entry", (void *)n_store_entry, "(ii)i", NULL},
    {"mc_store_installed", (void *)n_store_installed, "(ii)i", NULL},
    {"mc_store_install", (void *)n_store_install, "($)i", NULL},
    {"mc_store_remove", (void *)n_store_remove, "($i)i", NULL},
    {"mc_store_rollback", (void *)n_store_rollback, "($)i", NULL},
    {"mc_lang_info", (void *)n_lang_info, "(ii)i", NULL},
    {"mc_lang_set", (void *)n_lang_set, "($)i", NULL},
    {"mc_kbd_info", (void *)n_kbd_info, "(ii)i", NULL},
    {"mc_kbd_set_active", (void *)n_kbd_set_active, "($i)i", NULL},
    {"mc_display_info", (void *)n_display_info, "(i)i", NULL},
    {"mc_display_set_mode", (void *)n_display_set_mode, "(i)i", NULL},
    {"mc_fs_usage", (void *)n_fs_usage, "(i)i", NULL},
    {"mc_display_set_crisp", (void *)n_display_set_crisp, "(i)i", NULL},
    {"mc_net_info", (void *)n_net_info, "(i)i", NULL},
    {"mc_net_set_enabled", (void *)n_net_set_enabled, "(i)i", NULL},
    {"mc_net_scan", (void *)n_net_scan, "(ii)i", NULL},
    {"mc_net_connect", (void *)n_net_connect, "($$)i", NULL},
    {"mc_net_forget", (void *)n_net_forget, "()i", NULL},
    {"mc_net_get", (void *)n_net_get, "($*~)i", NULL},
    {"mc_ota_info", (void *)n_ota_info, "(i)i", NULL},
    {"mc_ota_check", (void *)n_ota_check, "()i", NULL},
    {"mc_ota_install", (void *)n_ota_install, "()i", NULL},
    {"mc_ota_restart", (void *)n_ota_restart, "()i", NULL},
    {"mc_store_refresh", (void *)n_store_refresh, "()i", NULL},
};

/* ---- runtime and apps ---------------------------------------------------- */

mc_err_t mc_wasm_init(void)
{
    if (s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_mem_quota_init(&s_quota, "os.wasm", WASM_POOL_INTERNAL, WASM_POOL_PSRAM);

    RuntimeInitArgs args;
    memset(&args, 0, sizeof(args));
    args.mem_alloc_type = Alloc_With_Allocator;
    args.mem_alloc_option.allocator.malloc_func = (void *)rt_malloc;
    args.mem_alloc_option.allocator.realloc_func = (void *)rt_realloc;
    args.mem_alloc_option.allocator.free_func = (void *)rt_free;
    args.native_module_name = "env";
    args.native_symbols = s_natives;
    args.n_native_symbols = sizeof(s_natives) / sizeof(s_natives[0]);
    if (!wasm_runtime_full_init(&args)) {
        MC_LOGE(TAG, "runtime init failed");
        return MC_ERR_NO_MEM;
    }
    s_ready = true;
    return MC_OK;
}

mc_err_t mc_wasm_register(const mc_wasm_app_t *app)
{
    if (!app || !app->manifest || (!app->module && !app->load) || app->module_size < 8 ||
        app->module_size > UINT32_MAX / 2 || !mc_app_id_valid(app->manifest->id)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = MC_ERR_FULL;
    mc_lock(&s_lock);
    for (size_t i = 0; i < MC_WASM_MAX_APPS; i++) {
        if (s_apps[i].manifest && strcmp(s_apps[i].manifest->id, app->manifest->id) == 0) {
            err = MC_ERR_INVALID_STATE;
            break;
        }
        if (!s_apps[i].manifest) {
            s_apps[i] = *app;
            err = MC_OK;
            break;
        }
    }
    mc_unlock(&s_lock);
    return err;
}

mc_err_t mc_wasm_unregister(const char *app_id)
{
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_lock(&s_lock);
    for (size_t i = 0; app_id && i < MC_WASM_MAX_APPS; i++) {
        if (s_apps[i].manifest && strcmp(s_apps[i].manifest->id, app_id) == 0) {
            err = MC_OK;
            for (size_t k = 0; k < MC_WASM_MAX_APPS; k++) {
                if (s_running[k].inst && strcmp(s_running[k].id, app_id) == 0) {
                    err = MC_ERR_INVALID_STATE;
                }
            }
            if (err == MC_OK) {
                memset(&s_apps[i], 0, sizeof(s_apps[i]));
            }
            break;
        }
    }
    mc_unlock(&s_lock);
    return err;
}

/* Copy of the registration, so a concurrent unregister cannot change it. */
static bool find(const char *id, mc_wasm_app_t *out)
{
    bool found = false;
    mc_lock(&s_lock);
    for (size_t i = 0; id && i < MC_WASM_MAX_APPS; i++) {
        if (s_apps[i].manifest && strcmp(s_apps[i].manifest->id, id) == 0) {
            *out = s_apps[i];
            found = true;
            break;
        }
    }
    mc_unlock(&s_lock);
    return found;
}

/* Linear memory (current and maximum) must fit the app's PSRAM quota. */
static mc_err_t check_memory(wasm_module_inst_t inst, const mc_app_manifest_t *m, size_t module_copy)
{
    wasm_memory_inst_t mem = wasm_runtime_get_default_memory(inst);
    if (!mem) {
        return MC_OK;
    }
    uint64_t page = wasm_memory_get_bytes_per_page(mem);
    uint64_t max = (uint64_t)wasm_memory_get_max_page_count(mem) * page;
    uint64_t quota = (uint64_t)m->psram_kib * 1024u;
    if (max + module_copy > quota) {
        MC_LOGE(TAG, "%s: memory up to %u KiB + module %u KiB exceeds its quota of %u KiB", m->id,
                (unsigned)(max / 1024), (unsigned)(module_copy / 1024), (unsigned)m->psram_kib);
        return MC_ERR_QUOTA;
    }
    return MC_OK;
}

/* ---- code that would run while instantiating ----------------------------
 * WAMR runs a start function and the exports below inside
 * wasm_runtime_instantiate(), before the instance is registered for
 * mc_wasm_terminate() and before its memory is checked: a loop there could
 * not be stopped. Such modules are refused; the SDK never produces them. */

static bool read_u32(const uint8_t **p, const uint8_t *end, uint32_t *out)
{
    uint32_t v = 0;
    for (unsigned shift = 0; shift < 35; shift += 7) {
        if (*p >= end) {
            return false;
        }
        uint8_t b = *(*p)++;
        v |= (uint32_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) {
            *out = v;
            return true;
        }
    }
    return false;
}

static mc_err_t check_start_section(const uint8_t *b, size_t size)
{
    if (size < 8) {
        return MC_ERR_INVALID_ARG;
    }
    const uint8_t *p = b + 8, *end = b + size; /* after magic and version */
    while (p < end) {
        uint8_t id = *p++;
        uint32_t len;
        if (!read_u32(&p, end, &len) || len > (size_t)(end - p)) {
            return MC_ERR_INVALID_ARG;
        }
        if (id == 8) {
            return MC_ERR_NOT_SUPPORTED;
        }
        p += len;
    }
    return MC_OK;
}

static mc_err_t check_init_exports(wasm_module_t module)
{
    static const char *const init[] = {"__wasm_call_ctors", "__post_instantiate", "_initialize"};
    int32_t n = wasm_runtime_get_export_count(module);
    for (int32_t i = 0; i < n; i++) {
        wasm_export_t ex;
        wasm_runtime_get_export_type(module, i, &ex);
        for (size_t k = 0; ex.name && k < sizeof(init) / sizeof(init[0]); k++) {
            if (strcmp(ex.name, init[k]) == 0) {
                return MC_ERR_NOT_SUPPORTED;
            }
        }
    }
    return MC_OK;
}

mc_err_t mc_wasm_app_main(mc_app_t *app)
{
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_wasm_app_t reg;
    if (!find(mc_gate_app_id(app), &reg)) {
        return MC_ERR_NOT_FOUND;
    }
    const mc_wasm_app_t *wa = &reg;

    /* WAMR may modify the module buffer, so it runs on a copy (app quota). */
    uint8_t *copy = mc_gate_mem_alloc(app, MC_GATE_MEM_PSRAM, wa->module_size);
    if (!copy) {
        return MC_ERR_QUOTA;
    }
    if (wa->module) {
        memcpy(copy, wa->module, wa->module_size);
    } else {
        mc_err_t lerr = wa->load(wa->manifest->id, copy, wa->module_size);
        if (lerr != MC_OK) {
            MC_LOGE(TAG, "%s: module not loaded: %s", wa->manifest->id, mc_err_name(lerr));
            mc_gate_mem_free(app, copy);
            return lerr;
        }
    }

    char error[128] = "";
    mc_err_t err = MC_OK;
    wasm_module_t module = NULL;
    wasm_module_inst_t inst = NULL;
    wasm_exec_env_t env = NULL;
    bool thread_env = wasm_runtime_init_thread_env();

    err = check_start_section(copy, wa->module_size);
    if (err != MC_OK) {
        snprintf(error, sizeof(error), "%s", err == MC_ERR_NOT_SUPPORTED ? "start function not supported" : "malformed module");
        goto out;
    }
    module = wasm_runtime_load(copy, (uint32_t)wa->module_size, error, sizeof(error));
    if (!module) {
        err = MC_ERR_INVALID_ARG;
        goto out;
    }
    err = check_init_exports(module);
    if (err != MC_OK) {
        snprintf(error, sizeof(error), "init exports not supported");
        goto out;
    }
    inst =wasm_runtime_instantiate(module, WASM_STACK_SIZE, 0, error, sizeof(error));
    if (!inst) {
        err = MC_ERR_NO_MEM;
        goto out;
    }
    err = check_memory(inst, wa->manifest, wa->module_size);
    if (err != MC_OK) {
        goto out;
    }
    env = wasm_runtime_create_exec_env(inst, WASM_STACK_SIZE);
    if (!env) {
        err = MC_ERR_NO_MEM;
        goto out;
    }
    wasm_runtime_set_user_data(env, app);

    wasm_function_inst_t fn = wasm_runtime_lookup_function(inst, "app_main");
    if (!fn) {
        snprintf(error, sizeof(error), "no export app_main");
        err = MC_ERR_NOT_FOUND;
        goto out;
    }
    uint32_t argv[1] = {0};
    set_running(wa->manifest->id, inst);
    bool ok = wasm_runtime_call_wasm(env, fn, 0, argv);
    set_running(wa->manifest->id, NULL);
    if (!ok) {
        snprintf(error, sizeof(error), "%s", wasm_runtime_get_exception(inst));
        err = MC_ERR_CRASHED;
        goto out;
    }
    err = (mc_err_t)(int32_t)argv[0];

out:
    if (error[0]) {
        MC_LOGE(TAG, "%s: %s", mc_gate_app_id(app), error);
    }
    if (env) {
        wasm_runtime_destroy_exec_env(env);
    }
    if (inst) {
        wasm_runtime_deinstantiate(inst);
    }
    if (module) {
        wasm_runtime_unload(module);
    }
    if (thread_env) {
        wasm_runtime_destroy_thread_env();
    }
    mc_gate_mem_free(app, copy);
    return err;
}
