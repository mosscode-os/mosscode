/* App store: signed catalog, install, update and remove. */
#include <stdio.h>
#include <string.h>

#include "mc_fs.h"
#include "mc_json.h"
#include "mc_log.h"
#include "mc_kbd.h"
#include "mc_lang.h"
#include "mc_net.h"
#include "mc_pkg_internal.h"
#include "mc_settings.h"

static const char *TAG = "mc_pkg";
static const char *OWNER = "os.pkg";

/* Capability mask of a list of names; false if a name is unknown (newer OS). */
static bool caps_of(const char (*names)[MC_SPORE_CAP_MAX], size_t n, mc_caps_t *out)
{
    const char *p[MC_SPORE_MAX_CAPS];
    for (size_t i = 0; i < n; i++) {
        p[i] = names[i];
    }
    return mc_caps_parse(p, n, out, NULL) == MC_OK;
}

static mc_err_t verify_hash_sig(const uint8_t hash[MC_SHA256_LEN], const uint8_t sig[MC_ED25519_SIG_LEN])
{
    return pkg_key_trusted_sig(sig, hash, MC_SHA256_LEN) ? MC_OK : MC_ERR_DENIED;
}

mc_err_t mc_pkg_store_load(mc_store_info_t *out)
{
    if (!g_pkg.ready || !out) {
        return g_pkg.ready ? MC_ERR_INVALID_ARG : MC_ERR_INVALID_STATE;
    }
    memset(out, 0, sizeof(*out));
    const char *path = PKG_STORE_DIR "/index.json";
    mc_fs_stat_t st;
    mc_err_t err = mc_fs_stat(path, &st);
    if (err != MC_OK) {
        return err;
    }
    if (st.size > PKG_CATALOG_BYTES) {
        return MC_ERR_NO_MEM;
    }
    char *json = pkg_alloc(st.size ? st.size : 1);
    size_t ntoks = st.size / 2 + 16;
    void *toks = pkg_alloc(ntoks * sizeof(mc_json_tok_t));
    mc_spore_catalog_entry_t *entries = pkg_alloc(sizeof(*entries) * PKG_CATALOG_MAX);
    size_t len = 0;
    uint8_t sig[MC_ED25519_SIG_LEN], hash[MC_SHA256_LEN];
    mc_spore_catalog_t cat;
    if (!json || !toks || !entries) {
        err = MC_ERR_NO_MEM;
        goto out;
    }
    err = mc_fs_read_file(path, json, st.size, &len);
    if (err == MC_OK) {
        err = pkg_read_sig(PKG_STORE_DIR "/index.json.sig", sig);
    }
    if (err == MC_OK) {
        mc_sha256(json, len, hash);
        err = verify_hash_sig(hash, sig);
        if (err != MC_OK) {
            MC_LOGE(TAG, "catalog: signature invalid or key unknown");
        }
    }
    if (err == MC_OK) {
        char lang[MC_LANG_CODE_MAX];
        mc_lang_code(lang);
        err = mc_spore_catalog_parse(json, len, lang, &cat, entries, PKG_CATALOG_MAX, toks,
                                     ntoks * sizeof(mc_json_tok_t));
    }
    if (err == MC_OK) {
        /* A catalog older than the last one could bring back fixed versions. */
        int64_t last = 0;
        size_t l = sizeof(last);
        mc_err_t read_err = mc_settings_get(OWNER, "catalog_ts", &last, &l);
        if (read_err != MC_OK && read_err != MC_ERR_NOT_FOUND) {
            err = read_err;
        } else if (read_err == MC_OK && l != sizeof(last)) {
            err = MC_ERR_INVALID_STATE;
        } else if (read_err == MC_OK && cat.timestamp < last) {
            MC_LOGE(TAG, "catalog from %lld is older than the last one (%lld)", (long long)cat.timestamp,
                    (long long)last);
            err = MC_ERR_DENIED;
        } else if (read_err == MC_ERR_NOT_FOUND || cat.timestamp != last) {
            err = mc_settings_set(OWNER, "catalog_ts", &cat.timestamp, sizeof(cat.timestamp));
        }
    }
    if (err == MC_OK) {
        mc_mutex_lock(&g_pkg.mutex);
        pkg_free(g_pkg.entries);
        g_pkg.entries = entries;
        g_pkg.cat = cat;
        entries = NULL;
        mc_mutex_unlock(&g_pkg.mutex);
        snprintf(out->name, sizeof(out->name), "%s", cat.name);
        out->timestamp = cat.timestamp;
        out->count = (uint32_t)cat.count;
        MC_LOGI(TAG, "catalog %s: %u apps", cat.name, (unsigned)cat.count);
    }
out:
    pkg_free(json);
    pkg_free(toks);
    pkg_free(entries);
    return err;
}

