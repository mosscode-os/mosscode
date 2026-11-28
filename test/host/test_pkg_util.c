#include <stdio.h>
#include <string.h>

#include "mc_crypto.h"
#include "mc_fs.h"
#include "mc_spore.h"
#include "test_pkg_util.h"

void test_pkg_keys(int n, uint8_t sk[64], uint8_t pk[32])
{
    uint8_t seed[32];
    memset(seed, n, sizeof(seed));
    mc_ed25519_keypair(seed, sk, pk);
}

mc_err_t test_pkg_build(const char *id, const char *version, const char *os_min, const void *wasm, size_t wasm_len,
                        uint8_t *out, size_t cap, size_t *len)
{
    char json[512];
    snprintf(json, sizeof(json),
             "{\"id\":\"%s\",\"name\":\"Test %s\",\"version\":\"%s\",\"os_min\":\"%s\",\"caps\":[\"NOTIFY\"],"
             "\"psram_kib\":80,\"icon\":\"list\",\"description\":\"Eine Test-App.\"}",
             id, id, version, os_min);
    mc_spore_file_t files[] = {{"app.json", json, strlen(json)}, {"app.wasm", wasm, wasm_len}};
    return mc_spore_build(files, 2, out, cap, len);
}

void test_pkg_sign(const void *pkg, size_t len, const uint8_t sk[64], char hex[129])
{
    uint8_t hash[MC_SHA256_LEN], sig[MC_ED25519_SIG_LEN];
    mc_sha256(pkg, len, hash);
    mc_ed25519_sign(sig, sk, hash, sizeof(hash));
    mc_hex_encode(sig, sizeof(sig), hex);
}

mc_err_t test_pkg_write_signed(const char *dir, const void *pkg, size_t len, const uint8_t *sk)
{
    char path[MC_FS_PATH_MAX];
    snprintf(path, sizeof(path), "%s/app.spore", dir);
    mc_err_t err = mc_fs_write_file(path, pkg, len);
    snprintf(path, sizeof(path), "%s/app.sig", dir);
    if (err == MC_OK && sk) {
        char hex[129];
        test_pkg_sign(pkg, len, sk, hex);
        err = mc_fs_write_file(path, hex, 128);
    } else if (err == MC_OK) {
        mc_fs_remove_tree(path);
    }
    return err;
}

mc_err_t test_pkg_install_dir(const char *id, const char *version, const char *os_min, const void *wasm,
                              size_t wasm_len, const uint8_t *sk)
{
    static uint8_t pkg[4096];
    size_t len = 0;
    char dir[MC_FS_PATH_MAX];
    snprintf(dir, sizeof(dir), "/sd/apps/%s", id);
    mc_err_t err = mc_fs_mkdir(dir);
    if (err == MC_OK) {
        err = test_pkg_build(id, version, os_min, wasm, wasm_len, pkg, sizeof(pkg), &len);
    }
    if (err == MC_OK) {
        err = test_pkg_write_signed(dir, pkg, len, sk);
    }
    return err;
}
