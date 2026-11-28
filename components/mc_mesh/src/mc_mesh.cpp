/* The OS mesh node: one Node on the radio service, run by the mesh task. */
#include <new>
#include <stdio.h>
#include <string.h>

#include "mc_clock.h"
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
#define CONTACTS_BLOB (32u * 135u)
#define CHANNELS_BLOB (MC_MESH_CHANNELS * 65u)

static mc_mem_quota_t s_quota;
static mc_mutex_t s_mutex;
static Node *s_node;
static bool s_contacts_dirty;
static char s_owner[MC_APP_ID_MAX];
static mc_mesh_listener_t s_listener;
static void *s_listener_ctx;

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
static void hook_contacts(void *)
{
    s_contacts_dirty = true;
}

static void hook_message(void *, const mc_mesh_message_t *m)
{
    if (m->state == MC_MESH_MSG_IN && s_owner[0]) {
        char text[MC_MESH_NAME_MAX + MC_MESH_TEXT_MAX + 4];
        snprintf(text, sizeof(text), "%s: %s", m->peer[0] ? m->peer : "?", m->text);
        mc_notify_post(s_owner, text);
    }
    if (s_listener) {
        s_listener(s_listener_ctx, m);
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

static void mesh_task(void *)
{
    uint32_t idle = 0;
    for (;;) {
        mc_mutex_lock(&s_mutex);
        s_node->loop();
        bool dirty = s_contacts_dirty;
        mc_mutex_unlock(&s_mutex);
        /* Store contacts when things have calmed down (NVS writes are slow). */
        idle = dirty ? idle + 1 : 0;
        if (dirty && idle > 100) {
            save_contacts();
            idle = 0;
        }
        mc_tasks_sleep_ms(LOOP_MS);
    }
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
    mc_mem_quota_init(&s_quota, OWNER, 0, 128 * 1024);
    void *mem = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, sizeof(Node));
    if (!mem) {
        return MC_ERR_NO_MEM;
    }
    mosscode::RadioPort port = {nullptr, port_recv, port_send, port_send_done, port_receiving, port_airtime, port_sf};
    mosscode::NodeHooks hooks = {nullptr, hook_contacts, hook_message, hook_now, hook_epoch};
    if (cfg && cfg->owner_app) {
        snprintf(s_owner, sizeof(s_owner), "%s", cfg->owner_app);
    }
    mc_mutex_init(&s_mutex);
    s_node = new (mem) Node(port, hooks);

    /* Identity: made once, then kept (losing it means a new node to everyone). */
    uint8_t id[128];
    size_t len = sizeof(id);
    bool have = mc_settings_get(OWNER, "identity", id, &len) == MC_OK && len > 0;
    char name[MC_MESH_NAME_MAX] = "";
    size_t nlen = sizeof(name) - 1;
    if (mc_settings_get(OWNER, "name", name, &nlen) == MC_OK) {
        name[nlen] = '\0';
    } else if (cfg && cfg->default_name) {
        snprintf(name, sizeof(name), "%s", cfg->default_name);
    }
    s_node->start(have ? id : nullptr, have ? len : 0, name);
    if (!name[0]) { /* "Mosscode-" and the start of the public key, like MeshCore names new nodes */
        uint8_t k[MC_MESH_KEY_LEN];
        s_node->selfKey(k);
        snprintf(name, sizeof(name), "Mosscode-%02X%02X", k[0], k[1]);
        s_node->setName(name);
    }
    if (!have) {
        len = s_node->identity(id, sizeof(id));
        mc_settings_set(OWNER, "identity", id, len);
        MC_LOGI(TAG, "new identity");
    }
    memset(id, 0, sizeof(id));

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

    uint8_t key[MC_MESH_KEY_LEN];
    s_node->selfKey(key);
    MC_LOGI(TAG, "node \"%s\" %02x%02x%02x%02x, %u contacts", s_node->name(), key[0], key[1], key[2], key[3],
            (unsigned)s_node->contactCount());
    mc_task_params_t p = {"os", "mesh", mesh_task, nullptr, 8192, 5};
    return mc_tasks_start(&p);
}

extern "C" bool mc_mesh_ready(void)
{
    return s_node != nullptr;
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

extern "C" mc_err_t mc_mesh_advert(void)
{
    if (!s_node) {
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
    if (!s_node) {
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
    if (!s_node) {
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
