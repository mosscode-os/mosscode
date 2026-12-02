#include <string.h>

#include "mc_gate_os.h"
#include "mc_ndef.h"
#include "mc_nfc.h"
#include "mc_tasks.h"
#include "mc_test.h"

/* ---- NDEF ------------------------------------------------------------------ */

void test_ndef(void)
{
    uint8_t msg[600];
    mc_ndef_writer_t w;
    mc_ndef_writer_init(&w, msg, sizeof(msg));
    CHECK_EQ(mc_ndef_add_text(&w, "de", "Hallo Moos"), MC_OK);
    CHECK_EQ(mc_ndef_add_uri(&w, "https://www.example.org/moos"), MC_OK);
    CHECK_EQ(mc_ndef_add_mime(&w, "text/vcard", "BEGIN:VCARD\r\nFN:Flechte\r\nEND:VCARD\r\n", 34), MC_OK);
    /* first record: MB, SR, well-known "T"; the last one ends the message */
    CHECK_EQ(msg[0], 0x91);
    CHECK_EQ(mc_ndef_count(msg, w.len), 3);

    size_t pos = 0;
    mc_ndef_record_t r;
    char lang[8], text[64];
    CHECK_EQ(mc_ndef_next(msg, w.len, &pos, &r), MC_OK);
    CHECK_EQ(mc_ndef_kind(&r), MC_NDEF_TEXT);
    CHECK_EQ(mc_ndef_text(&r, lang, sizeof(lang), text, sizeof(text)), MC_OK);
    CHECK_STR(lang, "de");
    CHECK_STR(text, "Hallo Moos");
    CHECK_EQ(mc_ndef_next(msg, w.len, &pos, &r), MC_OK);
    CHECK_EQ(mc_ndef_kind(&r), MC_NDEF_URI);
    CHECK_EQ(r.payload[0], 0x02); /* "https://www." as a code */
    CHECK_EQ(mc_ndef_uri(&r, text, sizeof(text)), MC_OK);
    CHECK_STR(text, "https://www.example.org/moos");
    CHECK_EQ(mc_ndef_next(msg, w.len, &pos, &r), MC_OK);
    CHECK_EQ(mc_ndef_kind(&r), MC_NDEF_VCARD);
    CHECK_EQ(r.payload_len, 34);
    CHECK_EQ(msg[w.last] & 0x40, 0x40); /* ME on the last record only */
    CHECK_EQ(mc_ndef_next(msg, w.len, &pos, &r), MC_ERR_NOT_FOUND);

    /* cut texts stay whole characters */
    char small[6];
    pos = 0;
    mc_ndef_writer_init(&w, msg, sizeof(msg));
    mc_ndef_add_text(&w, "de", "Grün");
    mc_ndef_next(msg, w.len, &pos, &r);
    CHECK_EQ(mc_ndef_text(&r, NULL, 0, small, 4), MC_ERR_BUF_TOO_SMALL);
    CHECK_STR(small, "Gr");

    /* a long payload uses the 4-byte length */
    static char big[300];
    memset(big, 'm', sizeof(big) - 1);
    mc_ndef_writer_init(&w, msg, sizeof(msg));
    CHECK_EQ(mc_ndef_add_text(&w, "en", big), MC_OK);
    CHECK_EQ(msg[0] & 0x10, 0);
    CHECK_EQ(mc_ndef_count(msg, w.len), 1);
    mc_ndef_writer_init(&w, msg, 100);
    CHECK_EQ(mc_ndef_add_text(&w, "en", big), MC_ERR_FULL);

    /* broken messages */
    const uint8_t cut[] = {0xD1, 0x01, 0x10, 'T', 0x02};
    CHECK_EQ(mc_ndef_count(cut, sizeof(cut)), MC_ERR_INVALID_ARG);
    const uint8_t chunk[] = {0xB1, 0x01, 0x01, 'T', 0x00};
    CHECK_EQ(mc_ndef_count(chunk, sizeof(chunk)), MC_ERR_NOT_SUPPORTED);
    const uint8_t utf16[] = {0xD1, 0x01, 0x05, 'T', 0x82, 'e', 'n', 'x', 0x00};
    pos = 0;
    CHECK_EQ(mc_ndef_next(utf16, sizeof(utf16), &pos, &r), MC_OK);
    CHECK_EQ(mc_ndef_text(&r, NULL, 0, text, sizeof(text)), MC_ERR_NOT_SUPPORTED);

    /* TLV: wrap and find, also after a lock control TLV and with a long length */
    uint8_t area[700];
    size_t n = 0, off = 0, len = 0;
    mc_ndef_writer_init(&w, msg, sizeof(msg));
    mc_ndef_add_uri(&w, "tel:+49301234");
    CHECK_EQ(mc_ndef_tlv_wrap(msg, w.len, area, sizeof(area), &n), MC_OK);
    CHECK_EQ(area[0], 0x03);
    CHECK_EQ(area[n - 1], 0xFE);
    CHECK_EQ(mc_ndef_tlv_find(area, n, &off, &len), MC_OK);
    CHECK_EQ(len, w.len);
    CHECK(memcmp(area + off, msg, len) == 0);
    uint8_t locked[16] = {0x01, 0x03, 0xA0, 0x10, 0x44, 0x00, 0x03, 0x00, 0xFE};
    CHECK_EQ(mc_ndef_tlv_find(locked, sizeof(locked), &off, &len), MC_OK);
    CHECK_EQ(off, 8); /* after the lock control TLV and a NULL TLV */
    CHECK_EQ(len, 0);
    const uint8_t blank[4] = {0x00, 0x00, 0xFE, 0x00};
    CHECK_EQ(mc_ndef_tlv_find(blank, sizeof(blank), &off, &len), MC_ERR_NOT_FOUND);
    static uint8_t longmsg[400];
    CHECK_EQ(mc_ndef_tlv_wrap(longmsg, sizeof(longmsg), area, sizeof(area), &n), MC_OK);
    CHECK_EQ(area[1], 0xFF);
    CHECK_EQ(n, 4 + sizeof(longmsg) + 1);
    CHECK_EQ(mc_ndef_tlv_find(area, n, &off, &len), MC_OK);
    CHECK_EQ(off, 4);
    CHECK_EQ(len, sizeof(longmsg));
    CHECK_EQ(mc_ndef_tlv_wrap(longmsg, sizeof(longmsg), area, 300, &n), MC_ERR_FULL);
}

