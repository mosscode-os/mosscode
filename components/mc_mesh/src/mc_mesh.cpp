/* The OS mesh node: one Node on the radio service, run by the mesh task. */
#include <new>
#include <stdio.h>
#include <string.h>

#include <atomic>

#include "mc_clock.h"
#include "mc_fs.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_mesh.h"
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
#define CONTACTS_BLOB (32u * 147u)
#define CHANNELS_BLOB (MC_MESH_CHANNELS * 65u)
#define LOG_DIR "/sd/mesh"
#define LOG_FILE "/sd/mesh/log.bin"
#define LOG_SAVE_IDLE_MS 3000  /* store the log when it has been quiet this long */
#define PRUNE_EVERY_MS 60000

static mc_mem_quota_t s_quota;
static mc_mutex_t s_mutex;
static Node *s_node;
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
static const mc_mesh_prefs_t DEFAULT_PREFS = {
    .notify_new_contacts = true, .share_position = false, .lat_e6 = 0, .lon_e6 = 0, .advert_hours = 0};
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
        snprintf(text, sizeof(text), "Neuer Kontakt: %s", name);
        mc_notify_post(s_owner, text);
    }
}

static void hook_contacts_full(void *)
{
    static uint32_t last;
    uint32_t now = (uint32_t)mc_clock_uptime_ms();
    if (s_owner[0] && (!last || now - last > 3600u * 1000u)) { /* at most hourly */
        last = now;
        mc_notify_post(s_owner, "Kontaktliste voll: neue Knoten werden nicht mehr gespeichert.");
    }
}

static void save_contacts(void)
{
    uint8_t *blob = (uint8_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, CONTACTS_BLOB);
    if (!blob) {
        return;
    }
    mc_mutex_lock(&s_mutex);
    size_t n = s_node->saveContacts(blob, CONTACTS_BLOB);
    s_contacts_dirty = false;
    mc_mutex_unlock(&s_mutex);
    if (n) {
        mc_settings_set(OWNER, "contacts", blob, n);
    } else {
        mc_settings_erase(OWNER, "contacts");
    }
    mc_mem_free(&s_quota, blob);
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
    mc_fs_mkdir(LOG_DIR);
    if (n && mc_fs_write_file(LOG_FILE, buf, n) != MC_OK) {
        MC_LOGW(TAG, "could not store the messages");
    }
    mc_mem_free(&s_quota, buf);
}

