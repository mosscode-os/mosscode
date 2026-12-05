#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_clock.h"
#include "app_diag.h"
#include "app_reader.h"
#include "app_hello.h"
#include "app_meshcore.h"
#include "app_meshtastic.h"
#include "app_nfc.h"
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
#include "boot_texts.h"
#include "mc_kbd.h"
#include "mc_lang.h"
#include "mc_log.h"
#include "mc_sem.h"
#include "mc_tasks.h"
#include "mc_mem.h"
#include "mc_mesh.h"
#include "mc_mtastic.h"
#include "mc_net.h"
#include "mc_ota.h"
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

static mc_err_t display_info(mc_gate_display_t *out)
{
    if (!mc_display_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_display_stats_t st;
    mc_display_get_stats(&st);
    out->mode = (uint32_t)mc_display_get_mode();
    out->partial_limit = MC_DISPLAY_PARTIAL_LIMIT;
    out->partial_since_full = st.partial_since_full;
    out->refreshes = st.fast + st.gray + st.full;
    out->crisp = mc_display_crisp_text() ? 1 : 0;
    return MC_OK;
}

static mc_err_t display_set_crisp(bool on)
{
    if (!mc_display_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    return mc_display_set_crisp_text(on); /* redraws the screen */
}

static mc_err_t net_info(mc_gate_net_t *out)
{
    mc_net_info_t i;
    mc_err_t err = mc_net_info(&i);
    if (err != MC_OK) {
        return err;
    }
    out->state = (uint8_t)i.state;
    out->enabled = mc_net_enabled();
    out->rssi = i.rssi;
    out->time_synced = i.time_synced;
    snprintf(out->ssid, sizeof(out->ssid), "%s", i.ssid);
    snprintf(out->ip, sizeof(out->ip), "%s", i.ip);
    return MC_OK;
}

static mc_err_t net_scan(mc_gate_net_ap_t *out, uint32_t max, uint32_t *count)
{
    mc_net_ap_t aps[MC_NET_SCAN_MAX];
    size_t n = 0;
    mc_err_t err = mc_net_scan(aps, max < MC_NET_SCAN_MAX ? max : MC_NET_SCAN_MAX, &n);
    for (size_t i = 0; err == MC_OK && i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        snprintf(out[i].ssid, sizeof(out[i].ssid), "%s", aps[i].ssid);
        out[i].rssi = aps[i].rssi;
        out[i].secure = aps[i].secure;
    }
    *count = err == MC_OK ? (uint32_t)n : 0;
    return err;
}

static mc_err_t ota_info(mc_gate_ota_t *out)
{
    mc_ota_info_t i;
    mc_err_t err = mc_ota_info(&i);
    if (err != MC_OK) {
        return err;
    }
    _Static_assert((int)MC_GATE_OTA_FAILED == (int)MC_OTA_FAILED, "OTA states");
    out->state = (uint8_t)i.state;
    snprintf(out->current, sizeof(out->current), "%s", i.current);
    snprintf(out->available, sizeof(out->available), "%s", i.available);
    out->size = i.size;
    out->done = i.done;
    out->error = i.error;
    return MC_OK;
}

static const char *plural_name(uint32_t n)
{
    return mc_lang_plural_name(mc_lang_plural(n));
}

static mc_err_t display_set_mode(uint32_t mode)
{
    if (!mc_display_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    /* the gate's numbers are the service's */
    _Static_assert((int)MC_GATE_DISPLAY_FULL == (int)MC_DISPLAY_MODE_FULL, "display modes");
    _Static_assert((int)MC_GATE_DISPLAY_FRAME == (int)MC_DISPLAY_MODE_FRAME, "display modes");
    return mc_display_set_mode((mc_display_mode_t)mode);
}

static mc_err_t fs_writer_open(const char *app_id, const char *name, uint64_t quota, void **writer)
{
    return mc_fs_app_writer_open(app_id, name, quota, (mc_fs_writer_t **)writer);
}

static mc_err_t fs_writer_append(void *writer, const void *data, size_t len)
{
    return mc_fs_writer_append((mc_fs_writer_t *)writer, data, len);
}

static mc_err_t fs_writer_close(void *writer, bool commit)
{
    if (commit) {
        return mc_fs_writer_commit((mc_fs_writer_t *)writer);
    }
    mc_fs_writer_abort((mc_fs_writer_t *)writer);
    return MC_OK;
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
        memcpy(out->scope, p.scope, sizeof(out->scope));
    }
    return err;
}

static mc_err_t mesh_channel_set_prefs(uint8_t slot, const mc_gate_mesh_channel_prefs_t *in)
{
    mc_mesh_channel_prefs_t p = {.notify = in->notify, .keep_days = in->keep_days};
    memcpy(p.scope, in->scope, sizeof(p.scope));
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
    *out = (mc_gate_mesh_prefs_t){.notify_new_contacts = p.notify_new_contacts,
                                  .share_position = p.share_position,
                                  .lat_e6 = p.lat_e6,
                                  .lon_e6 = p.lon_e6,
                                  .advert_hours = p.advert_hours};
    _Static_assert(sizeof(out->scope) == sizeof(p.scope), "scope sizes");
    memcpy(out->scope, p.scope, sizeof(out->scope));
    return MC_OK;
}

static mc_err_t mesh_set_prefs(const mc_gate_mesh_prefs_t *in)
{
    mc_mesh_prefs_t p = {.notify_new_contacts = in->notify_new_contacts,
                         .share_position = in->share_position,
                         .lat_e6 = in->lat_e6,
                         .lon_e6 = in->lon_e6,
                         .advert_hours = in->advert_hours};
    memcpy(p.scope, in->scope, sizeof(p.scope));
    p.scope[sizeof(p.scope) - 1] = '\0';
    return mc_mesh_set_prefs(&p);
}

/* The service's probe has the gate's fields. */
static mc_err_t mesh_probe(mc_gate_mesh_probe_t *out)
{
    mc_mesh_probe_t p;
    mc_err_t err = mc_mesh_probe(&p);
    if (err == MC_OK) {
        memset(out, 0, sizeof(*out));
        out->kind = p.kind;
        out->state = p.state;
        memcpy(out->key, p.key, sizeof(out->key));
        out->rtt_ms = p.rtt_ms;
        out->out_hops = p.out_hops;
        out->back_hops = p.back_hops;
        out->n = p.n;
        memcpy(out->hash, p.hash, sizeof(out->hash));
        memcpy(out->snr_x4, p.snr_x4, sizeof(out->snr_x4));
        out->battery_mv = p.battery_mv;
    }
    return err;
}

/* Login, requests: the gate types have the service's fields (same order). */
_Static_assert(sizeof(mc_gate_mesh_status_t) == sizeof(mc_mesh_status_t), "status layout");
_Static_assert(sizeof(mc_gate_mesh_reading_t) == sizeof(mc_mesh_reading_t), "reading layout");
_Static_assert(MC_GATE_MESH_READINGS_MAX == MC_MESH_READINGS_MAX, "readings");
_Static_assert(sizeof(mc_gate_mesh_peer_t) == sizeof(mc_mesh_peer_t), "peer layout");
_Static_assert(MC_GATE_MESH_PEERS_MAX == MC_MESH_PEERS_MAX, "peers");
_Static_assert(MC_GATE_MESH_SCOPE_MAX == MC_MESH_SCOPE_MAX, "scope");
_Static_assert((int)MC_GATE_MESH_REMOTE_NEIGHBOURS == (int)MC_MESH_REMOTE_NEIGHBOURS, "remote kinds");

static mc_err_t mesh_remote(mc_gate_mesh_remote_t *out)
{
    mc_mesh_remote_t r;
    mc_err_t err = mc_mesh_remote(&r);
    if (err != MC_OK) {
        return err;
    }
    memset(out, 0, sizeof(*out));
    out->kind = r.kind;
    out->state = r.state;
    memcpy(out->key, r.key, sizeof(out->key));
    out->rtt_ms = r.rtt_ms;
    out->admin = r.admin;
    out->permissions = r.permissions;
    out->fw_level = r.fw_level;
    out->their_time = r.their_time;
    memcpy(&out->status, &r.status, sizeof(out->status));
    out->n = r.n;
    memcpy(out->readings, r.readings, sizeof(out->readings));
    memcpy(out->text, r.text, sizeof(out->text));
    out->total = r.total;
    out->n_peers = r.n_peers;
    memcpy(out->peers, r.peers, sizeof(out->peers));
    return MC_OK;
}

static mc_err_t mesh_session(const uint8_t key[MC_GATE_MESH_KEY_LEN], mc_gate_mesh_session_t *out)
{
    mc_mesh_session_t s;
    mc_err_t err = mc_mesh_session(key, &s);
    if (err == MC_OK) {
        *out = (mc_gate_mesh_session_t){.admin = s.admin, .permissions = s.permissions, .since = s.since};
    }
    return err;
}

/* Export and import go through a file in the app's data folder. */
#define MESH_EXPORT_MAX (16 * 1024)
static mc_mem_quota_t s_export_quota;
static bool s_export_quota_ready;

static char *export_buf(void)
{
    if (!s_export_quota_ready) {
        mc_mem_quota_init(&s_export_quota, "os.boot", 0, 2 * MESH_EXPORT_MAX);
        s_export_quota_ready = true;
    }
    return mc_mem_alloc(&s_export_quota, MC_MEM_PSRAM, MESH_EXPORT_MAX + 1);
}

static void export_free(char *buf)
{
    memset(buf, 0, MESH_EXPORT_MAX + 1); /* it held the private key */
    mc_mem_free(&s_export_quota, buf);
}

static mc_err_t mesh_export(const char *app_id)
{
    char *buf = export_buf();
    if (!buf) {
        return MC_ERR_NO_MEM;
    }
    size_t len = 0;
    mc_err_t err = mc_mesh_export(buf, MESH_EXPORT_MAX + 1, &len);
    if (err == MC_OK) {
        err = mc_fs_app_write(app_id, MC_GATE_MESH_EXPORT_FILE, buf, len, 0);
    }
    export_free(buf);
    return err;
}

static mc_err_t mesh_import(const char *app_id, mc_gate_mesh_import_t *out)
{
    char *buf = export_buf();
    if (!buf) {
        return MC_ERR_NO_MEM;
    }
    size_t got = 0;
    mc_err_t err = mc_fs_app_read(app_id, MC_FS_AREA_DATA, MC_GATE_MESH_EXPORT_FILE, 0, buf, MESH_EXPORT_MAX, &got);
    mc_mesh_import_t r = {0};
    if (err == MC_OK) {
        err = mc_mesh_import(buf, got, &r);
    }
    export_free(buf);
    *out = (mc_gate_mesh_import_t){
        .identity = r.identity, .contacts = r.contacts, .channels = r.channels, .skipped = r.skipped};
    return err;
}

static mc_err_t mesh_request(const uint8_t key[MC_GATE_MESH_KEY_LEN], uint8_t kind)
{
    return mc_mesh_request(key, kind);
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


/* Meshtastic: the gate's structures are the service's, field for field
 * (checked here), so they are copied as a whole. */
#define SAME_FIELD(a, b, f)                                                                         \
    _Static_assert(offsetof(a, f) == offsetof(b, f) && sizeof(((a *)0)->f) == sizeof(((b *)0)->f), \
                   #a "." #f)
_Static_assert(sizeof(mc_gate_mt_node_t) == sizeof(mc_mt_node_t), "mc_gate_mt_node_t");
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, num);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, long_name);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, short_name);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, hw_model);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, role);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, flags);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, has_key);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, pub);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, heard);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, snr_x4);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, rssi);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, hops);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, has_pos);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, lat_e7);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, lon_e7);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, alt_m);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, pos_time);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, battery);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, voltage_mv);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, uptime_s);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, chan_util);
SAME_FIELD(mc_gate_mt_node_t, mc_mt_node_t, air_util_tx);
_Static_assert(sizeof(mc_gate_mt_channel_t) == sizeof(mc_mt_channel_t), "mc_gate_mt_channel_t");
SAME_FIELD(mc_gate_mt_channel_t, mc_mt_channel_t, name);
SAME_FIELD(mc_gate_mt_channel_t, mc_mt_channel_t, psk);
SAME_FIELD(mc_gate_mt_channel_t, mc_mt_channel_t, psk_len);
SAME_FIELD(mc_gate_mt_channel_t, mc_mt_channel_t, notify);
_Static_assert(sizeof(mc_gate_mt_prefs_t) == sizeof(mc_mt_prefs_t), "mc_gate_mt_prefs_t");
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, long_name);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, short_name);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, preset);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, role);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, hop_limit);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, tx_dbm);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, share_position);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, lat_e7);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, lon_e7);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, alt_m);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, nodeinfo_hours);
SAME_FIELD(mc_gate_mt_prefs_t, mc_mt_prefs_t, notify_new_nodes);
_Static_assert(sizeof(mc_gate_mt_message_t) == sizeof(mc_mt_message_t), "mc_gate_mt_message_t");
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, seq);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, id);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, time);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, channel);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, peer);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, peer_name);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, state);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, error);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, attempt);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, hops);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, snr_x4);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, rssi);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, flags);
SAME_FIELD(mc_gate_mt_message_t, mc_mt_message_t, text);
_Static_assert(sizeof(mc_gate_mt_trace_t) == sizeof(mc_mt_trace_t), "mc_gate_mt_trace_t");
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, state);
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, target);
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, rtt_ms);
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, n_towards);
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, n_back);
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, towards);
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, snr_towards);
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, back);
SAME_FIELD(mc_gate_mt_trace_t, mc_mt_trace_t, snr_back);
_Static_assert(sizeof(mc_gate_mt_info_t) == sizeof(mc_mt_info_t), "mc_gate_mt_info_t");
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, ready);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, num);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, long_name);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, short_name);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, pub);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, nodes);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, nodes_online);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, messages);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, newest);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, freq_khz);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, preset);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, tx_air_ms_hour);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, duty_limit_ms);
SAME_FIELD(mc_gate_mt_info_t, mc_mt_info_t, relayed);

