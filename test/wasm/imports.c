/* Gate ABI 0.8 .. 0.22 imports: all link, pointers outside memory are refused, and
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
IMPORT(mc_ui_set_image) int32_t mc_ui_set_image(int32_t id, int32_t w, int32_t h, const void *px, uint32_t len);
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
/* gate ABI 0.21: mesh details, tools and servers of 0.9 .. 0.11 */
IMPORT(mc_time_from_epoch) int32_t mc_time_from_epoch(uint32_t epoch, void *out);
IMPORT(mc_mesh_message_ex) int32_t mc_mesh_message_ex(uint32_t index, void *out);
IMPORT(mc_mesh_mark_read) int32_t mc_mesh_mark_read(uint32_t channel, const uint8_t *key);
IMPORT(mc_mesh_message_delete) int32_t mc_mesh_message_delete(uint32_t seq);
IMPORT(mc_mesh_chat_clear) int32_t mc_mesh_chat_clear(uint32_t channel, const uint8_t *key);
IMPORT(mc_mesh_resend) int32_t mc_mesh_resend(uint32_t seq);
IMPORT(mc_mesh_contact_info) int32_t mc_mesh_contact_info(const uint8_t *key, void *out);
IMPORT(mc_mesh_contact_set_flags) int32_t mc_mesh_contact_set_flags(const uint8_t *key, uint32_t flags);
IMPORT(mc_mesh_reset_path) int32_t mc_mesh_reset_path(const uint8_t *key);
IMPORT(mc_mesh_channel_rename) int32_t mc_mesh_channel_rename(uint32_t slot, const char *name);
IMPORT(mc_mesh_channel_prefs) int32_t mc_mesh_channel_prefs(uint32_t slot, void *out);
IMPORT(mc_mesh_channel_set_prefs) int32_t mc_mesh_channel_set_prefs(uint32_t slot, const void *prefs);
IMPORT(mc_mesh_block) int32_t mc_mesh_block(const char *name, int32_t blocked);
IMPORT(mc_mesh_blocked) int32_t mc_mesh_blocked(uint32_t index, char *name);
IMPORT(mc_mesh_prefs) int32_t mc_mesh_prefs(void *out);
IMPORT(mc_mesh_set_prefs) int32_t mc_mesh_set_prefs(const void *prefs);
IMPORT(mc_mesh_advert_local) int32_t mc_mesh_advert_local(void);
IMPORT(mc_mesh_self_pub) int32_t mc_mesh_self_pub(uint8_t *out);
IMPORT(mc_mesh_contact_add) int32_t mc_mesh_contact_add(const uint8_t *pub, const char *name, uint32_t type);
IMPORT(mc_mesh_set_path) int32_t mc_mesh_set_path(const uint8_t *key, const uint8_t *hashes, uint32_t n);
IMPORT(mc_mesh_ping) int32_t mc_mesh_ping(const uint8_t *key);
IMPORT(mc_mesh_trace) int32_t mc_mesh_trace(const uint8_t *key);
IMPORT(mc_mesh_probe) int32_t mc_mesh_probe(void *out);
IMPORT(mc_mesh_login) int32_t mc_mesh_login(const uint8_t *key, const char *password);
IMPORT(mc_mesh_logout) int32_t mc_mesh_logout(const uint8_t *key);
IMPORT(mc_mesh_session) int32_t mc_mesh_session(const uint8_t *key, void *out);
IMPORT(mc_mesh_request) int32_t mc_mesh_request(const uint8_t *key, uint32_t kind);
IMPORT(mc_mesh_remote) int32_t mc_mesh_remote(void *out);
IMPORT(mc_mesh_command) int32_t mc_mesh_command(const uint8_t *key, const char *text);
IMPORT(mc_mesh_export) int32_t mc_mesh_export(void);
IMPORT(mc_mesh_import) int32_t mc_mesh_import(void *out);
/* gate ABI 0.22: system settings, store, languages, time */
IMPORT(mc_time_set) int32_t mc_time_set(const void *dt);
IMPORT(mc_text_n) int32_t mc_text_n(const char *key, uint32_t n, char *buf, uint32_t size);
IMPORT(mc_power_set_idle) int32_t mc_power_set_idle(uint32_t seconds);
IMPORT(mc_power_sleep) int32_t mc_power_sleep(void);
IMPORT(mc_power_off) int32_t mc_power_off(void);
IMPORT(mc_radio_set) int32_t mc_radio_set(const void *cfg);
IMPORT(mc_devmode_get) int32_t mc_devmode_get(void);
IMPORT(mc_devmode_set) int32_t mc_devmode_set(int32_t on);
IMPORT(mc_store_load) int32_t mc_store_load(void *out);
IMPORT(mc_store_entry) int32_t mc_store_entry(uint32_t index, void *out);
IMPORT(mc_store_installed) int32_t mc_store_installed(uint32_t index, void *out);
IMPORT(mc_store_install) int32_t mc_store_install(const char *id);
IMPORT(mc_store_remove) int32_t mc_store_remove(const char *id, int32_t keep_data);
IMPORT(mc_store_rollback) int32_t mc_store_rollback(const char *id);
IMPORT(mc_lang_info) int32_t mc_lang_info(uint32_t index, void *out);
IMPORT(mc_lang_set) int32_t mc_lang_set(const char *code);
IMPORT(mc_kbd_info) int32_t mc_kbd_info(uint32_t index, void *out);
IMPORT(mc_kbd_set_active) int32_t mc_kbd_set_active(const char *code, int32_t on);
IMPORT(mc_display_info) int32_t mc_display_info(void *out);
IMPORT(mc_display_set_mode) int32_t mc_display_set_mode(uint32_t mode);
IMPORT(mc_fs_usage) int32_t mc_fs_usage(void *out);
IMPORT(mc_display_set_crisp) int32_t mc_display_set_crisp(int32_t on);
/* gate ABI 0.23: network, OS updates, catalog download */
IMPORT(mc_net_info) int32_t mc_net_info(void *out);
IMPORT(mc_net_set_enabled) int32_t mc_net_set_enabled(int32_t on);
IMPORT(mc_net_scan) int32_t mc_net_scan(void *out, uint32_t max);
IMPORT(mc_net_connect) int32_t mc_net_connect(const char *ssid, const char *password);
IMPORT(mc_net_forget) int32_t mc_net_forget(void);
IMPORT(mc_net_get) int32_t mc_net_get(const char *url, void *buf, uint32_t size);
IMPORT(mc_ota_info) int32_t mc_ota_info(void *out);
IMPORT(mc_ota_check) int32_t mc_ota_check(void);
IMPORT(mc_ota_install) int32_t mc_ota_install(void);
IMPORT(mc_ota_restart) int32_t mc_ota_restart(void);
IMPORT(mc_store_refresh) int32_t mc_store_refresh(void);

