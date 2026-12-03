#include <stdio.h>
#include <string.h>

#include "mc_lang.h"
#include "mc_lang_text.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_mutex.h"
#include "mc_settings.h"

static const char *TAG = "mc_lang";

#define OWNER "os.lang"
#define KEY "code"
#define LISTENERS_MAX 4
#define CACHE_MAX 32
#define PSRAM_LIMIT (2u * 1024u * 1024u) /* texts of loaded packs plus files being read */

typedef struct {
    const char *section, *key, *value;
} entry_t;

/* Texts of a loaded pack. Never freed: mc_lang_text() hands out pointers. */
typedef struct pack_data {
    struct pack_data *retired_next;
    char *blob;
    entry_t *entries;
    size_t n_entries;
    struct {
        const mc_text_table_t *table;
        const char **texts; /* per id, NULL = not in the pack or unsafe */
    } cache[CACHE_MAX];
} pack_data_t;

typedef struct {
    bool used;
    char code[MC_LANG_CODE_MAX];
    char name[MC_LANG_NAME_MAX];
    mc_lang_source_t src;
    char keyboard[MC_LANG_KEYBOARD_MAX];
    uint32_t gen; /* changes with every add or replace */
    pack_data_t *data;
} pack_t;

static const mc_lang_info_t BUILTIN[] = {{"de", "Deutsch", true, "de-qwertz"}, {"en", "English", true, "en-qwerty"}};
#define BUILTIN_N (sizeof(BUILTIN) / sizeof(BUILTIN[0]))

static mc_mutex_t s_mutex;
static bool s_ready;
static mc_mem_quota_t s_quota;
static char s_stored[MC_LANG_CODE_MAX] = "de";
static char s_active[MC_LANG_CODE_MAX] = "de";
static pack_t s_packs[MC_LANG_PACKS_MAX];
static pack_data_t *s_retired;
static uint32_t s_gen;
static bool s_changed; /* active language changed without listeners being told */
static struct {
    mc_lang_listener_t cb;
    void *ctx;
} s_listeners[LISTENERS_MAX];

bool mc_lang_code_valid(const char *code)
{
    if (!code) {
        return false;
    }
    size_t n = strnlen(code, MC_LANG_CODE_MAX);
    if (n < 2 || n >= MC_LANG_CODE_MAX) {
        return false;
    }
    size_t i = 0;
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
        char c = code[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
            return false;
        }
    }
    return true;
}

static bool builtin(const char *code)
{
    for (size_t i = 0; i < BUILTIN_N; i++) {
        if (strcmp(code, BUILTIN[i].code) == 0) {
            return true;
        }
    }
    return false;
}

/* Caller holds s_mutex. */
static pack_t *find_pack(const char *code)
{
    for (size_t i = 0; i < MC_LANG_PACKS_MAX; i++) {
        if (s_packs[i].used && strcmp(s_packs[i].code, code) == 0) {
            return &s_packs[i];
        }
    }
    return NULL;
}

mc_err_t mc_lang_init(void)
{
    if (s_ready) {
        return MC_OK;
    }
    mc_mutex_init(&s_mutex);
    mc_mem_quota_init(&s_quota, OWNER, 0, PSRAM_LIMIT);
    char code[MC_LANG_CODE_MAX] = "";
    size_t len = sizeof(code) - 1;
    mc_err_t err = mc_settings_get(OWNER, KEY, code, &len);
    if (err == MC_OK) {
        code[len < sizeof(code) ? len : sizeof(code) - 1] = '\0';
        if (mc_lang_code_valid(code)) {
            strcpy(s_stored, code);
        }
    } else if (err != MC_ERR_NOT_FOUND) {
        MC_LOGW(TAG, "stored language not readable: %s", mc_err_name(err));
    }
    /* A pack language starts in English until mc_lang_restore() finds the pack. */
    strcpy(s_active, builtin(s_stored) ? s_stored : MC_LANG_FALLBACK);
    s_ready = true;
    return MC_OK;
}

void mc_lang_stored(char out[MC_LANG_CODE_MAX])
{
    if (!s_ready) {
        strcpy(out, "de");
        return;
    }
    mc_mutex_lock(&s_mutex);
    strcpy(out, s_stored);
    mc_mutex_unlock(&s_mutex);
}