/* ---- the service, on a fake reader ----------------------------------------- */

static bool s_present;
static int s_field_offs, s_emu_runs, s_emu_stops;
static uint8_t s_pages[135 * 4]; /* an NTAG215 */
static uint8_t s_last_emu_uid[7];

static mc_err_t f_detect(void *ctx, uint32_t timeout_ms, mc_nfc_tag_t *out)
{
    (void)ctx;
    (void)timeout_ms;
    if (!s_present) {
        return MC_ERR_NOT_FOUND;
    }
    *out = (mc_nfc_tag_t){.tech = MC_NFC_TECH_A, .family = MC_NFC_FAMILY_ULTRALIGHT, .uid_len = 7,
                          .block_size = 4, .blocks = 135, .user_bytes = 504};
    memcpy(out->name, "NTAG215 and a name too long for the field", MC_NFC_NAME_MAX); /* not terminated */
    return MC_OK;
}

static mc_err_t f_ndef_read(void *ctx, uint8_t *buf, size_t size, size_t *len)
{
    (void)ctx;
    size_t off, n;
    mc_err_t err = mc_ndef_tlv_find(s_pages + 16, 496, &off, &n);
    if (err != MC_OK) {
        return err;
    }
    *len = n;
    if (n > size) {
        return MC_ERR_BUF_TOO_SMALL;
    }
    memcpy(buf, s_pages + 16 + off, n);
    return MC_OK;
}

