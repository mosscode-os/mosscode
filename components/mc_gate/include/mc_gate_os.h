/*
 * Gate OS side (L4): filled once at boot with the service implementations,
 * then sealed. Not for apps.
 */
#pragma once

#include "mc_gate.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_GATE_MAX_APPS 16

/** Service implementations behind the gate. NULL entries make the op unsupported. */
typedef struct {
    mc_err_t (*kv_get)(const char *owner, const char *key, void *buf, size_t *len);
    mc_err_t (*kv_set)(const char *owner, const char *key, const void *buf, size_t len);
    int64_t (*time_now_ms)(void);
    mc_err_t (*notify_post)(const char *app_id, const char *text);
    mc_err_t (*display_full_refresh)(void);
    mc_err_t (*time_local)(mc_datetime_t *out);
    mc_err_t (*frontlight_set)(bool on, int level);
    mc_err_t (*frontlight_get)(bool *on, int *level);
    mc_err_t (*sysinfo)(mc_sysinfo_t *out);
    mc_err_t (*devmode_get)(bool *on);
    mc_err_t (*devmode_set)(bool on);
    mc_err_t (*store_load)(mc_store_info_t *out);
    mc_err_t (*store_entry)(uint32_t i, mc_store_entry_t *out);
    mc_err_t (*store_installed)(uint32_t i, mc_store_entry_t *out);
    mc_err_t (*store_install)(const char *id);
    mc_err_t (*store_remove)(const char *id, bool keep_data);
    mc_err_t (*store_rollback)(const char *id); /* gate ABI 0.21 */
    mc_err_t (*power_info)(mc_power_info_t *out);
    mc_err_t (*power_set_idle)(uint32_t seconds);
    mc_err_t (*power_sleep)(void);
    mc_err_t (*power_off)(void);
    mc_err_t (*fs_read)(const char *app_id, mc_fs_area_t area, const char *name, uint32_t offset, void *buf,
                        size_t size, size_t *got);
    mc_err_t (*fs_size)(const char *app_id, mc_fs_area_t area, const char *name, uint32_t *size);
    mc_err_t (*fs_list)(const char *app_id, mc_fs_area_t area, uint32_t index, char *name, size_t name_size,
                        uint32_t *size);
    /* @p quota: bytes of the whole data folder, 0 = no limit (gate ABI 0.22) */
    mc_err_t (*fs_write)(const char *app_id, const char *name, const void *data, size_t len, uint64_t quota);
    mc_err_t (*fs_usage)(const char *app_id, uint64_t *bytes);
    mc_err_t (*fs_remove)(const char *app_id, const char *name);
    mc_err_t (*alarm_get)(int index, mc_gate_alarm_t *out);
    mc_err_t (*alarm_set)(int index, const mc_gate_alarm_t *alarm);
    mc_err_t (*timer_start)(uint32_t seconds);
    mc_err_t (*timer_stop)(void);
    mc_err_t (*timer_left)(uint32_t *seconds);
    mc_err_t (*mesh_info)(mc_gate_mesh_info_t *out);
    mc_err_t (*mesh_contact)(uint32_t index, mc_gate_mesh_contact_t *out);
    mc_err_t (*mesh_message)(uint32_t index, mc_gate_mesh_message_t *out);
    mc_err_t (*mesh_send)(const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *text);
    mc_err_t (*mesh_send_channel)(uint32_t slot, const char *text);
    mc_err_t (*mesh_advert)(void);
    mc_err_t (*mesh_set_name)(const char *name);
    mc_err_t (*mesh_contact_remove)(const uint8_t key[MC_GATE_MESH_KEY_LEN]);
    mc_err_t (*mesh_channel)(uint32_t slot, mc_gate_mesh_channel_t *out);
    mc_err_t (*mesh_channel_add)(const char *name, const char *psk, uint32_t *slot);
    mc_err_t (*mesh_channel_remove)(uint32_t slot);
    mc_err_t (*mesh_message_ex)(uint32_t index, mc_gate_mesh_message_ex_t *out);
    mc_err_t (*mesh_mark_read)(uint8_t channel, const uint8_t key[MC_GATE_MESH_KEY_LEN]);
    mc_err_t (*mesh_message_delete)(uint32_t seq);
    mc_err_t (*mesh_chat_clear)(uint8_t channel, const uint8_t key[MC_GATE_MESH_KEY_LEN]);
    mc_err_t (*mesh_resend)(uint32_t seq);
    mc_err_t (*mesh_contact_info)(const uint8_t key[MC_GATE_MESH_KEY_LEN], mc_gate_mesh_contact_info_t *out);
    mc_err_t (*mesh_contact_set_flags)(const uint8_t key[MC_GATE_MESH_KEY_LEN], uint8_t flags);
    mc_err_t (*mesh_reset_path)(const uint8_t key[MC_GATE_MESH_KEY_LEN]);
    mc_err_t (*mesh_channel_rename)(uint8_t slot, const char *name);
    mc_err_t (*mesh_channel_prefs)(uint8_t slot, mc_gate_mesh_channel_prefs_t *out);
    mc_err_t (*mesh_channel_set_prefs)(uint8_t slot, const mc_gate_mesh_channel_prefs_t *prefs);
    mc_err_t (*mesh_block)(const char *name, bool blocked);
    mc_err_t (*mesh_blocked)(uint32_t index, char name[32]);
    mc_err_t (*mesh_prefs)(mc_gate_mesh_prefs_t *out);
    mc_err_t (*mesh_set_prefs)(const mc_gate_mesh_prefs_t *prefs);
    mc_err_t (*mesh_advert_local)(void);
    mc_err_t (*mesh_self_pub)(uint8_t out[32]);
    mc_err_t (*mesh_contact_add)(const uint8_t pub[32], const char *name, uint8_t type);
    mc_err_t (*mesh_set_path)(const uint8_t key[MC_GATE_MESH_KEY_LEN], const uint8_t *hashes, uint8_t n);
    mc_err_t (*mesh_ping)(const uint8_t key[MC_GATE_MESH_KEY_LEN]);
    mc_err_t (*mesh_trace)(const uint8_t key[MC_GATE_MESH_KEY_LEN]);
    mc_err_t (*mesh_probe)(mc_gate_mesh_probe_t *out);
    mc_err_t (*mesh_login)(const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *password);
    mc_err_t (*mesh_logout)(const uint8_t key[MC_GATE_MESH_KEY_LEN]);
    mc_err_t (*mesh_session)(const uint8_t key[MC_GATE_MESH_KEY_LEN], mc_gate_mesh_session_t *out);
    mc_err_t (*mesh_request)(const uint8_t key[MC_GATE_MESH_KEY_LEN], uint8_t kind);
    mc_err_t (*mesh_remote)(mc_gate_mesh_remote_t *out);
    mc_err_t (*mesh_command)(const uint8_t key[MC_GATE_MESH_KEY_LEN], const char *text);
    mc_err_t (*mesh_export)(const char *app_id);
    mc_err_t (*mesh_import)(const char *app_id, mc_gate_mesh_import_t *out);
    mc_err_t (*time_from_epoch)(uint32_t epoch, mc_datetime_t *out);
    mc_err_t (*radio_get)(mc_gate_radio_t *out);
    mc_err_t (*radio_set)(const mc_gate_radio_t *cfg);
    mc_err_t (*asset_read)(const char *app_id, const char *name, uint32_t offset, void *buf, size_t size,
                           size_t *got);
    mc_err_t (*asset_size)(const char *app_id, const char *name, uint32_t *size);

    /* Languages (gate ABI 0.14). */
    mc_err_t (*lang_get)(char *buf, size_t size);
    mc_err_t (*app_text)(const char *app_id, const char *key, char *buf, size_t size);
    const char *(*text)(const mc_text_table_t *table, unsigned id);
    mc_err_t (*lang_info)(uint32_t index, mc_gate_lang_t *out);
    mc_err_t (*lang_set)(const char *code);
    /* Plural forms (gate ABI 0.22). */
    const char *(*text_n)(const mc_text_table_t *table, unsigned id_one, unsigned id_other, uint32_t n);
    const char *(*plural_name)(uint32_t n); /* "one", "few", ... of n in the active language */
    /* Setting the time (gate ABI 0.22). */
    mc_err_t (*time_set)(const mc_datetime_t *dt);
    /* Keyboard layouts (gate ABI 0.15). */
    mc_err_t (*kbd_info)(uint32_t index, mc_gate_kbd_t *out);
    mc_err_t (*kbd_set_active)(const char *code, bool on);
    /* Display (gate ABI 0.16). */
    mc_err_t (*display_info)(mc_gate_display_t *out);
    mc_err_t (*display_set_mode)(uint32_t mode);
    mc_err_t (*display_set_crisp)(bool on); /* gate ABI 0.22 */
    /* Network, OS updates, catalog download (gate ABI 0.23). */
    mc_err_t (*net_info)(mc_gate_net_t *out);
    mc_err_t (*net_set_enabled)(bool on);
    mc_err_t (*net_scan)(mc_gate_net_ap_t *out, uint32_t max, uint32_t *count);
    mc_err_t (*net_connect)(const char *ssid, const char *password);
    mc_err_t (*net_forget)(void);
    mc_err_t (*net_get)(const char *url, void *buf, size_t size, size_t *len);
    mc_err_t (*ota_info)(mc_gate_ota_t *out);
    mc_err_t (*ota_check)(void);
    mc_err_t (*ota_install)(void);
    mc_err_t (*ota_restart)(void);
    mc_err_t (*store_refresh)(void);
    /* Writing files in pieces (gate ABI 0.17): close commits or throws away. */
    mc_err_t (*fs_writer_open)(const char *app_id, const char *name, uint64_t quota, void **writer);
    mc_err_t (*fs_writer_append)(void *writer, const void *data, size_t len);
    mc_err_t (*fs_writer_close)(void *writer, bool commit);
    /* NFC (gate ABI 0.19). */
    mc_err_t (*nfc_status)(const char *app_id, mc_gate_nfc_status_t *out);
    mc_err_t (*nfc_scan)(const char *app_id, uint32_t timeout_ms, mc_gate_nfc_tag_t *out);
    mc_err_t (*nfc_ndef_read)(const char *app_id, uint8_t *buf, size_t size, size_t *len);
    mc_err_t (*nfc_ndef_write)(const char *app_id, const uint8_t *msg, size_t len);
    mc_err_t (*nfc_block_read)(const char *app_id, uint32_t block, const mc_gate_nfc_key_t *key, uint8_t *buf,
                               size_t size, size_t *got);
    mc_err_t (*nfc_block_write)(const char *app_id, uint32_t block, const mc_gate_nfc_key_t *key,
                                const uint8_t *data, size_t len);
    mc_err_t (*nfc_emulate)(const char *app_id, const uint8_t *ndef, size_t len);
    mc_err_t (*nfc_emulate_stop)(const char *app_id);
    /* An app ended: its current tag and emulation go (called by mc_gate_app_close). */
    void (*nfc_release)(const char *app_id);
    /* Meshtastic (gate ABI 0.18). */
    mc_err_t (*mt_info)(mc_gate_mt_info_t *out);
    mc_err_t (*mt_prefs)(mc_gate_mt_prefs_t *out);
    mc_err_t (*mt_set_prefs)(const mc_gate_mt_prefs_t *prefs);
    mc_err_t (*mt_node)(uint32_t index, mc_gate_mt_node_t *out);
    mc_err_t (*mt_node_find)(uint32_t num, mc_gate_mt_node_t *out);
    mc_err_t (*mt_node_set_flags)(uint32_t num, uint8_t flags);
    mc_err_t (*mt_node_remove)(uint32_t num);
    mc_err_t (*mt_request)(uint32_t num, uint32_t what);
    mc_err_t (*mt_traceroute)(uint32_t num);
    mc_err_t (*mt_trace)(mc_gate_mt_trace_t *out);
    mc_err_t (*mt_announce)(void);
    mc_err_t (*mt_channel)(uint8_t slot, mc_gate_mt_channel_t *out);
    mc_err_t (*mt_channel_set)(uint8_t slot, const mc_gate_mt_channel_t *ch);
    mc_err_t (*mt_channel_new)(const char *name, uint32_t *slot);
    mc_err_t (*mt_channel_remove)(uint8_t slot);
    mc_err_t (*mt_channel_url)(uint8_t slot, char *out, size_t size);
    mc_err_t (*mt_channel_import)(const char *url, uint32_t *added);
    mc_err_t (*mt_send_channel)(uint8_t slot, const char *text);
    mc_err_t (*mt_send_direct)(uint32_t num, const char *text);
    mc_err_t (*mt_message)(uint32_t index, mc_gate_mt_message_t *out);
    mc_err_t (*mt_mark_read)(uint8_t channel, uint32_t peer);
    mc_err_t (*mt_message_delete)(uint32_t seq);
    mc_err_t (*mt_chat_clear)(uint8_t channel, uint32_t peer);
    mc_err_t (*mt_resend)(uint32_t seq);

    /* User interface, provided by the shell (a callback the higher layer registers). */
    mc_err_t (*ui_add)(const char *app_id, mc_ui_id_t parent, mc_ui_kind_t kind, const char *text, mc_ui_id_t *out_id);
    mc_err_t (*ui_set_text)(const char *app_id, mc_ui_id_t id, const char *text);
    mc_err_t (*ui_set_value)(const char *app_id, mc_ui_id_t id, int32_t value);
    mc_err_t (*ui_get_value)(const char *app_id, mc_ui_id_t id, int32_t *out);
    mc_err_t (*ui_get_text)(const char *app_id, mc_ui_id_t id, char *buf, size_t size);
    mc_err_t (*ui_remove)(const char *app_id, mc_ui_id_t id);
    mc_err_t (*ui_next_event)(const char *app_id, mc_ui_event_t *ev, uint32_t timeout_ms);
    mc_err_t (*ui_set_icon)(const char *app_id, mc_ui_id_t id, const char *icon);
    /* gate ABI 0.21: the picture of an MC_UI_IMAGE, checked by the gate (2-bit rows) */
    mc_err_t (*ui_set_image)(const char *app_id, mc_ui_id_t id, int32_t w, int32_t h, const uint8_t *px);
    /* Canvas: arguments are checked and clipped by the gate. */
    mc_err_t (*canvas_show)(const char *app_id, bool on);
    mc_err_t (*canvas_draw)(const char *app_id, int32_t x, int32_t y, int32_t w, int32_t h, const uint8_t *px,
                            uint32_t stride, int32_t src_x, int32_t src_y);
    mc_err_t (*canvas_fill)(const char *app_id, int32_t x, int32_t y, int32_t w, int32_t h, uint8_t level);
    mc_err_t (*canvas_flush)(const char *app_id);
    mc_err_t (*canvas_pages)(const char *app_id, bool on); /* gate ABI 0.17 */

    /* Called by mc_gate_app_close() before the context is released. */
    void (*app_closed)(const char *app_id);
} mc_gate_ops_t;

