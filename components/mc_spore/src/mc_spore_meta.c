/* Manifest (app.json) and catalog (index.json) of app packages. */
#include <stdio.h>
#include <string.h>

#include "mc_json.h"
#include "mc_log.h"
#include "mc_spore.h"

static const char *TAG = "mc_spore";

#define MANIFEST_TOKS 192 /* room for names in several languages */

static bool digits(const char *s, size_t n)
{
    if (n == 0 || n > 5 || (n > 1 && s[0] == '0')) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
    }
    return true;
}

/* "A.B" (parts = 2) or "A.B.C" (parts = 3), parts up to 5 digits. */
static bool dotted(const char *v, int parts, long out[3])
{
    if (!v) {
        return false;
    }
    for (int i = 0; i < parts; i++) {
        const char *dot = strchr(v, '.');
        size_t n = (i < parts - 1) ? (dot ? (size_t)(dot - v) : 0) : strlen(v);
        if ((i < parts - 1 && !dot) || !digits(v, n)) {
            return false;
        }
        long x = 0;
        for (size_t k = 0; k < n; k++) {
            x = x * 10 + (v[k] - '0');
        }
        out[i] = x;
        v += n + 1;
    }
    return true;
}

bool mc_spore_version_valid(const char *v)
{
    long p[3];
    return dotted(v, 3, p);
}

int mc_spore_version_cmp(const char *a, const char *b)
{
    long x[3] = {0}, y[3] = {0};
    dotted(a, 3, x);
    dotted(b, 3, y);
    for (int i = 0; i < 3; i++) {
        if (x[i] != y[i]) {
            return x[i] < y[i] ? -1 : 1;
        }
    }
    return 0;
}

bool mc_spore_abi_ok(const char *os_min, int abi_major, int abi_minor)
{
    long p[3];
    if (!dotted(os_min, 2, p)) {
        return false;
    }
    /* Same major (no breaking change), and the OS has every function. */
    return p[0] == abi_major && p[1] <= abi_minor;
}

static bool display_text_ok(const char *s)
{
    for (; *s; s++) {
        if ((unsigned char)*s < 0x20) {
            return false; /* no line breaks or tabs in names */
        }
    }
    return true;
}

static bool cap_name_ok(const char *s)
{
    if (!*s) {
        return false;
    }
    for (; *s; s++) {
        char c = *s;
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '=')) {
            return false;
        }
    }
    return true;
}

static mc_err_t get_caps(const mc_json_t *doc, int obj, char (*caps)[MC_SPORE_CAP_MAX], size_t *count)
{
    int arr = mc_json_get(doc, obj, "caps");
    *count = 0;
    if (arr < 0) {
        return MC_OK; /* no capabilities */
    }
    if (mc_json_type(doc, arr) != MC_JSON_ARRAY || doc->toks[arr].size > MC_SPORE_MAX_CAPS) {
        return MC_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < doc->toks[arr].size; i++) {
        if (mc_json_string(doc, mc_json_elem(doc, arr, i), caps[i], MC_SPORE_CAP_MAX) != MC_OK ||
            !cap_name_ok(caps[i])) {
            return MC_ERR_INVALID_ARG;
        }
        for (size_t j = 0; j < i; j++) {
            if (strcmp(caps[i], caps[j]) == 0) {
                return MC_ERR_INVALID_ARG;
            }
        }
    }
    *count = doc->toks[arr].size;
    return MC_OK;
}

static mc_err_t fail(const char *what, const char *field)
{
    MC_LOGE(TAG, "%s: bad or missing \"%s\"", what, field);
    return MC_ERR_INVALID_ARG;
}

/* Optional string member: default if missing, error if malformed. */
static mc_err_t opt_string(const mc_json_t *doc, int obj, const char *key, char *buf, size_t size, const char *def)
{
    mc_err_t err = mc_json_get_string(doc, obj, key, buf, size);
    if (err == MC_ERR_NOT_FOUND) {
        snprintf(buf, size, "%s", def);
        return MC_OK;
    }
    return err;
}

