/* The OS mesh node: one Node on the radio service, run by the mesh task. */
#include <new>
#include <stdio.h>
#include <string.h>

#include <atomic>

#include "mc_clock.h"
#include "mc_fs.h"
#include "mc_json.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_mesh.h"
#include "mesh_texts.h"
#include "mc_lang.h"
#include "mc_mutex.h"
#include "mc_notify.h"
#include "mc_radio.h"
#include "mc_settings.h"
#include "mc_tasks.h"
#include "mesh_node.h"

using mosscode::Node;

static const char *TAG = "mc_mesh";
static const char *OWNER = "os.mesh";

#define LOOP_MS 10
#define CONTACTS_BLOB (32u * 151u) /* MAX_CONTACTS stored records */
#define CHANNELS_BLOB (MC_MESH_CHANNELS * 65u)
#define LOG_DIR "/sd/mesh"
#define LOG_FILE "/sd/mesh/log.bin"
#define LOG_SAVE_IDLE_MS 3000  /* store the log when it has been quiet this long */
#define PRUNE_EVERY_MS 60000

static mc_mem_quota_t s_quota;
static mc_mutex_t s_mutex;
/* Serializes contact snapshots and their writes so an older snapshot cannot
 * overwrite a newer one when an API call and the mesh task save together. */
static mc_mutex_t s_contacts_save_mutex;
static Node *s_node;
static bool s_start_incomplete; /* new identity exists in RAM but was not saved */
static void *s_node_mem;              /* the node lives here */
static char s_default_name[MC_MESH_NAME_MAX];
static std::atomic<bool> s_running;   /* the mesh task runs: the node sends and receives */
static std::atomic<bool> s_stop;      /* asks the mesh task to end */
static bool s_erased;                 /* the stored state was erased while stopped */
static bool s_contacts_dirty;
static char s_owner[MC_APP_ID_MAX];
static mc_mesh_listener_t s_listener;
static void *s_listener_ctx;
static mc_mesh_channel_prefs_t s_chprefs[MC_MESH_CHANNELS];
static bool scope_ok(const char *s);

/* Channel settings are stored as before (notify and keep_days, two bytes per
 * channel, "chprefs") and the scopes beside them ("chscope"). */
static void save_chprefs(void)
{
    uint8_t raw[MC_MESH_CHANNELS][2];
    char scopes[MC_MESH_CHANNELS][MC_MESH_SCOPE_MAX];
    for (int i = 0; i < MC_MESH_CHANNELS; i++) {
        raw[i][0] = s_chprefs[i].notify;
        raw[i][1] = s_chprefs[i].keep_days;
        memcpy(scopes[i], s_chprefs[i].scope, MC_MESH_SCOPE_MAX);
    }
    mc_settings_set(OWNER, "chprefs", raw, sizeof(raw));
    mc_settings_set(OWNER, "chscope", scopes, sizeof(scopes));
}

/* Under s_mutex: the node floods each channel in its scope. */
static void apply_channel_scopes(void)
{
    for (uint8_t i = 0; i < MC_MESH_CHANNELS; i++) {
        s_node->setChannelScope(i, s_chprefs[i].scope);
    }
}

static bool channel_scope_ok(const char *s)
{
    return !s[0] || strcmp(s, "*") == 0 || scope_ok(s);
}
static const mc_mesh_prefs_t DEFAULT_PREFS = {
    .notify_new_contacts = true, .share_position = false, .lat_e6 = 0, .lon_e6 = 0, .advert_hours = 0, .scope = ""};
static mc_mesh_prefs_t s_prefs = DEFAULT_PREFS;
static uint16_t (*s_battery_mv)(void);
static char s_blocked[MC_MESH_BLOCKED_MAX][MC_MESH_NAME_MAX];
static size_t s_blocked_count;

/* ---- radio port on the radio service ------------------------------------- */

static int port_recv(void *, uint8_t *buf, int size, float *rssi, float *snr)
{
    int n = mc_radio_recv(buf, size);
    if (n > 0) {
        mc_radio_stats_t st;
        mc_radio_get_stats(&st);
        *rssi = st.last_rssi;
        *snr = st.last_snr;
    }
    return n;
}

static bool port_send(void *, const uint8_t *data, int len)
{
    return mc_radio_send(data, len) == MC_OK;
}

static bool port_send_done(void *)
{
    return mc_radio_send_done();
}

static bool port_receiving(void *)
{
    return mc_radio_receiving();
}

static uint32_t port_airtime(void *, int len)
{
    return mc_radio_airtime_ms(len);
}

static uint8_t port_sf(void *)
{
    mc_radio_config_t rc;
    mc_radio_get_config(&rc);
    return rc.sf;
}

/* ---- hooks --------------------------------------------------------------- */

static uint32_t hook_now(void *)
{
    return (uint32_t)mc_clock_uptime_ms();
}

static uint32_t hook_epoch(void *)
{
    uint32_t e = 0;
    return mc_clock_epoch(&e) == MC_OK ? e : 0;
}

/* Under s_mutex (called from inside the node). */
static uint16_t hook_battery(void *)
{
    return s_battery_mv ? s_battery_mv() : 0;
}

static void hook_contacts(void *)
{
    s_contacts_dirty = true;
}

/* Under s_mutex: may use s_node directly. */
static bool wants_notification(const mc_mesh_message_t *m)
{
    if (m->state != MC_MESH_MSG_IN || !(m->flags & MC_MESH_MSGF_UNREAD) || !s_owner[0]) {
        return false;
    }
    if (m->channel == MC_MESH_DIRECT) {
        return !(s_node->contactFlags(m->key) & MC_MESH_CF_MUTED);
    }
    if (m->channel >= MC_MESH_CHANNELS) {
        return false;
    }
    switch (s_chprefs[m->channel].notify) {
    case MC_MESH_NOTIFY_ALL:
        return true;
    case MC_MESH_NOTIFY_MENTIONS:
        return (m->flags & MC_MESH_MSGF_MENTION) != 0;
    default:
        return false;
    }
}

static void hook_message(void *, const mc_mesh_message_t *m)
{
    if (wants_notification(m)) {
        char text[MC_MESH_NAME_MAX + MC_MESH_TEXT_MAX + 4];
        snprintf(text, sizeof(text), "%s: %s", m->peer[0] ? m->peer : "?", m->text);
        mc_notify_post(s_owner, text);
    }
    if (s_listener) {
        s_listener(s_listener_ctx, m);
    }
}

static void hook_new_contact(void *, const char *name)
{
    if (s_prefs.notify_new_contacts && s_owner[0]) {
        char text[MC_MESH_NAME_MAX + 24];
        const char *args[] = {name}; /* mc_text_fmt's compound literal is C only */
        mc_text_fmtv(text, sizeof(text), mc_lang_text(&mesh_texts, T_NEW_CONTACT), args, 1);
        mc_notify_post(s_owner, text);
    }
}

static void hook_contacts_full(void *)
{
    static uint32_t last;
    uint32_t now = (uint32_t)mc_clock_uptime_ms();
    if (s_owner[0] && (!last || now - last > 3600u * 1000u)) { /* at most hourly */
        last = now;
        mc_notify_post(s_owner, mc_lang_text(&mesh_texts, T_CONTACTS_FULL));
    }
}