void mc_lang_code(char out[MC_LANG_CODE_MAX])
{
    if (!s_ready) {
        strcpy(out, "de");
        return;
    }
    mc_mutex_lock(&s_mutex);
    strcpy(out, s_active);
    mc_mutex_unlock(&s_mutex);
}

/* ---- texts of a pack ----------------------------------------------------- */

/* Parses a pack's strings.txt in place. */
static pack_data_t *pack_parse(char *blob, size_t len)
{
    pack_data_t *d = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, sizeof(*d));
    if (!d) {
        return NULL;
    }
    memset(d, 0, sizeof(*d));
    d->blob = blob;
    size_t max = mc_lang_text_count(blob, len);
    d->entries = max ? mc_mem_alloc(&s_quota, MC_MEM_PSRAM, max * sizeof(entry_t)) : NULL;
    if (max && !d->entries) {
        mc_mem_free(&s_quota, d);
        return NULL;
    }
    mc_lang_text_iter_t it;
    mc_lang_text_iter_init(&it, blob, len);
    mc_lang_text_entry_t e;
    while (d->n_entries < max && mc_lang_text_next_inplace(&it, &e)) {
        d->entries[d->n_entries++] = (entry_t){e.section, e.key, e.value};
    }
    return d;
}

/* Reads and parses the texts of a pack; NULL if unreadable. Called without s_mutex. */
static pack_data_t *pack_load(const mc_lang_source_t *src, const char *code)
{
    uint32_t size = 0;
    mc_err_t err = src->size(src->ctx, code, "strings.txt", &size);
    if (err == MC_OK && (size == 0 || size > MC_LANG_TEXT_MAX)) {
        err = MC_ERR_INVALID_ARG;
    }
    char *blob = err == MC_OK ? mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size + 1) : NULL;
    if (err == MC_OK && !blob) {
        err = MC_ERR_NO_MEM;
    }
    if (err == MC_OK) {
        err = src->read(src->ctx, code, "strings.txt", blob, size);
    }
    pack_data_t *d = NULL;
    if (err == MC_OK) {
        blob[size] = '\0';
        d = pack_parse(blob, size);
        err = d ? MC_OK : MC_ERR_NO_MEM;
    }
    if (err != MC_OK) {
        MC_LOGE(TAG, "pack %s: texts not loaded: %s", code, mc_err_name(err));
        if (blob) {
            mc_mem_free(&s_quota, blob);
        }
        return NULL;
    }
    MC_LOGI(TAG, "pack %s: %u texts", code, (unsigned)d->n_entries);
    return d;
}

static void retire(pack_data_t *d)
{
    if (d) {
        d->retired_next = s_retired;
        s_retired = d;
    }
}

/* Texts of @p t from pack data @p d; NULL if out of memory. Caller holds s_mutex. */
static const char **pack_table(pack_data_t *d, const mc_text_table_t *t)
{
    size_t free_slot = CACHE_MAX;
    for (size_t i = 0; i < CACHE_MAX; i++) {
        if (d->cache[i].table == t) {
            return d->cache[i].texts;
        }
        if (!d->cache[i].table && free_slot == CACHE_MAX) {
            free_slot = i;
        }
    }
    if (free_slot == CACHE_MAX) {
        return NULL;
    }
    const char **texts = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, t->count * sizeof(*texts));
    if (!texts) {
        return NULL;
    }
    for (size_t k = 0; k < t->count; k++) {
        texts[k] = NULL;
        for (size_t e = 0; e < d->n_entries; e++) {
            if (strcmp(d->entries[e].section, t->owner) || strcmp(d->entries[e].key, t->keys[k])) {
                continue;
            }
            /* A placeholder the German text does not have would show an
             * argument the caller never meant for this text. */
            uint16_t allowed = mc_text_placeholders(t->de[k]);
            if (mc_text_placeholders(d->entries[e].value) & ~allowed) {
                MC_LOGW(TAG, "%s/%s: unknown placeholder, ignored", t->owner, t->keys[k]);
            } else {
                texts[k] = d->entries[e].value;
            }
            break;
        }
    }
    d->cache[free_slot].table = t;
    d->cache[free_slot].texts = texts;
    return texts;
}

