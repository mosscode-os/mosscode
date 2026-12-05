/* Network service (simulated WLAN, file:// downloads) and OS updates. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mc_crypto.h"
#include "mc_fs.h"
#include "mc_net.h"
#include "mc_ota.h"
#include "mc_test.h"

void mc_ota_host_set_target(const char *path);

static char s_dir[64];

static void write_native(const char *name, const void *data, size_t len)
{
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", s_dir, name);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        fwrite(data, 1, len, f);
        fclose(f);
    }
}

static void url_of(const char *name, char *out, size_t size)
{
    snprintf(out, size, "file://%s/%s", s_dir, name);
}

void test_net(void)
{
    snprintf(s_dir, sizeof(s_dir), "/tmp/mc_test_net_XXXXXX");
    CHECK(mkdtemp(s_dir) != NULL);
    char url[256];
    uint8_t buf[64];
    size_t len = 0;

    CHECK_EQ(mc_net_init(), MC_OK);
    mc_net_info_t info;
    CHECK_EQ(mc_net_info(&info), MC_OK);
    CHECK_EQ(info.state, MC_NET_OFF);
    CHECK(!mc_net_enabled());

    /* addresses: only http, https and (host) file; no spaces or control characters */
    CHECK_EQ(mc_net_get_buf("ftp://example.org/x", buf, sizeof(buf), &len), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_net_get_buf("https://example.org/a b", buf, sizeof(buf), &len), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_net_get_buf("https://example.org/a\r\nX: y", buf, sizeof(buf), &len), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_net_get_buf("https://example.org/", buf, sizeof(buf), &len), MC_ERR_INVALID_STATE); /* offline */

    /* local files work without a network (simulator, tests) */
    write_native("hello.txt", "Moos und Flechten", 17);
    url_of("hello.txt", url, sizeof(url));
    CHECK_EQ(mc_net_get_buf(url, buf, sizeof(buf), &len), MC_OK);
    CHECK(len == 17 && memcmp(buf, "Moos und Flechten", 17) == 0);
    CHECK_EQ(mc_net_get_buf(url, buf, 10, &len), MC_ERR_FULL);
    url_of("missing.txt", url, sizeof(url));
    CHECK_EQ(mc_net_get_buf(url, buf, sizeof(buf), &len), MC_ERR_NOT_FOUND);
    url_of("hello.txt", url, sizeof(url));
    CHECK_EQ(mc_net_get_file(url, "/sd/net-test.txt", 100), MC_OK);
    CHECK_EQ(mc_fs_read_file("/sd/net-test.txt", buf, sizeof(buf), &len), MC_OK);
    CHECK_EQ(len, 17);
    CHECK_EQ(mc_net_get_file(url, "/sd/net-test.txt", 5), MC_ERR_FULL);
    CHECK_EQ(mc_fs_read_file("/sd/net-test.txt", buf, sizeof(buf), &len), MC_OK);
    CHECK_EQ(len, 17); /* a failed download leaves the old file */
    CHECK_EQ(mc_fs_remove("/sd/net-test.txt"), MC_OK);

    /* WLAN (simulated): scan, wrong password, joined, stored, forgotten */
    mc_net_ap_t aps[MC_NET_SCAN_MAX];
    size_t n = 0;
    CHECK_EQ(mc_net_scan(aps, MC_NET_SCAN_MAX, &n), MC_OK);
    CHECK(mc_net_enabled()); /* a scan switches it on */
    CHECK_EQ(n, 3);
    CHECK_STR(aps[0].ssid, "Moos-WLAN");
    CHECK(aps[0].secure && aps[0].rssi > aps[1].rssi);
    CHECK_EQ(mc_net_connect("Moos-WLAN", "short"), MC_ERR_INVALID_ARG); /* WPA2: 8..63 */
    CHECK_EQ(mc_net_connect("", "moosmoos"), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_net_connect("Moos-WLAN", "falsches-pw"), MC_OK);
    CHECK_EQ(mc_net_info(&info), MC_OK);
    CHECK_EQ(info.state, MC_NET_FAILED);
    CHECK_EQ(mc_net_connect("Moos-WLAN", "moosmoos"), MC_OK);
    CHECK(mc_net_wait_connected(1000));
    CHECK_EQ(mc_net_info(&info), MC_OK);
    CHECK_STR(info.ssid, "Moos-WLAN");
    CHECK(info.ip[0] != '\0');
    CHECK_EQ(mc_net_set_enabled(false), MC_OK);
    CHECK_EQ(mc_net_info(&info), MC_OK);
    CHECK(info.state == MC_NET_OFF && info.ip[0] == '\0');
    CHECK_STR(info.ssid, "Moos-WLAN"); /* kept for the next time */
    CHECK_EQ(mc_net_set_enabled(true), MC_OK); /* joins it again */
    CHECK(mc_net_wait_connected(1000));
    CHECK_EQ(mc_net_forget(), MC_OK);
    CHECK_EQ(mc_net_info(&info), MC_OK);
    CHECK(info.ssid[0] == '\0' && info.state == MC_NET_IDLE);
    CHECK_EQ(mc_net_set_enabled(false), MC_OK);
}