/* ---- downloads ----------------------------------------------------------- */

static const mc_spore_catalog_entry_t *catalog_find_locked(const char *id);

void mc_pkg_store_url(char *out, size_t size)
{
    size_t len = size ? size - 1 : 0;
    if (!size || mc_settings_get(OWNER, "store_url", out, &len) != MC_OK || len == 0) {
        if (size) {
            snprintf(out, size, "%s", MC_PKG_STORE_URL_DEFAULT);
        }
        return;
    }
    out[len] = '\0';
}

mc_err_t mc_pkg_store_set_url(const char *url)
{
    if (!url || !url[0]) {
        mc_err_t err = mc_settings_erase(OWNER, "store_url");
        return err == MC_ERR_NOT_FOUND ? MC_OK : err;
    }
    size_t n = strnlen(url, MC_NET_URL_MAX);
    if (n < 8 || n >= MC_NET_URL_MAX - 16) {
        return MC_ERR_INVALID_ARG;
    }
    return mc_settings_set(OWNER, "store_url", url, n);
}

mc_err_t mc_pkg_store_refresh(void)
{
    if (!g_pkg.ready) {
        return MC_ERR_INVALID_STATE;
    }
    if (!mc_fs_mounted("sd")) {
        return MC_ERR_NOT_SUPPORTED; /* the catalog and packages live on the card */
    }
    char base[MC_NET_URL_MAX - 16], url[MC_NET_URL_MAX];
    mc_pkg_store_url(base, sizeof(base));
    char *json = pkg_alloc(PKG_CATALOG_BYTES);
    size_t ntoks = 0;
    void *toks = NULL;
    mc_spore_catalog_entry_t *entries = NULL;
    char sig_hex[2 * MC_ED25519_SIG_LEN + 8];
    size_t len = 0, slen = 0;
    uint8_t sig[MC_ED25519_SIG_LEN], hash[MC_SHA256_LEN];
    mc_err_t err = json ? MC_OK : MC_ERR_NO_MEM;
    if (err == MC_OK) {
        snprintf(url, sizeof(url), "%s/index.json", base);
        err = mc_net_get_buf(url, json, PKG_CATALOG_BYTES, &len);
    }
    if (err == MC_OK) {
        snprintf(url, sizeof(url), "%s/index.json.sig", base);
        err = mc_net_get_buf(url, sig_hex, sizeof(sig_hex) - 1, &slen);
    }
    if (err == MC_OK) {
        while (slen && (sig_hex[slen - 1] == '\n' || sig_hex[slen - 1] == '\r' || sig_hex[slen - 1] == ' ')) {
            slen--;
        }
        sig_hex[slen] = '\0';
        mc_sha256(json, len, hash);
        err = mc_hex_decode(sig_hex, sig, sizeof(sig)) == MC_OK ? verify_hash_sig(hash, sig) : MC_ERR_DENIED;
        if (err != MC_OK) {
            MC_LOGE(TAG, "downloaded catalog: signature invalid or key unknown");
        }
    }
    if (err == MC_OK) {
        /* never replace the card's catalog with an older one */
        ntoks = len / 2 + 16; /* as for the card's catalog: by its real size */
        toks = pkg_alloc(ntoks * sizeof(mc_json_tok_t));
        entries = pkg_alloc(sizeof(*entries) * PKG_CATALOG_MAX);
        mc_spore_catalog_t cat;
        int64_t last = 0;
        size_t l = sizeof(last);
        char lang[MC_LANG_CODE_MAX];
        mc_lang_code(lang);
        err = !toks || !entries ? MC_ERR_NO_MEM
                                : mc_spore_catalog_parse(json, len, lang, &cat, entries, PKG_CATALOG_MAX, toks,
                                                         ntoks * sizeof(mc_json_tok_t));
        if (err == MC_OK && mc_settings_get(OWNER, "catalog_ts", &last, &l) == MC_OK && l == sizeof(last) &&
            cat.timestamp < last) {
            MC_LOGE(TAG, "downloaded catalog is older than the last one");
            err = MC_ERR_DENIED;
        }
    }
    if (err == MC_OK) {
        err = mc_fs_mkdir(PKG_STORE_DIR);
    }
    if (err == MC_OK) {
        err = mc_fs_write_file(PKG_STORE_DIR "/index.json", json, len);
    }
    if (err == MC_OK) {
        strcat(sig_hex, "\n");
        err = mc_fs_write_file(PKG_STORE_DIR "/index.json.sig", sig_hex, strlen(sig_hex));
    }
    pkg_free(json);
    pkg_free(toks);
    pkg_free(entries);
    MC_LOGI(TAG, "catalog from %s: %s", base, mc_err_name(err));
    return err;
}

