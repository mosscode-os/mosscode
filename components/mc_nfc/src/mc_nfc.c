#include <string.h>

#include "mc_lock.h"
#include "mc_log.h"
#include "mc_mutex.h"
#include "mc_ndef.h"
#include "mc_nfc.h"
#include "mc_power.h"
#include "mc_tasks.h"

static const char *TAG = "mc_nfc";

#define EMU_SLICE_MS 50   /* the task answers the reader in slices of this length */
#define EMU_REST_EVERY 20 /* ... and gives the CPU free every that many slices */
#define EMU_AWAKE_EVERY 60 /* slices (3 s): keeps the device out of standby, a sleeping device does not answer */

static mc_nfc_backend_t s_backend;
static bool s_ready;
/* Serializes the backend: reader calls of the apps and the emulation task. */
static mc_mutex_t s_io;

/* Current tag and the app it belongs to; under s_io. */
static mc_nfc_tag_t s_tag;
static char s_tag_owner[MC_APP_ID_MAX];

/* Emulation; the memory is under s_io, the status under s_lock. */
static uint8_t s_emu_mem[MC_NFC_NTAG215_BYTES];
static mc_lock_t s_lock = MC_LOCK_INIT;
static mc_nfc_emu_status_t s_emu;
static bool s_emu_task; /* the emulation task runs */

mc_err_t mc_nfc_init(const mc_nfc_backend_t *backend)
{
    if (s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    if (!backend) {
        MC_LOGI(TAG, "no NFC");
        return MC_OK;
    }
    if (!backend->detect || !backend->ndef_read || !backend->ndef_write || !backend->block_read ||
        !backend->block_write) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_init(&s_io);
    s_backend = *backend;
    s_ready = true;
    return MC_OK;
}

bool mc_nfc_ready(void)
{
    return s_ready;
}

static bool emulating(void)
{
    mc_lock(&s_lock);
    bool on = s_emu.state != MC_NFC_EMU_OFF;
    mc_unlock(&s_lock);
    return on;
}

static void field_off(void)
{
    if (s_backend.field_off) {
        s_backend.field_off(s_backend.ctx);
    }
}

mc_err_t mc_nfc_scan(const char *owner, uint32_t timeout_ms, mc_nfc_tag_t *out)
{
    if (!owner || !out) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (timeout_ms > MC_NFC_SCAN_MAX_MS) {
        timeout_ms = MC_NFC_SCAN_MAX_MS;
    }
    mc_mutex_lock(&s_io);
    mc_err_t err = MC_ERR_INVALID_STATE;
    if (!emulating()) {
        mc_nfc_tag_t tag;
        memset(&tag, 0, sizeof(tag));
        err = s_backend.detect(s_backend.ctx, timeout_ms, &tag);
        field_off();
        if (err == MC_OK) {
            tag.name[MC_NFC_NAME_MAX - 1] = '\0';
            if (tag.uid_len > MC_NFC_UID_MAX) {
                tag.uid_len = MC_NFC_UID_MAX;
            }
            if (tag.block_size > MC_NFC_BLOCK_MAX) {
                tag.block_size = 0;
            }
            s_tag = tag;
            mc_text_copy(s_tag_owner, sizeof(s_tag_owner), owner);
            *out = tag;
        } else if (strcmp(s_tag_owner, owner) == 0) {
            s_tag_owner[0] = '\0'; /* the old tag is gone */
        }
    }
    mc_mutex_unlock(&s_io);
    return err;
}

/* Locks the backend for a call on the current tag of @p owner. */
static mc_err_t begin_tag(const char *owner)
{
    if (!owner) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_io);
    if (emulating() || !s_tag_owner[0] || strcmp(s_tag_owner, owner) != 0) {
        mc_mutex_unlock(&s_io);
        return MC_ERR_INVALID_STATE;
    }
    return MC_OK;
}

static mc_err_t end_tag(mc_err_t err)
{
    field_off();
    mc_mutex_unlock(&s_io);
    return err;
}

mc_err_t mc_nfc_ndef_read(const char *owner, uint8_t *buf, size_t size, size_t *len)
{
    if (!buf || !len) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = begin_tag(owner);
    if (err != MC_OK) {
        return err;
    }
    static uint8_t msg[MC_NFC_NDEF_MAX]; /* under s_io */
    size_t n = 0;
    err = s_backend.ndef_read(s_backend.ctx, msg, sizeof(msg), &n);
    if (err == MC_OK) {
        *len = n;
        if (n > size) {
            err = MC_ERR_BUF_TOO_SMALL;
        } else {
            memcpy(buf, msg, n);
        }
    }
    return end_tag(err);
}