bool mc_spore_lang_valid(const char *code)
{
    if (!code) {
        return false;
    }
    size_t n = strnlen(code, MC_SPORE_LANG_MAX), i = 0;
    if (n >= MC_SPORE_LANG_MAX) {
        return false;
    }
    while (i < n && code[i] >= 'a' && code[i] <= 'z') {
        i++;
    }
    if (i < 2 || i > 3) {
        return false;
    }
    if (i == n) {
        return true;
    }
    if (code[i++] != '-' || i == n) {
        return false;
    }
    for (; i < n; i++) {
        if (!((code[i] >= 'a' && code[i] <= 'z') || (code[i] >= '0' && code[i] <= '9'))) {
            return false;
        }
    }
    return true;
}

/* Keyboard layout code: [a-z0-9-], 2..15, not starting or ending with '-' (as mc_kbd). */
static bool layout_valid(const char *c)
{
    size_t n = strnlen(c, MC_SPORE_LAYOUT_MAX);
    if (n < 2 || n >= MC_SPORE_LAYOUT_MAX || c[0] == '-' || c[n - 1] == '-') {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!((c[i] >= 'a' && c[i] <= 'z') || (c[i] >= '0' && c[i] <= '9') || c[i] == '-')) {
            return false;
        }
    }
    return true;
}

/* "type": "app" (default), "lang" or "keyboard". */
static mc_err_t get_type(const mc_json_t *doc, int obj, mc_spore_type_t *out)
{
    char type[12];
    mc_err_t err = opt_string(doc, obj, "type", type, sizeof(type), "app");
    if (err != MC_OK) {
        return err;
    }
    if (strcmp(type, "app") == 0) {
        *out = MC_SPORE_TYPE_APP;
    } else if (strcmp(type, "lang") == 0) {
        *out = MC_SPORE_TYPE_LANG;
    } else if (strcmp(type, "keyboard") == 0) {
        *out = MC_SPORE_TYPE_KEYBOARD;
    } else {
        return MC_ERR_INVALID_ARG;
    }
    return MC_OK;
}

/* Checks "i18n" ({code: {"name", "description"}}, all optional) and replaces
 * name and description with the ones for @p lang: that language, else
 * English unless lang is German, else the plain fields stay. */
static mc_err_t get_i18n(const mc_json_t *doc, int obj, const char *lang, char *name, size_t name_size, char *desc,
                         size_t desc_size)
{
    int i18n = mc_json_get(doc, obj, "i18n");
    if (i18n < 0) {
        return MC_OK;
    }
    if (mc_json_type(doc, i18n) != MC_JSON_OBJECT) {
        return MC_ERR_INVALID_ARG;
    }
    int pick = -1, english = -1;
    size_t k = (size_t)i18n + 1;
    for (uint32_t i = 0; i < doc->toks[i18n].size; i++) {
        char code[MC_SPORE_LANG_MAX], tmp[MC_SPORE_DESC_MAX];
        int val = (int)k + 1;
        if (mc_json_string(doc, (int)k, code, sizeof(code)) != MC_OK || !mc_spore_lang_valid(code) ||
            mc_json_type(doc, val) != MC_JSON_OBJECT || doc->toks[val].size > 2) {
            return MC_ERR_INVALID_ARG;
        }
        size_t members = 0;
        mc_err_t err = mc_json_get_string(doc, val, "name", tmp, name_size);
        if (err == MC_OK && (!tmp[0] || !display_text_ok(tmp))) {
            err = MC_ERR_INVALID_ARG;
        }
        members += err == MC_OK;
        if (err != MC_OK && err != MC_ERR_NOT_FOUND) {
            return MC_ERR_INVALID_ARG;
        }
        err = mc_json_get_string(doc, val, "description", tmp, desc_size);
        if (err == MC_OK && !display_text_ok(tmp)) {
            err = MC_ERR_INVALID_ARG;
        }
        members += err == MC_OK;
        if ((err != MC_OK && err != MC_ERR_NOT_FOUND) || members != doc->toks[val].size) {
            return MC_ERR_INVALID_ARG; /* unknown member */
        }
        if (lang && strcmp(code, lang) == 0) {
            pick = val;
        } else if (strcmp(code, "en") == 0) {
            english = val;
        }
        k = doc->toks[val].next;
    }
    if (pick < 0 && lang && strcmp(lang, "de") != 0) {
        pick = english;
    }
    if (pick >= 0) {
        if (mc_json_get(doc, pick, "name") >= 0) {
            mc_json_get_string(doc, pick, "name", name, name_size);
        }
        if (mc_json_get(doc, pick, "description") >= 0) {
            mc_json_get_string(doc, pick, "description", desc, desc_size);
        }
    }
    return MC_OK;
}

