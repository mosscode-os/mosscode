#include <stdlib.h>
#include <unistd.h>

#include "mc_crypto.h"
#include "mc_fs.h"
#include "mc_net.h"
#include "mc_pkg.h"
#include "mc_settings.h"
#include "mc_spore.h"
#include "mc_kbd.h"
#include "mc_lang.h"
#include "mc_test.h"
#include "test_pkg_util.h"

extern char g_test_sd_root[64];

/* Fake hooks: remember what the package manager registers. */
static struct {
    char ids[8][MC_APP_ID_MAX];
    size_t count;
    mc_pkg_load_t load;
    uint32_t size[8];
    char running[MC_APP_ID_MAX]; /* remove() refuses this one */
    const mc_app_manifest_t *manifests[8];
} s_reg;

/* The manifests the package manager handed over must still be intact. */
static void check_manifests(void)
{
    for (size_t i = 0; i < s_reg.count; i++) {
        CHECK_STR(s_reg.manifests[i]->id, s_reg.ids[i]);
        CHECK(s_reg.manifests[i]->name && s_reg.manifests[i]->name[0]);
    }
}

static mc_err_t hook_add(const mc_app_manifest_t *m, uint32_t size, mc_pkg_load_t load)
{
    if (s_reg.count >= 8) {
        return MC_ERR_FULL;
    }
    s_reg.manifests[s_reg.count] = m; /* must stay valid while registered */
    snprintf(s_reg.ids[s_reg.count], MC_APP_ID_MAX, "%s", m->id);
    s_reg.size[s_reg.count++] = size;
    s_reg.load = load;
    return MC_OK;
}

static mc_err_t hook_remove(const char *id)
{
    if (strcmp(id, s_reg.running) == 0) {
        return MC_ERR_INVALID_STATE;
    }
    for (size_t i = 0; i < s_reg.count; i++) {
        if (strcmp(s_reg.ids[i], id) == 0) {
            s_reg.count--;
            memmove(&s_reg.ids[i], &s_reg.ids[i + 1], (s_reg.count - i) * MC_APP_ID_MAX);
            memmove(&s_reg.size[i], &s_reg.size[i + 1], (s_reg.count - i) * sizeof(uint32_t));
            memmove(&s_reg.manifests[i], &s_reg.manifests[i + 1], (s_reg.count - i) * sizeof(s_reg.manifests[0]));
            return MC_OK;
        }
    }
    return MC_OK;
}

static bool registered(const char *id)
{
    for (size_t i = 0; i < s_reg.count; i++) {
        if (strcmp(s_reg.ids[i], id) == 0) {
            return true;
        }
    }
    return false;
}

static uint32_t reg_size(const char *id)
{
    for (size_t i = 0; i < s_reg.count; i++) {
        if (strcmp(s_reg.ids[i], id) == 0) {
            return s_reg.size[i];
        }
    }
    return 0;
}

static const uint8_t WASM[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 0x42};

