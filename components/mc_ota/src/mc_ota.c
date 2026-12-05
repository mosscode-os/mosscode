/* OS updates: signed os.json, image into the other slot, hash checked. */
#include <stdio.h>
#include <string.h>

#include "mc_crypto.h"
#include "mc_json.h"
#include "mc_log.h"
#include "mc_mutex.h"
#include "mc_net.h"
#include "mc_ota.h"
#include "mc_settings.h"
#include "mc_spore.h"

static const char *TAG = "mc_ota";
#define OWNER "os.ota"
#define MANIFEST_MAX 2048
#define KEYS_MAX 4

static mc_mutex_t s_mutex;
static bool s_ready;
static uint8_t s_keys[KEYS_MAX][32];
static size_t s_key_count;
static mc_ota_info_t s_info;
static char s_image_url[MC_NET_URL_MAX];
static uint8_t s_image_hash[MC_SHA256_LEN];
static bool s_busy;

mc_err_t mc_ota_init(const uint8_t (*keys)[32], size_t key_count, const char *version)
{
    if (s_ready) {
        return MC_OK;
    }
    if (!version || strlen(version) >= MC_OTA_VERSION_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mutex_init(&s_mutex);
    s_key_count = 0;
    for (size_t i = 0; keys && i < key_count && i < KEYS_MAX; i++) {
        memcpy(s_keys[s_key_count++], keys[i], 32);
    }
    memset(&s_info, 0, sizeof(s_info));
    snprintf(s_info.current, sizeof(s_info.current), "%s", version);
    s_ready = true;
    return MC_OK;
}

void mc_ota_url(char *out, size_t size)
{
    size_t len = size ? size - 1 : 0;
    if (!size || mc_settings_get(OWNER, "url", out, &len) != MC_OK || len == 0) {
        if (size) {
            snprintf(out, size, "%s", MC_OTA_URL_DEFAULT);
        }
        return;
    }
    out[len] = '\0';
}

mc_err_t mc_ota_set_url(const char *url)
{
    if (!url || !url[0]) {
        mc_err_t err = mc_settings_erase(OWNER, "url");
        return err == MC_ERR_NOT_FOUND ? MC_OK : err;
    }
    size_t n = strnlen(url, MC_NET_URL_MAX);
    if (n >= MC_NET_URL_MAX || n < 8) {
        return MC_ERR_INVALID_ARG;
    }
    return mc_settings_set(OWNER, "url", url, n);
}

mc_err_t mc_ota_info(mc_ota_info_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        memset(out, 0, sizeof(*out));
        return MC_ERR_INVALID_STATE;
    }
    mc_mutex_lock(&s_mutex);
    *out = s_info;
    mc_mutex_unlock(&s_mutex);
    return MC_OK;
}

static bool sig_ok(const uint8_t hash[MC_SHA256_LEN], const char *sig_hex)
{
    uint8_t sig[MC_ED25519_SIG_LEN];
    char hex[2 * MC_ED25519_SIG_LEN + 1];
    size_t n = 0;
    for (const char *c = sig_hex; *c && n < sizeof(hex) - 1; c++) {
        if (*c != '\n' && *c != '\r' && *c != ' ') {
            hex[n++] = *c;
        }
    }
    hex[n] = '\0';
    if (mc_hex_decode(hex, sig, sizeof(sig)) != MC_OK) {
        return false;
    }
    for (size_t i = 0; i < s_key_count; i++) {
        if (mc_ed25519_verify(sig, s_keys[i], hash, MC_SHA256_LEN)) {
            return true;
        }
    }
    return false;
}

/* "https://host/path/os.json" + "file.bin" -> "https://host/path/file.bin" */
static bool sibling(const char *url, const char *file, char *out, size_t size)
{
    const char *slash = strrchr(url, '/');
    if (!slash || strchr(file, '/') || !file[0]) {
        return false;
    }
    int n = snprintf(out, size, "%.*s/%s", (int)(slash - url), url, file);
    return n > 0 && (size_t)n < size;
}