/* The package of catalog entry @p e on the card: "/sd/store/<last part of url>". */
static bool package_path(const mc_spore_catalog_entry_t *e, char out[MC_FS_PATH_MAX])
{
    const char *base = strrchr(e->url, '/');
    base = base ? base + 1 : e->url;
    return snprintf(out, MC_FS_PATH_MAX, "%s/%s", PKG_STORE_DIR, base) < MC_FS_PATH_MAX && mc_fs_path_valid(out);
}

/* Downloads the package of @p id into the store folder unless it is there
 * (its hash and signature are checked when it is installed). */
static mc_err_t fetch_package(const char *id)
{
    mc_spore_catalog_entry_t *e = pkg_alloc(sizeof(*e));
    if (!e) {
        return MC_ERR_NO_MEM;
    }
    mc_mutex_lock(&g_pkg.mutex);
    const mc_spore_catalog_entry_t *ce = catalog_find_locked(id);
    if (ce) {
        *e = *ce;
    }
    mc_mutex_unlock(&g_pkg.mutex);
    char path[MC_FS_PATH_MAX];
    mc_fs_stat_t st;
    mc_err_t err = MC_OK;
    mc_caps_t caps = 0;
    bool installable = ce && caps_of(e->caps, e->cap_count, &caps) &&
                       mc_spore_abi_ok(e->os_min, MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR);
    mc_net_info_t net;
    bool online = mc_net_info(&net) == MC_OK && net.state == MC_NET_CONNECTED;
    bool remote = installable && ((online && (strncmp(e->url, "https://", 8) == 0 || strncmp(e->url, "http://", 7) == 0)) ||
                                  strncmp(e->url, "file://", 7) == 0);
    if (remote && package_path(e, path) && mc_fs_stat(path, &st) != MC_OK) {
        err = mc_fs_mkdir(PKG_STORE_DIR);
        if (err == MC_OK) {
            MC_LOGI(TAG, "%s: downloading %s", id, e->url);
            err = mc_net_get_file(e->url, path, MC_PKG_MAX_SIZE);
        }
    }
    pkg_free(e);
    return err;
}