static void load_log(void)
{
    if (!mc_fs_mounted("sd")) {
        return;
    }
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
static void name_new_node(char *name, size_t size)
{
    uint8_t id[128];
    size_t len = s_node->identity(id, sizeof(id));
    mc_settings_set(OWNER, "identity", id, len);
    memset(id, 0, sizeof(id));
    MC_LOGI(TAG, "new identity");
    if (!name[0]) {
        uint8_t k[MC_MESH_KEY_LEN];
        s_node->selfKey(k);
        snprintf(name, size, "Mosscode-%02X%02X", k[0], k[1]);
    }
    s_node->setName(name);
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
    s_node = new (s_node_mem) Node(port, hooks);

    /* Identity: made once, then kept (losing it means a new node to everyone). */

    uint8_t id[128];
    size_t len = sizeof(id);
    bool have = mc_settings_get(OWNER, "identity", id, &len) == MC_OK && len > 0;
    char name[MC_MESH_NAME_MAX] = "";
    size_t nlen = sizeof(name) - 1;
    if (mc_settings_get(OWNER, "name", name, &nlen) == MC_OK) {
        name[nlen] = '\0';
    } else if (s_default_name[0]) {
        snprintf(name, sizeof(name), "%s", s_default_name);
    }
    s_node->start(have ? id : nullptr, have ? len : 0, name);
    memset(id, 0, sizeof(id));
    if (!have) {
        name_new_node(name, sizeof(name));
    } else if (!name[0]) {
        uint8_t k[MC_MESH_KEY_LEN];
        s_node->selfKey(k);
        snprintf(name, sizeof(name), "Mosscode-%02X%02X", k[0], k[1]);
        s_node->setName(name);
    }

    uint8_t *blob = (uint8_t *)mc_mem_alloc(&s_quota, MC_MEM_PSRAM, CONTACTS_BLOB);
    size_t blen = CONTACTS_BLOB;
    if (blob && mc_settings_get(OWNER, "contacts", blob, &blen) == MC_OK) {
        s_node->loadContacts(blob, blen);
    }
    mc_mem_free(&s_quota, blob);
    uint8_t chans[CHANNELS_BLOB];
    size_t clen = sizeof(chans);
    if (mc_settings_get(OWNER, "channels", chans, &clen) == MC_OK) {
        s_node->loadChannels(chans, clen);
    }
    size_t plen = sizeof(s_chprefs);
    if (mc_settings_get(OWNER, "chprefs", s_chprefs, &plen) != MC_OK || plen != sizeof(s_chprefs)) {
        memset(s_chprefs, 0, sizeof(s_chprefs));
    }
    /* older versions stored a shorter struct: what is missing keeps its default */
    uint8_t pbuf[sizeof(s_prefs) + 16];
    plen = sizeof(pbuf);
    s_prefs = DEFAULT_PREFS;
    if (mc_settings_get(OWNER, "prefs", pbuf, &plen) == MC_OK) {
        memcpy(&s_prefs, pbuf, plen < sizeof(s_prefs) ? plen : sizeof(s_prefs));
    }
    s_node->setPosition(s_prefs.lat_e6, s_prefs.lon_e6, s_prefs.share_position);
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
        return MC_ERR_INVALID_STATE;
    }
    if (!mc_radio_ready()) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mem_quota_init(&s_quota, OWNER, 0, 256 * 1024);
    s_node_mem = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, sizeof(Node));
    if (!s_node_mem) {
        return MC_ERR_NO_MEM;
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
    mc_mutex_init(&s_mutex);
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
    if (s_running.load()) {
        return MC_OK;
    }
    if (s_erased) { /* a new node in the same memory: nothing of the old one stays */
        mc_mutex_lock(&s_mutex);
        s_node->resetState();
        s_contacts_dirty = false;
        s_blocked_count = 0;
        memset(s_chprefs, 0, sizeof(s_chprefs));
        s_prefs = DEFAULT_PREFS;
        s_node->setPosition(0, 0, false);
        char name[MC_MESH_NAME_MAX];
        snprintf(name, sizeof(name), "%s", s_default_name);
        name_new_node(name, sizeof(name));
        mc_mutex_unlock(&s_mutex);
        s_erased = false;
    }
    MC_LOGI(TAG, "started again");
    return start_task();
}

extern "C" mc_err_t mc_mesh_erase_data(void)
{
    if (s_running.load()) {
        return MC_ERR_INVALID_STATE;
    }
    mc_settings_erase_owner(OWNER);
    if (mc_fs_mounted("sd")) {
        mc_fs_remove(LOG_FILE);
    }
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
    mc_mutex_unlock(&s_mutex);
    if (err == MC_OK) {
        save_channels();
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
    if (slot >= MC_MESH_CHANNELS || !prefs || prefs->notify > MC_MESH_NOTIFY_NONE) {
        return MC_ERR_INVALID_ARG;
    }
    WITH_NODE(s_chprefs[slot] = *prefs);
    return mc_settings_set(OWNER, "chprefs", s_chprefs, sizeof(s_chprefs));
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

extern "C" mc_err_t mc_mesh_set_prefs(const mc_mesh_prefs_t *prefs)
{
    if (!prefs) {
        return MC_ERR_INVALID_ARG;
    }
    if (prefs->lat_e6 < -90000000 || prefs->lat_e6 > 90000000 || prefs->lon_e6 < -180000000 ||
        prefs->lon_e6 > 180000000) {
        return MC_ERR_INVALID_ARG;
    }
    WITH_NODE({
        s_prefs = *prefs;
        s_node->setPosition(prefs->lat_e6, prefs->lon_e6, prefs->share_position);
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