const char *mc_lang_text(const mc_text_table_t *t, unsigned id)
{
    if (!t || id >= t->count) {
        return "";
    }
    if (!s_ready) {
        return t->de[id];
    }
    const char *text = NULL;
    mc_mutex_lock(&s_mutex);
    if (strcmp(s_active, "de") == 0) {
        text = t->de[id];
    } else if (strcmp(s_active, "en") != 0) {
        pack_t *p = find_pack(s_active);
        const char **texts = p && p->data ? pack_table(p->data, t) : NULL;
        text = texts ? texts[id] : NULL;
    }
    mc_mutex_unlock(&s_mutex);
    return text ? text : t->en[id];
}

const char *mc_lang_pack_text(const char *owner, const char *key)
{
    if (!s_ready || !owner || !key) {
        return NULL;
    }
    const char *text = NULL;
    mc_mutex_lock(&s_mutex);
    pack_t *p = find_pack(s_active);
    for (size_t e = 0; p && p->data && e < p->data->n_entries; e++) {
        const entry_t *en = &p->data->entries[e];
        if (strcmp(en->section, owner) == 0 && strcmp(en->key, key) == 0) {
            text = en->value;
            break;
        }
    }
    mc_mutex_unlock(&s_mutex);
    return text;
}

/* ---- plural forms -------------------------------------------------------- */

/* "pt-br" -> "pt": the base language decides, except where noted. */
static bool lang_is(const char *code, const char *const *list)
{
    size_t n = strcspn(code, "-");
    for (; *list; list++) {
        if (strlen(*list) == n && strncmp(code, *list, n) == 0) {
            return true;
        }
    }
    return false;
}

mc_plural_t mc_lang_plural_of(const char *code, uint32_t n)
{
    static const char *const NONE[] = {"ja", "zh", "ko", "vi", "th", "id", "ms", "lo", "my", "km", NULL};
    static const char *const ZERO_ONE[] = {"fr", "hy", "kab", "ff", NULL};
    static const char *const EAST_SLAVIC[] = {"ru", "uk", "be", NULL};
    static const char *const CS_SK[] = {"cs", "sk", NULL};
    static const char *const BCS[] = {"hr", "sr", "bs", NULL};
    static const char *const PL[] = {"pl", NULL}, *const SL[] = {"sl", NULL}, *const LT[] = {"lt", NULL};
    static const char *const LV[] = {"lv", NULL}, *const RO[] = {"ro", "mo", NULL}, *const AR[] = {"ar", NULL};
    static const char *const HE[] = {"he", "iw", NULL}, *const GA[] = {"ga", NULL}, *const CY[] = {"cy", NULL};
    static const char *const PT[] = {"pt", NULL};
    uint32_t n10 = n % 10, n100 = n % 100;
    bool teen = n100 >= 12 && n100 <= 14;
    if (!code) {
        return n == 1 ? MC_PLURAL_ONE : MC_PLURAL_OTHER;
    }
    if (lang_is(code, NONE)) {
        return MC_PLURAL_OTHER;
    }
    if (lang_is(code, ZERO_ONE) || (lang_is(code, PT) && strcmp(code, "pt-pt") != 0)) {
        return n <= 1 ? MC_PLURAL_ONE : MC_PLURAL_OTHER; /* French, Brazilian Portuguese: 0 and 1 */
    }
    if (lang_is(code, PL)) {
        return n == 1                             ? MC_PLURAL_ONE
               : n10 >= 2 && n10 <= 4 && !teen ? MC_PLURAL_FEW
                                                  : MC_PLURAL_MANY;
    }
    if (lang_is(code, EAST_SLAVIC)) {
        return n10 == 1 && n100 != 11             ? MC_PLURAL_ONE
               : n10 >= 2 && n10 <= 4 && !teen ? MC_PLURAL_FEW
                                                  : MC_PLURAL_MANY;
    }
    if (lang_is(code, CS_SK)) {
        return n == 1 ? MC_PLURAL_ONE : n >= 2 && n <= 4 ? MC_PLURAL_FEW : MC_PLURAL_OTHER;
    }
    if (lang_is(code, BCS)) {
        return n10 == 1 && n100 != 11             ? MC_PLURAL_ONE
               : n10 >= 2 && n10 <= 4 && !teen ? MC_PLURAL_FEW
                                                  : MC_PLURAL_OTHER;
    }
    if (lang_is(code, SL)) {
        return n100 == 1 ? MC_PLURAL_ONE : n100 == 2 ? MC_PLURAL_TWO : n100 == 3 || n100 == 4 ? MC_PLURAL_FEW
                                                                                            : MC_PLURAL_OTHER;
    }
    if (lang_is(code, LT)) {
        bool t = n100 >= 11 && n100 <= 19;
        return n10 == 1 && !t ? MC_PLURAL_ONE : n10 >= 2 && !t ? MC_PLURAL_FEW : MC_PLURAL_OTHER;
    }
    if (lang_is(code, LV)) {
        return n10 == 0 || (n100 >= 11 && n100 <= 19) ? MC_PLURAL_ZERO
               : n10 == 1                             ? MC_PLURAL_ONE
                                                      : MC_PLURAL_OTHER;
    }
    if (lang_is(code, RO)) {
        return n == 1 ? MC_PLURAL_ONE : n == 0 || (n100 >= 2 && n100 <= 19) ? MC_PLURAL_FEW : MC_PLURAL_OTHER;
    }
    if (lang_is(code, AR)) {
        return n == 0                     ? MC_PLURAL_ZERO
               : n == 1                   ? MC_PLURAL_ONE
               : n == 2                   ? MC_PLURAL_TWO
               : n100 >= 3 && n100 <= 10  ? MC_PLURAL_FEW
               : n100 >= 11              ? MC_PLURAL_MANY
                                          : MC_PLURAL_OTHER;
    }
    if (lang_is(code, HE)) {
        return n == 1 ? MC_PLURAL_ONE : n == 2 ? MC_PLURAL_TWO : MC_PLURAL_OTHER;
    }
    if (lang_is(code, GA)) {
        return n == 1 ? MC_PLURAL_ONE : n == 2 ? MC_PLURAL_TWO : n >= 3 && n <= 6 ? MC_PLURAL_FEW
                                                             : n >= 7 && n <= 10 ? MC_PLURAL_MANY
                                                                                 : MC_PLURAL_OTHER;
    }
    if (lang_is(code, CY)) {
        return n == 0 ? MC_PLURAL_ZERO : n == 1 ? MC_PLURAL_ONE : n == 2 ? MC_PLURAL_TWO : n == 3 ? MC_PLURAL_FEW
                                                                         : n == 6 ? MC_PLURAL_MANY
                                                                                  : MC_PLURAL_OTHER;
    }
    return n == 1 ? MC_PLURAL_ONE : MC_PLURAL_OTHER; /* German, English and most others */
}