static mc_err_t mt_ready_err(void)
{
    return mc_mt_ready() ? MC_OK : MC_ERR_NOT_SUPPORTED;
}

static mc_err_t mt_info(mc_gate_mt_info_t *out)
{
    mc_mt_info_t i;
    mc_mt_info(&i);
    memcpy(out, &i, sizeof(i));
    return i.num ? MC_OK : MC_ERR_NOT_SUPPORTED;
}

static mc_err_t mt_prefs(mc_gate_mt_prefs_t *out)
{
    mc_mt_prefs_t p;
    mc_mt_get_prefs(&p);
    memcpy(out, &p, sizeof(p));
    return mt_ready_err();
}

static mc_err_t mt_set_prefs(const mc_gate_mt_prefs_t *in)
{
    mc_mt_prefs_t p;
    memcpy(&p, in, sizeof(p));
    return mc_mt_set_prefs(&p);
}

static mc_err_t mt_node(uint32_t index, mc_gate_mt_node_t *out)
{
    mc_mt_node_t n;
    mc_err_t err = mc_mt_node_get(index, &n);
    if (err == MC_OK) {
        memcpy(out, &n, sizeof(n));
    }
    return err;
}

static mc_err_t mt_node_find(uint32_t num, mc_gate_mt_node_t *out)
{
    mc_mt_node_t n;
    mc_err_t err = mc_mt_node_find(num, &n);
    if (err == MC_OK) {
        memcpy(out, &n, sizeof(n));
    }
    return err;
}

