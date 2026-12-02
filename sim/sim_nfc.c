#include <string.h>
#include <time.h>
#include <unistd.h>

#include "mc_lock.h"
#include "mc_ndef.h"
#include "sim_nfc.h"

#define NTAG_BYTES MC_NFC_NTAG215_BYTES
#define CLASSIC_BYTES (64 * 16)
#define SLIX_BYTES (28 * 4)

static mc_lock_t s_lock = MC_LOCK_INIT;
static int s_placed = SIM_NFC_NONE;
static int s_selected = SIM_NFC_NONE; /* the tag of the last detect */
static bool s_ready;

static uint8_t s_ntag[NTAG_BYTES];
static uint8_t s_classic[CLASSIC_BYTES];
static uint8_t s_slix[SLIX_BYTES];

static const uint8_t s_ntag_uid[7] = {0x04, 0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6};
static const uint8_t s_classic_uid[4] = {0x5E, 0x71, 0x0C, 0x8A};
static const uint8_t s_slix_uid[8] = {0xE0, 0x04, 0x01, 0x50, 0x12, 0x34, 0x56, 0x78};
static const uint8_t s_sector15_key[6] = {0x4D, 0x4F, 0x53, 0x53, 0x43, 0x44}; /* "MOSSCD" */

/* Emulation: the service's NTAG215 memory and whether a phone just read it. */
static uint8_t *s_emu_mem;
static int s_emu_taps;

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void make_tags(void)
{
    /* NTAG215 with a text and a link */
    uint8_t msg[128];
    mc_ndef_writer_t w;
    mc_ndef_writer_init(&w, msg, sizeof(msg));
    mc_ndef_add_text(&w, "de", "Hallo aus dem Moos");
    mc_ndef_add_uri(&w, "https://github.com/mosscode-os");
    mc_nfc_ntag215_image(s_ntag_uid, msg, w.len, s_ntag, sizeof(s_ntag));

    /* MIFARE Classic 1K: manufacturer block, a little text, trailers */
    memset(s_classic, 0, sizeof(s_classic));
    memcpy(s_classic, s_classic_uid, 4);
    s_classic[4] = (uint8_t)(s_classic_uid[0] ^ s_classic_uid[1] ^ s_classic_uid[2] ^ s_classic_uid[3]);
    s_classic[5] = 0x08; /* SAK */
    s_classic[6] = 0x04; /* ATQA */
    memcpy(s_classic + 4 * 16, "Moos-Mitglied 42", 16);
    memcpy(s_classic + 60 * 16, "Geheimer Sektor", 15);
    static const uint8_t access[4] = {0xFF, 0x07, 0x80, 0x69};
    for (int sector = 0; sector < 16; sector++) {
        uint8_t *t = s_classic + (sector * 4 + 3) * 16;
        memset(t, 0xFF, 6);
        memcpy(t + 6, access, 4);
        memset(t + 10, 0xFF, 6);
        if (sector == 15) {
            memcpy(t, s_sector15_key, 6);
        }
    }

    /* ICODE SLIX: capability container (112 bytes), empty NDEF message */
    memset(s_slix, 0, sizeof(s_slix));
    static const uint8_t cc[4] = {0xE1, 0x40, 0x0E, 0x01};
    static const uint8_t empty[4] = {0x03, 0x00, 0xFE, 0x00};
    memcpy(s_slix, cc, 4);
    memcpy(s_slix + 4, empty, 4);
}

void sim_nfc_place(int which)
{
    mc_lock(&s_lock);
    s_placed = which >= 0 && which < SIM_NFC_COUNT ? which : SIM_NFC_NONE;
    mc_unlock(&s_lock);
}

int sim_nfc_placed(void)
{
    mc_lock(&s_lock);
    int p = s_placed;
    mc_unlock(&s_lock);
    return p;
}

void sim_nfc_next(void)
{
    int p = sim_nfc_placed();
    sim_nfc_place(p + 1 >= SIM_NFC_COUNT ? SIM_NFC_NONE : p + 1);
}

