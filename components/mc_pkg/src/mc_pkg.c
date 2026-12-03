#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mc_display.h"
#include "mc_fs.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_mutex.h"
#include "mc_kbd.h"
#include "mc_lang.h"
#include "mc_lang_text.h"
#include "mc_pkg_internal.h"
#include "mc_settings.h"

static const char *TAG = "mc_pkg";
static const char *OWNER = "os.pkg";

pkg_state_t g_pkg;

/* ---- helpers ------------------------------------------------------------- */

void *pkg_alloc(size_t size)
{
    return mc_mem_alloc(&g_pkg.quota, MC_MEM_PSRAM, size);
}

void pkg_free(void *p)
{
    mc_mem_free(&g_pkg.quota, p);
}

mc_err_t pkg_read_exact(void *ctx, uint32_t off, void *buf, size_t len)
{
    size_t got = 0;
    mc_err_t err = mc_fs_read_at(ctx, off, buf, len, &got);
    return err != MC_OK ? err : got == len ? MC_OK : MC_ERR_IO;
}

mc_err_t pkg_hash_range(const char *path, uint32_t off, uint32_t len, uint8_t out[MC_SHA256_LEN], uint32_t *crc)
{
    uint8_t *buf = pkg_alloc(PKG_CHUNK);
    if (!buf) {
        return MC_ERR_NO_MEM;
    }
    mc_sha256_t h;
    mc_sha256_init(&h);
    uint32_t c = 0;
    mc_err_t err = MC_OK;
    while (len && err == MC_OK) {
        size_t n = len < PKG_CHUNK ? len : PKG_CHUNK;
        err = pkg_read_exact((void *)path, off, buf, n);
        if (err == MC_OK) {
            mc_sha256_update(&h, buf, n);
            c = mc_crc32(c, buf, n);
            off += (uint32_t)n;
            len -= (uint32_t)n;
        }
    }
    pkg_free(buf);
    mc_sha256_final(&h, out);
    if (crc) {
        *crc = c;
    }
    return err;
}

mc_err_t pkg_read_sig(const char *path, uint8_t sig[MC_ED25519_SIG_LEN])
{
    char hex[2 * MC_ED25519_SIG_LEN + 8];
    size_t len = 0;
    mc_err_t err = mc_fs_read_file(path, hex, sizeof(hex) - 1, &len);
    if (err != MC_OK) {
        return err == MC_ERR_BUF_TOO_SMALL ? MC_ERR_INVALID_ARG : err;
    }
    while (len && (hex[len - 1] == '\n' || hex[len - 1] == '\r' || hex[len - 1] == ' ')) {
        len--;
    }
    hex[len] = '\0';
    return mc_hex_decode(hex, sig, MC_ED25519_SIG_LEN);
}

bool pkg_key_trusted_sig(const uint8_t sig[MC_ED25519_SIG_LEN], const void *msg, size_t len)
{
    for (size_t i = 0; i < g_pkg.key_count; i++) {
        if (mc_ed25519_verify(sig, g_pkg.keys[i], msg, len)) {
            return true;
        }
    }
    return false;
}

static const struct {
    const char *name;
    const char *icon;
} s_icons[] = {
    {"settings", MC_ICON_SETTINGS}, {"home", MC_ICON_HOME},   {"list", MC_ICON_LIST},
    {"image", MC_ICON_IMAGE},       {"mail", MC_ICON_ENVELOPE}, {"bell", MC_ICON_BELL},
    {"edit", MC_ICON_EDIT},         {"wifi", MC_ICON_WIFI},   {"gps", MC_ICON_GPS},
    {"call", MC_ICON_CALL},         {"folder", MC_ICON_DIRECTORY}, {"refresh", MC_ICON_REFRESH},
    {"file", MC_ICON_FILE},         {"clock", MC_ICON_CLOCK}, {"book", MC_ICON_BOOK},
    {"sliders", MC_ICON_SLIDERS},   {"tower", MC_ICON_TOWER}, {"smile", MC_ICON_SMILE},
    {"comment", MC_ICON_COMMENT},   {"user", MC_ICON_USER},   {"search", MC_ICON_SEARCH},
    {"seedling", MC_ICON_SEEDLING}, {"leaf", MC_ICON_LEAF},   {"info", MC_ICON_INFO},
    {"star", MC_ICON_STAR},         {"lock", MC_ICON_LOCK},
};

/* Fills the gate manifest from the parsed app.json. */
mc_err_t pkg_make_manifest(pkg_t *p)
{
    const char *names[MC_SPORE_MAX_CAPS];
    for (size_t i = 0; i < p->sm.cap_count; i++) {
        names[i] = p->sm.caps[i];
    }
    mc_caps_t caps = 0;
    if (mc_caps_parse(names, p->sm.cap_count, &caps, NULL) != MC_OK) {
        MC_LOGE(TAG, "%s: unknown capability", p->sm.id);
        return MC_ERR_INVALID_ARG;
    }
    memset(&p->m, 0, sizeof(p->m));
    p->m.id = p->sm.id;
    p->m.name = p->sm.name;
    p->m.version = p->sm.version;
    p->m.caps = caps;
    p->m.psram_kib = p->sm.psram_kib;
    p->m.data_kib = p->sm.data_kib;
    p->m.internal_kib = 0;
    /* The interpreter runs on the app task: at least 16 KiB. */
    p->m.stack_kib = p->sm.stack_kib < 16 ? 16 : p->sm.stack_kib;
    for (size_t i = 0; i < sizeof(s_icons) / sizeof(s_icons[0]); i++) {
        if (strcmp(p->sm.icon, s_icons[i].name) == 0) {
            p->m.icon = s_icons[i].icon;
        }
    }
    return MC_OK;
}