mc_plural_t mc_lang_plural(uint32_t n)
{
    char code[MC_LANG_CODE_MAX];
    mc_lang_code(code);
    return mc_lang_plural_of(code, n);
}

const char *mc_lang_plural_name(mc_plural_t p)
{
    static const char *const NAMES[] = {"zero", "one", "two", "few", "many", "other"};
    return (unsigned)p < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[p] : "other";
}

const char *mc_lang_text_n(const mc_text_table_t *t, unsigned id_one, unsigned id_other, uint32_t n)
{
    if (!t || id_one >= t->count || id_other >= t->count) {
        return "";
    }
    mc_plural_t p = mc_lang_plural(n);
    if (p == MC_PLURAL_ONE) {
        return mc_lang_text(t, id_one);
    }
    if (p != MC_PLURAL_OTHER) {
        /* KEY.few etc. only come from a pack: "hops.other" -> "hops.few" */
        const char *key = t->keys[id_other];
        const char *dot = strrchr(key, '.');
        char name[96];
        size_t base = dot ? (size_t)(dot - key) : strlen(key);
        if (base + 8 < sizeof(name)) {
            memcpy(name, key, base);
            snprintf(name + base, sizeof(name) - base, ".%s", mc_lang_plural_name(p));
            const char *text = mc_lang_pack_text(t->owner, name);
            if (text && !(mc_text_placeholders(text) & ~mc_text_placeholders(t->de[id_other]))) {
                return text;
            }
        }
    }
    return mc_lang_text(t, id_other);
}

/* ---- switching ----------------------------------------------------------- */

static void notify(void)
{
    mc_lang_listener_t cbs[LISTENERS_MAX];
    void *ctxs[LISTENERS_MAX];
    mc_mutex_lock(&s_mutex);
    for (size_t i = 0; i < LISTENERS_MAX; i++) {
        cbs[i] = s_listeners[i].cb;
        ctxs[i] = s_listeners[i].ctx;
    }
    s_changed = false;
    mc_mutex_unlock(&s_mutex);
    for (size_t i = 0; i < LISTENERS_MAX; i++) {
        if (cbs[i]) {
            cbs[i](ctxs[i]);
        }
    }
}

