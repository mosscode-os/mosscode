/*
 * Package manager (L5): WebAssembly apps on the microSD card.
 *
 *   /sd/apps/<id>/app.spore   signed package (see mc_spore.h)
 *   /sd/apps/<id>/app.sig     Ed25519 signature of its SHA-256, in hex
 *   /sd/apps/<id>/.prev/      the version before the last update
 *   /sd/apps/<id>/app.json    developer mode only: an unpacked app
 *   /sd/apps/<id>/<entry>     (app.json + module, no signature)
 *
 * A package counts only with a signature of a trusted key; in developer
 * mode unsigned packages and unpacked apps load too. Apps whose os_min is
 * newer than the gate ABI are listed as "needs update" but not started.
 * The module is read again when the app starts and must match the hash
 * taken when it was checked.
 *
 * Language packs ("type": "lang" in app.json) lie there as well; they are
 * not apps but are handed to mc_lang.
 *
 * The package manager does not know the shell or the WebAssembly host:
 * boot connects them through hooks.
 */
#pragma once

#include "mc_gate.h"
#include "mc_spore.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_PKG_MAX 24
#define MC_PKG_APPS_DIR "/sd/apps"
#define MC_PKG_MAX_SIZE (4u * 1024u * 1024u) /* bytes of one package */
#define MC_PKG_MAX_KEYS 4

/** Reads the module of an app into @p buf (exactly @p size bytes). */
typedef mc_err_t (*mc_pkg_load_t)(const char *app_id, void *buf, size_t size);

typedef struct {
    /* Makes an app startable (WebAssembly host + shell). */
    mc_err_t (*add)(const mc_app_manifest_t *manifest, uint32_t module_size, mc_pkg_load_t load);
    /* Forgets it again; MC_ERR_INVALID_STATE while it runs. */
    mc_err_t (*remove)(const char *app_id);
} mc_pkg_hooks_t;

typedef struct {
    const uint8_t (*keys)[MC_ED25519_PK_LEN]; /* trusted catalog keys */
    size_t key_count;
    mc_pkg_hooks_t hooks;
} mc_pkg_config_t;

typedef enum {
    MC_PKG_READY = 0,     /* registered, can be started */
    MC_PKG_NEEDS_UPDATE,  /* os_min newer than this OS */
} mc_pkg_state_t;

typedef struct {
    char id[MC_APP_ID_MAX];
    char name[MC_SPORE_APP_NAME_MAX];
    char version[MC_SPORE_VERSION_MAX];
    mc_caps_t caps;
    uint32_t size_kib;
    mc_pkg_state_t state;
    bool verified;   /* signed by a trusted key (else developer mode) */
    bool has_prev;   /* an older version is kept for a rollback */
} mc_pkg_info_t;

mc_err_t mc_pkg_init(const mc_pkg_config_t *cfg);

/**
 * Reads /sd/apps again: apps that are gone or changed are removed (unless
 * they run), new ones added. Without a card only running apps stay.
 */
mc_err_t mc_pkg_scan(void);

size_t mc_pkg_count(void);

/** Package number @p i in id order. MC_ERR_NOT_FOUND past the end. */
mc_err_t mc_pkg_info(size_t i, mc_pkg_info_t *out);

/** Looks up an installed package by id. */
mc_err_t mc_pkg_find(const char *app_id, mc_pkg_info_t *out);

/* App store (see mc_gate.h: mc_gate_store_*). Catalog in /sd/store/index.json
 * with index.json.sig; the packages it names lie next to it (the last part
 * of their url), until there is a download. */
mc_err_t mc_pkg_store_load(mc_store_info_t *out);
mc_err_t mc_pkg_store_entry(uint32_t i, mc_store_entry_t *out);
mc_err_t mc_pkg_store_installed(uint32_t i, mc_store_entry_t *out);
mc_err_t mc_pkg_store_install(const char *id);
mc_err_t mc_pkg_store_remove(const char *id, bool keep_data);
/* Puts the version before the last update back (it is checked like any
 * install); the current one becomes the previous, so this can be undone. */
mc_err_t mc_pkg_store_rollback(const char *id);

/* Downloads (gate ABI 0.23): the catalog comes from MC_PKG_STORE_URL_DEFAULT
 * or a stored address (index.json and index.json.sig there); it replaces the
 * one on the card only if its signature is valid and it is not older.
 * Installing downloads a missing package next to it first. */
#define MC_PKG_STORE_URL_DEFAULT "https://github.com/mosscode-os/spores/releases/latest/download"
mc_err_t mc_pkg_store_refresh(void);
void mc_pkg_store_url(char *out, size_t size);
mc_err_t mc_pkg_store_set_url(const char *url);

/** Developer mode (stored): also load unsigned apps. Rescans when it changes. */
/** Files an app brought in its package (assets/<name>), read only. Names are
 *  plain file names; MC_ERR_NOT_FOUND for unknown apps or names. */
mc_err_t mc_pkg_asset_read(const char *app_id, const char *name, uint32_t offset, void *buf, size_t size,
                           size_t *got);
mc_err_t mc_pkg_asset_size(const char *app_id, const char *name, uint32_t *size);

/** Text @p key for an app in the active language: language pack, then the
 *  app's assets/strings.txt (active language, en, de). MC_ERR_NOT_FOUND if
 *  none has it. */
mc_err_t mc_pkg_app_text(const char *app_id, const char *key, char *buf, size_t size);

bool mc_pkg_dev_mode(void);
mc_err_t mc_pkg_set_dev_mode(bool on);

#ifdef __cplusplus
}
#endif