/* ---- checking a directory ------------------------------------------------ */

/* Reads app.json from a package (dir) or a file (dir == NULL). */
static mc_err_t read_manifest(const char *path, const mc_spore_dir_t *dir, mc_spore_manifest_t *out)
{
    char *json = pkg_alloc(MC_SPORE_MANIFEST_MAX);
    if (!json) {
        return MC_ERR_NO_MEM;
    }
    mc_err_t err;
    size_t len = 0;
    if (dir) {
        const mc_spore_entry_t *e = mc_spore_find(dir, "app.json");
        err = !e ? MC_ERR_NOT_FOUND : mc_spore_read_entry(pkg_read_exact, (void *)path, e, json, MC_SPORE_MANIFEST_MAX);
        len = e ? e->size : 0;
    } else {
        err = mc_fs_read_file(path, json, MC_SPORE_MANIFEST_MAX, &len);
    }
    if (err == MC_OK) {
        char lang[MC_LANG_CODE_MAX];
        mc_lang_code(lang);
        err = mc_spore_manifest_parse(json, len, lang, out);
    }
    pkg_free(json);
    return err;
}

/* Version in the app.json of the kept previous package (only shown; the
 * signature is checked when it is put back). "" if unreadable. */
static void prev_version(const char *spore, uint32_t size, char out[16])
{
    out[0] = '\0';
    mc_spore_dir_t *dir = pkg_alloc(sizeof(*dir));
    mc_spore_manifest_t *sm = pkg_alloc(sizeof(*sm));
    if (dir && sm && size <= MC_PKG_MAX_SIZE && mc_spore_open(pkg_read_exact, (void *)spore, size, dir) == MC_OK &&
        read_manifest(spore, dir, sm) == MC_OK) {
        snprintf(out, 16, "%s", sm->version);
    }
    pkg_free(sm);
    pkg_free(dir);
}

mc_err_t pkg_check_spore(pkg_t *p, const char *spore, bool verified)
{
    mc_fs_stat_t st;
    mc_err_t err = mc_fs_stat(spore, &st);
    if (err != MC_OK || st.is_dir || st.size > MC_PKG_MAX_SIZE) {
        return err != MC_OK ? err : MC_ERR_INVALID_ARG;
    }
    mc_spore_dir_t *dir = pkg_alloc(sizeof(*dir));
    if (!dir) {
        return MC_ERR_NO_MEM;
    }
    err = mc_spore_open(pkg_read_exact, (void *)spore, st.size, dir);
    if (err == MC_OK) {
        err = read_manifest(spore, dir, &p->sm);
    }
    bool is_lang = err == MC_OK && p->sm.type != MC_SPORE_TYPE_APP; /* language or keyboard pack */
    const mc_spore_entry_t *mod = err == MC_OK && !is_lang ? mc_spore_find(dir, p->sm.entry) : NULL;
    if (err == MC_OK && !is_lang && (!mod || mod->size < 8)) {
        MC_LOGE(TAG, "%s: module %s missing", p->sm.id, p->sm.entry);
        err = MC_ERR_INVALID_ARG;
    }
    if (err == MC_OK) {
        uint32_t crc = 0;
        snprintf(p->path, sizeof(p->path), "%s", spore);
        p->module_off = mod ? mod->offset : 0;
        p->module_size = mod ? mod->size : 0;
        p->asset_count = 0;
        for (size_t i = 0; i < dir->count; i++) {
            const mc_spore_entry_t *a = &dir->entries[i];
            const char *n = a->name + 7;
            if (strncmp(a->name, "assets/", 7) != 0 || !*n || strlen(n) >= PKG_ASSET_NAME_MAX) {
                continue;
            }
            if (p->asset_count == PKG_ASSETS_MAX) {
                MC_LOGW(TAG, "%s: more than %d assets, %s left out", p->sm.id, PKG_ASSETS_MAX, n);
                continue;
            }
            pkg_asset_t *t = &p->assets[p->asset_count++];
            snprintf(t->name, sizeof(t->name), "%s", n);
            t->offset = a->offset;
            t->size = a->size;
        }
        if (mod) {
            err = pkg_hash_range(spore, mod->offset, mod->size, p->module_hash, &crc);
            if (err == MC_OK && crc != mod->crc32) {
                err = MC_ERR_INVALID_ARG;
            }
        }
    }
    pkg_free(dir);
    p->pkg_size = st.size;
    p->verified = verified;
    return err;
}