/* Contacts live on the flash volume (LittleFS: power-loss safe, wear
 * levelling; the NVS partition is only 24 KiB). Without it, and before the
 * first save after an update, they are in NVS ("contacts"). */
#define CONTACTS_DIR "/flash/mesh"
#define CONTACTS_FILE "/flash/mesh/contacts.bin"
static std::atomic<bool> s_contacts_in_nvs{false}; /* an old NVS copy to remove after the first save to flash */

static mc_err_t store_contacts(const uint8_t *blob, size_t n)
{
    if (!mc_fs_mounted("flash")) {
        mc_err_t err = n ? mc_settings_set(OWNER, "contacts", blob, n) : mc_settings_erase(OWNER, "contacts");
        s_contacts_in_nvs = n && err == MC_OK;
        return n == 0 && err == MC_ERR_NOT_FOUND ? MC_OK : err;
    }
    mc_err_t err = mc_fs_mkdir(CONTACTS_DIR);
    if (err == MC_OK) {
        err = n ? mc_fs_write_file(CONTACTS_FILE, blob, n) : mc_fs_remove(CONTACTS_FILE);
        err = n == 0 && err == MC_ERR_NOT_FOUND ? MC_OK : err;
    }
    if (err == MC_OK && s_contacts_in_nvs) {
        mc_err_t e = mc_settings_erase(OWNER, "contacts");
        if (e == MC_OK || e == MC_ERR_NOT_FOUND) {
            s_contacts_in_nvs = false;
            MC_LOGI(TAG, "contacts moved to the flash volume");
        }
    }
    return err;
}

static void save_contacts(void)
{
    mc_mutex_lock(&s_contacts_save_mutex);
    uint8_t *blob = (uint8_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, CONTACTS_BLOB);
    if (!blob) {
        mc_mutex_lock(&s_mutex);
        s_contacts_dirty = true;
        mc_mutex_unlock(&s_mutex);
        mc_mutex_unlock(&s_contacts_save_mutex);
        return;
    }
    mc_mutex_lock(&s_mutex);
    size_t n = s_node->saveContacts(blob, CONTACTS_BLOB);
    s_contacts_dirty = false;
    mc_mutex_unlock(&s_mutex);
    mc_err_t err = store_contacts(blob, n);
    if (err != MC_OK) {
        MC_LOGW(TAG, "could not store contacts: %s", mc_err_name(err));
        mc_mutex_lock(&s_mutex);
        s_contacts_dirty = true; /* retry, preserving any changes since the snapshot */
        mc_mutex_unlock(&s_mutex);
    }
    mc_mem_free(&s_quota, blob);
    mc_mutex_unlock(&s_contacts_save_mutex);
}

static void save_channels(void)
{
    uint8_t blob[CHANNELS_BLOB];
    mc_mutex_lock(&s_mutex);
    size_t n = s_node->saveChannels(blob, sizeof(blob));
    mc_mutex_unlock(&s_mutex);
    if (n) {
        mc_settings_set(OWNER, "channels", blob, n);
    } else {
        mc_settings_erase(OWNER, "channels");
    }
}

static void save_blob(const char *key, const void *data, size_t len)
{
    if (len) {
        mc_settings_set(OWNER, key, data, len);
    } else {
        mc_settings_erase(OWNER, key);
    }
}

/* The RAM log holds what is on the card (loaded at the start or merged when
 * a card came later); until then nothing is written to a card. Under s_mutex. */
static bool s_log_on_card;