/* Files in assets/ of a package, and of an unpacked app in developer mode. */
static void check_assets(const uint8_t sk[64])
{
    static uint8_t pkg[4096];
    const char *json = "{\"id\":\"de.test.assets\",\"name\":\"Dateien\",\"version\":\"1.0.0\",\"os_min\":\"0.12\","
                       "\"psram_kib\":80}";
    const char *data = "0123456789abcdef";
    mc_spore_file_t files[] = {{"app.json", json, strlen(json)},
                               {"app.wasm", WASM, sizeof(WASM)},
                               {"assets/data.bin", data, 16},
                               {"assets/empty.txt", "", 0}};
    size_t len = 0;
    CHECK_EQ(mc_spore_build(files, 4, pkg, sizeof(pkg), &len), MC_OK);
    CHECK_EQ(mc_fs_mkdir("/sd/apps/de.test.assets"), MC_OK);
    CHECK_EQ(test_pkg_write_signed("/sd/apps/de.test.assets", pkg, len, sk), MC_OK);
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK(registered("de.test.assets"));

    uint32_t size = 0;
    char buf[32];
    size_t got = 0;
    CHECK_EQ(mc_pkg_asset_size("de.test.assets", "data.bin", &size), MC_OK);
    CHECK_EQ(size, 16);
    CHECK_EQ(mc_pkg_asset_read("de.test.assets", "data.bin", 4, buf, 8, &got), MC_OK);
    CHECK_EQ(got, 8);
    CHECK(memcmp(buf, "456789ab", 8) == 0);
    CHECK_EQ(mc_pkg_asset_read("de.test.assets", "data.bin", 10, buf, sizeof(buf), &got), MC_OK);
    CHECK_EQ(got, 6); /* up to the end of the file, not into the next entry */
    CHECK(memcmp(buf, "abcdef", 6) == 0);
    CHECK_EQ(mc_pkg_asset_read("de.test.assets", "data.bin", 16, buf, sizeof(buf), &got), MC_OK);
    CHECK_EQ(got, 0);
    CHECK_EQ(mc_pkg_asset_size("de.test.assets", "empty.txt", &size), MC_OK);
    CHECK_EQ(size, 0);
    CHECK_EQ(mc_pkg_asset_size("de.test.assets", "app.json", &size), MC_ERR_NOT_FOUND); /* only assets/ */
    CHECK_EQ(mc_pkg_asset_size("de.test.assets", "missing", &size), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_asset_size("de.test.assets", "../app.json", &size), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_pkg_asset_size("de.test.assets", ".hidden", &size), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_pkg_asset_size("de.test.assets", "", &size), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_pkg_asset_size("de.test.none", "data.bin", &size), MC_ERR_NOT_FOUND);

    /* unpacked: the folder assets/ next to app.json */
    const char *loose = "{\"id\":\"de.test.loose\",\"name\":\"Lose\",\"version\":\"0.0.1\",\"os_min\":\"0.1\","
                        "\"psram_kib\":80,\"entry\":\"main.wasm\"}";
    CHECK_EQ(mc_fs_write_file("/sd/apps/de.test.loose/app.json", loose, strlen(loose)), MC_OK);
    CHECK_EQ(mc_fs_mkdir("/sd/apps/de.test.loose/assets"), MC_OK);
    CHECK_EQ(mc_fs_write_file("/sd/apps/de.test.loose/assets/font.bin", "xyz", 3), MC_OK);
    CHECK_EQ(mc_pkg_set_dev_mode(true), MC_OK);
    CHECK(registered("de.test.loose"));
    CHECK_EQ(mc_pkg_asset_size("de.test.loose", "font.bin", &size), MC_OK);
    CHECK_EQ(size, 3);
    CHECK_EQ(mc_pkg_asset_read("de.test.loose", "font.bin", 1, buf, sizeof(buf), &got), MC_OK);
    CHECK_EQ(got, 2);
    CHECK(memcmp(buf, "yz", 2) == 0);
    CHECK_EQ(mc_pkg_asset_size("de.test.loose", "app.json", &size), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_set_dev_mode(false), MC_OK);
    CHECK_EQ(mc_pkg_asset_size("de.test.loose", "font.bin", &size), MC_ERR_NOT_FOUND); /* not loaded any more */

    CHECK_EQ(mc_fs_remove_tree("/sd/apps/de.test.assets"), MC_OK); /* the store test counts the apps */
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK(!registered("de.test.assets"));
}