/* Caller holds the mutex. */
static void fill_from_catalog(const mc_spore_catalog_entry_t *e, mc_store_entry_t *out)
{
    memset(out, 0, sizeof(*out));
    snprintf(out->id, sizeof(out->id), "%s", e->id);
    snprintf(out->name, sizeof(out->name), "%s", e->name);
    snprintf(out->version, sizeof(out->version), "%s", e->version);
    snprintf(out->category, sizeof(out->category), "%s", e->category);
    snprintf(out->description, sizeof(out->description), "%s", e->description);
    out->size_kib = e->size_kib;
    out->is_lang = e->type == MC_SPORE_TYPE_LANG;
    out->is_keyboard = e->type == MC_SPORE_TYPE_KEYBOARD;
    snprintf(out->lang, sizeof(out->lang), "%s", e->lang);
    snprintf(out->layout, sizeof(out->layout), "%s", e->layout);
    bool known = caps_of(e->caps, e->cap_count, &out->caps);
    const pkg_t *p = pkg_find_locked(e->id);
    if (!known || !mc_spore_abi_ok(e->os_min, MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR)) {
        out->state = MC_STORE_NEEDS_OS;
    } else if (!p) {
        out->state = MC_STORE_AVAILABLE;
        out->new_caps = out->caps;
    } else {
        out->state = mc_spore_version_cmp(e->version, p->sm.version) > 0 ? MC_STORE_UPDATE : MC_STORE_INSTALLED;
        out->new_caps = out->caps & ~p->m.caps;
    }
    if (p) {
        snprintf(out->installed, sizeof(out->installed), "%s", p->sm.version);
        out->verified = p->verified;
        out->has_prev = p->has_prev;
        snprintf(out->prev_version, sizeof(out->prev_version), "%s", p->prev_version);
    }
}

mc_err_t mc_pkg_store_entry(uint32_t i, mc_store_entry_t *out)
{
    if (!g_pkg.ready || !out) {
        return g_pkg.ready ? MC_ERR_INVALID_ARG : MC_ERR_INVALID_STATE;
    }
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_mutex_lock(&g_pkg.mutex);
    if (g_pkg.entries && i < g_pkg.cat.count) {
        fill_from_catalog(&g_pkg.entries[i], out);
        err = MC_OK;
    }
    mc_mutex_unlock(&g_pkg.mutex);
    return err;
}

static const mc_spore_catalog_entry_t *catalog_find_locked(const char *id)
{
    for (size_t i = 0; g_pkg.entries && i < g_pkg.cat.count; i++) {
        if (strcmp(g_pkg.entries[i].id, id) == 0) {
            return &g_pkg.entries[i];
        }
    }
    return NULL;
}

mc_err_t mc_pkg_store_installed(uint32_t i, mc_store_entry_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    mc_pkg_info_t info;
    mc_err_t err = mc_pkg_info(i, &info);
    if (err != MC_OK) {
        return err;
    }
    mc_mutex_lock(&g_pkg.mutex);
    const pkg_t *p = pkg_find_locked(info.id);
    const mc_spore_catalog_entry_t *e = catalog_find_locked(info.id);
    if (!p) {
        err = MC_ERR_NOT_FOUND; /* removed meanwhile */
    } else if (e) {
        fill_from_catalog(e, out);
    } else {
        memset(out, 0, sizeof(*out));
        snprintf(out->id, sizeof(out->id), "%s", p->sm.id);
        snprintf(out->name, sizeof(out->name), "%s", p->sm.name);
        snprintf(out->version, sizeof(out->version), "%s", p->sm.version);
        snprintf(out->installed, sizeof(out->installed), "%s", p->sm.version);
        snprintf(out->category, sizeof(out->category), "%s", p->sm.category);
        snprintf(out->description, sizeof(out->description), "%s", p->sm.description);
        out->caps = p->m.caps;
        out->size_kib = (p->pkg_size + 1023) / 1024;
        out->state = p->state == MC_PKG_READY ? MC_STORE_INSTALLED : MC_STORE_NEEDS_OS;
        out->verified = p->verified;
        out->has_prev = p->has_prev;
        snprintf(out->prev_version, sizeof(out->prev_version), "%s", p->prev_version);
        out->is_lang = p->sm.type == MC_SPORE_TYPE_LANG;
        out->is_keyboard = p->sm.type == MC_SPORE_TYPE_KEYBOARD;
        snprintf(out->lang, sizeof(out->lang), "%s", p->sm.lang);
        snprintf(out->layout, sizeof(out->layout), "%s", p->sm.type == MC_SPORE_TYPE_KEYBOARD ? p->sm.layout : "");
    }
    if (p && e) {
        /* sizes and description of the installed package */
        snprintf(out->description, sizeof(out->description), "%s", p->sm.description);
    }
    mc_mutex_unlock(&g_pkg.mutex);
    return err;
}

/* Copies @p src to @p dst (committed only if its hash matches @p want and
 * its signature is valid). */
