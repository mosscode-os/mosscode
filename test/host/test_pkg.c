#include <stdlib.h>
#include <unistd.h>

#include "mc_crypto.h"
#include "mc_fs.h"
#include "mc_pkg.h"
#include "mc_spore.h"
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
} s_reg;

static mc_err_t hook_add(const mc_app_manifest_t *m, uint32_t size, mc_pkg_load_t load)
{
    if (s_reg.count >= 8) {
        return MC_ERR_FULL;
    }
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
}

/* Last test using the card: remove the directory. */
void test_fs_cleanup(void)
{
    CHECK_EQ(mc_fs_remove_tree("/sd/apps"), MC_OK);
    CHECK_EQ(mc_fs_remove_tree("/sd/store"), MC_OK);
    mc_fs_unmount("sd");
    CHECK_EQ(rmdir(g_test_sd_root), 0);
}