mc_err_t mc_nfc_ndef_write(const char *owner, const uint8_t *msg, size_t len)
{
    if ((!msg && len) || len > MC_NFC_NDEF_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    if (len && mc_ndef_count(msg, len) <= 0) {
        return MC_ERR_INVALID_ARG; /* not an NDEF message */
    }
    mc_err_t err = begin_tag(owner);
    if (err != MC_OK) {
        return err;
    }
    if (s_tag.user_bytes && len + 5 > s_tag.user_bytes) { /* TLV head and terminator */
        return end_tag(MC_ERR_FULL);
    }
    return end_tag(s_backend.ndef_write(s_backend.ctx, msg, len));
}

bool mc_nfc_block_protected(const mc_nfc_tag_t *tag, uint16_t block)
{
    if (!tag) {
        return true;
    }
    switch (tag->family) {
    case MC_NFC_FAMILY_ULTRALIGHT: {
        /* 0-1 UID, 2 UID/lock bytes, 3 capability container (one-time
         * programmable); after the user memory come lock and config pages */
        uint32_t end = 4u + tag->user_bytes / 4u;
        return block < 4 || block >= end;
    }
    case MC_NFC_FAMILY_CLASSIC:
        if (block == 0) {
            return true; /* manufacturer block */
        }
        /* sector trailers: 4 blocks per sector below block 128, 16 above (4K) */
        return block < 128 ? block % 4 == 3 : (block - 128) % 16 == 15;
    case MC_NFC_FAMILY_VICINITY:
        return false;
    default:
        return true; /* no block access */
    }
}

static const mc_nfc_key_t s_default_key = {.bytes = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

mc_err_t mc_nfc_block_read(const char *owner, uint16_t block, const mc_nfc_key_t *key, uint8_t *out, size_t size,
                           size_t *got)
{
    if (!out || !got) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = begin_tag(owner);
    if (err != MC_OK) {
        return err;
    }
    if (!s_tag.block_size) {
        return end_tag(MC_ERR_NOT_SUPPORTED);
    }
    if (block >= s_tag.blocks) {
        return end_tag(MC_ERR_INVALID_ARG);
    }
    if (size < s_tag.block_size) {
        return end_tag(MC_ERR_BUF_TOO_SMALL);
    }
    err = s_backend.block_read(s_backend.ctx, block, key ? key : &s_default_key, out);
    if (err == MC_OK) {
        *got = s_tag.block_size;
    }
    return end_tag(err);
}

mc_err_t mc_nfc_block_write(const char *owner, uint16_t block, const mc_nfc_key_t *key, const uint8_t *data,
                            size_t len)
{
    if (!data) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = begin_tag(owner);
    if (err != MC_OK) {
        return err;
    }
    if (!s_tag.block_size) {
        return end_tag(MC_ERR_NOT_SUPPORTED);
    }
    if (block >= s_tag.blocks || len != s_tag.block_size || mc_nfc_block_protected(&s_tag, block)) {
        return end_tag(MC_ERR_INVALID_ARG);
    }
    return end_tag(s_backend.block_write(s_backend.ctx, block, key ? key : &s_default_key, data));
}

/* ---- emulation ------------------------------------------------------------ */

static uint8_t xor_bytes(const uint8_t *p, size_t n, uint8_t v)
{
    for (size_t i = 0; i < n; i++) {
        v ^= p[i];
    }
    return v;
}

mc_err_t mc_nfc_ntag215_image(const uint8_t uid[7], const uint8_t *ndef, size_t len, uint8_t *mem, size_t size)
{
    if (!uid || !mem || size < MC_NFC_NTAG215_BYTES || len > MC_NFC_EMU_NDEF_MAX || (!ndef && len)) {
        return MC_ERR_INVALID_ARG;
    }
    memset(mem, 0, MC_NFC_NTAG215_BYTES);
    /* pages 0-2: UID with its two check bytes, internal byte, lock bytes */
    memcpy(mem, uid, 3);
    mem[3] = xor_bytes(uid, 3, 0x88); /* cascade tag */
    memcpy(mem + 4, uid + 3, 4);
    mem[8] = xor_bytes(uid + 3, 4, 0);
    mem[9] = 0x48;
    /* page 3: capability container, NDEF 1.0, 496 bytes, read and write */
    static const uint8_t cc[4] = {0xE1, 0x10, 0x3E, 0x00};
    memcpy(mem + 12, cc, 4);
    size_t n = 0;
    mc_err_t err = mc_ndef_tlv_wrap(ndef, len, mem + 16, 496, &n);
    if (err != MC_OK) {
        return err;
    }
    /* page 130 dynamic lock, 131-132 configuration (no password: AUTH0 = FF) */
    static const uint8_t cfg[12] = {0x00, 0x00, 0x00, 0xBD, 0x04, 0x00, 0x00, 0xFF, 0x00, 0x05, 0x00, 0x00};
    memcpy(mem + 130 * 4, cfg, sizeof(cfg));
    return MC_OK;
}

static void emu_task(void *arg)
{
    (void)arg;
    uint32_t slices = 0;
    for (;;) {
        mc_mutex_lock(&s_io);
        /* deciding to end and saying so happen under s_io, so a start
         * that sees the task still running can rely on it */
        mc_lock(&s_lock);
        bool on = s_emu.state != MC_NFC_EMU_OFF;
        if (!on) {
            s_emu_task = false;
        }
        mc_unlock(&s_lock);
        if (!on) {
            mc_mutex_unlock(&s_io);
            return;
        }
        int st = s_backend.emulate_run(s_backend.ctx, EMU_SLICE_MS);
        mc_lock(&s_lock);
        if (s_emu.state != MC_NFC_EMU_OFF && (st == MC_NFC_EMU_WAITING || st == MC_NFC_EMU_ACTIVE)) {
            if (st == MC_NFC_EMU_ACTIVE && s_emu.state != MC_NFC_EMU_ACTIVE) {
                s_emu.reads++;
            }
            s_emu.state = (mc_nfc_emu_state_t)st;
        }
        mc_unlock(&s_lock);
        mc_mutex_unlock(&s_io);
        /* The backend waits for the reader inside emulate_run; now and then
         * the task sleeps a tick so lower tasks (and the idle task) run. */
        if (++slices % EMU_REST_EVERY == 0) {
            mc_tasks_sleep_ms(10);
        }
        if (slices % EMU_AWAKE_EVERY == 0) {
            mc_power_activity();
        }
    }
}

/* Stops the backend's emulation; under s_io. */
static void emu_off(void)
{
    mc_lock(&s_lock);
    bool was = s_emu.state != MC_NFC_EMU_OFF;
    s_emu.state = MC_NFC_EMU_OFF;
    s_emu.owner[0] = '\0';
    mc_unlock(&s_lock);
    if (was) {
        s_backend.emulate_stop(s_backend.ctx);
        field_off();
        MC_LOGI(TAG, "emulation stopped");
    }
}

mc_err_t mc_nfc_emulate_start(const char *owner, const uint8_t *ndef, size_t len)
{
    if (!owner || !*owner || (!ndef && len) || len > MC_NFC_EMU_NDEF_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    if (len && mc_ndef_count(ndef, len) <= 0) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_NOT_SUPPORTED;
    }
    if (!s_backend.emulate_start || !s_backend.emulate_run || !s_backend.emulate_stop) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_io);
    mc_lock(&s_lock);
    bool other = s_emu.state != MC_NFC_EMU_OFF && strcmp(s_emu.owner, owner) != 0;
    mc_unlock(&s_lock);
    if (other) {
        mc_mutex_unlock(&s_io);
        return MC_ERR_INVALID_STATE;
    }
    emu_off(); /* a new message: start over */
    uint8_t uid[7];
    mc_random(uid, sizeof(uid));
    uid[0] = 0x04; /* NXP, as a real NTAG215 */
    mc_err_t err = mc_nfc_ntag215_image(uid, ndef, len, s_emu_mem, sizeof(s_emu_mem));
    if (err == MC_OK) {
        s_tag_owner[0] = '\0'; /* the reader has no tag while emulating */
        err = s_backend.emulate_start(s_backend.ctx, uid, s_emu_mem, sizeof(s_emu_mem));
    }
    if (err == MC_OK) {
        mc_lock(&s_lock);
        s_emu.state = MC_NFC_EMU_WAITING;
        s_emu.reads = 0;
        mc_text_copy(s_emu.owner, sizeof(s_emu.owner), owner);
        bool start_task = !s_emu_task;
        s_emu_task = true;
        mc_unlock(&s_lock);
        if (start_task) {
            mc_task_params_t p = {.owner = "os", .name = "nfc_emu", .fn = emu_task, .stack_bytes = 6144,
                                  .priority = 1}; /* lowest: it waits busily for the reader */
            err = mc_tasks_start(&p);
            if (err != MC_OK) {
                mc_lock(&s_lock);
                s_emu_task = false;
                mc_unlock(&s_lock);
                emu_off();
            }
        }
    } else {
        field_off();
    }
    mc_mutex_unlock(&s_io);
    if (err == MC_OK) {
        MC_LOGI(TAG, "emulating an NTAG215 for %s (%u bytes NDEF)", owner, (unsigned)len);
    }
    return err;
}

mc_err_t mc_nfc_emulate_stop(const char *owner)
{
    if (!s_ready) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_mutex_lock(&s_io);
    mc_lock(&s_lock);
    bool match = s_emu.state != MC_NFC_EMU_OFF && (!owner || strcmp(s_emu.owner, owner) == 0);
    mc_unlock(&s_lock);
    if (match) {
        emu_off();
    }
    mc_mutex_unlock(&s_io);
    return MC_OK;
}

void mc_nfc_emulate_status(mc_nfc_emu_status_t *out)
{
    if (!out) {
        return;
    }
    mc_lock(&s_lock);
    *out = s_emu;
    mc_unlock(&s_lock);
}

void mc_nfc_release(const char *owner)
{
    if (!s_ready || !owner) {
        return;
    }
    mc_nfc_emulate_stop(owner);
    mc_mutex_lock(&s_io);
    if (strcmp(s_tag_owner, owner) == 0) {
        s_tag_owner[0] = '\0';
    }
    mc_mutex_unlock(&s_io);
}