#define BAD ((void *)0x20000) /* past the 64 KiB memory */
#define INVALID (-1)
#define DENIED (-4)
#define NOT_SUPPORTED (-7)

static uint8_t buf[1024]; /* holds the largest struct (mc_mesh_remote_t, 732 bytes) */
static const uint8_t key[6] = {1, 2, 3, 4, 5, 6};

APP_MAIN
{
    int32_t r0;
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
    if (mc_time_from_epoch(0, BAD) != INVALID) return 70;
    if (mc_mesh_message_ex(0, BAD) != INVALID) return 71;
    if (mc_mesh_mark_read(0xFF, BAD) != INVALID) return 72;
    if (mc_mesh_chat_clear(0xFF, BAD) != INVALID) return 73;
    if (mc_mesh_contact_info(BAD, buf) != INVALID) return 74;
    if (mc_mesh_contact_info(key, BAD) != INVALID) return 75;
    if (mc_mesh_contact_set_flags(BAD, 1) != INVALID) return 76;
    if (mc_mesh_reset_path(BAD) != INVALID) return 77;
    if (mc_mesh_channel_prefs(0, BAD) != INVALID) return 78;
    if (mc_mesh_channel_set_prefs(0, BAD) != INVALID) return 79;
    if (mc_mesh_blocked(0, BAD) != INVALID) return 80;
    if (mc_mesh_prefs(BAD) != INVALID) return 81;
    if (mc_mesh_set_prefs(BAD) != INVALID) return 82;
    if (mc_mesh_self_pub(BAD) != INVALID) return 83;
    if (mc_mesh_contact_add(BAD, "x", 1) != INVALID) return 84;
    if (mc_mesh_set_path(BAD, buf, 1) != INVALID) return 85;
    if (mc_mesh_set_path(key, BAD, 1) != INVALID) return 86;
    if (mc_mesh_ping(BAD) != INVALID) return 87;
    if (mc_mesh_trace(BAD) != INVALID) return 88;
    if (mc_mesh_probe(BAD) != INVALID) return 89;
    if (mc_mesh_login(BAD, "") != INVALID) return 90;
    if (mc_mesh_logout(BAD) != INVALID) return 91;
    if (mc_mesh_session(BAD, buf) != INVALID) return 92;
    if (mc_mesh_session(key, BAD) != INVALID) return 93;
    if (mc_mesh_request(BAD, 2) != INVALID) return 94;
    if (mc_mesh_remote(BAD) != INVALID) return 95;
    if (mc_mesh_command(BAD, "x") != INVALID) return 96;
    if (mc_mesh_import(BAD) != INVALID) return 97;
    if (mc_time_set(BAD) != INVALID) return 140;
    if (mc_radio_set(BAD) != INVALID) return 141;
    if (mc_store_load(BAD) != INVALID) return 142;
    if (mc_store_entry(0, BAD) != INVALID) return 143;
    if (mc_store_installed(0, BAD) != INVALID) return 144;
    if (mc_lang_info(0, BAD) != INVALID) return 145;
    if (mc_kbd_info(0, BAD) != INVALID) return 146;
    if (mc_display_info(BAD) != INVALID) return 147;
    if (mc_fs_usage(BAD) != INVALID) return 149;
    if (mc_net_info(BAD) != INVALID) return 180;
    if (mc_net_scan(BAD, 4) != INVALID) return 181;
    if (mc_net_scan(buf, 0) != INVALID) return 182;
    if (mc_ota_info(BAD) != INVALID) return 183;
    if (mc_store_entry(0, (void *)(0x10000 - 400)) != INVALID) return 148; /* 412 bytes */
    /* a struct that ends past the memory */
    if (mc_mesh_message(0, (void *)(0x10000 - 100)) != INVALID) return 14;
    if (mc_mesh_remote((void *)(0x10000 - 700)) != INVALID) return 98;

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
    if (mc_mesh_message_ex(0, buf) != DENIED) return 100;
    if (mc_mesh_mark_read(0, 0) != DENIED) return 101; /* no key for a channel */
    if (mc_mesh_mark_read(0xFF, key) != DENIED) return 102;
    if (mc_mesh_message_delete(1) != DENIED) return 103;
    if (mc_mesh_chat_clear(0, 0) != DENIED) return 104;
    if (mc_mesh_resend(1) != DENIED) return 105;
    if (mc_mesh_contact_info(key, buf) != DENIED) return 106;
    if (mc_mesh_contact_set_flags(key, 1) != DENIED) return 107;
    if (mc_mesh_reset_path(key) != DENIED) return 108;
    if (mc_mesh_channel_rename(1, "x") != DENIED) return 109;
    if (mc_mesh_channel_prefs(0, buf) != DENIED) return 110;
    if (mc_mesh_channel_set_prefs(0, buf) != DENIED) return 111;
    if (mc_mesh_block("x", 1) != DENIED) return 112;
    if (mc_mesh_blocked(0, (char *)buf) != DENIED) return 113;
    if (mc_mesh_prefs(buf) != DENIED) return 114;
    buf[0] = 2; buf[1] = 255; /* arbitrary untrusted bool representations */
    if (mc_mesh_set_prefs(buf) != DENIED) return 115;
    if (mc_mesh_advert_local() != DENIED) return 116;
    if (mc_mesh_self_pub(buf) != DENIED) return 117;
    if (mc_mesh_contact_add(buf, "x", 1) != DENIED) return 118;
    if (mc_mesh_set_path(key, buf, 1) != DENIED) return 119;
    if (mc_mesh_set_path(key, 0, 0) != DENIED) return 120; /* no hashes: direct neighbour */
    if (mc_mesh_ping(key) != DENIED) return 121;
    if (mc_mesh_trace(key) != DENIED) return 122;
    if (mc_mesh_probe(buf) != DENIED) return 123;
    if (mc_mesh_login(key, "") != DENIED) return 124;
    if (mc_mesh_logout(key) != DENIED) return 125;
    if (mc_mesh_session(key, buf) != DENIED) return 126;
    if (mc_mesh_request(key, 2) != DENIED) return 127;
    if (mc_mesh_remote(buf) != DENIED) return 128;
    if (mc_mesh_command(key, "x") != DENIED) return 129;
    if (mc_mesh_export() != DENIED) return 130;
    if (mc_mesh_import(buf) != DENIED) return 131;
    /* gate ABI 0.22: SYSTEM and INSTALL */
    buf[0] = 0xEA; buf[1] = 0x07; buf[2] = 12; buf[3] = 24; buf[4] = 18; /* 2026-12-24 18:00 */
    if (mc_time_set(buf) != DENIED) return 150;
    if (mc_power_set_idle(60) != DENIED) return 151;
    if (mc_power_sleep() != DENIED) return 152;
    if (mc_power_off() != DENIED) return 153;
    if (mc_radio_set(buf) != DENIED) return 154;
    if (mc_devmode_get() != DENIED) return 155;
    if (mc_devmode_set(1) != DENIED) return 156;
    if (mc_store_load(buf) != DENIED) return 157;
    if (mc_store_entry(0, buf) != DENIED) return 158;
    if (mc_store_installed(0, buf) != DENIED) return 159;
    if (mc_store_install("org.example.x") != DENIED) return 160;
    if (mc_store_remove("org.example.x", 1) != DENIED) return 161;
    if (mc_store_rollback("org.example.x") != DENIED) return 162;
    if (mc_lang_set("en") != DENIED) return 163;
    if (mc_kbd_set_active("en-qwerty", 1) != DENIED) return 164;
    if (mc_display_set_mode(0) != DENIED) return 165;
    if (mc_fs_usage(buf) != DENIED) return 172;
    if (mc_display_set_crisp(1) != DENIED) return 173;
    /* gate ABI 0.23 */
    if (mc_net_set_enabled(1) != DENIED) return 184;
    if (mc_net_scan(buf, 4) != DENIED) return 185;
    if (mc_net_connect("Moos-WLAN", "moosmoos") != DENIED) return 186;
    if (mc_net_forget() != DENIED) return 187;
    if (mc_net_get("https://example.org/", buf, sizeof(buf)) != DENIED) return 188; /* needs NET */
    if (mc_ota_info(buf) != DENIED) return 189;
    if (mc_ota_check() != DENIED) return 190;
    if (mc_ota_install() != DENIED) return 191;
    if (mc_ota_restart() != DENIED) return 192;
    if (mc_store_refresh() != DENIED) return 193;
    r0 = mc_net_info(buf); /* free */
    if (r0 != 0 && r0 != NOT_SUPPORTED) return 194;
    /* free: languages, layouts and the display can be read */
    r0 = mc_lang_info(0, buf);
    if (r0 != 0 && r0 != NOT_SUPPORTED) return 166;
    if (r0 == 0 && (buf[0] != 'd' || buf[1] != 'e')) return 167;
    r0 = mc_kbd_info(0, buf);
    if (r0 != 0 && r0 != NOT_SUPPORTED) return 168;
    r0 = mc_display_info(buf);
    if (r0 != 0 && r0 != NOT_SUPPORTED) return 169;
    /* plural texts: without strings.txt the key with the form comes back */
    if (mc_text_n("hops", 1, (char *)buf, sizeof(buf)) != -6) return 170;
    if (buf[0] != 'h' || buf[4] != '.' || buf[5] != 'o' || buf[9] != 'r' || buf[10] != 0) return 171; /* hops.other */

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
    r = mc_time_from_epoch(1000000000, buf); /* 2001-09-09 in every time zone */
    if (r != 0 && r != NOT_SUPPORTED) return 42;
    if (r == 0 && (buf[0] | buf[1] << 8) != 2001) return 43;
    /* a picture: the size is checked first; this app has no page */
    if (mc_ui_set_image(1, 0, 1, buf, 1) != INVALID) return 44;
    if (mc_ui_set_image(1, 5, 1, buf, 1) != INVALID) return 45; /* a row of 5 pixels needs 2 bytes */
    r = mc_ui_set_image(1, 5, 1, buf, 2);
    if (r != NOT_SUPPORTED && r != -2) return 46;
    return 0;
}