mc_err_t mc_spore_manifest_parse(const char *json, size_t len, const char *lang, mc_spore_manifest_t *m)
{
    if (!json || !m || len > MC_SPORE_MANIFEST_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    memset(m, 0, sizeof(*m));
    mc_json_tok_t toks[MANIFEST_TOKS];
    mc_json_t doc;
    if (mc_json_parse(&doc, json, len, toks, MANIFEST_TOKS) != MC_OK || mc_json_type(&doc, 0) != MC_JSON_OBJECT) {
        return fail("app.json", "(syntax)");
    }
    int64_t v;
    if (mc_json_get_string(&doc, 0, "id", m->id, sizeof(m->id)) != MC_OK || !mc_app_id_valid(m->id)) {
        return fail("app.json", "id");
    }
    if (get_type(&doc, 0, &m->type) != MC_OK) {
        return fail(m->id, "type");
    }
    bool is_lang = m->type == MC_SPORE_TYPE_LANG, is_kbd = m->type == MC_SPORE_TYPE_KEYBOARD;
    if (is_lang && (mc_json_get_string(&doc, 0, "lang", m->lang, sizeof(m->lang)) != MC_OK ||
                    !mc_spore_lang_valid(m->lang) || strcmp(m->lang, "de") == 0 || strcmp(m->lang, "en") == 0)) {
        return fail(m->id, "lang");
    }
    if (is_lang && (mc_json_get_string(&doc, 0, "lang_name", m->lang_name, sizeof(m->lang_name)) != MC_OK ||
                    !m->lang_name[0] || !display_text_ok(m->lang_name))) {
        return fail(m->id, "lang_name");
    }
    if (!is_lang && (mc_json_get(&doc, 0, "lang") >= 0 || mc_json_get(&doc, 0, "lang_name") >= 0)) {
        return fail(m->id, "lang");
    }
    /* keyboard packs name their layout; language packs may suggest one */
    if (is_kbd && (mc_json_get_string(&doc, 0, "layout", m->layout, sizeof(m->layout)) != MC_OK ||
                   !layout_valid(m->layout))) {
        return fail(m->id, "layout");
    }
    if (is_kbd && (mc_json_get_string(&doc, 0, "layout_name", m->layout_name, sizeof(m->layout_name)) != MC_OK ||
                   !m->layout_name[0] || !display_text_ok(m->layout_name))) {
        return fail(m->id, "layout_name");
    }
    if (!is_kbd && (mc_json_get(&doc, 0, "layout") >= 0 || mc_json_get(&doc, 0, "layout_name") >= 0)) {
        return fail(m->id, "layout");
    }
    if (is_lang && mc_json_get(&doc, 0, "keyboard") >= 0 &&
        (mc_json_get_string(&doc, 0, "keyboard", m->layout, sizeof(m->layout)) != MC_OK || !layout_valid(m->layout))) {
        return fail(m->id, "keyboard");
    }
    if (!is_lang && mc_json_get(&doc, 0, "keyboard") >= 0) {
        return fail(m->id, "keyboard");
    }
    is_lang |= is_kbd; /* from here on: no module, no capabilities */
    if (mc_json_get_string(&doc, 0, "name", m->name, sizeof(m->name)) != MC_OK || !m->name[0] ||
        !display_text_ok(m->name)) {
        return fail(m->id, "name");
    }
    if (mc_json_get_string(&doc, 0, "version", m->version, sizeof(m->version)) != MC_OK ||
        !mc_spore_version_valid(m->version)) {
        return fail(m->id, "version");
    }
    long abi[3];
    if (mc_json_get_string(&doc, 0, "os_min", m->os_min, sizeof(m->os_min)) != MC_OK || !dotted(m->os_min, 2, abi)) {
        return fail(m->id, "os_min");
    }
    if (opt_string(&doc, 0, "entry", m->entry, sizeof(m->entry), "app.wasm") != MC_OK || strchr(m->entry, '/') ||
        strcmp(m->entry, "app.json") == 0 || !m->entry[0] || m->entry[0] == '.') {
        return fail(m->id, "entry");
    }
    if (get_caps(&doc, 0, m->caps, &m->cap_count) != MC_OK || (is_lang && m->cap_count)) {
        return fail(m->id, "caps");
    }
    mc_err_t perr = mc_json_get_int(&doc, 0, "psram_kib", 16, 4096, &v);
    if (perr == MC_ERR_NOT_FOUND && is_lang) {
        v = 0; /* nothing runs */
    } else if (perr != MC_OK) {
        return fail(m->id, "psram_kib");
    }
    m->psram_kib = (uint32_t)v;
    mc_err_t err = mc_json_get_int(&doc, 0, "stack_kib", 4, 64, &v);
    if (err == MC_ERR_NOT_FOUND) {
        v = 8;
    } else if (err != MC_OK) {
        return fail(m->id, "stack_kib");
    }
    m->stack_kib = (uint32_t)v;
    err = mc_json_get_int(&doc, 0, "data_kib", 0, MC_SPORE_DATA_KIB_MAX, &v);
    if (err == MC_ERR_NOT_FOUND) {
        v = MC_SPORE_DATA_KIB_DEFAULT;
    } else if (err != MC_OK) {
        return fail(m->id, "data_kib");
    }
    m->data_kib = (uint32_t)v;
    if (opt_string(&doc, 0, "refresh", m->refresh, sizeof(m->refresh), "text") != MC_OK ||
        (strcmp(m->refresh, "text") != 0 && strcmp(m->refresh, "image") != 0)) {
        return fail(m->id, "refresh");
    }
    if (opt_string(&doc, 0, "icon", m->icon, sizeof(m->icon), "") != MC_OK) {
        return fail(m->id, "icon");
    }
    if (opt_string(&doc, 0, "category", m->category, sizeof(m->category), "") != MC_OK ||
        !display_text_ok(m->category)) {
        return fail(m->id, "category");
    }
    if (opt_string(&doc, 0, "description", m->description, sizeof(m->description), "") != MC_OK ||
        !display_text_ok(m->description)) {
        return fail(m->id, "description");
    }
    if (get_i18n(&doc, 0, lang, m->name, sizeof(m->name), m->description, sizeof(m->description)) != MC_OK) {
        return fail(m->id, "i18n");
    }
    return MC_OK;
}

bool mc_spore_same_caps(const char (*a)[MC_SPORE_CAP_MAX], size_t na, const char (*b)[MC_SPORE_CAP_MAX], size_t nb)
{
    if (na != nb) {
        return false;
    }
    /* Both lists are free of duplicates (checked when parsing). */
    for (size_t i = 0; i < na; i++) {
        bool found = false;
        for (size_t j = 0; j < nb && !found; j++) {
            found = strcmp(a[i], b[j]) == 0;
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

static mc_err_t parse_entry(const mc_json_t *doc, int obj, const char *lang, mc_spore_catalog_entry_t *e)
{
    char hex[2 * MC_ED25519_SIG_LEN + 1];
    int64_t v;
    long abi[3];
    memset(e, 0, sizeof(*e));
    if (mc_json_type(doc, obj) != MC_JSON_OBJECT ||
        mc_json_get_string(doc, obj, "id", e->id, sizeof(e->id)) != MC_OK || !mc_app_id_valid(e->id) ||
        mc_json_get_string(doc, obj, "name", e->name, sizeof(e->name)) != MC_OK || !e->name[0] ||
        !display_text_ok(e->name) ||
        mc_json_get_string(doc, obj, "version", e->version, sizeof(e->version)) != MC_OK ||
        !mc_spore_version_valid(e->version) ||
        mc_json_get_string(doc, obj, "os_min", e->os_min, sizeof(e->os_min)) != MC_OK || !dotted(e->os_min, 2, abi) ||
        get_caps(doc, obj, e->caps, &e->cap_count) != MC_OK ||
        mc_json_get_int(doc, obj, "size_kib", 0, 1 << 20, &v) != MC_OK ||
        opt_string(doc, obj, "category", e->category, sizeof(e->category), "") != MC_OK ||
        opt_string(doc, obj, "description", e->description, sizeof(e->description), "") != MC_OK ||
        !display_text_ok(e->description) ||
        mc_json_get_string(doc, obj, "url", e->url, sizeof(e->url)) != MC_OK || !e->url[0]) {
        return MC_ERR_INVALID_ARG;
    }
    e->size_kib = (uint32_t)v;
    if (get_type(doc, obj, &e->type) != MC_OK ||
        (e->type == MC_SPORE_TYPE_LANG &&
         (mc_json_get_string(doc, obj, "lang", e->lang, sizeof(e->lang)) != MC_OK || !mc_spore_lang_valid(e->lang) ||
          e->cap_count)) ||
        (e->type == MC_SPORE_TYPE_KEYBOARD &&
         (mc_json_get_string(doc, obj, "layout", e->layout, sizeof(e->layout)) != MC_OK || !layout_valid(e->layout) ||
          e->cap_count)) ||
        get_i18n(doc, obj, lang, e->name, sizeof(e->name), e->description, sizeof(e->description)) != MC_OK) {
        return MC_ERR_INVALID_ARG;
    }
    if (mc_json_get_string(doc, obj, "sha256", hex, sizeof(hex)) != MC_OK ||
        mc_hex_decode(hex, e->sha256, sizeof(e->sha256)) != MC_OK ||
        mc_json_get_string(doc, obj, "sig", hex, sizeof(hex)) != MC_OK ||
        mc_hex_decode(hex, e->sig, sizeof(e->sig)) != MC_OK) {
        return MC_ERR_INVALID_ARG;
    }
    return MC_OK;
}

mc_err_t mc_spore_catalog_parse(const char *json, size_t len, const char *lang, mc_spore_catalog_t *cat,
                                mc_spore_catalog_entry_t *entries, size_t max, void *toks, size_t toks_size)
{
    if (!json || !cat || (!entries && max) || !toks) {
        return MC_ERR_INVALID_ARG;
    }
    memset(cat, 0, sizeof(*cat));
    mc_json_t doc;
    mc_err_t err = mc_json_parse(&doc, json, len, toks, toks_size / sizeof(mc_json_tok_t));
    if (err != MC_OK) {
        MC_LOGE(TAG, "catalog: %s", err == MC_ERR_FULL ? "too large" : "syntax error");
        return err == MC_ERR_FULL ? MC_ERR_NO_MEM : MC_ERR_INVALID_ARG;
    }
    if (mc_json_type(&doc, 0) != MC_JSON_OBJECT ||
        mc_json_get_string(&doc, 0, "catalog", cat->name, sizeof(cat->name)) != MC_OK ||
        mc_json_get_int(&doc, 0, "timestamp", 1, INT64_MAX, &cat->timestamp) != MC_OK) {
        return fail("catalog", "catalog/timestamp");
    }
    int apps = mc_json_get(&doc, 0, "apps");
    if (mc_json_type(&doc, apps) != MC_JSON_ARRAY) {
        return fail("catalog", "apps");
    }
    cat->total = doc.toks[apps].size;
    for (size_t i = 0; i < cat->total && cat->count < max; i++) {
        mc_spore_catalog_entry_t *e = &entries[cat->count];
        if (parse_entry(&doc, mc_json_elem(&doc, apps, i), lang, e) != MC_OK) {
            MC_LOGE(TAG, "catalog: entry %u skipped", (unsigned)i);
            continue;
        }
        bool dup = false;
        for (size_t j = 0; j < cat->count && !dup; j++) {
            dup = strcmp(entries[j].id, e->id) == 0;
        }
        if (dup) {
            MC_LOGE(TAG, "catalog: %s listed twice, later entry skipped", e->id);
            continue;
        }
        cat->count++;
    }
    return MC_OK;
}
