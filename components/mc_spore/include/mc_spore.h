/*
 * App package format (L0), shared by the OS and the `spore` tool.
 *
 * A package "<id>-<version>.spore" is a ZIP whose entries are stored
 * uncompressed: app.json (manifest), the entry module (app.wasm) and
 * optional assets. The reader is strict: no comment, no ZIP64, no
 * encryption, no duplicate or overlapping entries, names from
 * [A-Za-z0-9._-] in at most two levels. Signatures are Ed25519 over the
 * SHA-256 of the whole package; the catalog index.json is signed as a whole.
 */
#pragma once

#include "mc_base.h"
#include "mc_crypto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_SPORE_MAX_ENTRIES 16
#define MC_SPORE_NAME_MAX 64
#define MC_SPORE_MAX_CAPS 16
#define MC_SPORE_CAP_MAX 16       /* one capability name incl. NUL */
#define MC_SPORE_APP_NAME_MAX 32  /* display name incl. NUL */
#define MC_SPORE_VERSION_MAX 16
#define MC_SPORE_DATA_KIB_DEFAULT (64u * 1024u)   /* 64 MiB */
#define MC_SPORE_DATA_KIB_MAX (4u * 1024u * 1024u) /* 4 GiB */
#define MC_SPORE_DESC_MAX 200
#define MC_SPORE_URL_MAX 192
#define MC_SPORE_MANIFEST_MAX 4096 /* bytes of app.json */
#define MC_SPORE_LANG_MAX 8        /* language code incl. NUL ("de", "pt-br") */
#define MC_SPORE_LANG_NAME_MAX 32  /* name of a language in itself, "Polski" */
#define MC_SPORE_LAYOUT_MAX 16     /* keyboard layout code incl. NUL ("fr-azerty") */

typedef enum {
    MC_SPORE_TYPE_APP = 0, /* a WebAssembly app */
    MC_SPORE_TYPE_LANG,    /* a language pack: assets only, no module, no capabilities */
    MC_SPORE_TYPE_KEYBOARD, /* a keyboard layout: assets only (layout.txt), no module, no capabilities */
} mc_spore_type_t;

/* ---- ZIP container ------------------------------------------------------- */

/** Reads exactly @p len bytes at @p off. */
typedef mc_err_t (*mc_spore_read_t)(void *ctx, uint32_t off, void *buf, size_t len);

typedef struct {
    char name[MC_SPORE_NAME_MAX];
    uint32_t offset; /* of the data in the package */
    uint32_t size;
    uint32_t crc32;
} mc_spore_entry_t;

typedef struct {
    mc_spore_entry_t entries[MC_SPORE_MAX_ENTRIES];
    size_t count;
} mc_spore_dir_t;

/** Reads the directory of a package of @p size bytes. MC_ERR_INVALID_ARG if malformed. */
mc_err_t mc_spore_open(mc_spore_read_t read, void *ctx, uint32_t size, mc_spore_dir_t *out);

const mc_spore_entry_t *mc_spore_find(const mc_spore_dir_t *dir, const char *name);

/** Reads a whole entry and checks its CRC. MC_ERR_BUF_TOO_SMALL if it does not fit. */
mc_err_t mc_spore_read_entry(mc_spore_read_t read, void *ctx, const mc_spore_entry_t *e, void *buf, size_t size);

uint32_t mc_crc32(uint32_t crc, const void *data, size_t len);

typedef struct {
    const char *name;
    const void *data;
    size_t size;
} mc_spore_file_t;

/** Writes a package with stored entries into @p out (tools, tests). */
mc_err_t mc_spore_build(const mc_spore_file_t *files, size_t count, uint8_t *out, size_t cap, size_t *len);

/* ---- manifest (app.json) ------------------------------------------------- */