static mc_err_t f_ndef_write(void *ctx, const uint8_t *msg, size_t len)
{
    (void)ctx;
    size_t n;
    return s_present ? mc_ndef_tlv_wrap(msg, len, s_pages + 16, 496, &n) : MC_ERR_IO;
}

static mc_err_t f_block_read(void *ctx, uint16_t block, const mc_nfc_key_t *key, uint8_t *out)
{
    (void)ctx;
    CHECK(key != NULL);
    memcpy(out, s_pages + block * 4, 4);
    return MC_OK;
}

static mc_err_t f_block_write(void *ctx, uint16_t block, const mc_nfc_key_t *key, const uint8_t *data)
{
    (void)ctx;
    (void)key;
    memcpy(s_pages + block * 4, data, 4);
    return MC_OK;
}

static void f_field_off(void *ctx)
{
    (void)ctx;
    s_field_offs++;
}

static mc_err_t f_emulate_start(void *ctx, const uint8_t uid[7], uint8_t *mem, size_t size)
{
    (void)ctx;
    CHECK_EQ(size, MC_NFC_NTAG215_BYTES);
    CHECK_EQ(mem[12], 0xE1); /* capability container */
    memcpy(s_last_emu_uid, uid, 7);
    return MC_OK;
}

static int f_emulate_run(void *ctx, uint32_t ms)
{
    (void)ctx;
    mc_tasks_sleep_ms(ms < 5 ? ms : 5);
    return ++s_emu_runs % 4 == 0 ? MC_NFC_EMU_ACTIVE : MC_NFC_EMU_WAITING;
}

static void f_emulate_stop(void *ctx)
{
    (void)ctx;
    s_emu_stops++;
}