/* Writes os.json for @p version and an image of @p size bytes, signed with @p sk. */
static void release(const uint8_t sk[64], const char *version, const uint8_t *image, size_t size, bool bad_hash)
{
    uint8_t h[32];
    char hex[65], json[512], sig_hex[130];
    mc_sha256(image, size, h);
    if (bad_hash) {
        h[0] ^= 1;
    }
    mc_hex_encode(h, 32, hex);
    write_native("mosscode.bin", image, size);
    int n = snprintf(json, sizeof(json),
                     "{\"version\": \"%s\", \"abi\": \"0.23\", \"file\": \"mosscode.bin\", \"size\": %u, "
                     "\"sha256\": \"%s\"}",
                     version, (unsigned)size, hex);
    write_native("os.json", json, (size_t)n);
    uint8_t jh[32], sig[64];
    mc_sha256(json, (size_t)n, jh);
    mc_ed25519_sign(sig, sk, jh, 32);
    mc_hex_encode(sig, 64, sig_hex);
    write_native("os.json.sig", sig_hex, 128);
}

void test_ota(void)
{
    uint8_t seed[32], sk[64], pk[32], other_sk[64], other_pk[32];
    mc_random(seed, sizeof(seed));
    mc_ed25519_keypair(seed, sk, pk);
    mc_random(seed, sizeof(seed));
    mc_ed25519_keypair(seed, other_sk, other_pk);
    const uint8_t (*keys)[32] = (const uint8_t (*)[32])pk;
    CHECK_EQ(mc_ota_init(keys, 1, "0.37.0"), MC_OK);
    mc_ota_info_t info;
    CHECK_EQ(mc_ota_info(&info), MC_OK);
    CHECK_STR(info.current, "0.37.0");
    CHECK_EQ(info.state, MC_OTA_IDLE);
    CHECK_EQ(mc_ota_install(), MC_ERR_INVALID_STATE); /* nothing checked yet */

    char url[256], target[160];
    url_of("os.json", url, sizeof(url));
    CHECK_EQ(mc_ota_set_url(url), MC_OK);
    char got[256];
    mc_ota_url(got, sizeof(got));
    CHECK_STR(got, url);
    snprintf(target, sizeof(target), "%s/slot.bin", s_dir);
    mc_ota_host_set_target(target);

    static uint8_t image[20000];
    mc_random(image, sizeof(image));
    /* the same version: nothing to do */
    release(sk, "0.37.0", image, sizeof(image), false);
    CHECK_EQ(mc_ota_check(), MC_OK);
    CHECK_EQ(mc_ota_info(&info), MC_OK);
    CHECK_EQ(info.state, MC_OTA_UP_TO_DATE);
    /* signed by an unknown key: refused */
    release(other_sk, "0.38.0", image, sizeof(image), false);
    CHECK_EQ(mc_ota_check(), MC_ERR_DENIED);
    CHECK_EQ(mc_ota_info(&info), MC_OK);
    CHECK_EQ(info.state, MC_OTA_FAILED);
    /* a hash that does not match the image: written, but never activated */
    release(sk, "0.38.0", image, sizeof(image), true);
    CHECK_EQ(mc_ota_check(), MC_OK);
    CHECK_EQ(mc_ota_info(&info), MC_OK);
    CHECK_EQ(info.state, MC_OTA_AVAILABLE);
    CHECK_STR(info.available, "0.38.0");
    CHECK_EQ(mc_ota_install(), MC_ERR_DENIED);
    CHECK_EQ(access(target, F_OK), -1); /* thrown away */
    /* correct: written to the slot, ready for the restart */
    release(sk, "0.38.0", image, sizeof(image), false);
    CHECK_EQ(mc_ota_check(), MC_OK);
    CHECK_EQ(mc_ota_install(), MC_OK);
    CHECK_EQ(mc_ota_info(&info), MC_OK);
    CHECK_EQ(info.state, MC_OTA_READY);
    CHECK_EQ(info.done, sizeof(image));
    FILE *f = fopen(target, "rb");
    CHECK(f != NULL);
    if (f) {
        static uint8_t back[sizeof(image) + 1];
        size_t n = fread(back, 1, sizeof(back), f);
        fclose(f);
        CHECK(n == sizeof(image) && memcmp(back, image, sizeof(image)) == 0);
    }
    CHECK_EQ(mc_ota_restart(), MC_ERR_NOT_SUPPORTED); /* not on the host */
    mc_ota_host_set_target(NULL);
    CHECK_EQ(mc_ota_set_url(NULL), MC_OK);
    mc_ota_url(got, sizeof(got));
    CHECK_STR(got, MC_OTA_URL_DEFAULT);

    const char *files[] = {"hello.txt", "mosscode.bin", "os.json", "os.json.sig", "slot.bin"};
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        char p[160];
        snprintf(p, sizeof(p), "%s/%s", s_dir, files[i]);
        remove(p);
    }
    CHECK_EQ(rmdir(s_dir), 0);
}