/* Checks the signature of a package file. */
bool pkg_verify_file(const char *spore, const char *sig_path)
{
    uint8_t sig[MC_ED25519_SIG_LEN];
    uint8_t hash[MC_SHA256_LEN];
    mc_fs_stat_t st;
    if (pkg_read_sig(sig_path, sig) != MC_OK || mc_fs_stat(spore, &st) != MC_OK ||
        pkg_hash_range(spore, 0, st.size, hash, NULL) != MC_OK) {
        return false;
    }
    return pkg_key_trusted_sig(sig, hash, sizeof(hash));
}

bool pkg_path(char out[MC_FS_PATH_MAX], const char *id, const char *file)
{
    int n = snprintf(out, MC_FS_PATH_MAX, "%s/%s%s%s", MC_PKG_APPS_DIR, id, file ? "/" : "", file ? file : "");
    return n > 0 && n < MC_FS_PATH_MAX;
}

mc_err_t pkg_check_dir(const char *id, pkg_t *p)
{
    char base[MC_FS_PATH_MAX];
    char path[MC_FS_PATH_MAX];
    char sig[MC_FS_PATH_MAX];
    mc_fs_stat_t st;
    mc_err_t err;
    memset(p, 0, sizeof(*p));
    if (strncmp(id, "os.", 3) == 0) {
        MC_LOGE(TAG, "%s: ids starting with \"os.\" belong to the system", id);
        return MC_ERR_DENIED;
    }
    if (!pkg_path(base, id, NULL) || !pkg_path(path, id, "app.spore") || !pkg_path(sig, id, "app.sig")) {
        return MC_ERR_INVALID_ARG;
    }

    if (mc_fs_stat(path, &st) == MC_OK) {
        bool verified = pkg_verify_file(path, sig);
        if (!verified && !g_pkg.dev_mode) {
            MC_LOGE(TAG, "%s: no valid signature, not loaded", id);
            return MC_ERR_DENIED;
        }
        err = pkg_check_spore(p, path, verified);
    } else {
        pkg_path(path, id, "app.json");
        if (!g_pkg.dev_mode || mc_fs_stat(path, &st) != MC_OK) {
            return MC_ERR_NOT_FOUND;
        }
        err = read_manifest(path, NULL, &p->sm);
        if (err == MC_OK && p->sm.type != MC_SPORE_TYPE_APP) {
            MC_LOGE(TAG, "%s: language and keyboard packs load only as a package", id);
            err = MC_ERR_INVALID_ARG;
        }
        if (err == MC_OK && !pkg_path(p->path, id, p->sm.entry)) {
            err = MC_ERR_INVALID_ARG;
        }
        if (err == MC_OK && (mc_fs_stat(p->path, &st) != MC_OK || st.is_dir || st.size < 8 || st.size > MC_PKG_MAX_SIZE)) {
            MC_LOGE(TAG, "%s: module %s missing", id, p->sm.entry);
            err = MC_ERR_INVALID_ARG;
        }
        if (err == MC_OK) {
            p->unpacked = true;
            p->module_off = 0;
            p->module_size = st.size;
            p->pkg_size = st.size;
            err = pkg_hash_range(p->path, 0, st.size, p->module_hash, NULL);
        }
    }
    if (err != MC_OK) {
        MC_LOGE(TAG, "%s: not loaded: %s", id, mc_err_name(err));
        return err;
    }
    if (strcmp(p->sm.id, id) != 0) {
        MC_LOGE(TAG, "%s: app.json names %s", id, p->sm.id);
        return MC_ERR_INVALID_ARG;
    }
    err = pkg_make_manifest(p);
    if (err != MC_OK) {
        return err;
    }
    p->state = mc_spore_abi_ok(p->sm.os_min, MC_GATE_ABI_MAJOR, MC_GATE_ABI_MINOR) ? MC_PKG_READY
                                                                                    : MC_PKG_NEEDS_UPDATE;
    pkg_path(path, id, ".prev/app.spore");
    p->has_prev = mc_fs_stat(path, &st) == MC_OK;
    if (p->has_prev) {
        prev_version(path, st.size, p->prev_version);
    }
    return MC_OK;
}

/* ---- loading a module when the app starts -------------------------------- */

static mc_err_t load_module(const char *app_id, void *buf, size_t size)
{
    char path[MC_FS_PATH_MAX];
    uint8_t want[MC_SHA256_LEN];
    uint32_t off = 0;
    bool found = false;
    mc_mutex_lock(&g_pkg.mutex);
    pkg_t *p = pkg_find_locked(app_id);
    if (p && p->module_size == size) {
        snprintf(path, sizeof(path), "%s", p->path);
        memcpy(want, p->module_hash, sizeof(want));
        off = p->module_off;
        found = true;
    }
    mc_mutex_unlock(&g_pkg.mutex);
    if (!found) {
        return MC_ERR_NOT_FOUND;
    }
    mc_err_t err = pkg_read_exact(path, off, buf, size);
    if (err != MC_OK) {
        return err;
    }
    uint8_t got[MC_SHA256_LEN];
    mc_sha256(buf, size, got);
    if (!mc_crypto_equal(got, want, sizeof(got))) {
        MC_LOGE(TAG, "%s: module changed on the card since it was checked", app_id);
        return MC_ERR_DENIED;
    }
    return MC_OK;
}

/* ---- files of a package -------------------------------------------------- */