void test_nfc(void)
{
    /* the NTAG215 picture of the emulation */
    static const uint8_t uid[7] = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    uint8_t mem[MC_NFC_NTAG215_BYTES];
    const uint8_t msg[] = {0xD1, 0x01, 0x05, 'U', 0x04, 'm', 'o', 'o', 's'}; /* https://moos */
    CHECK_EQ(mc_nfc_ntag215_image(uid, msg, sizeof(msg), mem, sizeof(mem)), MC_OK);
    CHECK_EQ(mem[3], 0x88 ^ 0x04 ^ 0x11 ^ 0x22); /* BCC0 with cascade tag */
    CHECK_EQ(mem[8], 0x33 ^ 0x44 ^ 0x55 ^ 0x66);
    CHECK_EQ(mem[14], 0x3E);
    CHECK_EQ(mem[16], 0x03);
    CHECK_EQ(mem[17], sizeof(msg));
    CHECK_EQ(mem[18 + sizeof(msg)], 0xFE);
    CHECK_EQ(mem[131 * 4 + 3], 0xFF); /* AUTH0: no password */
    uint8_t too_big[MC_NFC_EMU_NDEF_MAX + 1] = {0};
    CHECK_EQ(mc_nfc_ntag215_image(uid, too_big, sizeof(too_big), mem, sizeof(mem)), MC_ERR_INVALID_ARG);

    /* protected blocks */
    mc_nfc_tag_t t = {.family = MC_NFC_FAMILY_ULTRALIGHT, .user_bytes = 504, .blocks = 135, .block_size = 4};
    CHECK(mc_nfc_block_protected(&t, 2));
    CHECK(!mc_nfc_block_protected(&t, 4));
    CHECK(!mc_nfc_block_protected(&t, 129));
    CHECK(mc_nfc_block_protected(&t, 130)); /* dynamic lock */
    t.family = MC_NFC_FAMILY_CLASSIC;
    CHECK(mc_nfc_block_protected(&t, 0));
    CHECK(!mc_nfc_block_protected(&t, 1));
    CHECK(mc_nfc_block_protected(&t, 7));
    CHECK(!mc_nfc_block_protected(&t, 128));
    CHECK(mc_nfc_block_protected(&t, 143)); /* 4K: trailer of a 16-block sector */
    t.family = MC_NFC_FAMILY_VICINITY;
    CHECK(!mc_nfc_block_protected(&t, 0));

    /* the service */
    mc_nfc_tag_t tag;
    CHECK(!mc_nfc_ready());
    CHECK_EQ(mc_nfc_scan("a", 10, &tag), MC_ERR_NOT_SUPPORTED);
    const mc_nfc_backend_t be = {
        .detect = f_detect,
        .ndef_read = f_ndef_read,
        .ndef_write = f_ndef_write,
        .block_read = f_block_read,
        .block_write = f_block_write,
        .field_off = f_field_off,
        .emulate_start = f_emulate_start,
        .emulate_run = f_emulate_run,
        .emulate_stop = f_emulate_stop,
    };
    CHECK_EQ(mc_nfc_init(&be), MC_OK);
    CHECK(mc_nfc_ready());
    CHECK_EQ(mc_nfc_init(&be), MC_ERR_INVALID_STATE);

    size_t len = 0;
    uint8_t buf[64];
    CHECK_EQ(mc_nfc_ndef_read("a", buf, sizeof(buf), &len), MC_ERR_INVALID_STATE); /* no tag yet */
    CHECK_EQ(mc_nfc_scan("a", 10, &tag), MC_ERR_NOT_FOUND);
    s_present = true;
    int offs = s_field_offs;
    CHECK_EQ(mc_nfc_scan("a", 10, &tag), MC_OK);
    CHECK(s_field_offs > offs); /* the field goes off after a call */
    CHECK_EQ(strlen(tag.name), MC_NFC_NAME_MAX - 1);
    CHECK_EQ(mc_nfc_ndef_read("a", buf, sizeof(buf), &len), MC_ERR_NOT_FOUND); /* blank tag */
    CHECK_EQ(mc_nfc_ndef_read("b", buf, sizeof(buf), &len), MC_ERR_INVALID_STATE); /* not b's tag */

    CHECK_EQ(mc_nfc_ndef_write("a", msg, sizeof(msg)), MC_OK);
    CHECK_EQ(mc_nfc_ndef_read("a", buf, sizeof(buf), &len), MC_OK);
    CHECK_EQ(len, sizeof(msg));
    CHECK_EQ(mc_nfc_ndef_read("a", buf, 4, &len), MC_ERR_BUF_TOO_SMALL);
    CHECK_EQ(len, sizeof(msg));
    const uint8_t junk[] = {0x00, 0x01, 0x02};
    CHECK_EQ(mc_nfc_ndef_write("a", junk, sizeof(junk)), MC_ERR_INVALID_ARG); /* not NDEF */
    static uint8_t huge[600];
    mc_ndef_writer_t w;
    mc_ndef_writer_init(&w, huge, sizeof(huge));
    static char long_text[560];
    memset(long_text, 'x', sizeof(long_text) - 1);
    mc_ndef_add_text(&w, "en", long_text);
    CHECK_EQ(mc_nfc_ndef_write("a", huge, w.len), MC_ERR_FULL); /* more than 504 bytes */

    uint8_t page[4] = {1, 2, 3, 4};
    size_t got = 0;
    CHECK_EQ(mc_nfc_block_write("a", 5, NULL, page, 4), MC_OK);
    CHECK_EQ(mc_nfc_block_read("a", 5, NULL, buf, sizeof(buf), &got), MC_OK);
    CHECK_EQ(got, 4);
    CHECK(memcmp(buf, page, 4) == 0);
    CHECK_EQ(mc_nfc_block_write("a", 2, NULL, page, 4), MC_ERR_INVALID_ARG);   /* lock bytes */
    CHECK_EQ(mc_nfc_block_write("a", 5, NULL, page, 3), MC_ERR_INVALID_ARG);   /* not a block */
    CHECK_EQ(mc_nfc_block_read("a", 135, NULL, buf, sizeof(buf), &got), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_nfc_block_read("a", 5, NULL, buf, 2, &got), MC_ERR_BUF_TOO_SMALL);

    /* emulation: one owner at a time, reading stops meanwhile */
    mc_nfc_emu_status_t st;
    CHECK_EQ(mc_nfc_emulate_start("a", junk, sizeof(junk)), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_nfc_emulate_start("a", msg, sizeof(msg)), MC_OK);
    CHECK_EQ(s_last_emu_uid[0], 0x04);
    CHECK_EQ(mc_nfc_emulate_start("b", msg, sizeof(msg)), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_nfc_scan("b", 10, &tag), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_nfc_ndef_read("a", buf, sizeof(buf), &len), MC_ERR_INVALID_STATE); /* the tag is gone */
    for (int i = 0; i < 200; i++) {
        mc_nfc_emulate_status(&st);
        if (st.reads >= 2) {
            break;
        }
        mc_tasks_sleep_ms(5);
    }
    CHECK(st.reads >= 2);
    CHECK_STR(st.owner, "a");
    CHECK_EQ(mc_nfc_emulate_start("a", msg, sizeof(msg)), MC_OK); /* new message, same owner */
    mc_nfc_emulate_status(&st);
    CHECK_EQ(st.reads, 0);
    int stops = s_emu_stops;
    CHECK_EQ(mc_nfc_emulate_stop("b"), MC_OK); /* not b's: stays */
    mc_nfc_emulate_status(&st);
    CHECK(st.state != MC_NFC_EMU_OFF);
    mc_nfc_release("a"); /* the app ended */
    mc_nfc_emulate_status(&st);
    CHECK_EQ(st.state, MC_NFC_EMU_OFF);
    CHECK_EQ(s_emu_stops, stops + 1);
    CHECK_EQ(mc_nfc_scan("b", 10, &tag), MC_OK);
    /* stop and start again right away: the task carries on or starts anew */
    CHECK_EQ(mc_nfc_emulate_start("b", msg, sizeof(msg)), MC_OK);
    CHECK_EQ(mc_nfc_emulate_stop(NULL), MC_OK);
    CHECK_EQ(mc_nfc_emulate_start("b", msg, sizeof(msg)), MC_OK);
    mc_tasks_sleep_ms(30);
    mc_nfc_emulate_status(&st);
    CHECK(st.state != MC_NFC_EMU_OFF);
    CHECK_EQ(mc_nfc_emulate_stop("b"), MC_OK);
    s_present = false;
}