/* Makes @p code active (loads a pack's texts first). Sets *changed. */
static mc_err_t activate(const char *code, bool *changed)
{
    *changed = false;
    mc_mutex_lock(&s_mutex);
    pack_t *p = builtin(code) ? NULL : find_pack(code);
    if (!builtin(code) && !p) {
        mc_mutex_unlock(&s_mutex);
        return MC_ERR_NOT_FOUND;
    }
    if (p && !p->data) {
        /* Load without the lock: the source reads through other services. */
        mc_lang_source_t src = p->src;
        uint32_t gen = p->gen;
        mc_mutex_unlock(&s_mutex);
        pack_data_t *d = pack_load(&src, code);
        if (!d) {
            return MC_ERR_IO;
        }
        mc_mutex_lock(&s_mutex);
        p = find_pack(code);
        if (!p || p->gen != gen || p->data) {
            retire(d); /* removed, replaced or loaded meanwhile */
            if (!p || !p->data) {
                mc_mutex_unlock(&s_mutex);
                return MC_ERR_NOT_FOUND;
            }
        } else {
            p->data = d;
        }
    }
    if (strcmp(s_active, code) != 0) {
        strcpy(s_active, code);
        *changed = true;
    }
    *changed |= s_changed;
    mc_mutex_unlock(&s_mutex);
    return MC_OK;
}