static mc_err_t copy_checked(const char *src, const char *dst, uint32_t size, const uint8_t want[MC_SHA256_LEN],
                             const uint8_t sig[MC_ED25519_SIG_LEN])
{
    uint8_t *buf = pkg_alloc(PKG_CHUNK);
    if (!buf) {
        return MC_ERR_NO_MEM;
    }
    mc_fs_writer_t *w = NULL;
    mc_err_t err = mc_fs_writer_open(dst, &w);
    mc_sha256_t h;
    mc_sha256_init(&h);
    for (uint32_t off = 0; err == MC_OK && off < size;) {
        size_t n = size - off < PKG_CHUNK ? size - off : PKG_CHUNK;
        err = pkg_read_exact((void *)src, off, buf, n);
        if (err == MC_OK) {
            mc_sha256_update(&h, buf, n);
            err = mc_fs_writer_append(w, buf, n);
            off += (uint32_t)n;
        }
    }
    pkg_free(buf);
    uint8_t got[MC_SHA256_LEN];
    mc_sha256_final(&h, got);
    if (err == MC_OK && !mc_crypto_equal(got, want, sizeof(got))) {
        MC_LOGE(TAG, "%s: SHA-256 differs from the catalog", src);
        err = MC_ERR_DENIED;
    }
    if (err == MC_OK && verify_hash_sig(got, sig) != MC_OK) {
        MC_LOGE(TAG, "%s: signature invalid", src);
        err = MC_ERR_DENIED;
    }
    if (!w) {
        return err;
    }
    if (err != MC_OK) {
        mc_fs_writer_abort(w);
        return err;
    }
    return mc_fs_writer_commit(w);
}

static bool file_exists(const char *path)
{
    mc_fs_stat_t st;
    return mc_fs_stat(path, &st) == MC_OK;
}

/* Copy without consuming the source: recovery can be retried after interruption. */
static mc_err_t copy_file(const char *from, const char *to)
{
    mc_fs_stat_t st;
    mc_err_t err = mc_fs_stat(from, &st);
    if (err != MC_OK || st.is_dir) {
        return err != MC_OK ? err : MC_ERR_INVALID_ARG;
    }
    uint8_t *buf = pkg_alloc(PKG_CHUNK);
    if (!buf) {
        return MC_ERR_NO_MEM;
    }
    mc_fs_writer_t *w = NULL;
    err = mc_fs_writer_open(to, &w);
    for (uint32_t off = 0; err == MC_OK && off < st.size;) {
        size_t n = st.size - off < PKG_CHUNK ? st.size - off : PKG_CHUNK;
        err = pkg_read_exact((void *)from, off, buf, n);
        if (err == MC_OK) {
            err = mc_fs_writer_append(w, buf, n);
            off += (uint32_t)n;
        }
    }
    pkg_free(buf);
    if (w && err != MC_OK) {
        mc_fs_writer_abort(w);
    } else if (w) {
        err = mc_fs_writer_commit(w);
    }
    return err;
}

/* An update marker is written only after the old package and signature have
 * been copied to .prev. On interruption, always restore them before scanning.
 * P = signed package, U = unsigned package, D = unpacked app, N = new app. */
mc_err_t pkg_recover_update(const char *id)
{
    char marker[MC_FS_PATH_MAX], from[MC_FS_PATH_MAX], to[MC_FS_PATH_MAX];
    char state = 0;
    size_t len = 0;
    pkg_path(marker, id, ".update");
    mc_err_t err = mc_fs_read_file(marker, &state, 1, &len);
    if (err == MC_ERR_NOT_FOUND) {
        return MC_OK;
    }
    if (err != MC_OK || len != 1 || !state || !strchr("PUDN", state)) {
        return err != MC_OK ? err : MC_ERR_INVALID_STATE;
    }
    pkg_path(to, id, "app.spore");
    if (state == 'P' || state == 'U') {
        pkg_path(from, id, ".prev/app.spore");
        err = copy_file(from, to);
    } else {
        err = mc_fs_remove_tree(to);
    }
    if (err == MC_OK) {
        pkg_path(to, id, "app.sig");
        if (state == 'P') {
            pkg_path(from, id, ".prev/app.sig");
            err = copy_file(from, to);
        } else {
            err = mc_fs_remove_tree(to);
        }
    }
    if (err == MC_OK) {
        err = mc_fs_remove(marker);
    }
    if (err != MC_OK) {
        MC_LOGE(TAG, "%s: update recovery failed: %s", id, mc_err_name(err));
    }
    return err;
}