/* Texts of an app (assets/strings.txt, names in app.json) and a language pack. */
static void check_langs(const uint8_t sk[64])
{
    static uint8_t pkg[4096];
    size_t len = 0;
    char buf[32];
    const char *json = "{\"id\":\"de.test.texts\",\"name\":\"Zähler\",\"version\":\"1.0.0\",\"os_min\":\"0.14\","
                       "\"psram_kib\":80,\"description\":\"Zählt.\","
                       "\"i18n\":{\"en\":{\"name\":\"Counter\",\"description\":\"Counts.\"},"
                       "\"fr\":{\"name\":\"Compteur\"}}}";
    const char *strings = "[de]\ntitle=Zähler\ncount={1} Klicks\nonly_de=Nur hier\n"
                          "[en]\ntitle=Counter\ncount={1} clicks\n";
    mc_spore_file_t files[] = {{"app.json", json, strlen(json)},
                               {"app.wasm", WASM, sizeof(WASM)},
                               {"assets/strings.txt", strings, strlen(strings)}};
    CHECK_EQ(mc_spore_build(files, 3, pkg, sizeof(pkg), &len), MC_OK);
    CHECK_EQ(mc_fs_mkdir("/sd/apps/de.test.texts"), MC_OK);
    CHECK_EQ(test_pkg_write_signed("/sd/apps/de.test.texts", pkg, len, sk), MC_OK);

    /* a language pack: not an app, handed to mc_lang */
    const char *pl_json = "{\"id\":\"de.test.lang-pl\",\"type\":\"lang\",\"lang\":\"pl\",\"lang_name\":\"Polski\","
                          "\"name\":\"Polski\",\"version\":\"1.0.0\",\"os_min\":\"0.14\",\"keyboard\":\"pl\"}";
    const char *pl_strings = "[de.test.texts]\ntitle=Licznik\n[os.test]\ngreeting=Cześć\n";
    mc_spore_file_t pl_files[] = {{"app.json", pl_json, strlen(pl_json)},
                                  {"assets/strings.txt", pl_strings, strlen(pl_strings)},
                                  {"assets/font-20.bin", "FONT", 4}};
    CHECK_EQ(mc_spore_build(pl_files, 3, pkg, sizeof(pkg), &len), MC_OK);
    CHECK_EQ(mc_fs_mkdir("/sd/apps/de.test.lang-pl"), MC_OK);
    CHECK_EQ(test_pkg_write_signed("/sd/apps/de.test.lang-pl", pkg, len, sk), MC_OK);
    /* the same with a capability: refused */
    const char *bad_json = "{\"id\":\"de.test.lang-cs\",\"type\":\"lang\",\"lang\":\"cs\",\"lang_name\":\"Čeština\","
                           "\"name\":\"Čeština\",\"version\":\"1.0.0\",\"os_min\":\"0.14\",\"caps\":[\"SD\"]}";
    pl_files[0] = (mc_spore_file_t){"app.json", bad_json, strlen(bad_json)};
    CHECK_EQ(mc_spore_build(pl_files, 3, pkg, sizeof(pkg), &len), MC_OK);
    CHECK_EQ(mc_fs_mkdir("/sd/apps/de.test.lang-cs"), MC_OK);
    CHECK_EQ(test_pkg_write_signed("/sd/apps/de.test.lang-cs", pkg, len, sk), MC_OK);

    /* a keyboard pack: handed to mc_kbd */
    const char *kb_json = "{\"id\":\"de.test.kbd-pl\",\"type\":\"keyboard\",\"layout\":\"pl\","
                          "\"layout_name\":\"Polski\",\"name\":\"Polnisch\",\"version\":\"1.0.0\",\"os_min\":\"0.15\"}";
    const char *kb_layout = "extra=ąę\n[lower]\nq w e {extra} {bksp} {enter}\n[extra]\ną ę ł {abc}\n";
    mc_spore_file_t kb_files[] = {{"app.json", kb_json, strlen(kb_json)},
                                  {"assets/layout.txt", kb_layout, strlen(kb_layout)}};
    CHECK_EQ(mc_spore_build(kb_files, 2, pkg, sizeof(pkg), &len), MC_OK);
    CHECK_EQ(mc_fs_mkdir("/sd/apps/de.test.kbd-pl"), MC_OK);
    CHECK_EQ(test_pkg_write_signed("/sd/apps/de.test.kbd-pl", pkg, len, sk), MC_OK);

    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK(!registered("de.test.kbd-pl"));
    CHECK_EQ(mc_kbd_count(), 3);
    mc_kbd_info_t ki;
    CHECK_EQ(mc_kbd_info(2, &ki), MC_OK);
    CHECK_STR(ki.code, "pl");
    CHECK_STR(ki.name, "Polski");
    mc_lang_info_t li;
    CHECK_EQ(mc_lang_info(2, &li), MC_OK);
    CHECK_STR(li.keyboard, "pl"); /* the language pack suggests it */
    CHECK_EQ(mc_kbd_select("pl"), MC_OK);
    CHECK_STR(mc_kbd_layout()->extra_label, "ąę"); /* read through the package */
    CHECK_STR(mc_kbd_layout()->layer[MC_KBD_EXTRA].row[0].keys[2].text, "ł");
    CHECK(registered("de.test.texts"));
    CHECK(!registered("de.test.lang-pl"));
    mc_pkg_info_t info;
    CHECK_EQ(mc_pkg_find("de.test.lang-pl", &info), MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.lang-cs", &info), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_lang_count(), 3);
    CHECK_EQ(mc_pkg_find("de.test.texts", &info), MC_OK);
    CHECK_STR(info.name, "Zähler");

    CHECK_EQ(mc_pkg_app_text("de.test.texts", "title", buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "Zähler");
    CHECK_EQ(mc_pkg_app_text("de.test.texts", "count", buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "{1} Klicks");
    CHECK_EQ(mc_pkg_app_text("de.test.texts", "none", buf, sizeof(buf)), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_app_text("de.test.none", "title", buf, sizeof(buf)), MC_ERR_NOT_FOUND);

    CHECK_EQ(mc_lang_set("en"), MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.texts", &info), MC_OK);
    CHECK_STR(info.name, "Counter"); /* names follow the language without a scan */
    CHECK_EQ(mc_pkg_app_text("de.test.texts", "title", buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "Counter");
    CHECK_EQ(mc_pkg_app_text("de.test.texts", "only_de", buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "Nur hier"); /* English, then German */

    CHECK_EQ(mc_lang_set("pl"), MC_OK);
    CHECK_EQ(mc_pkg_app_text("de.test.texts", "title", buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "Licznik"); /* from the pack */
    CHECK_EQ(mc_pkg_app_text("de.test.texts", "count", buf, sizeof(buf)), MC_OK);
    CHECK_STR(buf, "{1} clicks"); /* not in the pack: the app's English */
    void *font = NULL;
    size_t font_len = 0;
    CHECK_EQ(mc_lang_file_load("font-20.bin", 1024, &font, &font_len), MC_OK);
    CHECK(font_len == 4 && memcmp(font, "FONT", 4) == 0);
    mc_lang_file_free(font);
    CHECK_EQ(mc_pkg_scan(), MC_OK); /* a rescan keeps the pack */
    char code[MC_LANG_CODE_MAX];
    mc_lang_code(code);
    CHECK_STR(code, "pl");
    CHECK_EQ(mc_pkg_find("de.test.texts", &info), MC_OK);
    CHECK_STR(info.name, "Counter"); /* no Polish name: English */

    /* the packs go: English and German QWERTZ until they are back */
    CHECK_EQ(mc_fs_remove_tree("/sd/apps/de.test.kbd-pl"), MC_OK);
    CHECK_EQ(mc_fs_remove_tree("/sd/apps/de.test.lang-pl"), MC_OK);
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    mc_lang_code(code);
    CHECK_STR(code, "en");
    CHECK_EQ(mc_lang_count(), 2);
    CHECK_EQ(mc_kbd_count(), 2);
    char kcode[MC_KBD_CODE_MAX];
    mc_kbd_current(kcode);
    CHECK_STR(kcode, "de-qwertz");
    CHECK_EQ(mc_kbd_select("de-qwertz"), MC_OK);
    CHECK_EQ(mc_kbd_active_count(), 1);

    CHECK_EQ(mc_lang_set("de"), MC_OK);
    CHECK_EQ(mc_fs_remove_tree("/sd/apps/de.test.texts"), MC_OK);
    CHECK_EQ(mc_fs_remove_tree("/sd/apps/de.test.lang-cs"), MC_OK);
    CHECK_EQ(mc_pkg_scan(), MC_OK);
}

void test_pkg(void)
{
    uint8_t sk[64], pk[32], other_sk[64], other_pk[32];
    test_pkg_keys(1, sk, pk);
    test_pkg_keys(2, other_sk, other_pk);

    /* installed apps */
    CHECK_EQ(test_pkg_install_dir("de.test.signed", "1.0.0", "0.1", WASM, sizeof(WASM), sk), MC_OK);
    CHECK_EQ(test_pkg_install_dir("de.test.newer", "1.0.0", "0.99", WASM, sizeof(WASM), sk), MC_OK);
    CHECK_EQ(test_pkg_install_dir("de.test.unsigned", "1.0.0", "0.1", WASM, sizeof(WASM), NULL), MC_OK);
    CHECK_EQ(test_pkg_install_dir("de.test.otherkey", "1.0.0", "0.1", WASM, sizeof(WASM), other_sk), MC_OK);
    /* package in a directory of another name */
    CHECK_EQ(test_pkg_install_dir("de.test.mismatch", "1.0.0", "0.1", WASM, sizeof(WASM), sk), MC_OK);
    CHECK_EQ(mc_fs_rename("/sd/apps/de.test.mismatch", "/sd/apps/de.test.renamed"), MC_OK);
    /* unpacked app for the developer mode */
    CHECK_EQ(mc_fs_mkdir("/sd/apps/de.test.loose"), MC_OK);
    const char *loose = "{\"id\":\"de.test.loose\",\"name\":\"Lose\",\"version\":\"0.0.1\",\"os_min\":\"0.1\","
                        "\"psram_kib\":80,\"entry\":\"main.wasm\"}";
    CHECK_EQ(mc_fs_write_file("/sd/apps/de.test.loose/app.json", loose, strlen(loose)), MC_OK);
    CHECK_EQ(mc_fs_write_file("/sd/apps/de.test.loose/main.wasm", WASM, sizeof(WASM)), MC_OK);
    /* a broken package with a valid signature over its bytes */
    CHECK_EQ(mc_fs_mkdir("/sd/apps/de.test.broken"), MC_OK);
    CHECK_EQ(test_pkg_write_signed("/sd/apps/de.test.broken", "not a zip", 9, sk), MC_OK);

    CHECK_EQ(mc_pkg_scan(), MC_ERR_INVALID_STATE); /* before init */
    const uint8_t (*keys)[32] = (const uint8_t (*)[32])&pk;
    mc_pkg_config_t cfg = {.keys = keys, .key_count = 1, .hooks = {hook_add, hook_remove}};
    CHECK_EQ(mc_pkg_init(&cfg), MC_OK);
    CHECK_EQ(mc_pkg_init(&cfg), MC_ERR_INVALID_STATE);
    CHECK(!mc_pkg_dev_mode());
    CHECK_EQ(mc_pkg_scan(), MC_OK);

    CHECK_EQ(mc_pkg_count(), 2); /* signed + newer */
    check_manifests();
    CHECK_EQ(s_reg.count, 1);
    CHECK(registered("de.test.signed"));
    CHECK_EQ(reg_size("de.test.signed"), sizeof(WASM));
    mc_pkg_info_t info;
    CHECK_EQ(mc_pkg_info(0, &info), MC_OK);
    CHECK_STR(info.id, "de.test.newer"); /* id order */
    CHECK_EQ(info.state, MC_PKG_NEEDS_UPDATE);
    CHECK_EQ(mc_pkg_info(1, &info), MC_OK);
    CHECK_STR(info.id, "de.test.signed");
    CHECK_EQ(info.state, MC_PKG_READY);
    CHECK(info.verified);
    CHECK_EQ(info.caps, MC_CAP_NOTIFY);
    CHECK_EQ(mc_pkg_info(2, &info), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_find("de.test.unsigned", &info), MC_ERR_NOT_FOUND);

    /* the module is read from the card when the app starts */
    uint8_t buf[sizeof(WASM)];
    CHECK(s_reg.load != NULL);
    CHECK_EQ(s_reg.load("de.test.signed", buf, sizeof(buf)), MC_OK);
    CHECK(memcmp(buf, WASM, sizeof(WASM)) == 0);
    CHECK_EQ(s_reg.load("de.test.signed", buf, sizeof(buf) - 1), MC_ERR_NOT_FOUND);
    CHECK_EQ(s_reg.load("de.test.none", buf, sizeof(buf)), MC_ERR_NOT_FOUND);
    /* swapped on the card after the check (same size): refused */
    uint8_t evil[sizeof(WASM)];
    memcpy(evil, WASM, sizeof(WASM));
    evil[8] = 0x43;
    CHECK_EQ(test_pkg_install_dir("de.test.signed", "1.0.0", "0.1", evil, sizeof(evil), other_sk), MC_OK);
    CHECK_EQ(s_reg.load("de.test.signed", buf, sizeof(buf)), MC_ERR_DENIED);
    /* and the next scan drops it (signature of an unknown key) */
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK(!registered("de.test.signed"));
    CHECK_EQ(test_pkg_install_dir("de.test.signed", "1.0.0", "0.1", WASM, sizeof(WASM), sk), MC_OK);

    /* developer mode loads unsigned and unpacked apps */
    CHECK_EQ(mc_pkg_set_dev_mode(true), MC_OK);
    CHECK(mc_pkg_dev_mode());
    CHECK(registered("de.test.signed"));
    CHECK(registered("de.test.unsigned"));
    CHECK(registered("de.test.otherkey"));
    CHECK(registered("de.test.loose"));
    check_manifests();
    CHECK(!registered("de.test.renamed")); /* id must match the directory */
    CHECK(!registered("de.test.newer"));
    CHECK_EQ(mc_pkg_find("de.test.loose", &info), MC_OK);
    CHECK(!info.verified);
    CHECK_EQ(s_reg.load("de.test.loose", buf, sizeof(buf)), MC_OK);
    CHECK(memcmp(buf, WASM, sizeof(WASM)) == 0);

    /* a running app stays while the mode is switched off */
    snprintf(s_reg.running, sizeof(s_reg.running), "de.test.loose");
    CHECK_EQ(mc_pkg_set_dev_mode(false), MC_OK);
    CHECK(registered("de.test.signed"));
    CHECK(!registered("de.test.unsigned"));
    CHECK(registered("de.test.loose"));
    s_reg.running[0] = '\0';
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK(!registered("de.test.loose"));
    CHECK_EQ(s_reg.count, 1);

    /* without the card only running apps stay */
    mc_fs_unmount("sd");
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK_EQ(s_reg.count, 0);
    CHECK_EQ(mc_pkg_count(), 0);
    CHECK_EQ(mc_fs_mount("sd", g_test_sd_root), MC_OK);
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK_EQ(s_reg.count, 1);

    check_assets(sk);
    check_langs(sk);
}

/* Last test using the card: remove the directory. */
void test_fs_cleanup(void)
{
    CHECK_EQ(mc_fs_remove_tree("/sd/apps"), MC_OK);
    CHECK_EQ(mc_fs_remove_tree("/sd/store"), MC_OK);
    CHECK_EQ(mc_fs_remove_tree("/sd/data"), MC_OK);
    mc_fs_unmount("sd");
    CHECK_EQ(rmdir(g_test_sd_root), 0);
}

/* ---- store ------------------------------------------------------------- */

typedef struct {
    const char *id, *version, *os_min, *caps; /* caps as JSON list body */
    const char *file;                         /* package file in /sd/store */
    const uint8_t *sha;                       /* NULL: hash of the file */
} cat_app_t;

static size_t write_store_pkg(const char *id, const char *version, const char *file, uint8_t sha[32])
{
    static uint8_t pkg[4096];
    size_t len = 0;
    char path[MC_FS_PATH_MAX];
    CHECK_EQ(test_pkg_build(id, version, "0.1", WASM, sizeof(WASM), pkg, sizeof(pkg), &len), MC_OK);
    snprintf(path, sizeof(path), "/sd/store/%s", file);
    CHECK_EQ(mc_fs_write_file(path, pkg, len), MC_OK);
    mc_sha256(pkg, len, sha);
    return len;
}

static char s_url_base[200] = "https://example.org/x";

static void write_catalog(int64_t ts, const uint8_t sk[64], const cat_app_t *apps, size_t n, const uint8_t (*shas)[32])
{
    static char json[8192];
    int o = snprintf(json, sizeof(json), "{\"catalog\":\"test\",\"timestamp\":%lld,\"apps\":[", (long long)ts);
    for (size_t i = 0; i < n; i++) {
        char sha[65], sig[129];
        uint8_t s[64];
        mc_hex_encode(shas[i], 32, sha);
        mc_ed25519_sign(s, sk, shas[i], 32);
        mc_hex_encode(s, 64, sig);
        o += snprintf(json + o, sizeof(json) - (size_t)o,
                      "%s{\"id\":\"%s\",\"name\":\"N\",\"version\":\"%s\",\"os_min\":\"%s\",\"caps\":[%s],"
                      "\"size_kib\":1,\"url\":\"%s/%s\",\"sha256\":\"%s\",\"sig\":\"%s\"}",
                      i ? "," : "", apps[i].id, apps[i].version, apps[i].os_min, apps[i].caps, s_url_base, apps[i].file,
                      sha, sig);
    }
    o += snprintf(json + o, sizeof(json) - (size_t)o, "]}");
    CHECK_EQ(mc_fs_write_file("/sd/store/index.json", json, (size_t)o), MC_OK);
    char hex[129];
    uint8_t hash[32], s[64];
    mc_sha256(json, (size_t)o, hash);
    mc_ed25519_sign(s, sk, hash, 32);
    mc_hex_encode(s, 64, hex);
    CHECK_EQ(mc_fs_write_file("/sd/store/index.json.sig", hex, 128), MC_OK);
}

static mc_store_entry_t entry_of(const char *id)
{
    mc_store_entry_t e;
    memset(&e, 0, sizeof(e));
    for (uint32_t i = 0; mc_pkg_store_entry(i, &e) == MC_OK; i++) {
        if (strcmp(e.id, id) == 0) {
            return e;
        }
    }
    memset(&e, 0, sizeof(e));
    return e;
}

/* Runs after test_pkg (package manager with key 1, de.test.signed 1.0.0 installed). */
void test_store(void)
{
    uint8_t sk[64], pk[32], other_sk[64], other_pk[32];
    test_pkg_keys(1, sk, pk);
    test_pkg_keys(2, other_sk, other_pk);
    mc_store_info_t info;
    CHECK_EQ(mc_pkg_store_load(&info), MC_ERR_NOT_FOUND); /* no catalog */
    CHECK_EQ(mc_fs_mkdir("/sd/store"), MC_OK);

    uint8_t shas[6][32];
    write_store_pkg("de.store.a", "1.0.0", "a.spore", shas[0]);
    write_store_pkg("de.store.b", "1.0.0", "b.spore", shas[1]);
    shas[1][0] ^= 1; /* catalog hash does not match the file */
    write_store_pkg("de.store.c", "1.0.0", "c.spore", shas[2]);
    memset(shas[3], 7, 32);
    memset(shas[4], 7, 32);
    write_store_pkg("de.test.signed", "2.0.0", "signed2.spore", shas[5]);
    const cat_app_t apps[] = {
        {"de.store.a", "1.0.0", "0.1", "\"NOTIFY\"", "a.spore", NULL},
        {"de.store.b", "1.0.0", "0.1", "\"NOTIFY\"", "b.spore", NULL},
        {"de.store.c", "1.0.0", "0.1", "\"NOTIFY\",\"NET\"", "c.spore", NULL}, /* package asks for less */
        {"de.store.new", "1.0.0", "0.99", "", "new.spore", NULL},
        {"de.store.missing", "1.0.0", "0.1", "", "missing.spore", NULL},
        {"de.test.signed", "2.0.0", "0.1", "\"NOTIFY\"", "signed2.spore", NULL},
    };

    /* signed by an unknown key */
    write_catalog(1000, other_sk, apps, 6, shas);
    CHECK_EQ(mc_pkg_store_load(&info), MC_ERR_DENIED);

    write_catalog(1000, sk, apps, 6, shas);
    CHECK_EQ(mc_pkg_store_load(&info), MC_OK);
    CHECK_STR(info.name, "test");
    CHECK_EQ(info.count, 6);
    mc_store_entry_t e = entry_of("de.store.a");
    CHECK_EQ(e.state, MC_STORE_AVAILABLE);
    CHECK_EQ(e.caps, MC_CAP_NOTIFY);
    CHECK_EQ(e.new_caps, MC_CAP_NOTIFY);
    e = entry_of("de.test.signed");
    CHECK_EQ(e.state, MC_STORE_UPDATE);
    CHECK_STR(e.installed, "1.0.0");
    CHECK_EQ(e.new_caps, 0);
    CHECK_EQ(entry_of("de.store.new").state, MC_STORE_NEEDS_OS);
    CHECK_EQ(mc_pkg_store_entry(6, &e), MC_ERR_NOT_FOUND);

    /* install */
    CHECK_EQ(mc_pkg_store_install("de.store.a"), MC_OK);
    CHECK(registered("de.store.a"));
    CHECK_EQ(entry_of("de.store.a").state, MC_STORE_INSTALLED);
    mc_pkg_info_t pi;
    CHECK_EQ(mc_pkg_find("de.store.a", &pi), MC_OK);
    CHECK(pi.verified);
    CHECK(!pi.has_prev);
    CHECK_EQ(mc_pkg_store_install("de.store.a"), MC_ERR_INVALID_STATE); /* nothing newer */
    CHECK_EQ(mc_pkg_scan(), MC_OK);                                     /* survives a boot */
    CHECK(registered("de.store.a"));

    /* refused: wrong hash, app.json differs, too new, file missing, unknown, system id */
    mc_fs_stat_t st;
    CHECK_EQ(mc_pkg_store_install("de.store.b"), MC_ERR_DENIED);
    CHECK_EQ(mc_fs_stat("/sd/apps/de.store.b", &st), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_store_install("de.store.c"), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_fs_stat("/sd/apps/de.store.c", &st), MC_ERR_NOT_FOUND);
    CHECK(!registered("de.store.c"));
    CHECK_EQ(mc_pkg_store_install("de.store.new"), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(mc_pkg_store_install("de.store.missing"), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_store_install("de.store.none"), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_store_install("os.mosscode.settings"), MC_ERR_INVALID_ARG);

    /* update: not while it runs; afterwards the old version is kept */
    snprintf(s_reg.running, sizeof(s_reg.running), "de.test.signed");
    CHECK_EQ(mc_pkg_store_install("de.test.signed"), MC_ERR_INVALID_STATE);
    s_reg.running[0] = '\0';
    CHECK_EQ(mc_pkg_store_install("de.test.signed"), MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.signed", &pi), MC_OK);
    CHECK_STR(pi.version, "2.0.0");
    CHECK(pi.has_prev);
    CHECK(registered("de.test.signed"));
    CHECK_EQ(entry_of("de.test.signed").state, MC_STORE_INSTALLED);
    check_manifests();

    /* Simulate power loss after the new package was installed but before its
     * signature was installed: scan restores the complete previous pair. */
    CHECK_EQ(mc_fs_write_file("/sd/apps/de.test.signed/.update", "P", 1), MC_OK);
    CHECK_EQ(mc_fs_write_file("/sd/apps/de.test.signed/app.sig", "broken", 6), MC_OK);
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.signed", &pi), MC_OK);
    CHECK_STR(pi.version, "1.0.0");
    CHECK(pi.verified);
    CHECK_EQ(mc_fs_stat("/sd/apps/de.test.signed/.update", &st), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_store_install("de.test.signed"), MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.signed", &pi), MC_OK);
    CHECK_STR(pi.version, "2.0.0");

    /* A malformed recovery marker must not allow an incomplete app to load. */
    CHECK_EQ(mc_fs_write_file("/sd/apps/de.test.signed/.update", "?", 1), MC_OK);
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.signed", &pi), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_remove("/sd/apps/de.test.signed/.update"), MC_OK);
    CHECK_EQ(mc_pkg_scan(), MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.signed", &pi), MC_OK);

    /* rollback: the previous version comes back, checked; it can be undone */
    CHECK(entry_of("de.test.signed").has_prev);
    CHECK_EQ(mc_pkg_store_rollback("de.store.a"), MC_ERR_INVALID_STATE); /* never updated */
    CHECK_EQ(mc_pkg_store_rollback("de.store.none"), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_store_rollback("os.mosscode.settings"), MC_ERR_INVALID_ARG);
    snprintf(s_reg.running, sizeof(s_reg.running), "de.test.signed");
    CHECK_EQ(mc_pkg_store_rollback("de.test.signed"), MC_ERR_INVALID_STATE);
    s_reg.running[0] = '\0';
    CHECK_EQ(mc_pkg_store_rollback("de.test.signed"), MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.signed", &pi), MC_OK);
    CHECK_STR(pi.version, "1.0.0");
    CHECK(pi.verified);
    CHECK(pi.has_prev);
    CHECK(registered("de.test.signed"));
    CHECK_EQ(entry_of("de.test.signed").state, MC_STORE_UPDATE);
    CHECK_EQ(mc_fs_stat("/sd/apps/de.test.signed/new.spore", &st), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_store_rollback("de.test.signed"), MC_OK); /* and back */
    CHECK_EQ(mc_pkg_find("de.test.signed", &pi), MC_OK);
    CHECK_STR(pi.version, "2.0.0");
    CHECK(pi.verified);
    /* a broken previous package changes nothing */
    CHECK_EQ(mc_fs_write_file("/sd/apps/de.test.signed/.prev/app.spore", "kaputt", 6), MC_OK);
    CHECK(mc_pkg_store_rollback("de.test.signed") != MC_OK);
    CHECK_EQ(mc_pkg_find("de.test.signed", &pi), MC_OK);
    CHECK_STR(pi.version, "2.0.0");
    CHECK(registered("de.test.signed"));
    check_manifests();

    /* installed list, in id order */
    CHECK_EQ(mc_pkg_store_installed(0, &e), MC_OK);
    CHECK_STR(e.id, "de.store.a");
    CHECK_EQ(mc_pkg_store_installed(1, &e), MC_OK);
    CHECK_STR(e.id, "de.test.newer"); /* not in the catalog, needs a newer OS */
    CHECK_EQ(e.state, MC_STORE_NEEDS_OS);
    CHECK_EQ(mc_pkg_store_installed(2, &e), MC_OK);
    CHECK_STR(e.id, "de.test.signed");
    CHECK_EQ(mc_pkg_store_installed(3, &e), MC_ERR_NOT_FOUND);

    /* remove with its data */
    CHECK_EQ(mc_fs_mkdir("/sd/data/de.store.a"), MC_OK);
    CHECK_EQ(mc_fs_write_file("/sd/data/de.store.a/x", "1", 1), MC_OK);
    int v = 1;
    CHECK_EQ(mc_settings_set("de.store.a", "k", &v, sizeof(v)), MC_OK);
    CHECK_EQ(mc_pkg_store_remove("de.store.a", false), MC_OK);
    CHECK(!registered("de.store.a"));
    CHECK_EQ(mc_fs_stat("/sd/apps/de.store.a", &st), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_stat("/sd/data/de.store.a", &st), MC_ERR_NOT_FOUND);
    size_t len = sizeof(v);
    CHECK_EQ(mc_settings_get("de.store.a", "k", &v, &len), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_store_remove("de.store.a", false), MC_ERR_NOT_FOUND);
    CHECK_EQ(entry_of("de.store.a").state, MC_STORE_AVAILABLE);

    /* an older catalog is refused */
    write_catalog(999, sk, apps, 6, shas);
    CHECK_EQ(mc_pkg_store_load(&info), MC_ERR_DENIED);
    write_catalog(1001, sk, apps, 6, shas);
    CHECK_EQ(mc_pkg_store_load(&info), MC_OK);

    /* A broken persisted watermark must not silently disable rollback checks. */
    char bad_timestamp[16] = {0};
    CHECK_EQ(mc_settings_set("os.pkg", "catalog_ts", bad_timestamp, sizeof(bad_timestamp)), MC_OK);
    CHECK_EQ(mc_pkg_store_load(&info), MC_ERR_BUF_TOO_SMALL);
    int64_t timestamp = 1001;
    CHECK_EQ(mc_settings_set("os.pkg", "catalog_ts", &timestamp, sizeof(timestamp)), MC_OK);
    CHECK_EQ(mc_pkg_store_load(&info), MC_OK);

    /* gate ABI 0.23: catalog and package from the network (file:// stands in) */
    CHECK_EQ(mc_net_init(), MC_OK);
    char url[256];
    snprintf(s_url_base, sizeof(s_url_base), "file://%s/remote", g_test_sd_root);
    CHECK_EQ(mc_fs_mkdir("/sd/remote"), MC_OK);
    uint8_t dl_sha[1][32];
    write_store_pkg("de.store.dl", "1.0.0", "dl.spore", dl_sha[0]);
    CHECK_EQ(mc_fs_rename("/sd/store/dl.spore", "/sd/remote/dl.spore"), MC_OK); /* only on the "server" */
    const cat_app_t dl_apps[] = {{"de.store.dl", "1.0.0", "0.1", "\"NOTIFY\"", "dl.spore", NULL}};
    write_catalog(1002, sk, dl_apps, 1, (const uint8_t (*)[32])dl_sha);
    CHECK_EQ(mc_fs_rename("/sd/store/index.json", "/sd/remote/index.json"), MC_OK);
    CHECK_EQ(mc_fs_rename("/sd/store/index.json.sig", "/sd/remote/index.json.sig"), MC_OK);
    CHECK_EQ(mc_pkg_store_set_url(s_url_base), MC_OK);
    mc_pkg_store_url(url, sizeof(url));
    CHECK_STR(url, s_url_base);
    CHECK_EQ(mc_pkg_store_refresh(), MC_OK);
    CHECK_EQ(mc_pkg_store_load(&info), MC_OK);
    CHECK_EQ(info.count, 1);
    CHECK_EQ(mc_pkg_store_install("de.store.dl"), MC_OK); /* downloads the package first */
    CHECK(registered("de.store.dl"));
    CHECK_EQ(mc_fs_stat("/sd/store/dl.spore", &st), MC_OK);
    /* an older or foreign catalog from the network leaves the card's one */
    write_catalog(1001, sk, dl_apps, 1, (const uint8_t (*)[32])dl_sha);
    CHECK_EQ(mc_fs_remove("/sd/remote/index.json"), MC_OK);
    CHECK_EQ(mc_fs_remove("/sd/remote/index.json.sig"), MC_OK);
    CHECK_EQ(mc_fs_rename("/sd/store/index.json", "/sd/remote/index.json"), MC_OK);
    CHECK_EQ(mc_fs_rename("/sd/store/index.json.sig", "/sd/remote/index.json.sig"), MC_OK);
    CHECK_EQ(mc_pkg_store_refresh(), MC_ERR_DENIED);
    CHECK_EQ(mc_pkg_store_load(&info), MC_ERR_NOT_FOUND); /* none written on the card */
    CHECK_EQ(mc_pkg_store_set_url("file:///nowhere"), MC_OK);
    CHECK_EQ(mc_pkg_store_refresh(), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_pkg_store_set_url(NULL), MC_OK);
    mc_pkg_store_url(url, sizeof(url));
    CHECK_STR(url, MC_PKG_STORE_URL_DEFAULT);
    CHECK_EQ(mc_pkg_store_refresh(), MC_ERR_INVALID_STATE); /* offline */
    CHECK_EQ(mc_pkg_store_remove("de.store.dl", false), MC_OK);
    CHECK_EQ(mc_fs_remove_tree("/sd/remote"), MC_OK);
    snprintf(s_url_base, sizeof(s_url_base), "https://example.org/x");
}