/* The log goes to the microSD card (too big and too busy for NVS). */
static void save_log(void)
{
    if (!mc_fs_mounted("sd")) {
        mc_mutex_lock(&s_mutex);
        s_node->clearLogDirty(); /* RAM only */
        mc_mutex_unlock(&s_mutex);
        return;
    }
    size_t size = mosscode::Node::logBytes();
    uint8_t *buf = (uint8_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    if (!buf) {
        return;
    }
    mc_mutex_lock(&s_mutex);
    size_t n = s_node->saveLog(buf, size);
    s_node->clearLogDirty();
    mc_mutex_unlock(&s_mutex);
    mc_err_t err = mc_fs_mkdir(LOG_DIR);
    if (err == MC_OK && n) {
        err = mc_fs_write_file(LOG_FILE, buf, n);
    } else if (err == MC_OK) {
        err = MC_ERR_IO;
    }
    if (err != MC_OK) {
        MC_LOGW(TAG, "could not store the messages: %s", mc_err_name(err));
        mc_mutex_lock(&s_mutex);
        s_node->markLogDirty(); /* retry without losing newer changes */
        mc_mutex_unlock(&s_mutex);
    }
    mc_mem_free(&s_quota, buf);
}

static void load_log(void)
{
    if (!mc_fs_mounted("sd")) {
        return;
    }
    s_log_on_card = true;
    size_t size = mosscode::Node::logBytes(), len = 0;
    uint8_t *buf = (uint8_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    if (!buf) {
        return;
    }
    if (mc_fs_read_file(LOG_FILE, buf, size, &len) == MC_OK && !s_node->loadLog(buf, len)) {
        MC_LOGW(TAG, "stored messages are of another version, starting empty");
    }
    mc_mem_free(&s_quota, buf);
}

/* Channels with a retention time: drop older messages. */
static void prune(void)
{
    uint32_t now = 0;
    if (mc_clock_epoch(&now) != MC_OK) {
        return; /* without the date nothing is old */
    }
    mc_mutex_lock(&s_mutex);
    for (uint8_t i = 0; i < MC_MESH_CHANNELS; i++) {
        uint32_t keep = s_chprefs[i].keep_days * 86400u;
        if (keep && now > keep) {
            s_node->pruneChannel(i, now - keep);
        }
    }
    mc_mutex_unlock(&s_mutex);
}

static void mesh_task(void *)
{
    uint32_t idle = 0, log_quiet = 0, since_prune = 0;
    uint64_t since_advert = 0;
    while (!s_stop.load()) {
        mc_mutex_lock(&s_mutex);
        s_node->loop();
        /* automatic advert into the mesh every advert_hours (0: off) */
        since_advert += LOOP_MS;
        if (s_prefs.advert_hours && since_advert >= (uint64_t)s_prefs.advert_hours * 3600000u) {
            since_advert = 0;
            s_node->advert();
            MC_LOGI(TAG, "automatic advert");
        }
        bool dirty = s_contacts_dirty;
        bool log_dirty = s_node->logDirty();
        mc_mutex_unlock(&s_mutex);
        /* Store contacts when things have calmed down (NVS writes are slow). */
        idle = dirty ? idle + 1 : 0;
        if (dirty && idle > 100) {
            save_contacts();
            idle = 0;
        }
        log_quiet = log_dirty ? log_quiet + LOOP_MS : 0;
        if (log_dirty && log_quiet >= LOG_SAVE_IDLE_MS) {
            save_log();
            log_quiet = 0;
        }
        since_prune += LOOP_MS;
        if (since_prune >= PRUNE_EVERY_MS) {
            since_prune = 0;
            prune();
        }
        mc_tasks_sleep_ms(LOOP_MS);
    }
    /* stopped: keep what is not stored yet */
    mc_mutex_lock(&s_mutex);
    bool dirty = s_contacts_dirty, log_dirty = s_node->logDirty();
    mc_mutex_unlock(&s_mutex);
    if (dirty) {
        save_contacts();
    }
    if (log_dirty) {
        save_log();
    }
    s_running.store(false);
}

static mc_err_t start_task(void)
{
    s_stop.store(false);
    s_running.store(true);
    mc_task_params_t p = {"os", "mesh", mesh_task, nullptr, 8192, 5};
    mc_err_t err = mc_tasks_start(&p);
    if (err != MC_OK) {
        s_running.store(false);
    }
    return err;
}

/* A new identity (stored at once) and, without a stored name, the default
 * name: "Mosscode-" and the start of the public key, like MeshCore names new
 * nodes. Under s_mutex. */
static mc_err_t name_new_node(char *name, size_t size)
{
    uint8_t id[128];
    size_t len = s_node->identity(id, sizeof(id));
    mc_err_t err = len ? mc_settings_set(OWNER, "identity", id, len) : MC_ERR_IO;
    memset(id, 0, sizeof(id));
    if (err != MC_OK) {
        MC_LOGE(TAG, "could not save new identity: %s", mc_err_name(err));
        return err;
    }
    MC_LOGI(TAG, "new identity");
    if (!name[0]) {
        uint8_t k[MC_MESH_KEY_LEN];
        s_node->selfKey(k);
        snprintf(name, size, "Mosscode-%02X%02X", k[0], k[1]);
    }
    s_node->setName(name);
    return MC_OK;
}

/* Builds the node in s_node_mem from the stored state (a new identity if
 * there is none) and starts the mesh task. Once: the node is never rebuilt,
 * because MeshCore's packet pools are not freed by its destructor. */
static mc_err_t start_node(void)
{
    mosscode::RadioPort port = {nullptr, port_recv, port_send, port_send_done, port_receiving, port_airtime, port_sf};
    mosscode::NodeHooks hooks = {nullptr, hook_contacts, hook_message, hook_now, hook_epoch, hook_new_contact,
                                 hook_contacts_full, hook_battery};
    mc_mutex_lock(&s_mutex);
    /* Identity: made once, then kept (losing it means a new node to everyone). */
    uint8_t id[128];
    size_t len = sizeof(id);
    bool have = false;
    if (!s_node) {
        mc_err_t err = mc_settings_get(OWNER, "identity", id, &len);
        if (err != MC_OK && err != MC_ERR_NOT_FOUND) {
            memset(id, 0, sizeof(id));
            mc_mutex_unlock(&s_mutex);
            return err;
        }
        have = err == MC_OK;
        if (have && len != 64 && len != 96) {
            memset(id, 0, sizeof(id));
            mc_mutex_unlock(&s_mutex);
            return MC_ERR_INVALID_STATE;
        }
    }
    char name[MC_MESH_NAME_MAX] = "";
    size_t nlen = sizeof(name) - 1;
    if (mc_settings_get(OWNER, "name", name, &nlen) == MC_OK) {
        name[nlen] = '\0';
    } else if (s_default_name[0]) {
        snprintf(name, sizeof(name), "%s", s_default_name);
    }
    if (!s_node) {
        s_node = new (s_node_mem) Node(port, hooks);
        s_node->start(have ? id : nullptr, have ? len : 0, name);
        s_start_incomplete = !have;
    }
    memset(id, 0, sizeof(id));
    if (s_start_incomplete) {
        mc_err_t err = name_new_node(name, sizeof(name));
        if (err != MC_OK) {
            mc_mutex_unlock(&s_mutex);
            return err;
        }
        s_start_incomplete = false;
    } else if (!name[0]) {
        uint8_t k[MC_MESH_KEY_LEN];
        s_node->selfKey(k);
        snprintf(name, sizeof(name), "Mosscode-%02X%02X", k[0], k[1]);
        s_node->setName(name);
    }

    uint8_t *blob = (uint8_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, CONTACTS_BLOB);
    size_t blen = CONTACTS_BLOB;
    if (blob && mc_fs_mounted("flash") && mc_fs_read_file(CONTACTS_FILE, blob, CONTACTS_BLOB, &blen) == MC_OK) {
        s_node->loadContacts(blob, blen);
        uint8_t probe;
        blen = sizeof(probe);
        mc_err_t e = mc_settings_get(OWNER, "contacts", &probe, &blen);
        s_contacts_in_nvs = e == MC_OK || e == MC_ERR_BUF_TOO_SMALL; /* left over */
        s_contacts_dirty |= s_contacts_in_nvs;
    } else if (blob && (blen = CONTACTS_BLOB, mc_settings_get(OWNER, "contacts", blob, &blen) == MC_OK)) {
        s_node->loadContacts(blob, blen);
        s_contacts_in_nvs = true;
        s_contacts_dirty |= mc_fs_mounted("flash"); /* moves them on the next save */
    }
    mc_mem_free(&s_quota, blob);
    uint8_t chans[CHANNELS_BLOB];
    size_t clen = sizeof(chans);
    if (mc_settings_get(OWNER, "channels", chans, &clen) == MC_OK) {
        s_node->loadChannels(chans, clen);
    }
    memset(s_chprefs, 0, sizeof(s_chprefs));
    uint8_t raw[MC_MESH_CHANNELS][2];
    size_t plen = sizeof(raw);
    if (mc_settings_get(OWNER, "chprefs", raw, &plen) == MC_OK && plen == sizeof(raw)) {
        for (int i = 0; i < MC_MESH_CHANNELS; i++) {
            s_chprefs[i].notify = raw[i][0] <= MC_MESH_NOTIFY_NONE ? raw[i][0] : (uint8_t)MC_MESH_NOTIFY_ALL;
            s_chprefs[i].keep_days = raw[i][1];
        }
    }
    char scopes[MC_MESH_CHANNELS][MC_MESH_SCOPE_MAX];
    plen = sizeof(scopes);
    if (mc_settings_get(OWNER, "chscope", scopes, &plen) == MC_OK && plen == sizeof(scopes)) {
        for (int i = 0; i < MC_MESH_CHANNELS; i++) {
            scopes[i][MC_MESH_SCOPE_MAX - 1] = '\0';
            if (channel_scope_ok(scopes[i])) {
                memcpy(s_chprefs[i].scope, scopes[i], MC_MESH_SCOPE_MAX);
            }
        }
    }
    apply_channel_scopes();
    /* older versions stored a shorter struct: what is missing keeps its default */
    uint8_t pbuf[sizeof(s_prefs) + 16];
    plen = sizeof(pbuf);
    s_prefs = DEFAULT_PREFS;
    if (mc_settings_get(OWNER, "prefs", pbuf, &plen) == MC_OK) {
        memcpy(&s_prefs, pbuf, plen < sizeof(s_prefs) ? plen : sizeof(s_prefs));
    }
    s_prefs.scope[MC_MESH_SCOPE_MAX - 1] = '\0';
    s_node->setPosition(s_prefs.lat_e6, s_prefs.lon_e6, s_prefs.share_position);
    s_node->setScope(s_prefs.scope);
    plen = sizeof(s_blocked);
    if (mc_settings_get(OWNER, "blocked", s_blocked, &plen) == MC_OK) {
        s_blocked_count = plen / MC_MESH_NAME_MAX;
        for (size_t i = 0; i < s_blocked_count; i++) {
            s_blocked[i][MC_MESH_NAME_MAX - 1] = '\0';
        }
        s_node->setBlocked(s_blocked, s_blocked_count);
    }
    load_log();

    uint8_t key[MC_MESH_KEY_LEN];
    s_node->selfKey(key);
    MC_LOGI(TAG, "node \"%s\" %02x%02x%02x%02x, %u contacts", s_node->name(), key[0], key[1], key[2], key[3],
            (unsigned)s_node->contactCount());
    mc_mutex_unlock(&s_mutex);
    return start_task();
}

/* ---- API ----------------------------------------------------------------- */

extern "C" mc_err_t mc_mesh_init(const mc_mesh_config_t *cfg)
{
    if (s_node) {
        return s_start_incomplete ? start_node() : MC_ERR_INVALID_STATE;
    }
    if (!mc_radio_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (!s_node_mem) {
        mc_mem_quota_init(&s_quota, OWNER, 0, 256 * 1024);
        s_node_mem = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, sizeof(Node));
        if (!s_node_mem) {
            return MC_ERR_NO_MEM;
        }
        mc_mutex_init(&s_mutex);
        mc_mutex_init(&s_contacts_save_mutex);
    }
    if (cfg && cfg->owner_app) {
        snprintf(s_owner, sizeof(s_owner), "%s", cfg->owner_app);
    }
    if (cfg && cfg->default_name) {
        snprintf(s_default_name, sizeof(s_default_name), "%s", cfg->default_name);
    }
    if (cfg) {
        s_battery_mv = cfg->battery_mv;
    }
    return start_node();
}

extern "C" mc_err_t mc_mesh_stop(void)
{
    if (!s_running.load()) {
        return MC_OK;
    }
    s_stop.store(true);
    for (int i = 0; i < 300 && s_running.load(); i++) {
        mc_tasks_sleep_ms(10);
    }
    if (s_running.load()) {
        return MC_ERR_TIMEOUT;
    }
    MC_LOGI(TAG, "stopped");
    return MC_OK;
}

extern "C" mc_err_t mc_mesh_restart(void)
{
    if (!s_node) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (s_start_incomplete) {
        return start_node(); /* never start an unpersisted identity */
    }
    if (s_running.load()) {
        return MC_OK;
    }
    if (s_erased) { /* a new node in the same memory: nothing of the old one stays */
        mc_mutex_lock(&s_mutex);
        s_node->resetState();
        s_contacts_dirty = false;
        s_blocked_count = 0;
        memset(s_chprefs, 0, sizeof(s_chprefs));
        apply_channel_scopes();
        s_prefs = DEFAULT_PREFS;
        s_node->setPosition(0, 0, false); /* the scope went with resetState() */
        char name[MC_MESH_NAME_MAX];
        snprintf(name, sizeof(name), "%s", s_default_name);
        mc_err_t err = name_new_node(name, sizeof(name));
        mc_mutex_unlock(&s_mutex);
        if (err != MC_OK) {
            return err;
        }
        s_erased = false;
    }
    mc_mutex_lock(&s_mutex);
    s_contacts_dirty |= s_contacts_in_nvs && mc_fs_mounted("flash"); /* moves them now */
    mc_mutex_unlock(&s_mutex);
    MC_LOGI(TAG, "started again");
    return start_task();
}

extern "C" void mc_mesh_sd_changed(bool present)
{
    if (!present || !s_node) {
        return; /* without a card the log stays in RAM (save_log) */
    }
    size_t size = mosscode::Node::logBytes(), len = 0;
    uint8_t *buf = (uint8_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    mc_mutex_lock(&s_mutex);
    bool merge = !s_log_on_card;
    mc_mutex_unlock(&s_mutex);
    mc_err_t err = merge && buf ? mc_fs_read_file(LOG_FILE, buf, size, &len) : MC_ERR_NOT_FOUND;
    mc_mutex_lock(&s_mutex);
    if (err == MC_OK && !s_log_on_card && !s_node->mergeLog(buf, len)) {
        MC_LOGW(TAG, "messages on the card are of another version, not merged");
    }
    if (buf || !merge) {
        s_log_on_card = true;
        s_node->markLogDirty(); /* messages from the time without a card */
    }
    mc_mutex_unlock(&s_mutex);
    mc_mem_free(&s_quota, buf);
    MC_LOGI(TAG, "card back: messages %s", merge ? "merged" : "kept");
}

mc_err_t mc_mesh_erase_data(void)
{
    if (s_running.load()) {
        return MC_ERR_INVALID_STATE;
    }
    mc_err_t err = mc_settings_erase_owner(OWNER);
    if (err != MC_OK) {
        return err;
    }
    if (mc_fs_mounted("sd")) {
        mc_fs_remove(LOG_FILE);
    }
    if (mc_fs_mounted("flash")) {
        mc_fs_remove(CONTACTS_FILE);
    }
    s_contacts_in_nvs = false;
    s_start_incomplete = false;
    s_erased = s_node != nullptr; /* the next restart starts afresh */
    MC_LOGI(TAG, "stored state erased");
    return MC_OK;
}

extern "C" bool mc_mesh_ready(void)
{
    return s_node != nullptr && s_running.load();
}

extern "C" mc_err_t mc_mesh_get_name(char *buf, size_t size)
{
    if (!s_node) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mutex);
    snprintf(buf, size, "%s", s_node->name());
    mc_mutex_unlock(&s_mutex);
    return MC_OK;
}

extern "C" mc_err_t mc_mesh_set_name(const char *name)
{
    if (!s_node) {
        return MC_ERR_NOT_SUPPORTED;
    }
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= MC_MESH_NAME_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mutex);
    s_node->setName(name);
    mc_mutex_unlock(&s_mutex);
    return mc_settings_set(OWNER, "name", name, n);
}

extern "C" void mc_mesh_self_key(uint8_t out[MC_MESH_KEY_LEN])
{
    memset(out, 0, MC_MESH_KEY_LEN);
    if (s_node) {
        s_node->selfKey(out);
    }
}

extern "C" void mc_mesh_self_pub(uint8_t out[32])
{
    memset(out, 0, 32);
    if (s_node) {
        s_node->selfPub(out);
    }
}

extern "C" mc_err_t mc_mesh_advert(void)
{
    if (!mc_mesh_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mutex);
    bool ok = s_node->advert();
    mc_mutex_unlock(&s_mutex);
    return ok ? MC_OK : MC_ERR_NO_MEM;
}

extern "C" size_t mc_mesh_contact_count(void)
{
    if (!s_node) {
        return 0;
    }
    mc_mutex_lock(&s_mutex);
    size_t n = s_node->contactCount();
    mc_mutex_unlock(&s_mutex);
    return n;
}

extern "C" mc_err_t mc_mesh_contact_get(size_t index, mc_mesh_contact_t *out)
{
    if (!s_node || !out) {
        return s_node ? MC_ERR_INVALID_ARG : MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mutex);
    bool ok = s_node->contact(index, out);
    mc_mutex_unlock(&s_mutex);
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_contact_remove(const uint8_t key[MC_MESH_KEY_LEN])
{
    if (!s_node) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mutex);
    bool ok = s_node->removeContact(key);
    mc_mutex_unlock(&s_mutex);
    if (!ok) {
        return MC_ERR_NOT_FOUND;
    }
    save_contacts();
    return MC_OK;
}

extern "C" mc_err_t mc_mesh_channel_get(uint8_t slot, mc_mesh_channel_t *out)
{
    if (!s_node || !out) {
        return s_node ? MC_ERR_INVALID_ARG : MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mutex);
    bool ok = s_node->channel(slot, out);
    mc_mutex_unlock(&s_mutex);
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_channel_add(const char *name, const char *psk, uint8_t *slot)
{
    if (!s_node) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mutex);
    mc_err_t err = s_node->channelAdd(name, psk, slot);
    mc_mutex_unlock(&s_mutex);
    if (err == MC_OK) {
        save_channels();
    }
    return err;
}

extern "C" mc_err_t mc_mesh_channel_remove(uint8_t slot)
{
    if (!s_node) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mutex);
    mc_err_t err = s_node->channelRemove(slot);
    if (err == MC_OK) { /* a new channel in this slot starts with the defaults */
        memset(&s_chprefs[slot], 0, sizeof(s_chprefs[slot]));
        s_node->setChannelScope(slot, "");
    }
    mc_mutex_unlock(&s_mutex);
    if (err == MC_OK) {
        save_channels();
        save_chprefs();
    }
    return err;
}