/* Puts the checked new.spore/new.sig in place; the old version goes to .prev. */
static mc_err_t swap_in(const char *id)
{
    char a[MC_FS_PATH_MAX], b[MC_FS_PATH_MAX];
    mc_err_t err = MC_OK;
    pkg_path(a, id, "app.spore");
    bool had_package = file_exists(a);
    pkg_path(b, id, "app.sig");
    bool had_sig = had_package && file_exists(b);
    char state = had_package ? (had_sig ? 'P' : 'U') : 'D';
    pkg_path(b, id, "app.json");
    if (!had_package && !file_exists(b)) {
        state = 'N';
    }
    if (had_package) {
        pkg_path(b, id, ".prev");
        err = mc_fs_remove_tree(b);
        if (err == MC_OK) {
            err = mc_fs_mkdir(b);
        }
        pkg_path(b, id, ".prev/app.spore");
        if (err == MC_OK) {
            err = copy_file(a, b);
        }
        pkg_path(a, id, "app.sig");
        pkg_path(b, id, ".prev/app.sig");
        if (err == MC_OK && had_sig) {
            err = copy_file(a, b);
        }
    }
    pkg_path(a, id, ".update");
    if (err == MC_OK) {
        err = mc_fs_write_file(a, &state, 1);
    }
    pkg_path(a, id, "new.spore");
    pkg_path(b, id, "app.spore");
    if (err == MC_OK) {
        err = copy_file(a, b);
    }
    pkg_path(a, id, "new.sig");
    pkg_path(b, id, "app.sig");
    if (err == MC_OK) {
        err = file_exists(a) ? copy_file(a, b) : mc_fs_remove_tree(b); /* a rollback to an unsigned one */
    }
    if (err == MC_OK) {
        pkg_path(a, id, ".update");
        err = mc_fs_remove(a);
    } else {
        mc_err_t recovery = pkg_recover_update(id);
        if (recovery != MC_OK) {
            MC_LOGE(TAG, "%s: recovery deferred until next scan", id);
        }
    }
    return err;
}

/* Registers whatever is in /sd/apps/<id> now. Caller holds the mutex. */
static mc_err_t activate_dir_locked(const char *id)
{
    pkg_t *tmp = pkg_alloc(sizeof(*tmp));
    if (!tmp) {
        return MC_ERR_NO_MEM;
    }
    mc_err_t err = pkg_check_dir(id, tmp);
    pkg_t *slot = err == MC_OK ? pkg_free_slot_locked() : NULL;
    if (err == MC_OK && !slot) {
        err = MC_ERR_FULL;
    }
    if (err == MC_OK) {
        pkg_copy(slot, tmp);
        err = pkg_activate_locked(slot);
    }
    pkg_free(tmp);
    return err;
}

