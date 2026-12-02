/* Gate ABI 0.8 imports: all link, pointers outside memory are refused, and
 * without capabilities the gate denies. Returns 0 or the failed check. */
#include "imports.h"

IMPORT(mc_frontlight_set) int32_t mc_frontlight_set(int32_t on, int32_t level);
IMPORT(mc_frontlight_get) int32_t mc_frontlight_get(int32_t *out2);
IMPORT(mc_sysinfo) int32_t mc_sysinfo(void *out);
IMPORT(mc_display_full_refresh) int32_t mc_display_full_refresh(void);
IMPORT(mc_power_info) int32_t mc_power_info(void *out);
IMPORT(mc_alarm_get) int32_t mc_alarm_get(int32_t index, void *out);
IMPORT(mc_alarm_set) int32_t mc_alarm_set(int32_t index, const void *in);
IMPORT(mc_timer_start) int32_t mc_timer_start(uint32_t seconds);
IMPORT(mc_timer_stop) int32_t mc_timer_stop(void);
IMPORT(mc_timer_left) int32_t mc_timer_left(void);
IMPORT(mc_mesh_info) int32_t mc_mesh_info(void *out);
IMPORT(mc_mesh_contact) int32_t mc_mesh_contact(uint32_t index, void *out);
IMPORT(mc_mesh_message) int32_t mc_mesh_message(uint32_t index, void *out);
IMPORT(mc_mesh_channel) int32_t mc_mesh_channel(uint32_t slot, void *out);
IMPORT(mc_mesh_send) int32_t mc_mesh_send(const uint8_t *key, const char *text);
IMPORT(mc_mesh_send_channel) int32_t mc_mesh_send_channel(uint32_t slot, const char *text);
IMPORT(mc_mesh_advert) int32_t mc_mesh_advert(void);
IMPORT(mc_mesh_set_name) int32_t mc_mesh_set_name(const char *name);
IMPORT(mc_mesh_contact_remove) int32_t mc_mesh_contact_remove(const uint8_t *key);
IMPORT(mc_mesh_channel_add) int32_t mc_mesh_channel_add(const char *name, const char *psk, uint32_t *slot);
IMPORT(mc_mesh_channel_remove) int32_t mc_mesh_channel_remove(uint32_t slot);
IMPORT(mc_radio_get) int32_t mc_radio_get(void *out);
/* gate ABI 0.12 */
IMPORT(mc_asset_read) int32_t mc_asset_read(const char *name, uint32_t offset, void *buf, uint32_t size);
IMPORT(mc_asset_size) int32_t mc_asset_size(const char *name);
IMPORT(mc_canvas_show) int32_t mc_canvas_show(int32_t on);
IMPORT(mc_canvas_draw) int32_t mc_canvas_draw(int32_t x, int32_t y, int32_t w, int32_t h, const void *px, uint32_t len);
IMPORT(mc_canvas_fill) int32_t mc_canvas_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t level);
IMPORT(mc_canvas_flush) int32_t mc_canvas_flush(void);
/* gate ABI 0.14 */
IMPORT(mc_lang_get) int32_t mc_lang_get(char *buf, uint32_t size);
IMPORT(mc_text) int32_t mc_text(const char *key, char *buf, uint32_t size);
/* gate ABI 0.19 */
IMPORT(mc_nfc_status) int32_t mc_nfc_status(void *out);
IMPORT(mc_nfc_scan) int32_t mc_nfc_scan(uint32_t timeout_ms, void *out);
IMPORT(mc_nfc_ndef_read) int32_t mc_nfc_ndef_read(void *buf, uint32_t size);
IMPORT(mc_nfc_ndef_write) int32_t mc_nfc_ndef_write(const void *msg, uint32_t len);
IMPORT(mc_nfc_block_read) int32_t mc_nfc_block_read(uint32_t block, const void *key, void *buf, uint32_t size);
IMPORT(mc_nfc_block_write) int32_t mc_nfc_block_write(uint32_t block, const void *key, const void *data, uint32_t len);
IMPORT(mc_nfc_emulate) int32_t mc_nfc_emulate(const void *ndef, uint32_t len);
IMPORT(mc_nfc_emulate_stop) int32_t mc_nfc_emulate_stop(void);

#define BAD ((void *)0x20000) /* past the 64 KiB memory */
#define INVALID (-1)
#define DENIED (-4)
#define NOT_SUPPORTED (-7)

static uint8_t buf[256];
static const uint8_t key[6] = {1, 2, 3, 4, 5, 6};