static void fill_tag(int which, mc_nfc_tag_t *out)
{
    memset(out, 0, sizeof(*out));
    switch (which) {
    case SIM_NFC_NTAG215:
        *out = (mc_nfc_tag_t){.tech = MC_NFC_TECH_A, .family = MC_NFC_FAMILY_ULTRALIGHT, .uid_len = 7,
                              .sak = 0x00, .atqa = 0x0044, .block_size = 4, .blocks = 135, .user_bytes = 504};
        memcpy(out->uid, s_ntag_uid, 7);
        strcpy(out->name, "NTAG215");
        break;
    case SIM_NFC_CLASSIC_1K:
        *out = (mc_nfc_tag_t){.tech = MC_NFC_TECH_A, .family = MC_NFC_FAMILY_CLASSIC, .uid_len = 4, .sak = 0x08,
                              .atqa = 0x0004, .block_size = 16, .blocks = 64, .user_bytes = 752};
        memcpy(out->uid, s_classic_uid, 4);
        strcpy(out->name, "MIFARE Classic 1K");
        break;
    case SIM_NFC_ICODE_SLIX:
        *out = (mc_nfc_tag_t){.tech = MC_NFC_TECH_V, .family = MC_NFC_FAMILY_VICINITY, .uid_len = 8,
                              .block_size = 4, .blocks = 28, .user_bytes = 108};
        memcpy(out->uid, s_slix_uid, 8);
        strcpy(out->name, "ICODE SLIX");
        break;
    default:
        break;
    }
}

static mc_err_t n_detect(void *ctx, uint32_t timeout_ms, mc_nfc_tag_t *out)
{
    (void)ctx;
    int64_t end = now_ms() + timeout_ms;
    for (;;) {
        int p = sim_nfc_placed();
        if (p != SIM_NFC_NONE) {
            fill_tag(p, out);
            mc_lock(&s_lock);
            s_selected = p;
            mc_unlock(&s_lock);
            return MC_OK;
        }
        if (now_ms() >= end) {
            return MC_ERR_NOT_FOUND;
        }
        usleep(20000);
    }
}

/* The selected tag, if it is still in the field; its NDEF area. */
static int present(uint8_t **area, size_t *area_len)
{
    mc_lock(&s_lock);
    int sel = s_selected == s_placed ? s_selected : SIM_NFC_NONE;
    mc_unlock(&s_lock);
    if (area) {
        *area = sel == SIM_NFC_NTAG215 ? s_ntag + 16 : sel == SIM_NFC_ICODE_SLIX ? s_slix + 4 : NULL;
        *area_len = sel == SIM_NFC_NTAG215 ? 496 : sel == SIM_NFC_ICODE_SLIX ? SLIX_BYTES - 4 : 0;
    }
    return sel;
}

static mc_err_t n_ndef_read(void *ctx, uint8_t *buf, size_t size, size_t *len)
{
    (void)ctx;
    uint8_t *area;
    size_t area_len;
    int sel = present(&area, &area_len);
    if (sel == SIM_NFC_NONE) {
        return MC_ERR_IO;
    }
    if (!area) {
        return MC_ERR_NOT_SUPPORTED; /* Classic: no NDEF in the simulation */
    }
    size_t off = 0, n = 0;
    mc_lock(&s_lock);
    mc_err_t err = mc_ndef_tlv_find(area, area_len, &off, &n);
    if (err == MC_OK && n == 0) {
        err = MC_ERR_NOT_FOUND; /* empty message */
    }
    if (err == MC_OK) {
        *len = n;
        if (n > size) {
            err = MC_ERR_BUF_TOO_SMALL;
        } else {
            memcpy(buf, area + off, n);
        }
    }
    mc_unlock(&s_lock);
    return err;
}

static mc_err_t n_ndef_write(void *ctx, const uint8_t *msg, size_t len)
{
    (void)ctx;
    uint8_t *area;
    size_t area_len;
    int sel = present(&area, &area_len);
    if (sel == SIM_NFC_NONE) {
        return MC_ERR_IO;
    }
    if (!area) {
        return MC_ERR_NOT_SUPPORTED;
    }
    uint8_t tmp[512];
    size_t n = 0;
    mc_err_t err = mc_ndef_tlv_wrap(msg, len, tmp, area_len < sizeof(tmp) ? area_len : sizeof(tmp), &n);
    if (err != MC_OK) {
        return err;
    }
    mc_lock(&s_lock);
    memset(area, 0, area_len);
    memcpy(area, tmp, n);
    mc_unlock(&s_lock);
    return MC_OK;
}

/* Classic: the key must match the sector's trailer. */
static bool classic_auth(uint16_t block, const mc_nfc_key_t *key)
{
    const uint8_t *t = s_classic + ((block / 4) * 4 + 3) * 16;
    return memcmp(key->bytes, key->key_b ? t + 10 : t, 6) == 0;
}