static mc_err_t mt_request(uint32_t num, uint32_t what)
{
    return what == 0 ? mc_mt_request_info(num) : mc_mt_request_position(num);
}

static mc_err_t mt_trace(mc_gate_mt_trace_t *out)
{
    mc_mt_trace_t t;
    mc_mt_trace(&t);
    memcpy(out, &t, sizeof(t));
    return MC_OK;
}

static mc_err_t mt_channel(uint8_t slot, mc_gate_mt_channel_t *out)
{
    mc_mt_channel_t c;
    mc_err_t err = mc_mt_channel_get(slot, &c);
    if (err == MC_OK) {
        memcpy(out, &c, sizeof(c));
    }
    return err;
}

static mc_err_t mt_channel_set(uint8_t slot, const mc_gate_mt_channel_t *in)
{
    mc_mt_channel_t c;
    memcpy(&c, in, sizeof(c));
    return mc_mt_channel_set(slot, &c);
}

static mc_err_t mt_channel_new(const char *name, uint32_t *slot)
{
    uint8_t s = 0;
    mc_err_t err = mc_mt_channel_new(name, &s);
    if (slot) {
        *slot = s;
    }
    return err;
}

static mc_err_t mt_channel_import(const char *url, uint32_t *added)
{
    uint8_t n = 0;
    mc_err_t err = mc_mt_channel_import(url, &n);
    if (added) {
        *added = n;
    }
    return err;
}