/** All operations apps can call; also the list of future WASM imports. */
typedef enum {
    MC_OP_KV_GET,
    MC_OP_KV_SET,
    MC_OP_TIME_NOW,
    MC_OP_NOTIFY_POST,
    MC_OP_MEM_ALLOC,
    MC_OP_MEM_FREE,
    MC_OP_DISPLAY_FULL_REFRESH,
    MC_OP_UI_ADD,
    MC_OP_UI_SET_TEXT,
    MC_OP_UI_SET_VALUE,
    MC_OP_UI_GET_VALUE,
    MC_OP_UI_REMOVE,
    MC_OP_UI_NEXT_EVENT,
    MC_OP_TIME_LOCAL,
    MC_OP_FRONTLIGHT_SET,
    MC_OP_FRONTLIGHT_GET,
    MC_OP_SYSINFO,
    MC_OP_UI_GET_TEXT,
    MC_OP_DEVMODE_GET,
    MC_OP_DEVMODE_SET,
    MC_OP_STORE_LOAD,
    MC_OP_STORE_ENTRY,
    MC_OP_STORE_INSTALLED,
    MC_OP_STORE_INSTALL,
    MC_OP_STORE_REMOVE,
    MC_OP_POWER_INFO,
    MC_OP_POWER_SET_IDLE,
    MC_OP_POWER_SLEEP,
    MC_OP_FS_READ,
    MC_OP_FS_SIZE,
    MC_OP_FS_LIST,
    MC_OP_FS_WRITE,
    MC_OP_FS_REMOVE,
    MC_OP_ALARM_GET,
    MC_OP_ALARM_SET,
    MC_OP_TIMER_START,
    MC_OP_TIMER_STOP,
    MC_OP_TIMER_LEFT,
    MC_OP_MESH_INFO,
    MC_OP_MESH_CONTACT,
    MC_OP_MESH_MESSAGE,
    MC_OP_MESH_SEND,
    MC_OP_MESH_SEND_CHANNEL,
    MC_OP_MESH_ADVERT,
    MC_OP_MESH_SET_NAME,
    MC_OP_MESH_CONTACT_REMOVE,
    MC_OP_MESH_CHANNEL,
    MC_OP_MESH_CHANNEL_ADD,
    MC_OP_MESH_CHANNEL_REMOVE,
    MC_OP_RADIO_GET,
    MC_OP_RADIO_SET,
    MC_OP_MESH_MESSAGE_EX,
    MC_OP_MESH_MARK_READ,
    MC_OP_MESH_MESSAGE_DELETE,
    MC_OP_MESH_CHAT_CLEAR,
    MC_OP_MESH_RESEND,
    MC_OP_MESH_CONTACT_INFO,
    MC_OP_MESH_CONTACT_SET_FLAGS,
    MC_OP_MESH_RESET_PATH,
    MC_OP_MESH_CHANNEL_RENAME,
    MC_OP_MESH_CHANNEL_PREFS,
    MC_OP_MESH_CHANNEL_SET_PREFS,
    MC_OP_MESH_BLOCK,
    MC_OP_MESH_BLOCKED,
    MC_OP_MESH_PREFS,
    MC_OP_MESH_SET_PREFS,
    MC_OP_MESH_ADVERT_LOCAL,
    MC_OP_TIME_FROM_EPOCH,
    MC_OP_MESH_SELF_PUB,
    MC_OP_UI_SET_ICON,
    MC_OP_MESH_CONTACT_ADD,
    MC_OP_MESH_SET_PATH,
    MC_OP_MESH_PING,
    MC_OP_MESH_TRACE,
    MC_OP_MESH_PROBE,
    MC_OP_MESH_LOGIN,
    MC_OP_MESH_LOGOUT,
    MC_OP_MESH_SESSION,
    MC_OP_MESH_REQUEST,
    MC_OP_MESH_REMOTE,
    MC_OP_MESH_COMMAND,
    MC_OP_MESH_EXPORT,
    MC_OP_MESH_IMPORT,
    MC_OP_ASSET_READ,
    MC_OP_ASSET_SIZE,
    MC_OP_CANVAS_SHOW,
    MC_OP_CANVAS_DRAW,
    MC_OP_CANVAS_FILL,
    MC_OP_CANVAS_FLUSH,
    MC_OP_POWER_OFF,
    MC_OP_LANG_GET,
    MC_OP_APP_TEXT,
    MC_OP_TEXT,
    MC_OP_LANG_INFO,
    MC_OP_LANG_SET,
    MC_OP_KBD_INFO,
    MC_OP_KBD_SET_ACTIVE,
    MC_OP_DISPLAY_INFO,
    MC_OP_DISPLAY_SET_MODE,
    MC_OP_FS_WRITER_OPEN,
    MC_OP_FS_WRITER_APPEND,
    MC_OP_FS_WRITER_CLOSE,
    MC_OP_CANVAS_PAGES,
    MC_OP_MT_INFO,
    MC_OP_MT_PREFS,
    MC_OP_MT_SET_PREFS,
    MC_OP_MT_NODE,
    MC_OP_MT_NODE_FIND,
    MC_OP_MT_NODE_SET_FLAGS,
    MC_OP_MT_NODE_REMOVE,
    MC_OP_MT_REQUEST,
    MC_OP_MT_TRACEROUTE,
    MC_OP_MT_TRACE,
    MC_OP_MT_ANNOUNCE,
    MC_OP_MT_CHANNEL,
    MC_OP_MT_CHANNEL_SET,
    MC_OP_MT_CHANNEL_REMOVE,
    MC_OP_MT_CHANNEL_URL,
    MC_OP_MT_CHANNEL_IMPORT,
    MC_OP_MT_SEND_CHANNEL,
    MC_OP_MT_SEND_DIRECT,
    MC_OP_MT_MESSAGE,
    MC_OP_MT_MARK_READ,
    MC_OP_MT_MESSAGE_DELETE,
    MC_OP_MT_CHAT_CLEAR,
    MC_OP_MT_RESEND,
    MC_OP_MT_CHANNEL_NEW,
    MC_OP_NFC_STATUS,
    MC_OP_NFC_SCAN,
    MC_OP_NFC_NDEF_READ,
    MC_OP_NFC_NDEF_WRITE,
    MC_OP_NFC_BLOCK_READ,
    MC_OP_NFC_BLOCK_WRITE,
    MC_OP_NFC_EMULATE,
    MC_OP_NFC_EMULATE_STOP,
    MC_OP_UI_SET_IMAGE,
    MC_OP_STORE_ROLLBACK,
    MC_OP_TIME_SET,
    MC_OP_TEXT_N,
    MC_OP_APP_TEXT_N,
    MC_OP_FS_USAGE,
    MC_OP_DISPLAY_SET_CRISP,
    MC_OP_NET_INFO,
    MC_OP_NET_SET_ENABLED,
    MC_OP_NET_SCAN,
    MC_OP_NET_CONNECT,
    MC_OP_NET_FORGET,
    MC_OP_NET_GET,
    MC_OP_OTA_INFO,
    MC_OP_OTA_CHECK,
    MC_OP_OTA_INSTALL,
    MC_OP_OTA_RESTART,
    MC_OP_STORE_REFRESH,
    MC_OP_COUNT_,
} mc_gate_op_t;

typedef struct {
    const char *name;
    mc_caps_t required;
} mc_gate_op_info_t;

/** Name and required capabilities of an op, NULL for an invalid op. */
const mc_gate_op_info_t *mc_gate_op_info(mc_gate_op_t op);

/** Copies the ops table and seals the gate. A second call fails. */
mc_err_t mc_gate_init(const mc_gate_ops_t *ops);

/**
 * Creates the context for an app. The manifest must stay valid until
 * mc_gate_app_close(). An app id can be open only once.
 */
mc_err_t mc_gate_app_open(const mc_app_manifest_t *manifest, mc_app_t **out);

/** Releases the app context and all memory the app still holds. */
void mc_gate_app_close(mc_app_t *app);

const char *mc_gate_app_id(const mc_app_t *app);

/** Number of calls refused because of a missing capability. */
uint32_t mc_gate_app_denied(const mc_app_t *app);

/** Bytes the app currently holds, per memory kind. */
size_t mc_gate_app_mem_used(const mc_app_t *app, mc_gate_mem_t kind);

#ifdef __cplusplus
}
#endif
