#pragma once

#include "mc_mem.h"
#include "mc_mutex.h"
#include "mc_pkg.h"
#include "mc_fs.h"

#define PKG_CHUNK 4096
#define PKG_CATALOG_MAX 64              /* entries kept from the catalog */
#define PKG_CATALOG_BYTES (128u * 1024u) /* largest index.json */
#define PKG_STORE_DIR "/sd/store"
#define PKG_DATA_DIR "/sd/data"
#define PKG_QUOTA (512u * 1024u) /* table, catalog and buffers (PSRAM) */
#define PKG_ASSETS_MAX 8          /* files in assets/ of a package */
#define PKG_ASSET_NAME_MAX 48     /* incl. NUL, without "assets/" */
#define PKG_STRINGS_MAX (32u * 1024u) /* assets/strings.txt of an app */

typedef struct {
    char name[PKG_ASSET_NAME_MAX];
    uint32_t offset; /* in the package file */
    uint32_t size;
} pkg_asset_t;

typedef struct {
    bool used;
    bool registered; /* known to the shell */
    mc_spore_manifest_t sm;
    mc_app_manifest_t m; /* points into sm */
    char path[MC_FS_PATH_MAX]; /* file that holds the module */
    uint32_t module_off;
    uint32_t module_size;
    uint8_t module_hash[MC_SHA256_LEN];
    uint32_t pkg_size;
    mc_pkg_state_t state;
    bool verified;
    bool has_prev;
    char prev_version[16]; /* version of the kept previous package, "" if unreadable */
    bool unpacked;   /* developer mode: app.json, module and assets/ as files */
    uint8_t asset_count;
    pkg_asset_t assets[PKG_ASSETS_MAX];
    char *strings;     /* assets/strings.txt, read on the first text (NUL-terminated) */
    uint32_t strings_len;
    bool strings_tried;
} pkg_t;

typedef struct {
    bool ready;
    bool dev_mode; /* under mutex */
    mc_mutex_t mutex; /* table, scans and installs */
    mc_mem_quota_t quota;
    pkg_t *pkgs; /* MC_PKG_MAX */
    uint8_t keys[MC_PKG_MAX_KEYS][MC_ED25519_PK_LEN];
    size_t key_count;
    mc_pkg_hooks_t hooks;
    /* last loaded catalog (under mutex) */
    mc_spore_catalog_t cat;
    mc_spore_catalog_entry_t *entries; /* PKG_CATALOG_MAX */
} pkg_state_t;

extern pkg_state_t g_pkg;

void *pkg_alloc(size_t size);
void pkg_free(void *p);
mc_err_t pkg_read_exact(void *path, uint32_t off, void *buf, size_t len);
mc_err_t pkg_hash_range(const char *path, uint32_t off, uint32_t len, uint8_t out[MC_SHA256_LEN], uint32_t *crc);
mc_err_t pkg_read_sig(const char *path, uint8_t sig[MC_ED25519_SIG_LEN]);
bool pkg_key_trusted_sig(const uint8_t sig[MC_ED25519_SIG_LEN], const void *msg, size_t len);
bool pkg_verify_file(const char *spore, const char *sig_path);
/* Checks a package file and fills p (manifest, module location and hash). */
mc_err_t pkg_check_spore(pkg_t *p, const char *spore, bool verified);
mc_err_t pkg_make_manifest(pkg_t *p);
/* "/sd/apps/<id>[/<file>]"; false if too long. */
bool pkg_path(char out[MC_FS_PATH_MAX], const char *id, const char *file);

/* Checks /sd/apps/<id> and fills p. */
mc_err_t pkg_check_dir(const char *id, pkg_t *p);
/* Recover an interrupted store installation before opening its files. */
mc_err_t pkg_recover_update(const char *id);

/* Copies a checked package into its slot; the manifest then points into the slot. */
void pkg_copy(pkg_t *dst, const pkg_t *src);

/* Callers hold g_pkg.mutex. */
pkg_t *pkg_find_locked(const char *id);
pkg_t *pkg_free_slot_locked(void);
mc_err_t pkg_activate_locked(pkg_t *p);
mc_err_t pkg_deactivate_locked(pkg_t *p);
/* Tells mc_lang which language packs there are (after scans, installs, removals). */
void pkg_sync_langs_locked(void);