/* The gate: NFC needs its capability (the test gate has no NFC service). */
void test_gate_nfc(void)
{
    static const mc_app_manifest_t with = {.id = "test.nfc", .name = "N", .caps = MC_CAP_NFC, .psram_kib = 1};
    static const mc_app_manifest_t without = {.id = "test.nonfc", .name = "O", .caps = 0, .psram_kib = 1};
    mc_app_t *app = NULL;
    mc_gate_nfc_tag_t tag;
    mc_gate_nfc_status_t st;
    CHECK_EQ(mc_gate_app_open(&without, &app), MC_OK);
    CHECK_EQ(mc_gate_nfc_scan(app, 10, &tag), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_nfc_status(app, &st), MC_ERR_DENIED);
    CHECK_EQ(mc_gate_app_denied(app), 2);
    mc_gate_app_close(app);
    CHECK_EQ(mc_gate_app_open(&with, &app), MC_OK);
    CHECK_EQ(mc_gate_nfc_status(app, &st), MC_OK);
    CHECK_EQ(st.ready, 0);
    CHECK_EQ(mc_gate_nfc_scan(app, 10, &tag), MC_ERR_NOT_SUPPORTED);
    const uint8_t msg[] = {0xD0, 0x00, 0x00};
    CHECK_EQ(mc_gate_nfc_ndef_write(app, msg, 0), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_gate_nfc_emulate(app, msg, MC_GATE_NFC_EMU_MAX + 1), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_gate_app_denied(app), 0);
    mc_gate_app_close(app);
    CHECK_EQ(sizeof(mc_gate_nfc_tag_t), 48);
    CHECK_EQ(sizeof(mc_gate_nfc_status_t), 8);
    CHECK_EQ(sizeof(mc_gate_nfc_key_t), 8);
}