typedef struct {
    char id[MC_APP_ID_MAX];
    mc_spore_type_t type;              /* "type": "app" (default) or "lang" */
    char name[MC_SPORE_APP_NAME_MAX];
    char version[MC_SPORE_VERSION_MAX];
    char os_min[MC_SPORE_VERSION_MAX]; /* "MAJOR.MINOR" of the gate ABI */
    char lang[MC_SPORE_LANG_MAX];      /* language packs: code and name */
    char lang_name[MC_SPORE_LANG_NAME_MAX];
    char layout[MC_SPORE_LAYOUT_MAX];  /* keyboard packs: their layout; language packs: the one they suggest */
    char layout_name[MC_SPORE_LANG_NAME_MAX]; /* keyboard packs */
    char entry[MC_SPORE_NAME_MAX];     /* default "app.wasm" */
    char caps[MC_SPORE_MAX_CAPS][MC_SPORE_CAP_MAX];
    size_t cap_count;
    uint32_t psram_kib;
    uint32_t stack_kib;                /* default 8 */
    uint32_t data_kib;                 /* data folder on the SD card, default MC_SPORE_DATA_KIB_DEFAULT */
    char refresh[8];                   /* "text" (default) or "image" */
    char icon[16];                     /* optional icon name, "" = none */
    char category[24];                 /* optional, for the store */
    char description[MC_SPORE_DESC_MAX];
} mc_spore_manifest_t;

/**
 * Parses and checks app.json. MC_ERR_INVALID_ARG names no field; see the log.
 * Name and description come in language @p lang if "i18n" has it (then
 * English unless @p lang is "de", then the plain fields):
 *     "i18n": {"en": {"name": "Counter", "description": "..."}}
 * NULL for @p lang: the plain fields.
 */
mc_err_t mc_spore_manifest_parse(const char *json, size_t len, const char *lang, mc_spore_manifest_t *out);

/** True for a language code as in "lang" and "i18n": [a-z]{2,3}, optionally "-" and [a-z0-9]. */
bool mc_spore_lang_valid(const char *code);

/** True if both manifests ask for the same capabilities (order ignored). */
bool mc_spore_same_caps(const char (*a)[MC_SPORE_CAP_MAX], size_t na, const char (*b)[MC_SPORE_CAP_MAX], size_t nb);

/** Checks "MAJOR.MINOR.PATCH" (no leading zeros, no suffix). */
bool mc_spore_version_valid(const char *v);

/** Compares two valid versions: <0, 0, >0. */
int mc_spore_version_cmp(const char *a, const char *b);

/** True if an app with os_min "MAJOR.MINOR" runs on gate ABI major.minor. */
bool mc_spore_abi_ok(const char *os_min, int abi_major, int abi_minor);

/* ---- catalog (index.json) ------------------------------------------------ */

typedef struct {
    char id[MC_APP_ID_MAX];
    mc_spore_type_t type;
    char lang[MC_SPORE_LANG_MAX]; /* language packs */
    char layout[MC_SPORE_LAYOUT_MAX]; /* keyboard packs */
    char name[MC_SPORE_APP_NAME_MAX];
    char version[MC_SPORE_VERSION_MAX];
    char os_min[MC_SPORE_VERSION_MAX];
    char caps[MC_SPORE_MAX_CAPS][MC_SPORE_CAP_MAX];
    size_t cap_count;
    uint32_t size_kib;
    char category[24];
    char description[MC_SPORE_DESC_MAX];
    char url[MC_SPORE_URL_MAX];
    uint8_t sha256[MC_SHA256_LEN];
    uint8_t sig[MC_ED25519_SIG_LEN];
} mc_spore_catalog_entry_t;

typedef struct {
    char name[32];
    int64_t timestamp; /* seconds since 1970, must grow with every release */
    size_t count;      /* entries filled */
    size_t total;      /* entries in the file (may exceed the array) */
} mc_spore_catalog_t;

/**
 * Parses a catalog into @p entries (at most @p max). Entries with errors are
 * skipped and counted in total only. @p toks is scratch space for the parser.
 * Names and descriptions in @p lang as for the manifest ("type", "lang" and
 * "i18n" as in app.json).
 */
mc_err_t mc_spore_catalog_parse(const char *json, size_t len, const char *lang, mc_spore_catalog_t *cat,
                                mc_spore_catalog_entry_t *entries, size_t max, void *toks, size_t toks_size);

#ifdef __cplusplus
}
#endif