mc_err_t mc_lang_set(const char *code)
{
    if (!mc_lang_code_valid(code)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    bool changed;
    mc_err_t err = activate(code, &changed);
    if (err != MC_OK) {
        return err;
    }
    mc_mutex_lock(&s_mutex);
    strcpy(s_stored, code);
    mc_mutex_unlock(&s_mutex);
    err = mc_settings_set(OWNER, KEY, code, strlen(code));
    if (err != MC_OK) {
        MC_LOGW(TAG, "language not stored: %s", mc_err_name(err));
    }
    if (changed) {
        MC_LOGI(TAG, "language %s", code);
        notify();
    }
    return err;
}

mc_err_t mc_lang_restore(void)
{
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    char want[MC_LANG_CODE_MAX];
    mc_mutex_lock(&s_mutex);
    strcpy(want, builtin(s_stored) || find_pack(s_stored) ? s_stored : MC_LANG_FALLBACK);
    mc_mutex_unlock(&s_mutex);
    bool changed;
    mc_err_t err = activate(want, &changed);
    if (err != MC_OK && strcmp(want, MC_LANG_FALLBACK) != 0) {
        mc_err_t ferr = activate(MC_LANG_FALLBACK, &changed);
        (void)ferr;
    }
    if (changed) {
        char code[MC_LANG_CODE_MAX];
        mc_lang_code(code);
        MC_LOGI(TAG, "language %s", code);
        notify();
    }
    return err;
}

size_t mc_lang_count(void)
{
    size_t n = BUILTIN_N;
    if (!s_ready) {
        return n;
    }
    mc_mutex_lock(&s_mutex);
    for (size_t i = 0; i < MC_LANG_PACKS_MAX; i++) {
        n += s_packs[i].used;
    }
    mc_mutex_unlock(&s_mutex);
    return n;
}

mc_err_t mc_lang_info(size_t index, mc_lang_info_t *out)
{
    if (!out) {
        return MC_ERR_INVALID_ARG;
    }
    if (index < BUILTIN_N) {
        *out = BUILTIN[index];
        return MC_OK;
    }
    index -= BUILTIN_N;
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_mutex_lock(&s_mutex);
    for (size_t i = 0; s_ready && i < MC_LANG_PACKS_MAX; i++) {
        if (s_packs[i].used && index-- == 0) {
            memset(out, 0, sizeof(*out));
            strcpy(out->code, s_packs[i].code);
            strcpy(out->name, s_packs[i].name);
            strcpy(out->keyboard, s_packs[i].keyboard);
            err = MC_OK;
            break;
        }
    }
    mc_mutex_unlock(&s_mutex);
    return err;
}

mc_err_t mc_lang_pack_add(const char *code, const char *name, const mc_lang_source_t *src)
{
    if (!mc_lang_code_valid(code) || builtin(code) || !name || !name[0] || strlen(name) >= MC_LANG_NAME_MAX ||
        !mc_utf8_text_valid(name, strlen(name)) || strchr(name, '\n') || !src || !src->size || !src->read ||
        (src->keyboard && strlen(src->keyboard) >= MC_LANG_KEYBOARD_MAX)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_err_t err = MC_ERR_FULL;
    mc_mutex_lock(&s_mutex);
    pack_t *p = find_pack(code);
    if (p) {
        snprintf(p->keyboard, sizeof(p->keyboard), "%s", src->keyboard ? src->keyboard : "");
    }
    if (p && strcmp(p->name, name) == 0 && p->src.size == src->size && p->src.read == src->read &&
        p->src.ctx == src->ctx && p->src.stamp == src->stamp) { /* the suggestion was refreshed above */
        mc_mutex_unlock(&s_mutex);
        return MC_OK; /* the same pack again (a rescan) */
    }
    if (p) {
        /* A new version: old texts stay valid, the new ones load on activation. */
        retire(p->data);
        p->data = NULL;
        if (strcmp(s_active, code) == 0) {
            s_changed = true;
        }
    }
    for (size_t i = 0; !p && i < MC_LANG_PACKS_MAX; i++) {
        if (!s_packs[i].used) {
            p = &s_packs[i];
            memset(p, 0, sizeof(*p));
            p->used = true;
            strcpy(p->code, code);
        }
    }
    if (p) {
        strcpy(p->name, name);
        p->src = *src;
        p->src.keyboard = NULL; /* copied below, the caller's string may go */
        snprintf(p->keyboard, sizeof(p->keyboard), "%s", src->keyboard ? src->keyboard : "");
        p->gen = ++s_gen;
        err = MC_OK;
    }
    mc_mutex_unlock(&s_mutex);
    return err;
}

mc_err_t mc_lang_pack_remove(const char *code)
{
    if (!s_ready || !code) {
        return MC_ERR_NOT_FOUND;
    }
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_mutex_lock(&s_mutex);
    pack_t *p = find_pack(code);
    if (p) {
        retire(p->data);
        memset(p, 0, sizeof(*p));
        if (strcmp(s_active, code) == 0) {
            strcpy(s_active, MC_LANG_FALLBACK); /* the stored choice stays */
            s_changed = true;
        }
        err = MC_OK;
    }
    mc_mutex_unlock(&s_mutex);
    return err;
}

mc_err_t mc_lang_file_load(const char *file, size_t max, void **out, size_t *len)
{
    if (!file || !out || !len) {
        return MC_ERR_INVALID_ARG;
    }
    *out = NULL;
    *len = 0;
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_mutex_lock(&s_mutex);
    pack_t *p = find_pack(s_active);
    mc_lang_source_t src = p ? p->src : (mc_lang_source_t){0};
    char code[MC_LANG_CODE_MAX];
    strcpy(code, s_active);
    mc_mutex_unlock(&s_mutex);
    if (!src.read) {
        return MC_ERR_NOT_FOUND;
    }
    uint32_t size = 0;
    mc_err_t err = src.size(src.ctx, code, file, &size);
    if (err != MC_OK) {
        return err;
    }
    if (size == 0 || size > max) {
        return MC_ERR_INVALID_ARG;
    }
    void *buf = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size);
    if (!buf) {
        return MC_ERR_NO_MEM;
    }
    err = src.read(src.ctx, code, file, buf, size);
    if (err != MC_OK) {
        mc_mem_free(&s_quota, buf);
        return err;
    }
    *out = buf;
    *len = size;
    return MC_OK;
}

void mc_lang_file_free(void *buf)
{
    if (buf) {
        mc_mem_free(&s_quota, buf);
    }
}

mc_err_t mc_lang_add_listener(mc_lang_listener_t cb, void *ctx)
{
    if (!cb) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_err_t err = MC_ERR_FULL;
    mc_mutex_lock(&s_mutex);
    for (size_t i = 0; i < LISTENERS_MAX; i++) {
        if (!s_listeners[i].cb) {
            s_listeners[i].cb = cb;
            s_listeners[i].ctx = ctx;
            err = MC_OK;
            break;
        }
    }
    mc_mutex_unlock(&s_mutex);
    return err;
}