static mc_err_t mt_message(uint32_t index, mc_gate_mt_message_t *out)
{
    mc_mt_message_t m;
    mc_err_t err = mc_mt_message_get(index, &m);
    if (err == MC_OK) {
        memcpy(out, &m, sizeof(m));
    }
    return err;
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
        .managed = mc_radio_managed(),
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
        .sync_word = MC_RADIO_SYNC_PRIVATE,
        .preamble = in->sf <= 8 ? 32 : 16, /* as MeshCore */
    };
    return mc_radio_set_config(&c);
}

/* ---- NFC: gate types to the service ------------------------------------- */

static mc_err_t nfc_status(const char *app_id, mc_gate_nfc_status_t *out)
{
    mc_nfc_emu_status_t st;
    mc_nfc_emulate_status(&st);
    *out = (mc_gate_nfc_status_t){
        .ready = mc_nfc_ready(),
        .emu_state = (uint8_t)st.state,
        .emu_mine = st.state != MC_NFC_EMU_OFF && strcmp(st.owner, app_id) == 0,
        .emu_reads = st.reads,
    };
    return MC_OK;
}

static mc_err_t nfc_scan(const char *app_id, uint32_t timeout_ms, mc_gate_nfc_tag_t *out)
{
    mc_nfc_tag_t t;
    mc_err_t err = mc_nfc_scan(app_id, timeout_ms, &t);
    if (err != MC_OK) {
        return err;
    }
    *out = (mc_gate_nfc_tag_t){
        .tech = (uint8_t)t.tech,
        .family = (uint8_t)t.family,
        .uid_len = t.uid_len,
        .sak = t.sak,
        .atqa = t.atqa,
        .block_size = t.block_size,
        .blocks = t.blocks,
        .user_bytes = t.user_bytes,
    };
    memcpy(out->uid, t.uid, sizeof(out->uid));
    mc_text_copy(out->name, sizeof(out->name), t.name);
    return MC_OK;
}

static void nfc_key(const mc_gate_nfc_key_t *in, mc_nfc_key_t *out)
{
    memcpy(out->bytes, in->key, sizeof(out->bytes));
    out->key_b = in->key_b != 0;
}

static mc_err_t nfc_block_read(const char *app_id, uint32_t block, const mc_gate_nfc_key_t *key, uint8_t *buf,
                               size_t size, size_t *got)
{
    mc_nfc_key_t k;
    if (key) {
        nfc_key(key, &k);
    }
    return mc_nfc_block_read(app_id, (uint16_t)block, key ? &k : NULL, buf, size, got);
}

static mc_err_t nfc_block_write(const char *app_id, uint32_t block, const mc_gate_nfc_key_t *key,
                                const uint8_t *data, size_t len)
{
    mc_nfc_key_t k;
    if (key) {
        nfc_key(key, &k);
    }
    return mc_nfc_block_write(app_id, (uint16_t)block, key ? &k : NULL, data, len);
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
    mc_shell_end_paused(app_id, MC_SHELL_QUIT_TIMEOUT_MS + 500); /* a paused app is not in use */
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
    {.manifest = &app_diag_manifest, .main = app_diag_main},
    {.manifest = &app_reader_manifest, .main = app_reader_main},
    {.manifest = &app_nfc_manifest, .main = app_nfc_main},
};

/* ---- optional built-in apps -------------------------------------------------
 * Built-in apps that can be installed and removed in the store: the radio
 * chats MeshCore (installed by default) and Meshtastic (not). Only one radio
 * app at a time: installing one removes the other, keeping its data. The ids
 * of removed default apps and of added optional ones are stored; apps not
 * installed are neither registered nor is their service started at boot. */

typedef struct {
    mc_shell_app_t app;
    unsigned description; /* text in boot_texts */
    mc_err_t (*start)(void); /* its service: start, or start again */
    void (*stop)(void);
    void (*erase)(void);     /* its service's data, when removed without keeping data */
    bool default_off;        /* not installed until the user installs it */
    bool radio;              /* uses the LoRa radio: one at a time */
} optional_app_t;