/* One block of the selected tag: read into @p out or write @p in; under s_lock. */
static mc_err_t block_io(int sel, uint16_t block, const mc_nfc_key_t *key, uint8_t *out, const uint8_t *in)
{
    uint8_t *mem = sel == SIM_NFC_NTAG215 ? s_ntag : sel == SIM_NFC_ICODE_SLIX ? s_slix : s_classic;
    size_t bs = sel == SIM_NFC_CLASSIC_1K ? 16 : 4;
    switch (sel) {
    case SIM_NFC_NTAG215:
    case SIM_NFC_ICODE_SLIX:
        break;
    case SIM_NFC_CLASSIC_1K:
        if (!classic_auth(block, key)) {
            return MC_ERR_DENIED;
        }
        break;
    default:
        return MC_ERR_IO;
    }
    if (in) {
        memcpy(mem + block * bs, in, bs);
        return MC_OK;
    }
    memcpy(out, mem + block * bs, bs);
    if (sel == SIM_NFC_CLASSIC_1K && block % 4 == 3) {
        memset(out, 0, 6); /* key A never reads back */
    }
    return MC_OK;
}

static mc_err_t n_block_read(void *ctx, uint16_t block, const mc_nfc_key_t *key, uint8_t *out)
{
    (void)ctx;
    int sel = present(NULL, NULL);
    mc_lock(&s_lock);
    mc_err_t err = block_io(sel, block, key, out, NULL);
    mc_unlock(&s_lock);
    return err;
}

static mc_err_t n_block_write(void *ctx, uint16_t block, const mc_nfc_key_t *key, const uint8_t *data)
{
    (void)ctx;
    int sel = present(NULL, NULL);
    mc_lock(&s_lock);
    mc_err_t err = block_io(sel, block, key, NULL, data);
    mc_unlock(&s_lock);
    return err;
}

static mc_err_t n_emulate_start(void *ctx, const uint8_t uid[7], uint8_t *mem, size_t size)
{
    (void)ctx;
    (void)uid;
    if (size < NTAG_BYTES) {
        return MC_ERR_INVALID_ARG;
    }
    mc_lock(&s_lock);
    s_emu_mem = mem;
    s_emu_taps = 0;
    mc_unlock(&s_lock);
    return MC_OK;
}

static int n_emulate_run(void *ctx, uint32_t ms)
{
    (void)ctx;
    usleep(ms * 1000);
    mc_lock(&s_lock);
    int taps = s_emu_taps;
    s_emu_taps = 0;
    mc_unlock(&s_lock);
    return taps ? MC_NFC_EMU_ACTIVE : MC_NFC_EMU_WAITING;
}

static void n_emulate_stop(void *ctx)
{
    (void)ctx;
    mc_lock(&s_lock);
    s_emu_mem = NULL;
    mc_unlock(&s_lock);
}

int sim_nfc_phone_read(uint8_t *buf, size_t size)
{
    mc_lock(&s_lock);
    int n = -1;
    if (s_emu_mem) {
        size_t off = 0, len = 0;
        if (mc_ndef_tlv_find(s_emu_mem + 16, 496, &off, &len) == MC_OK && len <= size) {
            memcpy(buf, s_emu_mem + 16 + off, len);
            n = (int)len;
            s_emu_taps++;
        }
    }
    mc_unlock(&s_lock);
    return n;
}

int sim_nfc_tag_ndef(int which, uint8_t *buf, size_t size)
{
    const uint8_t *area = which == SIM_NFC_NTAG215 ? s_ntag + 16 : which == SIM_NFC_ICODE_SLIX ? s_slix + 4 : NULL;
    size_t area_len = which == SIM_NFC_NTAG215 ? 496 : SLIX_BYTES - 4;
    size_t off = 0, len = 0;
    mc_lock(&s_lock);
    bool ok = area && mc_ndef_tlv_find(area, area_len, &off, &len) == MC_OK && len <= size;
    if (ok) {
        memcpy(buf, area + off, len);
    }
    mc_unlock(&s_lock);
    return ok ? (int)len : -1;
}

void sim_nfc_backend(mc_nfc_backend_t *out)
{
    if (!s_ready) {
        make_tags();
        s_ready = true;
    }
    *out = (mc_nfc_backend_t){
        .detect = n_detect,
        .ndef_read = n_ndef_read,
        .ndef_write = n_ndef_write,
        .block_read = n_block_read,
        .block_write = n_block_write,
        .emulate_start = n_emulate_start,
        .emulate_run = n_emulate_run,
        .emulate_stop = n_emulate_stop,
    };
}