mc_err_t mc_pkg_store_install(const char *id)
{
    if (!g_pkg.ready || !mc_app_id_valid(id) || strncmp(id, "os.", 3) == 0) {
        return g_pkg.ready ? MC_ERR_INVALID_ARG : MC_ERR_INVALID_STATE;
    }
    char src[MC_FS_PATH_MAX], dst[MC_FS_PATH_MAX];
    mc_spore_catalog_entry_t e;
    mc_err_t ferr = fetch_package(id); /* without the lock: may take minutes */
    if (ferr != MC_OK) {
        MC_LOGE(TAG, "%s: package not downloaded: %s", id, mc_err_name(ferr));
        return ferr;
    }
    pkg_t *tmp = pkg_alloc(sizeof(*tmp));
    if (!tmp) {
        return MC_ERR_NO_MEM;
    }
    mc_mutex_lock(&g_pkg.mutex);
    mc_err_t err = MC_OK;
    bool had_old = false;
    const mc_spore_catalog_entry_t *ce = catalog_find_locked(id);
    mc_caps_t caps = 0;
    if (!ce) {
        err = MC_ERR_NOT_FOUND;
        goto out;
    }
    e = *ce;
    if (!caps_of(e.caps, e.cap_count, &caps) || !mc_spore_abi_ok(e.os_min, MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR)) {
        err = MC_ERR_NOT_SUPPORTED; /* needs a newer OS */
        goto out;
    }
    pkg_t *old = pkg_find_locked(id);
    if (old && mc_spore_version_cmp(e.version, old->sm.version) <= 0) {
        err = MC_ERR_INVALID_STATE; /* nothing newer */
        goto out;
    }
    /* The package lies next to the catalog under the last part of its url. */
    if (!package_path(&e, src)) {
        err = MC_ERR_INVALID_ARG;
        goto out;
    }
    const char *base = strrchr(src, '/') + 1;
    mc_fs_stat_t st;
    err = mc_fs_stat(src, &st);
    if (err != MC_OK || st.is_dir || st.size > MC_PKG_MAX_SIZE) {
        MC_LOGE(TAG, "%s: package %s not on the card", id, base);
        err = err != MC_OK ? err : MC_ERR_INVALID_ARG;
        goto out;
    }
    if (old) {
        err = pkg_deactivate_locked(old); /* MC_ERR_INVALID_STATE while it runs */
        if (err != MC_OK) {
            goto out;
        }
        had_old = true;
    }

    pkg_path(dst, id, NULL);
    err = mc_fs_mkdir(dst);
    pkg_path(dst, id, "new.spore");
    if (err == MC_OK) {
        err = copy_checked(src, dst, st.size, e.sha256, e.sig);
    }
    if (err == MC_OK) {
        char hex[2 * MC_ED25519_SIG_LEN + 1];
        mc_hex_encode(e.sig, sizeof(e.sig), hex);
        pkg_path(dst, id, "new.sig");
        err = mc_fs_write_file(dst, hex, 2 * MC_ED25519_SIG_LEN);
    }
    /* What counts is the app.json in the signed package: it must say what
     * the catalog promised. */
    if (err == MC_OK) {
        pkg_path(dst, id, "new.spore");
        err = pkg_check_spore(tmp, dst, true);
    }
    if (err == MC_OK && (strcmp(tmp->sm.id, e.id) != 0 || strcmp(tmp->sm.version, e.version) != 0 ||
                         !mc_spore_same_caps(tmp->sm.caps, tmp->sm.cap_count, e.caps, e.cap_count) ||
                         tmp->sm.type != e.type || strcmp(tmp->sm.lang, e.lang) != 0 ||
                         (e.type == MC_SPORE_TYPE_KEYBOARD && strcmp(tmp->sm.layout, e.layout) != 0))) {
        MC_LOGE(TAG, "%s: app.json does not match the catalog", id);
        err = MC_ERR_INVALID_ARG;
    }
    if (err == MC_OK) {
        err = swap_in(id);
    }
    if (err != MC_OK) {
        pkg_path(dst, id, "new.spore");
        mc_fs_remove_tree(dst);
        pkg_path(dst, id, "new.sig");
        mc_fs_remove_tree(dst);
        if (!had_old) {
            pkg_path(dst, id, NULL);
            mc_fs_remove(dst); /* only if empty */
        }
    } else {
        pkg_path(dst, id, "new.spore");
        mc_fs_remove_tree(dst);
        pkg_path(dst, id, "new.sig");
        mc_fs_remove_tree(dst);
    }
    /* New version, or the old one again after an error. */
    if (err == MC_OK || (had_old && pkg_recover_update(id) == MC_OK)) {
        mc_err_t aerr = activate_dir_locked(id);
        if (err == MC_OK) {
            err = aerr;
        }
    }
    if (err == MC_OK) {
        MC_LOGI(TAG, "%s %s installed", id, e.version);
    }
out:
    pkg_sync_langs_locked();
    mc_mutex_unlock(&g_pkg.mutex);
    mc_lang_restore(); /* a language pack may have come or changed */
    mc_kbd_restore();
    pkg_free(tmp);
    if (err != MC_OK) {
        MC_LOGE(TAG, "%s: not installed: %s", id, mc_err_name(err));
    }
    return err;
}