static bool text_ok(const char *text)
{
    size_t n = text ? strlen(text) : 0;
    return n > 0 && n <= MC_MESH_TEXT_MAX;
}

extern "C" mc_err_t mc_mesh_send(const uint8_t key[MC_MESH_KEY_LEN], const char *text)
{
    if (!mc_mesh_ready()) { /* also while stopped */
        return MC_ERR_NOT_SUPPORTED;
    }
    if (!key || !text_ok(text)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mutex);
    mc_err_t err = s_node->send(key, text);
    mc_mutex_unlock(&s_mutex);
    return err;
}

extern "C" mc_err_t mc_mesh_send_channel(uint8_t slot, const char *text)
{
    if (!mc_mesh_ready()) { /* also while stopped */
        return MC_ERR_NOT_SUPPORTED;
    }
    if (!text_ok(text)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_lock(&s_mutex);
    mc_err_t err = s_node->sendChannel(slot, text);
    mc_mutex_unlock(&s_mutex);
    return err;
}

extern "C" size_t mc_mesh_message_count(void)
{
    if (!s_node) {
        return 0;
    }
    mc_mutex_lock(&s_mutex);
    size_t n = s_node->messageCount();
    mc_mutex_unlock(&s_mutex);
    return n;
}

extern "C" mc_err_t mc_mesh_message_get(size_t index, mc_mesh_message_t *out)
{
    if (!s_node || !out) {
        return s_node ? MC_ERR_INVALID_ARG : MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_mutex);
    bool ok = s_node->message(index, out);
    mc_mutex_unlock(&s_mutex);
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" void mc_mesh_set_listener(mc_mesh_listener_t listener, void *ctx)
{
    s_listener_ctx = ctx;
    s_listener = listener;
}

/* ---- chats, contacts, channels (0.21) -------------------------------------- */

/* Runs @p fn on the node under the mutex; MC_ERR_NOT_SUPPORTED without a node. */
#define WITH_NODE(expr)                     \
    do {                                    \
        if (!s_node) {                      \
            return MC_ERR_NOT_SUPPORTED;    \
        }                                   \
        mc_mutex_lock(&s_mutex);            \
        expr;                               \
        mc_mutex_unlock(&s_mutex);          \
    } while (0)

extern "C" mc_err_t mc_mesh_contact_info(const uint8_t key[MC_MESH_KEY_LEN], mc_mesh_contact_info_t *out)
{
    if (!key || !out) {
        return MC_ERR_INVALID_ARG;
    }
    bool ok = false;
    WITH_NODE(ok = s_node->contactInfo(key, out));
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_contact_set_flags(const uint8_t key[MC_MESH_KEY_LEN], uint8_t flags)
{
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    bool ok = false;
    WITH_NODE(ok = s_node->setContactFlags(key, flags));
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_reset_path(const uint8_t key[MC_MESH_KEY_LEN])
{
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    bool ok = false;
    WITH_NODE(ok = s_node->resetPath(key));
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_channel_rename(uint8_t slot, const char *name)
{
    mc_err_t err = MC_OK;
    WITH_NODE(err = s_node->channelRename(slot, name));
    if (err == MC_OK && slot > 0) {
        save_channels();
    }
    return err;
}

extern "C" mc_err_t mc_mesh_channel_prefs(uint8_t slot, mc_mesh_channel_prefs_t *out)
{
    if (slot >= MC_MESH_CHANNELS || !out) {
        return MC_ERR_INVALID_ARG;
    }
    WITH_NODE(*out = s_chprefs[slot]);
    return MC_OK;
}

extern "C" mc_err_t mc_mesh_channel_set_prefs(uint8_t slot, const mc_mesh_channel_prefs_t *prefs)
{
    if (slot >= MC_MESH_CHANNELS || !prefs || prefs->notify > MC_MESH_NOTIFY_NONE ||
        strnlen(prefs->scope, MC_MESH_SCOPE_MAX) >= MC_MESH_SCOPE_MAX || !channel_scope_ok(prefs->scope)) {
        return MC_ERR_INVALID_ARG;
    }
    WITH_NODE({
        s_chprefs[slot] = *prefs;
        s_node->setChannelScope(slot, prefs->scope);
    });
    save_chprefs();
    return MC_OK;
}

extern "C" mc_err_t mc_mesh_block(const char *name, bool blocked)
{
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= MC_MESH_NAME_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = MC_OK;
    WITH_NODE({
        size_t i = 0;
        while (i < s_blocked_count && strcmp(s_blocked[i], name) != 0) {
            i++;
        }
        if (blocked && i == s_blocked_count) {
            if (s_blocked_count < MC_MESH_BLOCKED_MAX) {
                snprintf(s_blocked[s_blocked_count++], MC_MESH_NAME_MAX, "%s", name);
            } else {
                err = MC_ERR_FULL;
            }
        } else if (!blocked && i < s_blocked_count) {
            memmove(s_blocked[i], s_blocked[i + 1], MC_MESH_NAME_MAX * (s_blocked_count - i - 1));
            s_blocked_count--;
        }
        s_node->setBlocked(s_blocked, s_blocked_count);
    });
    if (err == MC_OK) {
        save_blob("blocked", s_blocked, s_blocked_count * MC_MESH_NAME_MAX);
    }
    return err;
}

extern "C" mc_err_t mc_mesh_blocked(size_t index, char out[MC_MESH_NAME_MAX])
{
    bool ok = false;
    WITH_NODE({
        ok = index < s_blocked_count;
        if (ok) {
            memcpy(out, s_blocked[index], MC_MESH_NAME_MAX);
        }
    });
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" void mc_mesh_get_prefs(mc_mesh_prefs_t *out)
{
    *out = s_prefs;
}

/* A region name as MeshCore takes it: letters, digits, '-', '_', '.', an
 * optional '#' in front. */
static bool scope_ok(const char *s)
{
    size_t n = strnlen(s, MC_MESH_SCOPE_MAX);
    if (n >= MC_MESH_SCOPE_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                  c == '_' || c == '.' || (c == '#' && i == 0);
        if (!ok) {
            return false;
        }
    }
    return !(n == 1 && s[0] == '#');
}

extern "C" mc_err_t mc_mesh_set_prefs(const mc_mesh_prefs_t *prefs)
{
    if (!prefs) {
        return MC_ERR_INVALID_ARG;
    }
    if (prefs->lat_e6 < -90000000 || prefs->lat_e6 > 90000000 || prefs->lon_e6 < -180000000 ||
        prefs->lon_e6 > 180000000 || !scope_ok(prefs->scope)) {
        return MC_ERR_INVALID_ARG;
    }
    WITH_NODE({
        s_prefs = *prefs;
        s_node->setPosition(prefs->lat_e6, prefs->lon_e6, prefs->share_position);
        s_node->setScope(prefs->scope);
    });
    return mc_settings_set(OWNER, "prefs", &s_prefs, sizeof(s_prefs));
}

extern "C" mc_err_t mc_mesh_advert_local(void)
{
    if (!mc_mesh_ready()) { /* sends: not while stopped */
        return MC_ERR_NOT_SUPPORTED;
    }
    bool ok = false;
    WITH_NODE(ok = s_node->advertLocal());
    return ok ? MC_OK : MC_ERR_NO_MEM;
}

extern "C" mc_err_t mc_mesh_mark_read(uint8_t channel, const uint8_t key[MC_MESH_KEY_LEN])
{
    WITH_NODE(s_node->markRead(channel, key));
    return MC_OK;
}

extern "C" mc_err_t mc_mesh_message_delete(uint32_t seq)
{
    bool ok = false;
    WITH_NODE(ok = s_node->deleteMessage(seq));
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_chat_clear(uint8_t channel, const uint8_t key[MC_MESH_KEY_LEN])
{
    if (channel == MC_MESH_DIRECT && !key) {
        return MC_ERR_INVALID_ARG;
    }
    WITH_NODE(s_node->clearChat(channel, key));
    return MC_OK;
}

extern "C" mc_err_t mc_mesh_resend(uint32_t seq)
{
    if (!mc_mesh_ready()) { /* sends: not while stopped */
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    WITH_NODE(err = s_node->resend(seq));
    return err;
}

/* ---- contacts by key, paths, ping and trace -------------------------------- */

extern "C" mc_err_t mc_mesh_contact_add(const uint8_t pub[32], const char *name, uint8_t type)
{
    size_t n = name ? strlen(name) : 0;
    if (!pub || n == 0 || n >= MC_MESH_NAME_MAX || type < 1 || type > 4) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = MC_OK;
    WITH_NODE(err = s_node->addContactKey(pub, name, type));
    return err;
}

extern "C" mc_err_t mc_mesh_set_path(const uint8_t key[MC_MESH_KEY_LEN], const uint8_t *hashes, uint8_t n)
{
    if (!key || (n && !hashes) || n > MC_MESH_PROBE_HOPS) {
        return MC_ERR_INVALID_ARG;
    }
    bool ok = false;
    WITH_NODE(ok = s_node->setPath(key, hashes, n));
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_ping(const uint8_t key[MC_MESH_KEY_LEN])
{
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    if (!mc_mesh_ready()) { /* sends: not while stopped */
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    WITH_NODE(err = s_node->ping(key));
    return err;
}

extern "C" mc_err_t mc_mesh_trace(const uint8_t key[MC_MESH_KEY_LEN])
{
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    if (!mc_mesh_ready()) { /* sends: not while stopped */
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    WITH_NODE(err = s_node->trace(key));
    return err;
}

extern "C" mc_err_t mc_mesh_probe(mc_mesh_probe_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    WITH_NODE(s_node->probe(out));
    return MC_OK;
}

/* ---- login, requests, commands (0.23) --------------------------------------- */

extern "C" mc_err_t mc_mesh_login(const uint8_t key[MC_MESH_KEY_LEN], const char *password)
{
    if (!key || (password && strlen(password) > MC_MESH_PASSWORD_MAX)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!mc_mesh_ready()) { /* sends: not while stopped */
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    WITH_NODE(err = s_node->login(key, password));
    return err;
}

extern "C" mc_err_t mc_mesh_logout(const uint8_t key[MC_MESH_KEY_LEN])
{
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    bool ok = false;
    WITH_NODE(ok = s_node->logout(key));
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_session(const uint8_t key[MC_MESH_KEY_LEN], mc_mesh_session_t *out)
{
    if (!key || !out) {
        return MC_ERR_INVALID_ARG;
    }
    bool ok = false;
    WITH_NODE(ok = s_node->session(key, out));
    return ok ? MC_OK : MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_mesh_request(const uint8_t key[MC_MESH_KEY_LEN], uint8_t kind)
{
    if (!key) {
        return MC_ERR_INVALID_ARG;
    }
    if (!mc_mesh_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    WITH_NODE(err = s_node->request(key, kind));
    return err;
}

extern "C" mc_err_t mc_mesh_remote(mc_mesh_remote_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    WITH_NODE(s_node->remote(out));
    return MC_OK;
}

extern "C" mc_err_t mc_mesh_command(const uint8_t key[MC_MESH_KEY_LEN], const char *text)
{
    if (!key || !text_ok(text)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!mc_mesh_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = MC_OK;
    WITH_NODE(err = s_node->command(key, text));
    return err;
}

/* ---- export and import -------------------------------------------------------- */

#define EXPORT_FORMAT "mosscode-meshcore"
#define IMPORT_TOKENS 1024

namespace {

/* Appends to a fixed buffer; remembers when it ran out. */
struct Out {
    char *buf;
    size_t size, len;
    bool full;

    void put(const char *s, size_t n)
    {
        if (full || len + n >= size) {
            full = true;
            return;
        }
        memcpy(buf + len, s, n);
        len += n;
        buf[len] = '\0';
    }
    void put(const char *s) { put(s, strlen(s)); }
    void fmt(const char *f, long a)
    {
        char t[32];
        int n = snprintf(t, sizeof(t), f, a);
        put(t, (size_t)n);
    }
    void str(const char *s) /* a JSON string */
    {
        put("\"");
        for (const unsigned char *c = (const unsigned char *)s; *c; c++) {
            if (*c == '"' || *c == '\\') {
                char e[2] = {'\\', (char)*c};
                put(e, 2);
            } else if (*c < 0x20) {
                char e[8];
                snprintf(e, sizeof(e), "\\u%04x", *c);
                put(e, 6);
            } else {
                put((const char *)c, 1);
            }
        }
        put("\"");
    }
    void hex(const uint8_t *d, size_t n)
    {
        static const char digits[] = "0123456789abcdef";
        put("\"");
        for (size_t i = 0; i < n; i++) {
            char h[2] = {digits[d[i] >> 4], digits[d[i] & 15]};
            put(h, 2);
        }
        put("\"");
    }
};

int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Exactly @p n bytes from 2n hex digits. */
bool from_hex(const char *s, size_t len, uint8_t *out, size_t n)
{
    if (len != 2 * n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        int h = hexval(s[2 * i]), l = hexval(s[2 * i + 1]);
        if (h < 0 || l < 0) {
            return false;
        }
        out[i] = (uint8_t)(h << 4 | l);
    }
    return true;
}

bool json_bool(const mc_json_t *doc, int obj, const char *key, bool *out)
{
    int t = mc_json_get(doc, obj, key);
    mc_json_type_t ty = mc_json_type(doc, t);
    if (ty != MC_JSON_TRUE && ty != MC_JSON_FALSE) {
        return false;
    }
    *out = ty == MC_JSON_TRUE;
    return true;
}

template <typename T> bool json_num(const mc_json_t *doc, int obj, const char *key, int64_t min, int64_t max, T *out)
{
    int64_t v = 0;
    if (mc_json_get_int(doc, obj, key, min, max, &v) != MC_OK) {
        return false;
    }
    *out = (T)v;
    return true;
}

} // namespace

extern "C" mc_err_t mc_mesh_export(char *buf, size_t size, size_t *len)
{
    if (!buf || !size || !len) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_node) {
        return MC_ERR_NOT_SUPPORTED;
    }
    Out o = {buf, size, 0, false};
    buf[0] = '\0';
    uint8_t id[128];
    mc_mesh_contact_info_t ci;
    mc_mesh_channel_t ch;
    mc_mutex_lock(&s_mutex);
    size_t id_len = s_node->identity(id, sizeof(id));
    o.put("{\n  \"format\": \"" EXPORT_FORMAT "\",\n  \"version\": 1,\n  \"name\": ");
    o.str(s_node->name());
    o.put(",\n  \"private_key\": ");
    o.hex(id, id_len >= 64 ? 64 : 0);
    o.put(",\n  \"public_key\": ");
    o.hex(id + 64, id_len >= 96 ? 32 : 0);
    memset(id, 0, sizeof(id));
    o.put(",\n  \"prefs\": {\"notify_new_contacts\": ");
    o.put(s_prefs.notify_new_contacts ? "true" : "false");
    o.put(", \"share_position\": ");
    o.put(s_prefs.share_position ? "true" : "false");
    o.fmt(", \"lat_e6\": %ld", (long)s_prefs.lat_e6);
    o.fmt(", \"lon_e6\": %ld", (long)s_prefs.lon_e6);
    o.fmt(", \"advert_hours\": %ld", (long)s_prefs.advert_hours);
    o.put(", \"scope\": ");
    o.str(s_prefs.scope);
    o.put("},\n  \"channels\": [");
    bool first = true;
    for (uint8_t slot = 0; slot < MC_MESH_CHANNELS; slot++) {
        if (!s_node->channel(slot, &ch)) {
            continue;
        }
        o.put(first ? "\n    {\"name\": " : ",\n    {\"name\": ");
        first = false;
        o.str(ch.name);
        o.put(", \"psk\": ");
        o.str(ch.psk);
        o.fmt(", \"notify\": %ld", (long)s_chprefs[slot].notify);
        o.fmt(", \"keep_days\": %ld", (long)s_chprefs[slot].keep_days);
        o.put(", \"scope\": ");
        o.str(s_chprefs[slot].scope);
        o.put("}");
    }
    o.put(first ? "],\n  \"contacts\": [" : "\n  ],\n  \"contacts\": [");
    first = true;
    for (size_t i = 0; s_node->contactInfoAt(i, &ci); i++) {
        o.put(first ? "\n    {\"name\": " : ",\n    {\"name\": ");
        first = false;
        o.str(ci.name);
        o.put(", \"public_key\": ");
        o.hex(ci.pub, sizeof(ci.pub));
        o.fmt(", \"type\": %ld", (long)ci.type);
        o.fmt(", \"flags\": %ld", (long)ci.flags);
        o.fmt(", \"lat_e6\": %ld", (long)ci.lat_e6);
        o.fmt(", \"lon_e6\": %ld}", (long)ci.lon_e6);
    }
    o.put(first ? "],\n  \"blocked\": [" : "\n  ],\n  \"blocked\": [");
    for (size_t i = 0; i < s_blocked_count; i++) {
        if (i) {
            o.put(", ");
        }
        o.str(s_blocked[i]);
    }
    o.put("]\n}\n");
    mc_mutex_unlock(&s_mutex);
    if (o.full) {
        memset(buf, 0, size); /* no half export with a key in it */
        return MC_ERR_BUF_TOO_SMALL;
    }
    *len = o.len;
    return MC_OK;
}

/* A new private key: the node becomes the exported one. */
static mc_err_t import_identity(const uint8_t prv[64], bool *changed)
{
    uint8_t cur[128];
    *changed = false;
    mc_mutex_lock(&s_mutex);
    size_t n = s_node->identity(cur, sizeof(cur));
    mc_mutex_unlock(&s_mutex);
    bool same = n >= 64 && memcmp(cur, prv, 64) == 0;
    memset(cur, 0, sizeof(cur));
    if (same) {
        return MC_OK;
    }
    if (!mesh::LocalIdentity::validatePrivateKey(prv)) {
        return MC_ERR_INVALID_ARG;
    }
    uint8_t *scratch = (uint8_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, CONTACTS_BLOB);
    if (!scratch) {
        return MC_ERR_NO_MEM;
    }
    mesh::LocalIdentity next;
    next.readFrom(prv, 64);
    size_t len = next.writeTo(cur, sizeof(cur));
    mc_mutex_lock(&s_mutex);
    /* Persist before switching the live identity; the mesh task cannot send
     * under an identity that would be lost at the next reboot. */
    mc_err_t err = len ? mc_settings_set(OWNER, "identity", cur, len) : MC_ERR_IO;
    bool ok = err == MC_OK && s_node->replaceIdentity(prv, scratch, CONTACTS_BLOB);
    mc_mutex_unlock(&s_mutex);
    mc_mem_free(&s_quota, scratch);
    memset(cur, 0, sizeof(cur));
    if (err != MC_OK) {
        return err;
    }
    if (!ok) {
        return MC_ERR_INVALID_ARG;
    }
    MC_LOGI(TAG, "identity imported");
    *changed = true;
    return MC_OK;
}

static bool only_hex(const char *t, size_t len, size_t *start, size_t *n)
{
    size_t a = 0, b = len;
    while (a < b && (t[a] == ' ' || t[a] == '\n' || t[a] == '\r' || t[a] == '\t')) {
        a++;
    }
    while (b > a && (t[b - 1] == ' ' || t[b - 1] == '\n' || t[b - 1] == '\r' || t[b - 1] == '\t')) {
        b--;
    }
    for (size_t i = a; i < b; i++) {
        if (hexval(t[i]) < 0) {
            return false;
        }
    }
    *start = a;
    *n = b - a;
    return b > a;
}

extern "C" mc_err_t mc_mesh_import(const char *text, size_t len, mc_mesh_import_t *out)
{
    if (!text || !out) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_node) {
        return MC_ERR_NOT_SUPPORTED;
    }
    memset(out, 0, sizeof(*out));
    uint8_t prv[64];
    size_t hs = 0, hn = 0;
    if (only_hex(text, len, &hs, &hn)) { /* just a private key, as the MeshCore app exports it */
        if (!from_hex(text + hs, hn, prv, sizeof(prv))) {
            return MC_ERR_INVALID_ARG;
        }
        mc_err_t err = import_identity(prv, &out->identity);
        memset(prv, 0, sizeof(prv));
        return err;
    }

    mc_json_tok_t *toks =
        (mc_json_tok_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, sizeof(mc_json_tok_t) * IMPORT_TOKENS);
    if (!toks) {
        return MC_ERR_NO_MEM;
    }
    mc_json_t doc;
    char s[160];
    mc_err_t err = mc_json_parse(&doc, text, len, toks, IMPORT_TOKENS);
    if (err == MC_OK && (mc_json_type(&doc, 0) != MC_JSON_OBJECT ||
                         mc_json_get_string(&doc, 0, "format", s, sizeof(s)) != MC_OK || strcmp(s, EXPORT_FORMAT) != 0)) {
        err = MC_ERR_INVALID_ARG;
    }
    int64_t version = 0;
    if (err == MC_OK && (mc_json_get_int(&doc, 0, "version", 1, 1, &version) != MC_OK)) {
        err = MC_ERR_NOT_SUPPORTED; /* a newer format */
    }
    if (err != MC_OK) {
        mc_mem_free(&s_quota, toks);
        return err;
    }

    /* identity first: contacts and channels are then added to the new node */
    if (mc_json_get_string(&doc, 0, "private_key", s, sizeof(s)) == MC_OK && s[0]) {
        if (!from_hex(s, strlen(s), prv, sizeof(prv))) {
            err = MC_ERR_INVALID_ARG;
        } else {
            err = import_identity(prv, &out->identity);
        }
        memset(prv, 0, sizeof(prv));
        memset(s, 0, sizeof(s));
        if (err != MC_OK) {
            mc_mem_free(&s_quota, toks);
            return err;
        }
    }
    if (mc_json_get_string(&doc, 0, "name", s, MC_MESH_NAME_MAX) == MC_OK && s[0]) {
        mc_mesh_set_name(s);
    }

    int pr = mc_json_get(&doc, 0, "prefs");
    if (mc_json_type(&doc, pr) == MC_JSON_OBJECT) {
        mc_mesh_prefs_t p = s_prefs;
        json_bool(&doc, pr, "notify_new_contacts", &p.notify_new_contacts);
        json_bool(&doc, pr, "share_position", &p.share_position);
        int32_t lat = p.lat_e6, lon = p.lon_e6;
        if (json_num(&doc, pr, "lat_e6", -90000000, 90000000, &lat) &&
            json_num(&doc, pr, "lon_e6", -180000000, 180000000, &lon)) {
            p.lat_e6 = lat;
            p.lon_e6 = lon;
        }
        json_num(&doc, pr, "advert_hours", 0, 24 * 7, &p.advert_hours);
        char scope[MC_MESH_SCOPE_MAX];
        if (mc_json_get_string(&doc, pr, "scope", scope, sizeof(scope)) == MC_OK && scope_ok(scope)) {
            memcpy(p.scope, scope, sizeof(p.scope));
        }
        mc_mesh_set_prefs(&p);
    }

    int chs = mc_json_get(&doc, 0, "channels");
    bool chprefs_changed = false;
    for (size_t i = 0; mc_json_type(&doc, chs) == MC_JSON_ARRAY; i++) {
        int c = mc_json_elem(&doc, chs, i);
        if (c < 0) {
            break;
        }
        char name[MC_MESH_NAME_MAX], psk[MC_MESH_PSK_MAX];
        if (mc_json_get_string(&doc, c, "name", name, sizeof(name)) != MC_OK ||
            mc_json_get_string(&doc, c, "psk", psk, sizeof(psk)) != MC_OK) {
            continue;
        }
        uint8_t slot = 0;
        mc_mutex_lock(&s_mutex);
        bool known = false;
        mc_mesh_channel_t have;
        for (uint8_t k = 0; k < MC_MESH_CHANNELS && !known; k++) {
            known = s_node->channel(k, &have) && strcmp(have.psk, psk) == 0;
        }
        mc_err_t e = s_node->channelAdd(name, psk, &slot);
        if (e == MC_OK) {
            json_num(&doc, c, "notify", 0, MC_MESH_NOTIFY_NONE, &s_chprefs[slot].notify);
            json_num(&doc, c, "keep_days", 0, 255, &s_chprefs[slot].keep_days);
            char cscope[MC_MESH_SCOPE_MAX];
            if (mc_json_get_string(&doc, c, "scope", cscope, sizeof(cscope)) == MC_OK && channel_scope_ok(cscope)) {
                memcpy(s_chprefs[slot].scope, cscope, sizeof(cscope));
                s_node->setChannelScope(slot, cscope);
            }
            chprefs_changed = true;
        }
        mc_mutex_unlock(&s_mutex);
        if (e == MC_OK && !known) {
            out->channels++;
        } else if (e == MC_ERR_FULL) {
            out->skipped++;
        }
    }
    save_channels();
    if (chprefs_changed) {
        save_chprefs();
    }

    int cts = mc_json_get(&doc, 0, "contacts");
    for (size_t i = 0; mc_json_type(&doc, cts) == MC_JSON_ARRAY; i++) {
        int c = mc_json_elem(&doc, cts, i);
        if (c < 0) {
            break;
        }
        char name[MC_MESH_NAME_MAX];
        uint8_t pub[32], type = 1, flags = 0;
        int32_t lat = 0, lon = 0;
        if (mc_json_get_string(&doc, c, "name", name, sizeof(name)) != MC_OK || !name[0] ||
            mc_json_get_string(&doc, c, "public_key", s, sizeof(s)) != MC_OK || !from_hex(s, strlen(s), pub, 32)) {
            continue;
        }
        json_num(&doc, c, "type", 1, 4, &type);
        json_num(&doc, c, "flags", 0, 255, &flags);
        json_num(&doc, c, "lat_e6", -90000000, 90000000, &lat);
        json_num(&doc, c, "lon_e6", -180000000, 180000000, &lon);
        mc_mutex_lock(&s_mutex);
        mc_err_t e = s_node->addContactKey(pub, name, type);
        if (e == MC_OK) {
            s_node->setContactExtra(pub, flags, lat, lon);
        }
        mc_mutex_unlock(&s_mutex);
        if (e == MC_OK) {
            out->contacts++;
        } else if (e == MC_ERR_FULL) {
            out->skipped++;
        }
    }
    save_contacts();

    int bl = mc_json_get(&doc, 0, "blocked");
    for (size_t i = 0; mc_json_type(&doc, bl) == MC_JSON_ARRAY; i++) {
        int b = mc_json_elem(&doc, bl, i);
        char name[MC_MESH_NAME_MAX];
        if (b < 0) {
            break;
        }
        if (mc_json_string(&doc, b, name, sizeof(name)) == MC_OK && name[0]) {
            mc_mesh_block(name, true);
        }
    }
    mc_mem_free(&s_quota, toks);
    MC_LOGI(TAG, "imported: %u contacts, %u channels", (unsigned)out->contacts, (unsigned)out->channels);
    return MC_OK;
}