APP_MAIN
{
    /* bad pointers first: refused before anything else */
    if (mc_frontlight_get(BAD) != INVALID) return 1;
    if (mc_sysinfo(BAD) != INVALID) return 2;
    if (mc_power_info(BAD) != INVALID) return 3;
    if (mc_alarm_get(0, BAD) != INVALID) return 4;
    if (mc_alarm_set(0, BAD) != INVALID) return 5;
    if (mc_mesh_info(BAD) != INVALID) return 6;
    if (mc_mesh_contact(0, BAD) != INVALID) return 7;
    if (mc_mesh_message(0, BAD) != INVALID) return 8;
    if (mc_mesh_channel(0, BAD) != INVALID) return 9;
    if (mc_mesh_send(BAD, "x") != INVALID) return 10;
    if (mc_mesh_contact_remove(BAD) != INVALID) return 11;
    if (mc_mesh_channel_add("#a", "", BAD) != INVALID) return 12;
    if (mc_radio_get(BAD) != INVALID) return 13;
    if (mc_nfc_status(BAD) != INVALID) return 15;
    if (mc_nfc_scan(10, BAD) != INVALID) return 16;
    if (mc_nfc_block_read(4, BAD, buf, 16) != INVALID) return 17;
    /* a struct that ends past the memory */
    if (mc_mesh_message(0, (void *)(0x10000 - 100)) != INVALID) return 14;

    /* no capabilities in the manifest */
    if (mc_frontlight_set(1, 50) != DENIED) return 20;
    if (mc_frontlight_get((int32_t *)buf) != DENIED) return 21;
    if (mc_sysinfo(buf) != DENIED) return 22;
    if (mc_display_full_refresh() != DENIED) return 23;
    if (mc_alarm_get(0, buf) != DENIED) return 24;
    buf[0] = 2; buf[1] = 255; /* arbitrary untrusted bool representations */
    if (mc_alarm_set(0, buf) != DENIED) return 25;
    if (mc_timer_start(60) != DENIED) return 26;
    if (mc_timer_stop() != DENIED) return 27;
    if (mc_timer_left() != DENIED) return 28;
    if (mc_mesh_info(buf) != DENIED) return 29;
    if (mc_mesh_contact(0, buf) != DENIED) return 30;
    if (mc_mesh_message(0, buf) != DENIED) return 31;
    if (mc_mesh_channel(0, buf) != DENIED) return 32;
    if (mc_mesh_send(key, "x") != DENIED) return 33;
    if (mc_mesh_send_channel(0, "x") != DENIED) return 34;
    if (mc_mesh_advert() != DENIED) return 35;
    if (mc_mesh_set_name("x") != DENIED) return 36;
    if (mc_mesh_contact_remove(key) != DENIED) return 37;
    if (mc_mesh_channel_add("#a", "", 0) != DENIED) return 38;
    if (mc_mesh_channel_remove(1) != DENIED) return 39;
    if (mc_canvas_show(1) != DENIED) return 50;
    if (mc_canvas_draw(0, 0, 4, 1, buf, 1) != DENIED) return 51;
    if (mc_canvas_fill(0, 0, 1, 1, 0) != DENIED) return 52;
    if (mc_canvas_flush() != DENIED) return 53;
    if (mc_nfc_status(buf) != DENIED) return 60;
    if (mc_nfc_scan(10, buf) != DENIED) return 61;
    if (mc_nfc_ndef_read(buf, sizeof(buf)) != DENIED) return 62;
    buf[0] = 0xD0; buf[1] = 0; buf[2] = 0; /* an empty record */
    if (mc_nfc_ndef_write(buf, 3) != DENIED) return 63;
    if (mc_nfc_block_read(4, 0, buf, 16) != DENIED) return 64;
    if (mc_nfc_block_write(4, key, buf, 4) != DENIED) return 65;
    if (mc_nfc_emulate(buf, 3) != DENIED) return 66;
    if (mc_nfc_emulate_stop() != DENIED) return 67;
    /* files of the package need no capability; a test module has none */
    if (mc_asset_size("a.bin") != -6) return 54; /* MC_ERR_NOT_FOUND */
    if (mc_asset_read("a.bin", 0, buf, 16) != -6) return 55;

    /* languages: free; a module without strings.txt gets its key back */
    int32_t n = mc_lang_get((char *)buf, sizeof(buf));
    if (!(n == 2 || n == NOT_SUPPORTED)) return 56;
    if (mc_text("app.title", (char *)buf, sizeof(buf)) != -6) return 57;
    if (buf[0] != 'a' || buf[8] != 'e' || buf[9] != 0) return 58;
    mc_text("app.title", (char *)buf, 4);
    if (buf[2] != 'p' || buf[3] != 0) return 59;

    /* free to read (the test OS may not provide them) */
    int32_t r = mc_power_info(buf);
    if (r != 0 && r != NOT_SUPPORTED) return 40;
    r = mc_radio_get(buf);
    if (r != 0 && r != NOT_SUPPORTED) return 41;
    return 0;
}