/* The battery for answers to a ping (0: unknown). */
static uint16_t battery_mv(void)
{
    mc_power_battery_t b;
    return mc_power_battery(&b) == MC_OK && b.mv > 0 ? (uint16_t)b.mv : 0;
}

static mc_err_t meshcore_start(void)
{
    if (!mc_radio_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = mc_mesh_restart();
    if (err == MC_ERR_NOT_SUPPORTED) { /* first start since boot */
        mc_mesh_config_t mc = {
            .owner_app = app_meshcore_manifest.id, .default_name = NULL, .battery_mv = battery_mv};
        err = mc_mesh_init(&mc);
    }
    return err;
}

static void meshcore_stop(void)
{
    mc_mesh_stop();
}

static void meshcore_erase(void)
{
    mc_mesh_erase_data();
}

static uint8_t battery_percent(void)
{
    mc_power_battery_t b;
    if (mc_power_battery(&b) != MC_OK || b.percent < 0) {
        return 0;
    }
    return b.charging == 1 ? 101 : (uint8_t)(b.percent > 100 ? 100 : b.percent < 1 ? 1 : b.percent);
}

static mc_err_t meshtastic_start(void)
{
    if (!mc_radio_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = mc_mt_restart();
    if (err == MC_ERR_NOT_SUPPORTED) { /* first start since boot */
        mc_mt_config_t c = {
            .owner_app = app_meshtastic_manifest.id, .battery_percent = battery_percent, .battery_mv = battery_mv};
        err = mc_mt_init(&c);
    }
    return err;
}

static void meshtastic_stop(void)
{
    mc_mt_stop();
}

static void meshtastic_erase(void)
{
    mc_mt_erase_data();
}

static const optional_app_t s_optional[] = {
    {
        .app = {.manifest = &app_meshcore_manifest, .main = app_meshcore_main},
        .description = T_MESHCORE_DESCRIPTION,
        .start = meshcore_start,
        .stop = meshcore_stop,
        .erase = meshcore_erase,
        .radio = true,
    },
    {
        .app = {.manifest = &app_meshtastic_manifest, .main = app_meshtastic_main},
        .description = T_MESHTASTIC_DESCRIPTION,
        .start = meshtastic_start,
        .stop = meshtastic_stop,
        .erase = meshtastic_erase,
        .default_off = true,
        .radio = true,
    },
};
#define OPTIONAL_N (sizeof(s_optional) / sizeof(s_optional[0]))

static const char *BOOT_OWNER = "os.boot";

/* A stored list of app ids, each with its NUL. */
typedef struct {
    const char *key;
    char ids[256];
    size_t len;
} id_list_t;

static id_list_t s_removed = {.key = "removed"}; /* default apps the user removed */
static id_list_t s_added = {.key = "added"};     /* default-off apps the user installed */

static void list_load(id_list_t *l)
{
    size_t len = sizeof(l->ids) - 1;
    l->len = mc_settings_get(BOOT_OWNER, l->key, l->ids, &len) == MC_OK ? len : 0;
    l->ids[l->len] = '\0';
}

static void removed_load(void)
{
    list_load(&s_removed);
    list_load(&s_added);
}

static bool listed(const id_list_t *l, const char *id)
{
    for (size_t o = 0; o < l->len; o += strlen(l->ids + o) + 1) {
        if (strcmp(l->ids + o, id) == 0) {
            return true;
        }
    }
    return false;
}

static void list_set(id_list_t *l, const char *id, bool in)
{
    char list[sizeof(l->ids)];
    size_t n = 0;
    for (size_t o = 0; o < l->len; o += strlen(l->ids + o) + 1) {
        size_t k = strlen(l->ids + o) + 1;
        if (strcmp(l->ids + o, id) != 0) {
            memcpy(list + n, l->ids + o, k);
            n += k;
        }
    }
    size_t k = strlen(id) + 1;
    if (in && n + k < sizeof(list)) {
        memcpy(list + n, id, k);
        n += k;
    }
    memcpy(l->ids, list, n);
    l->len = n;
    l->ids[n] = '\0';
    if (n) {
        mc_settings_set(BOOT_OWNER, l->key, l->ids, n);
    } else {
        mc_settings_erase(BOOT_OWNER, l->key);
    }
}

static bool installed(const optional_app_t *o)
{
    const char *id = o->app.manifest->id;
    return o->default_off ? listed(&s_added, id) : !listed(&s_removed, id);
}

static void set_installed(const optional_app_t *o, bool on)
{
    const char *id = o->app.manifest->id;
    if (o->default_off) {
        list_set(&s_added, id, on);
    } else {
        list_set(&s_removed, id, !on);
    }
}

/* Only one radio app: if the stored state says otherwise, the first one wins. */
static void radio_apps_check(void)
{
    bool have = false;
    for (size_t i = 0; i < OPTIONAL_N; i++) {
        const optional_app_t *o = &s_optional[i];
        if (o->radio && installed(o)) {
            if (have) {
                set_installed(o, false);
            }
            have = true;
        }
    }
}

static const optional_app_t *optional_find(const char *id)
{
    for (size_t i = 0; id && i < OPTIONAL_N; i++) {
        if (strcmp(s_optional[i].app.manifest->id, id) == 0) {
            return &s_optional[i];
        }
    }
    return NULL;
}

/* The store sees an optional app like one of its catalog. */
static void optional_entry(const optional_app_t *o, mc_store_entry_t *out)
{
    const mc_app_manifest_t *m = o->app.manifest;
    bool installed_now = installed(o);
    memset(out, 0, sizeof(*out));
    snprintf(out->id, sizeof(out->id), "%s", m->id);
    mc_text_copy(out->name, sizeof(out->name), mc_shell_display_name(m));
    snprintf(out->version, sizeof(out->version), "%s", m->version);
    snprintf(out->installed, sizeof(out->installed), "%s", installed_now ? m->version : "");
    mc_text_copy(out->category, sizeof(out->category), mc_lang_text(&boot_texts, T_STORE_BUILTIN));
    mc_text_copy(out->description, sizeof(out->description), mc_lang_text(&boot_texts, o->description));
    out->caps = m->caps;
    out->state = installed_now ? MC_STORE_INSTALLED : MC_STORE_AVAILABLE;
    out->verified = true;
}

static mc_err_t store_entry(uint32_t i, mc_store_entry_t *out)
{
    if (i < OPTIONAL_N) {
        optional_entry(&s_optional[i], out);
        return MC_OK;
    }
    return mc_pkg_store_entry(i - (uint32_t)OPTIONAL_N, out);
}

static mc_err_t store_installed(uint32_t i, mc_store_entry_t *out)
{
    for (size_t k = 0; k < OPTIONAL_N; k++) {
        if (installed(&s_optional[k]) && i-- == 0) {
            optional_entry(&s_optional[k], out);
            return MC_OK;
        }
    }
    return mc_pkg_store_installed(i, out);
}

static mc_err_t store_install(const char *id)
{
    const optional_app_t *o = optional_find(id);
    if (!o) {
        return mc_pkg_store_install(id);
    }
    if (installed(o)) {
        return MC_OK;
    }
    /* another radio app gives up the radio, keeping its data */
    for (size_t i = 0; o->radio && i < OPTIONAL_N; i++) {
        const optional_app_t *r = &s_optional[i];
        if (r != o && r->radio && installed(r) && mc_shell_running(r->app.manifest->id)) {
            return MC_ERR_INVALID_STATE;
        }
    }
    for (size_t i = 0; o->radio && i < OPTIONAL_N; i++) {
        const optional_app_t *r = &s_optional[i];
        if (r != o && r->radio && installed(r)) {
            mc_err_t e = mc_shell_unregister(r->app.manifest->id);
            if (e != MC_OK && e != MC_ERR_NOT_FOUND) {
                return e;
            }
            if (r->stop) {
                r->stop();
            }
            set_installed(r, false);
            MC_LOGI(TAG, "%s removed for %s, data kept", r->app.manifest->id, id);
        }
    }
    mc_err_t err = mc_shell_register(&o->app);
    if (err != MC_OK) {
        return err;
    }
    set_installed(o, true);
    if (o->start && (err = o->start()) != MC_OK) {
        MC_LOGW(TAG, "%s: service did not start: %s", id, mc_err_name(err)); /* the app tells */
    }
    MC_LOGI(TAG, "%s installed again", id);
    return MC_OK;
}

static mc_err_t store_remove(const char *id, bool keep_data)
{
    const optional_app_t *o = optional_find(id);
    if (!o) {
        return mc_pkg_store_remove(id, keep_data);
    }
    if (!installed(o)) {
        return MC_OK;
    }
    if (mc_shell_running(id)) {
        return MC_ERR_INVALID_STATE;
    }
    mc_err_t err = mc_shell_unregister(id);
    if (err != MC_OK && err != MC_ERR_NOT_FOUND) {
        return err;
    }
    if (o->stop) {
        o->stop();
    }
    set_installed(o, false);
    if (!keep_data) {
        if (o->erase) {
            o->erase();
        }
        mc_settings_erase_owner(id); /* the app's own store */
    }
    MC_LOGI(TAG, "%s removed%s", id, keep_data ? ", data kept" : "");
    return MC_OK;
}

static mc_err_t lang_get(char *buf, size_t size)
{
    char code[MC_LANG_CODE_MAX];
    mc_lang_code(code);
    return mc_text_copy(buf, size, code) == strlen(code) ? MC_OK : MC_ERR_BUF_TOO_SMALL;
}

static mc_err_t lang_info(uint32_t index, mc_gate_lang_t *out)
{
    mc_lang_info_t li;
    mc_err_t err = mc_lang_info(index, &li);
    if (err == MC_OK) {
        snprintf(out->code, sizeof(out->code), "%s", li.code);
        snprintf(out->name, sizeof(out->name), "%s", li.name);
    }
    return err;
}

/* Fonts of a pack extend the built-in ones (characters beyond Latin-1). */
static void load_fonts(mc_font_src_t src, mc_err_t (*load)(const char *, size_t, void **, size_t *),
                       void (*release)(void *))
{
    for (int slot = 0; slot < MC_FONT_SLOTS; slot++) {
        void *data = NULL;
        size_t len = 0;
        mc_err_t err = load(mc_display_font_file(slot), 1024u * 1024u, &data, &len);
        if (err != MC_OK && err != MC_ERR_NOT_FOUND) {
            MC_LOGW(TAG, "%s: %s", mc_display_font_file(slot), mc_err_name(err));
        }
        mc_display_font_extend(src, slot, data, len); /* NULL: no extension */
        release(data);
    }
}

/* Language listener: its pack's fonts. */
static void lang_fonts(void *ctx)
{
    (void)ctx;
    load_fonts(MC_FONT_SRC_LANG, mc_lang_file_load, mc_lang_file_free);
}

/* Keyboard fonts: the current layout's pack's fonts (letters on its keys and
 * what is typed with them). The keyboard key switches layouts on the UI
 * thread, which holds the UI lock that loading fonts takes: a task loads
 * them; switches in quick succession load once. */
static mc_sem_t s_kbd_font_sem;

static void kbd_font_task(void *arg)
{
    (void)arg;
    for (;;) {
        mc_sem_take(&s_kbd_font_sem, MC_SEM_FOREVER);
        load_fonts(MC_FONT_SRC_KEYBOARD, mc_kbd_file_load, mc_kbd_file_free);
    }
}

static void kbd_fonts(void *ctx)
{
    (void)ctx;
    mc_sem_give(&s_kbd_font_sem);
}

/* Language listener: a language switched to by the user brings its keyboard
 * layout if that is installed. Not when the stored language merely comes
 * back at boot (the layout chosen then stays). */
static char s_kbd_lang[MC_LANG_CODE_MAX];

static void lang_keyboard(void *ctx)
{
    (void)ctx;
    char code[MC_LANG_CODE_MAX];
    mc_lang_code(code);
    if (strcmp(code, s_kbd_lang) == 0) {
        return;
    }
    snprintf(s_kbd_lang, sizeof(s_kbd_lang), "%s", code);
    mc_lang_info_t li;
    for (size_t i = 0; mc_lang_info(i, &li) == MC_OK; i++) {
        if (strcmp(li.code, code) == 0 && li.keyboard[0]) {
            mc_err_t err = mc_kbd_select(li.keyboard);
            if (err != MC_OK && err != MC_ERR_NOT_FOUND) {
                MC_LOGW(TAG, "layout %s: %s", li.keyboard, mc_err_name(err));
            }
        }
    }
}

static mc_err_t kbd_info(uint32_t index, mc_gate_kbd_t *out)
{
    mc_kbd_info_t ki;
    mc_err_t err = mc_kbd_info(index, &ki);
    if (err == MC_OK) {
        snprintf(out->code, sizeof(out->code), "%s", ki.code);
        snprintf(out->name, sizeof(out->name), "%s", ki.name);
        out->active = ki.active;
        out->current = ki.current;
    }
    return err;
}

void mc_boot_sd_changed(bool present)
{
    MC_LOGI(TAG, "microSD card %s", present ? "inserted" : "removed");
    mc_err_t err = mc_pkg_scan();
    if (err != MC_OK) {
        MC_LOGW(TAG, "apps on the card not scanned: %s", mc_err_name(err));
    }
    mc_mesh_sd_changed(present);
    mc_mt_sd_changed(present);
}

void mc_boot(const mc_board_t *board)
{
    mc_clock_init();
    MC_LOGI(TAG, "Mosscode %s, gate ABI %d.%d", os_version(), MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR);

    mc_err_t err = mc_settings_init();
    if (err != MC_OK) {
        MC_LOGE(TAG, "settings unavailable: %s", mc_err_name(err));
    }
    mc_lang_init(); /* a pack language follows once the packages are scanned */
    mc_kbd_init();
    mc_lang_stored(s_kbd_lang); /* the stored language coming back keeps the stored layout */
    mc_lang_add_listener(lang_keyboard, NULL);
    mc_crash_boot();
    removed_load();
    radio_apps_check();

    if (board && board->panel) {
        err = mc_display_init(board->panel);
        if (err == MC_OK) {
            err = mc_display_refresh_start_task(); /* the UI keeps running while the panel refreshes */
        }
        if (err != MC_OK) {
            MC_LOGE(TAG, "display unavailable: %s", mc_err_name(err));
        }
        if (err == MC_OK) {
            mc_lang_add_listener(lang_fonts, NULL); /* before the packages: a pack language loads with them */
            mc_sem_init(&s_kbd_font_sem);
            mc_task_params_t fp = {.owner = "os", .name = "fonts", .fn = kbd_font_task, .stack_bytes = 4096,
                                   .priority = 3};
            if (mc_tasks_start(&fp) == MC_OK) {
                mc_kbd_add_listener(kbd_fonts, NULL);
                mc_sem_give(&s_kbd_font_sem); /* the stored layout's pack, once it is added */
            }
        }
    } else {
        MC_LOGI(TAG, "no display panel yet");
    }
    mc_frontlight_init(board ? board->frontlight : NULL);
    err = mc_alarm_init(board ? board->alarm : NULL, app_clock_manifest.id);
    if (err != MC_OK) {
        MC_LOGE(TAG, "alarms: %s", mc_err_name(err));
    }
    /* LoRa, and the services of the installed optional apps (MeshCore) */
    err = mc_radio_init(board ? board->radio : NULL);
    if (err != MC_OK) {
        MC_LOGE(TAG, "radio: %s", mc_err_name(err));
    }
    err = mc_nfc_init(board ? board->nfc : NULL);
    if (err != MC_OK) {
        MC_LOGE(TAG, "NFC: %s", mc_err_name(err));
    }
    err = mc_net_init(); /* joins the stored network if WLAN is on */
    if (err != MC_OK) {
        MC_LOGE(TAG, "network: %s", mc_err_name(err));
    }
    err = mc_ota_init(board ? board->catalog_keys : NULL, board ? board->catalog_key_count : 0, os_version());
    if (err != MC_OK) {
        MC_LOGE(TAG, "OS updates: %s", mc_err_name(err));
    }
    for (size_t i = 0; i < OPTIONAL_N; i++) {
        const optional_app_t *o = &s_optional[i];
        if (installed(o) && o->start && (err = o->start()) != MC_OK) {
            MC_LOGE(TAG, "%s: %s", o->app.manifest->id, mc_err_name(err));
        }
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
        .store_entry = store_entry,
        .store_installed = store_installed,
        .store_install = store_install,
        .store_remove = store_remove,
        .store_rollback = mc_pkg_store_rollback,
        .power_info = power_info,
        .power_set_idle = mc_power_set_idle_timeout_s,
        .power_sleep = mc_power_sleep_now,
        .power_off = mc_power_off,
        .fs_read = fs_read,
        .fs_size = fs_size,
        .fs_list = fs_list,
        .fs_write = mc_fs_app_write,
        .fs_usage = mc_fs_app_usage,
        .fs_remove = mc_fs_app_remove,
        .asset_read = mc_pkg_asset_read,
        .asset_size = mc_pkg_asset_size,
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
        .mesh_contact_add = mc_mesh_contact_add,
        .mesh_set_path = mc_mesh_set_path,
        .mesh_ping = mc_mesh_ping,
        .mesh_trace = mc_mesh_trace,
        .mesh_probe = mesh_probe,
        .mesh_login = mc_mesh_login,
        .mesh_logout = mc_mesh_logout,
        .mesh_session = mesh_session,
        .mesh_request = mesh_request,
        .mesh_remote = mesh_remote,
        .mesh_command = mc_mesh_command,
        .mesh_export = mesh_export,
        .mesh_import = mesh_import,
        .time_from_epoch = mc_clock_local,
        .radio_get = radio_get,
        .radio_set = radio_set,
        .lang_get = lang_get,
        .app_text = mc_pkg_app_text,
        .text = mc_lang_text,
        .lang_info = lang_info,
        .lang_set = mc_lang_set,
        .text_n = mc_lang_text_n,
        .plural_name = plural_name,
        .time_set = mc_clock_set,
        .kbd_info = kbd_info,
        .kbd_set_active = mc_kbd_set_active,
        .display_info = display_info,
        .display_set_mode = display_set_mode,
        .display_set_crisp = display_set_crisp,
        .net_info = net_info,
        .net_set_enabled = mc_net_set_enabled,
        .net_scan = net_scan,
        .net_connect = mc_net_connect,
        .net_forget = mc_net_forget,
        .net_get = mc_net_get_buf,
        .ota_info = ota_info,
        .ota_check = mc_ota_check,
        .ota_install = mc_ota_install,
        .ota_restart = mc_ota_restart,
        .store_refresh = mc_pkg_store_refresh,
        .fs_writer_open = fs_writer_open,
        .fs_writer_append = fs_writer_append,
        .fs_writer_close = fs_writer_close,
        .mt_info = mt_info,
        .mt_prefs = mt_prefs,
        .mt_set_prefs = mt_set_prefs,
        .mt_node = mt_node,
        .mt_node_find = mt_node_find,
        .mt_node_set_flags = mc_mt_node_set_flags,
        .mt_node_remove = mc_mt_node_remove,
        .mt_request = mt_request,
        .mt_traceroute = mc_mt_traceroute,
        .mt_trace = mt_trace,
        .mt_announce = mc_mt_announce,
        .mt_channel = mt_channel,
        .mt_channel_set = mt_channel_set,
        .mt_channel_new = mt_channel_new,
        .mt_channel_remove = mc_mt_channel_remove,
        .mt_channel_url = mc_mt_channel_url,
        .mt_channel_import = mt_channel_import,
        .mt_send_channel = mc_mt_send_channel,
        .mt_send_direct = mc_mt_send_direct,
        .mt_message = mt_message,
        .mt_mark_read = mc_mt_mark_read,
        .mt_message_delete = mc_mt_message_delete,
        .mt_chat_clear = mc_mt_chat_clear,
        .mt_resend = mc_mt_resend,
        .nfc_status = nfc_status,
        .nfc_scan = nfc_scan,
        .nfc_ndef_read = mc_nfc_ndef_read,
        .nfc_ndef_write = mc_nfc_ndef_write,
        .nfc_block_read = nfc_block_read,
        .nfc_block_write = nfc_block_write,
        .nfc_emulate = mc_nfc_emulate_start,
        .nfc_emulate_stop = mc_nfc_emulate_stop,
        .nfc_release = mc_nfc_release,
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
    for (size_t i = 0; i < OPTIONAL_N; i++) {
        if (installed(&s_optional[i])) {
            err = mc_shell_register(&s_optional[i].app);
            if (err != MC_OK) {
                MC_LOGE(TAG, "cannot register %s: %s", s_optional[i].app.manifest->id, mc_err_name(err));
            }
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