/* Plain file names: letters, digits, '.', '-', '_', not starting with '.'. */
static bool asset_name_ok(const char *name)
{
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= PKG_ASSET_NAME_MAX || name[0] == '.') {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
              c == '_')) {
            return false;
        }
    }
    return true;
}

/* Where an asset lies: file, offset and size (an unpacked app: its own file). */
static mc_err_t asset_locate(const char *app_id, const char *name, char path[MC_FS_PATH_MAX], uint32_t *off,
                             uint32_t *size)
{
    if (!app_id || !asset_name_ok(name)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_err_t err = MC_ERR_NOT_FOUND;
    bool unpacked = false;
    mc_mutex_lock(&g_pkg.mutex);
    pkg_t *p = pkg_find_locked(app_id);
    if (p && p->unpacked) {
        unpacked = true;
    } else if (p) {
        for (size_t i = 0; i < p->asset_count; i++) {
            if (strcmp(p->assets[i].name, name) == 0) {
                snprintf(path, MC_FS_PATH_MAX, "%s", p->path);
                *off = p->assets[i].offset;
                *size = p->assets[i].size;
                err = MC_OK;
            }
        }
    }
    mc_mutex_unlock(&g_pkg.mutex);
    if (unpacked) {
        char file[PKG_ASSET_NAME_MAX + 8];
        mc_fs_stat_t st;
        snprintf(file, sizeof(file), "assets/%s", name);
        if (!pkg_path(path, app_id, file)) {
            return MC_ERR_INVALID_ARG;
        }
        err = mc_fs_stat(path, &st);
        if (err == MC_OK && st.is_dir) {
            err = MC_ERR_NOT_FOUND;
        }
        *off = 0;
        *size = err == MC_OK ? st.size : 0;
    }
    return err;
}

mc_err_t mc_pkg_asset_size(const char *app_id, const char *name, uint32_t *size)
{
    char path[MC_FS_PATH_MAX];
    uint32_t off = 0;
    if (!size) {
        return MC_ERR_INVALID_ARG;
    }
    return asset_locate(app_id, name, path, &off, size);
}

mc_err_t mc_pkg_asset_read(const char *app_id, const char *name, uint32_t offset, void *buf, size_t size,
                           size_t *got)
{
    char path[MC_FS_PATH_MAX];
    uint32_t off = 0, len = 0;
    if ((!buf && size) || !got) {
        return MC_ERR_INVALID_ARG;
    }
    *got = 0;
    mc_err_t err = asset_locate(app_id, name, path, &off, &len);
    if (err != MC_OK || offset >= len || !size) {
        return err;
    }
    if (size > len - offset) {
        size = len - offset;
    }
    return mc_fs_read_at(path, off + offset, buf, size, got);
}

/* ---- table ------------------------------------------------------------- */

void pkg_copy(pkg_t *dst, const pkg_t *src)
{
    *dst = *src;
    dst->m.id = dst->sm.id;
    dst->m.name = dst->sm.name;
    dst->m.version = dst->sm.version;
}

pkg_t *pkg_find_locked(const char *id)
{
    for (size_t i = 0; id && g_pkg.pkgs && i < MC_PKG_MAX; i++) {
        if (g_pkg.pkgs[i].used && strcmp(g_pkg.pkgs[i].sm.id, id) == 0) {
            return &g_pkg.pkgs[i];
        }
    }
    return NULL;
}

/* Registers a checked package in slot @p p (marks it used). */
mc_err_t pkg_activate_locked(pkg_t *p)
{
    p->used = true;
    p->registered = false;
    if (p->state != MC_PKG_READY) {
        MC_LOGW(TAG, "%s %s needs OS ABI %s, not started", p->sm.id, p->sm.version, p->sm.os_min);
        return MC_OK;
    }
    if (p->sm.type != MC_SPORE_TYPE_APP) {
        MC_LOGI(TAG, "%s %s: %s %s", p->sm.id, p->sm.version,
                p->sm.type == MC_SPORE_TYPE_LANG ? "language" : "keyboard",
                p->sm.type == MC_SPORE_TYPE_LANG ? p->sm.lang : p->sm.layout);
        return MC_OK; /* mc_lang/mc_kbd learn of it in pkg_sync_langs_locked() */
    }
    mc_err_t err = g_pkg.hooks.add ? g_pkg.hooks.add(&p->m, p->module_size, load_module) : MC_OK;
    if (err != MC_OK) {
        MC_LOGE(TAG, "%s: cannot register: %s", p->sm.id, mc_err_name(err));
        p->used = false;
        return err;
    }
    p->registered = true;
    MC_LOGI(TAG, "%s %s%s", p->sm.id, p->sm.version, p->verified ? "" : " (unsigned, developer mode)");
    return MC_OK;
}

/* Unregisters a package and frees its slot. MC_ERR_INVALID_STATE while it runs. */
mc_err_t pkg_deactivate_locked(pkg_t *p)
{
    if (p->registered && g_pkg.hooks.remove) {
        mc_err_t err = g_pkg.hooks.remove(p->sm.id);
        if (err == MC_ERR_INVALID_STATE) {
            return err;
        }
    }
    p->registered = false;
    p->used = false;
    pkg_free(p->strings);
    p->strings = NULL;
    p->strings_len = 0;
    p->strings_tried = false;
    return MC_OK;
}

/* ---- language packs and texts of apps ------------------------------------ */

/* The ready language or keyboard pack for @p code (the first in id order). */
static pkg_t *kind_pack_locked(mc_spore_type_t type, const char *code)
{
    for (size_t i = 0; g_pkg.pkgs && i < MC_PKG_MAX; i++) {
        pkg_t *p = &g_pkg.pkgs[i];
        if (p->used && p->sm.type == type && p->state == MC_PKG_READY &&
            strcmp(type == MC_SPORE_TYPE_LANG ? p->sm.lang : p->sm.layout, code) == 0) {
            return p;
        }
    }
    return NULL;
}

static pkg_t *lang_pack_locked(const char *code)
{
    return kind_pack_locked(MC_SPORE_TYPE_LANG, code);
}

/* Where the files of the language and keyboard packs lie. mc_lang and mc_kbd
 * read them while others hold the UI lock (the keyboard builds its keys on
 * the UI thread), and g_pkg.mutex is taken before the UI lock elsewhere: so
 * reading must not need g_pkg.mutex. A copy under its own lock, refreshed by
 * pkg_sync_langs_locked(); lock order g_pkg.mutex -> s_files_mutex. */
typedef struct {
    uint8_t type; /* mc_spore_type_t, 0 = unused */
    char code[MC_KBD_CODE_MAX];
    char path[MC_FS_PATH_MAX];
    uint8_t asset_count;
    pkg_asset_t assets[PKG_ASSETS_MAX];
} pack_files_t;

static mc_mutex_t s_files_mutex;
static pack_files_t s_files[MC_LANG_PACKS_MAX + MC_KBD_PACKS_MAX];

/* ctx of a pack source: its package type. */
static mc_err_t lang_locate(void *ctx, const char *code, const char *file, char path[MC_FS_PATH_MAX], uint32_t *off,
                            uint32_t *size)
{
    mc_err_t err = MC_ERR_NOT_FOUND;
    uint8_t type = (uint8_t)(uintptr_t)ctx;
    mc_mutex_lock(&s_files_mutex);
    for (size_t i = 0; i < sizeof(s_files) / sizeof(s_files[0]) && err == MC_ERR_NOT_FOUND; i++) {
        const pack_files_t *f = &s_files[i];
        if (f->type != type || strcmp(f->code, code) != 0) {
            continue;
        }
        for (size_t a = 0; a < f->asset_count; a++) {
            if (strcmp(f->assets[a].name, file) == 0) {
                snprintf(path, MC_FS_PATH_MAX, "%s", f->path);
                *off = f->assets[a].offset;
                *size = f->assets[a].size;
                err = MC_OK;
            }
        }
        break;
    }
    mc_mutex_unlock(&s_files_mutex);
    return err;
}

/* Refreshes s_files from the table. Caller holds g_pkg.mutex. */
static void files_refresh_locked(void)
{
    size_t n = 0;
    mc_mutex_lock(&s_files_mutex);
    memset(s_files, 0, sizeof(s_files));
    for (size_t i = 0; g_pkg.pkgs && i < MC_PKG_MAX && n < sizeof(s_files) / sizeof(s_files[0]); i++) {
        const pkg_t *p = &g_pkg.pkgs[i];
        if (!p->used || p->sm.type == MC_SPORE_TYPE_APP) {
            continue;
        }
        const char *code = p->sm.type == MC_SPORE_TYPE_LANG ? p->sm.lang : p->sm.layout;
        if (kind_pack_locked(p->sm.type, code) != p) {
            continue; /* not ready, or a second pack for the same code */
        }
        pack_files_t *f = &s_files[n++];
        f->type = (uint8_t)p->sm.type;
        snprintf(f->code, sizeof(f->code), "%s", code);
        snprintf(f->path, sizeof(f->path), "%s", p->path);
        f->asset_count = p->asset_count;
        memcpy(f->assets, p->assets, sizeof(f->assets));
    }
    mc_mutex_unlock(&s_files_mutex);
}

static mc_err_t lang_size(void *ctx, const char *code, const char *file, uint32_t *size)
{
    char path[MC_FS_PATH_MAX];
    uint32_t off;
    return lang_locate(ctx, code, file, path, &off, size);
}

static mc_err_t lang_read(void *ctx, const char *code, const char *file, void *buf, size_t size)
{
    char path[MC_FS_PATH_MAX];
    uint32_t off, len;
    size_t got = 0;
    mc_err_t err = lang_locate(ctx, code, file, path, &off, &len);
    if (err == MC_OK && size > len) {
        err = MC_ERR_INVALID_ARG;
    }
    if (err == MC_OK) {
        err = mc_fs_read_at(path, off, buf, size, &got);
    }
    return err == MC_OK && got != size ? MC_ERR_IO : err;
}

void pkg_sync_langs_locked(void)
{
    files_refresh_locked();
    /* Packs mc_lang knows that are gone now. */
    char gone[MC_LANG_PACKS_MAX][MC_LANG_CODE_MAX];
    size_t n_gone = 0;
    mc_lang_info_t info;
    for (size_t i = 0; mc_lang_info(i, &info) == MC_OK; i++) {
        if (!info.builtin && !lang_pack_locked(info.code) && n_gone < MC_LANG_PACKS_MAX) {
            snprintf(gone[n_gone++], MC_LANG_CODE_MAX, "%s", info.code);
        }
    }
    for (size_t i = 0; i < n_gone; i++) {
        mc_lang_pack_remove(gone[i]);
    }
    for (size_t i = 0; g_pkg.pkgs && i < MC_PKG_MAX; i++) {
        pkg_t *p = &g_pkg.pkgs[i];
        if (!p->used || p->sm.type != MC_SPORE_TYPE_LANG || lang_pack_locked(p->sm.lang) != p) {
            continue;
        }
        /* The same version and size again keeps the loaded texts. */
        uint32_t stamp = mc_crc32(p->pkg_size, p->sm.version, strlen(p->sm.version));
        mc_lang_source_t src = {.size = lang_size,
                                .read = lang_read,
                                .ctx = (void *)(uintptr_t)MC_SPORE_TYPE_LANG,
                                .stamp = stamp,
                                .keyboard = p->sm.layout};
        mc_err_t err = mc_lang_pack_add(p->sm.lang, p->sm.lang_name, &src);
        if (err != MC_OK) {
            MC_LOGE(TAG, "%s: language %s not added: %s", p->sm.id, p->sm.lang, mc_err_name(err));
        }
    }

    /* The same for keyboard packs and mc_kbd. */
    char kgone[MC_KBD_PACKS_MAX][MC_KBD_CODE_MAX];
    size_t n_kgone = 0;
    mc_kbd_info_t kinfo;
    for (size_t i = 0; mc_kbd_info(i, &kinfo) == MC_OK; i++) {
        if (!kinfo.builtin && !kind_pack_locked(MC_SPORE_TYPE_KEYBOARD, kinfo.code) && n_kgone < MC_KBD_PACKS_MAX) {
            snprintf(kgone[n_kgone++], MC_KBD_CODE_MAX, "%s", kinfo.code);
        }
    }
    for (size_t i = 0; i < n_kgone; i++) {
        mc_kbd_pack_remove(kgone[i]);
    }
    for (size_t i = 0; g_pkg.pkgs && i < MC_PKG_MAX; i++) {
        pkg_t *p = &g_pkg.pkgs[i];
        if (!p->used || p->sm.type != MC_SPORE_TYPE_KEYBOARD ||
            kind_pack_locked(MC_SPORE_TYPE_KEYBOARD, p->sm.layout) != p) {
            continue;
        }
        uint32_t stamp = mc_crc32(p->pkg_size, p->sm.version, strlen(p->sm.version));
        mc_kbd_source_t src = {.size = lang_size,
                               .read = lang_read,
                               .ctx = (void *)(uintptr_t)MC_SPORE_TYPE_KEYBOARD,
                               .stamp = stamp};
        mc_err_t err = mc_kbd_pack_add(p->sm.layout, p->sm.layout_name, &src);
        if (err != MC_OK) {
            MC_LOGE(TAG, "%s: keyboard %s not added: %s", p->sm.id, p->sm.layout, mc_err_name(err));
        }
    }
}

/* Copies the app's strings.txt into its slot (once); false if it has none. */
static bool app_strings_locked(pkg_t *p)
{
    if (p->strings || p->strings_tried) {
        return p->strings != NULL;
    }
    p->strings_tried = true;
    if (p->unpacked) {
        /* Developer mode: assets/strings.txt next to app.json. */
        char path[MC_FS_PATH_MAX];
        mc_fs_stat_t st;
        size_t got = 0;
        if (!pkg_path(path, p->sm.id, "assets/strings.txt") || mc_fs_stat(path, &st) != MC_OK || st.is_dir ||
            st.size == 0 || st.size > PKG_STRINGS_MAX) {
            return false;
        }
        char *buf = pkg_alloc(st.size + 1);
        if (buf && mc_fs_read_file(path, buf, st.size, &got) == MC_OK && got == st.size) {
            buf[got] = '\0';
            p->strings = buf;
            p->strings_len = (uint32_t)got;
            return true;
        }
        pkg_free(buf);
        return false;
    }
    for (size_t i = 0; i < p->asset_count; i++) {
        const pkg_asset_t *a = &p->assets[i];
        if (strcmp(a->name, "strings.txt") != 0) {
            continue;
        }
        if (a->size == 0 || a->size > PKG_STRINGS_MAX) {
            MC_LOGW(TAG, "%s: strings.txt empty or larger than %u bytes", p->sm.id, (unsigned)PKG_STRINGS_MAX);
            return false;
        }
        char *buf = pkg_alloc(a->size + 1);
        size_t got = 0;
        if (buf && mc_fs_read_at(p->path, a->offset, buf, a->size, &got) == MC_OK && got == a->size) {
            buf[a->size] = '\0';
            p->strings = buf;
            p->strings_len = a->size;
            return true;
        }
        pkg_free(buf);
        MC_LOGW(TAG, "%s: strings.txt not readable", p->sm.id);
    }
    return false;
}

mc_err_t mc_pkg_app_text(const char *app_id, const char *key, char *buf, size_t size)
{
    if (!app_id || !key || !buf || !size) {
        return MC_ERR_INVALID_ARG;
    }
    buf[0] = '\0';
    const char *pack = mc_lang_pack_text(app_id, key);
    if (pack) {
        mc_text_copy(buf, size, pack);
        return MC_OK;
    }
    char lang[MC_LANG_CODE_MAX];
    mc_lang_code(lang);
    const char *chain[] = {lang, "en", "de"};
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_mutex_lock(&g_pkg.mutex);
    pkg_t *p = pkg_find_locked(app_id);
    if (p && p->sm.type == MC_SPORE_TYPE_APP && app_strings_locked(p)) {
        for (size_t i = 0; i < 3 && err != MC_OK; i++) {
            err = mc_lang_text_find(p->strings, p->strings_len, chain[i], key, buf, size);
        }
    }
    mc_mutex_unlock(&g_pkg.mutex);
    return err;
}

pkg_t *pkg_free_slot_locked(void)
{
    for (size_t i = 0; g_pkg.pkgs && i < MC_PKG_MAX; i++) {
        if (!g_pkg.pkgs[i].used) {
            return &g_pkg.pkgs[i];
        }
    }
    return NULL;
}

typedef struct {
    char (*ids)[MC_APP_ID_MAX];
    size_t count;
    size_t max;
} id_list_t;

static bool collect(void *ctx, const char *name, const mc_fs_stat_t *st)
{
    id_list_t *l = ctx;
    if (st->is_dir && mc_app_id_valid(name) && l->count < l->max) {
        snprintf(l->ids[l->count++], MC_APP_ID_MAX, "%s", name);
    }
    return true;
}

static int cmp_id(const void *a, const void *b)
{
    return strcmp(a, b);
}

mc_err_t mc_pkg_scan(void)
{
    if (!g_pkg.ready) {
        return MC_ERR_INVALID_STATE;
    }
    id_list_t list = {.max = MC_PKG_MAX};
    list.ids = pkg_alloc(sizeof(*list.ids) * list.max);
    if (!list.ids) {
        return MC_ERR_NO_MEM;
    }
    mc_err_t err = MC_OK;
    if (mc_fs_mounted("sd")) {
        err = mc_fs_list(MC_PKG_APPS_DIR, collect, &list);
        if (err == MC_ERR_NOT_FOUND) {
            err = MC_OK; /* no apps yet */
        }
        qsort(list.ids, list.count, sizeof(*list.ids), cmp_id);
    }

    mc_mutex_lock(&g_pkg.mutex);
    for (size_t i = 0; i < MC_PKG_MAX; i++) {
        pkg_t *p = &g_pkg.pkgs[i];
        if (p->used && pkg_deactivate_locked(p) != MC_OK) {
            MC_LOGW(TAG, "%s runs, kept as it is", p->sm.id);
        }
    }
    pkg_t *tmp = pkg_alloc(sizeof(*tmp));
    for (size_t i = 0; tmp && i < list.count; i++) {
        if (pkg_find_locked(list.ids[i])) {
            continue; /* still running */
        }
        if (pkg_recover_update(list.ids[i]) != MC_OK || pkg_check_dir(list.ids[i], tmp) != MC_OK) {
            continue;
        }
        pkg_t *slot = pkg_free_slot_locked();
        if (!slot) {
            MC_LOGE(TAG, "more than %d apps, %s skipped", MC_PKG_MAX, list.ids[i]);
            break;
        }
        pkg_copy(slot, tmp);
        pkg_activate_locked(slot);
    }
    pkg_sync_langs_locked();
    mc_mutex_unlock(&g_pkg.mutex);
    mc_lang_restore(); /* outside the lock: it reads packs and calls listeners */
    mc_kbd_restore();
    if (!tmp) {
        err = MC_ERR_NO_MEM;
    }
    pkg_free(tmp);
    pkg_free(list.ids);
    return err;
}

static void fill_info(const pkg_t *p, mc_pkg_info_t *out)
{
    memset(out, 0, sizeof(*out));
    snprintf(out->id, sizeof(out->id), "%s", p->sm.id);
    snprintf(out->name, sizeof(out->name), "%s", p->sm.name);
    snprintf(out->version, sizeof(out->version), "%s", p->sm.version);
    out->caps = p->m.caps;
    out->size_kib = (p->pkg_size + 1023) / 1024;
    out->state = p->state;
    out->verified = p->verified;
    out->has_prev = p->has_prev;
}

size_t mc_pkg_count(void)
{
    size_t n = 0;
    if (!g_pkg.ready) {
        return 0;
    }
    mc_mutex_lock(&g_pkg.mutex);
    for (size_t i = 0; i < MC_PKG_MAX; i++) {
        n += g_pkg.pkgs[i].used;
    }
    mc_mutex_unlock(&g_pkg.mutex);
    return n;
}

mc_err_t mc_pkg_info(size_t i, mc_pkg_info_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    if (!g_pkg.ready) {
        return MC_ERR_NOT_FOUND;
    }
    /* In id order: pick the i-th smallest id. */
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_mutex_lock(&g_pkg.mutex);
    for (size_t k = 0; k < MC_PKG_MAX; k++) {
        const pkg_t *p = &g_pkg.pkgs[k];
        if (!p->used) {
            continue;
        }
        size_t smaller = 0;
        for (size_t j = 0; j < MC_PKG_MAX; j++) {
            smaller += g_pkg.pkgs[j].used && strcmp(g_pkg.pkgs[j].sm.id, p->sm.id) < 0;
        }
        if (smaller == i) {
            fill_info(p, out);
            err = MC_OK;
            break;
        }
    }
    mc_mutex_unlock(&g_pkg.mutex);
    return err;
}

mc_err_t mc_pkg_find(const char *app_id, mc_pkg_info_t *out)
{
    if (!out || !app_id) {
        return MC_ERR_INVALID_ARG;
    }
    if (!g_pkg.ready) {
        return MC_ERR_NOT_FOUND;
    }
    mc_mutex_lock(&g_pkg.mutex);
    const pkg_t *p = pkg_find_locked(app_id);
    if (p) {
        fill_info(p, out);
    }
    mc_mutex_unlock(&g_pkg.mutex);
    return p ? MC_OK : MC_ERR_NOT_FOUND;
}

bool mc_pkg_dev_mode(void)
{
    if (!g_pkg.ready) {
        return false;
    }
    mc_mutex_lock(&g_pkg.mutex);
    bool on = g_pkg.dev_mode;
    mc_mutex_unlock(&g_pkg.mutex);
    return on;
}

mc_err_t mc_pkg_set_dev_mode(bool on)
{
    if (!g_pkg.ready) {
        return MC_ERR_INVALID_STATE;
    }
    uint8_t v = on;
    mc_err_t err = mc_settings_set(OWNER, "devmode", &v, 1);
    if (err != MC_OK) {
        return err;
    }
    mc_mutex_lock(&g_pkg.mutex);
    bool changed = g_pkg.dev_mode != on;
    g_pkg.dev_mode = on;
    mc_mutex_unlock(&g_pkg.mutex);
    if (changed) {
        MC_LOGI(TAG, "developer mode %s", on ? "on" : "off");
        return mc_pkg_scan();
    }
    return MC_OK;
}

/* Language listener: names and descriptions of the packages in the new
 * language (app.json "i18n"); the shell shows them when it rebuilds. */
static void pkg_lang_changed(void *ctx)
{
    (void)ctx;
    mc_spore_manifest_t *sm = pkg_alloc(sizeof(*sm));
    mc_spore_dir_t *dir = pkg_alloc(sizeof(*dir));
    mc_mutex_lock(&g_pkg.mutex);
    for (size_t i = 0; sm && dir && i < MC_PKG_MAX; i++) {
        pkg_t *p = &g_pkg.pkgs[i];
        if (!p->used) {
            continue;
        }
        char path[MC_FS_PATH_MAX];
        mc_err_t err;
        if (p->unpacked) {
            err = pkg_path(path, p->sm.id, "app.json") ? read_manifest(path, NULL, sm) : MC_ERR_INVALID_ARG;
        } else {
            err = mc_spore_open(pkg_read_exact, p->path, p->pkg_size, dir);
            if (err == MC_OK) {
                err = read_manifest(p->path, dir, sm);
            }
        }
        if (err != MC_OK || strcmp(sm->id, p->sm.id) != 0) {
            continue; /* changed on the card: the next scan sorts it out */
        }
        bool ui = mc_display_ready(); /* the shell reads names under the UI lock */
        if (ui) {
            mc_display_ui_lock();
        }
        memcpy(p->sm.name, sm->name, sizeof(p->sm.name));
        memcpy(p->sm.description, sm->description, sizeof(p->sm.description));
        if (ui) {
            mc_display_ui_unlock();
        }
    }
    mc_mutex_unlock(&g_pkg.mutex);
    pkg_free(dir);
    pkg_free(sm);
}

mc_err_t mc_pkg_init(const mc_pkg_config_t *cfg)
{
    if (g_pkg.ready) {
        return MC_ERR_INVALID_STATE;
    }
    if (!cfg || cfg->key_count > MC_PKG_MAX_KEYS || (cfg->key_count && !cfg->keys)) {
        return MC_ERR_INVALID_ARG;
    }
    mc_mem_quota_init(&g_pkg.quota, OWNER, 0, PKG_QUOTA);
    g_pkg.pkgs = pkg_alloc(sizeof(pkg_t) * MC_PKG_MAX);
    if (!g_pkg.pkgs) {
        return MC_ERR_NO_MEM;
    }
    memset(g_pkg.pkgs, 0, sizeof(pkg_t) * MC_PKG_MAX);
    for (size_t i = 0; i < cfg->key_count; i++) {
        memcpy(g_pkg.keys[i], cfg->keys[i], MC_ED25519_PK_LEN);
    }
    g_pkg.key_count = cfg->key_count;
    g_pkg.hooks = cfg->hooks;
    uint8_t v = 0;
    size_t len = 1;
    g_pkg.dev_mode = mc_settings_get(OWNER, "devmode", &v, &len) == MC_OK && len == 1 && v;
    mc_mutex_init(&g_pkg.mutex);
    mc_mutex_init(&s_files_mutex);
    g_pkg.ready = true;
    mc_lang_add_listener(pkg_lang_changed, NULL); /* before the shell's: names are ready when it rebuilds */
    return MC_OK;
}