mc_err_t mc_ota_check(void)
{
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_mutex_lock(&s_mutex);
    bool busy = s_busy;
    s_busy = true;
    if (!busy) {
        s_info.state = MC_OTA_CHECKING;
        s_info.error = MC_OK;
    }
    mc_mutex_unlock(&s_mutex);
    if (busy) {
        return MC_ERR_INVALID_STATE;
    }
    char url[MC_NET_URL_MAX], sig_url[MC_NET_URL_MAX + 4];
    mc_ota_url(url, sizeof(url));
    snprintf(sig_url, sizeof(sig_url), "%s.sig", url);
    static char json[MANIFEST_MAX + 1];
    char sig[2 * MC_ED25519_SIG_LEN + 8];
    size_t len = 0, slen = 0;
    mc_err_t err = mc_net_get_buf(url, json, MANIFEST_MAX, &len);
    if (err == MC_OK) {
        err = mc_net_get_buf(sig_url, sig, sizeof(sig) - 1, &slen);
    }
    char version[MC_OTA_VERSION_MAX] = "", file[96] = "", hash_hex[2 * MC_SHA256_LEN + 1] = "";
    int64_t size = 0;
    if (err == MC_OK) {
        sig[slen] = '\0';
        json[len] = '\0';
        uint8_t h[MC_SHA256_LEN];
        mc_sha256(json, len, h);
        if (!sig_ok(h, sig)) {
            MC_LOGE(TAG, "os.json: signature invalid or key unknown");
            err = MC_ERR_DENIED;
        }
    }
    if (err == MC_OK) {
        mc_json_tok_t toks[48];
        mc_json_t doc;
        err = mc_json_parse(&doc, json, len, toks, sizeof(toks) / sizeof(toks[0]));
        if (err == MC_OK && (mc_json_get_string(&doc, 0, "version", version, sizeof(version)) != MC_OK ||
                             !mc_spore_version_valid(version) ||
                             mc_json_get_int(&doc, 0, "size", 1, MC_OTA_IMAGE_MAX, &size) != MC_OK ||
                             mc_json_get_string(&doc, 0, "sha256", hash_hex, sizeof(hash_hex)) != MC_OK ||
                             mc_hex_decode(hash_hex, s_image_hash, sizeof(s_image_hash)) != MC_OK)) {
            err = MC_ERR_INVALID_ARG;
        }
        if (err == MC_OK) {
            char abs[MC_NET_URL_MAX];
            if (mc_json_get_string(&doc, 0, "url", abs, sizeof(abs)) == MC_OK) {
                snprintf(s_image_url, sizeof(s_image_url), "%s", abs);
            } else if (mc_json_get_string(&doc, 0, "file", file, sizeof(file)) != MC_OK ||
                       !sibling(url, file, s_image_url, sizeof(s_image_url))) {
                err = MC_ERR_INVALID_ARG;
            }
        }
        if (err != MC_OK) {
            MC_LOGE(TAG, "os.json: missing or bad fields");
        }
    }
    mc_mutex_lock(&s_mutex);
    if (err == MC_OK) {
        snprintf(s_info.available, sizeof(s_info.available), "%s", version);
        s_info.size = (uint32_t)size;
        s_info.done = 0;
        s_info.state = mc_spore_version_cmp(version, s_info.current) > 0 ? MC_OTA_AVAILABLE : MC_OTA_UP_TO_DATE;
    } else {
        s_info.state = MC_OTA_FAILED;
    }
    s_info.error = err;
    s_busy = false;
    mc_mutex_unlock(&s_mutex);
    MC_LOGI(TAG, "check: %s, this %s, offered %s", mc_err_name(err), s_info.current, version);
    return err;
}

typedef struct {
    mc_sha256_t sha;
    uint32_t got;
} dl_t;

static mc_err_t to_slot(void *ctx, const void *data, size_t len)
{
    dl_t *d = ctx;
    mc_sha256_update(&d->sha, data, len);
    d->got += (uint32_t)len;
    mc_mutex_lock(&s_mutex);
    s_info.done = d->got;
    mc_mutex_unlock(&s_mutex);
    return mc_ota_port_write(data, len);
}

mc_err_t mc_ota_install(void)
{
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_mutex_lock(&s_mutex);
    bool ok = !s_busy && s_info.state == MC_OTA_AVAILABLE;
    uint32_t size = s_info.size;
    if (ok) {
        s_busy = true;
        s_info.state = MC_OTA_DOWNLOADING;
        s_info.done = 0;
        s_info.error = MC_OK;
    }
    mc_mutex_unlock(&s_mutex);
    if (!ok) {
        return MC_ERR_INVALID_STATE;
    }
    static dl_t d;
    mc_sha256_init(&d.sha);
    d.got = 0;
    mc_err_t err = mc_ota_port_begin(size);
    if (err == MC_OK) {
        err = mc_net_get(s_image_url, size, to_slot, &d, NULL);
    }
    uint8_t h[MC_SHA256_LEN];
    mc_sha256_final(&d.sha, h);
    if (err == MC_OK && (d.got != size || memcmp(h, s_image_hash, sizeof(h)) != 0)) {
        MC_LOGE(TAG, "image: %u of %u bytes, hash %s", (unsigned)d.got, (unsigned)size,
                d.got == size ? "wrong" : "not checked");
        err = MC_ERR_DENIED;
    }
    mc_err_t end = mc_ota_port_end(err == MC_OK);
    if (err == MC_OK) {
        err = end;
    }
    mc_mutex_lock(&s_mutex);
    s_info.state = err == MC_OK ? MC_OTA_READY : MC_OTA_FAILED;
    s_info.error = err;
    s_busy = false;
    mc_mutex_unlock(&s_mutex);
    MC_LOGI(TAG, "install %s: %s", s_info.available, mc_err_name(err));
    return err;
}

mc_err_t mc_ota_restart(void)
{
    mc_ota_info_t i;
    mc_ota_info(&i);
    return i.state == MC_OTA_READY ? mc_ota_port_restart() : MC_ERR_INVALID_STATE;
}

void mc_ota_confirm(void)
{
    mc_ota_port_confirm();
}