mc_err_t mc_pkg_store_rollback(const char *id)
{
    if (!g_pkg.ready || !mc_app_id_valid(id) || strncmp(id, "os.", 3) == 0) {
        return g_pkg.ready ? MC_ERR_INVALID_ARG : MC_ERR_INVALID_STATE;
    }
    char src[MC_FS_PATH_MAX], dst[MC_FS_PATH_MAX];
    pkg_t *tmp = pkg_alloc(sizeof(*tmp));
    if (!tmp) {
        return MC_ERR_NO_MEM;
    }
    mc_mutex_lock(&g_pkg.mutex);
    pkg_t *cur = pkg_find_locked(id);
    mc_err_t err = !cur ? MC_ERR_NOT_FOUND : !cur->has_prev ? MC_ERR_INVALID_STATE : MC_OK;
    uint8_t type = cur ? cur->sm.type : 0;
    if (err == MC_OK) {
        err = pkg_deactivate_locked(cur); /* MC_ERR_INVALID_STATE while it runs */
    }
    if (err == MC_ERR_INVALID_STATE || err == MC_ERR_NOT_FOUND) {
        goto out;
    }
    /* the previous package becomes the new one; it must still be this app */
    pkg_path(src, id, ".prev/app.spore");
    pkg_path(dst, id, "new.spore");
    if (err == MC_OK) {
        err = copy_file(src, dst);
    }
    pkg_path(src, id, ".prev/app.sig");
    pkg_path(dst, id, "new.sig");
    if (err == MC_OK && file_exists(src)) {
        err = copy_file(src, dst);
    }
    if (err == MC_OK) {
        pkg_path(dst, id, "new.spore");
        err = pkg_check_spore(tmp, dst, false);
    }
    if (err == MC_OK && (strcmp(tmp->sm.id, id) != 0 || tmp->sm.type != type)) {
        MC_LOGE(TAG, "%s: the previous package is another app", id);
        err = MC_ERR_INVALID_ARG;
    }
    if (err == MC_OK) {
        err = swap_in(id);
    }
    pkg_path(dst, id, "new.spore");
    mc_fs_remove_tree(dst);
    pkg_path(dst, id, "new.sig");
    mc_fs_remove_tree(dst);
    /* The previous version, or the current one again after an error; its
     * signature is checked here as at every start. */
    mc_err_t aerr = activate_dir_locked(id);
    if (err == MC_OK) {
        err = aerr;
    }
    if (err == MC_OK) {
        MC_LOGI(TAG, "%s rolled back", id);
    }
out:
    pkg_sync_langs_locked();
    mc_mutex_unlock(&g_pkg.mutex);
    mc_lang_restore();
    mc_kbd_restore();
    pkg_free(tmp);
    if (err != MC_OK) {
        MC_LOGE(TAG, "%s: no rollback: %s", id, mc_err_name(err));
    }
    return err;
}

mc_err_t mc_pkg_store_remove(const char *id, bool keep_data)
{
    if (!g_pkg.ready || !mc_app_id_valid(id)) {
        return g_pkg.ready ? MC_ERR_INVALID_ARG : MC_ERR_INVALID_STATE;
    }
    char path[MC_FS_PATH_MAX];
    mc_mutex_lock(&g_pkg.mutex);
    pkg_t *p = pkg_find_locked(id);
    mc_err_t err = p ? pkg_deactivate_locked(p) : MC_ERR_NOT_FOUND;
    if (err == MC_OK) {
        pkg_path(path, id, NULL);
        err = mc_fs_remove_tree(path);
    }
    if (err == MC_OK && !keep_data) {
        if (snprintf(path, sizeof(path), "%s/%s", PKG_DATA_DIR, id) < (int)sizeof(path)) {
            mc_fs_remove_tree(path);
        }
        mc_settings_erase_owner(id);
    }
    pkg_sync_langs_locked();
    mc_mutex_unlock(&g_pkg.mutex);
    mc_lang_restore(); /* the active language pack may be gone */
    mc_kbd_restore();
    if (err == MC_OK) {
        MC_LOGI(TAG, "%s removed%s", id, keep_data ? " (data kept)" : "");
    }
    return err;
}
