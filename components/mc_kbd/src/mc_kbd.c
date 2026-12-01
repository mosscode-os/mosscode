#include <stdio.h>
#include <string.h>

#include "mc_kbd.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_mutex.h"
#include "mc_settings.h"

static const char *TAG = "mc_kbd";

#define OWNER "os.keyboard"
#define LISTENERS_MAX 4
#define PSRAM_LIMIT (256u * 1024u)

static const char DE_QWERTZ[] = "[lower]\n"
                                "q w e r t z u i o p ü\n"
                                "a s d f g h j k l ö ä\n"
                                "{shift} y x c v b n m ß {bksp}\n"
                                "{sym} , {space} . {enter}\n"
                                "[upper]\n"
                                "Q W E R T Z U I O P Ü\n"
                                "A S D F G H J K L Ö Ä\n"
                                "{shift} Y X C V B N M ß {bksp}\n"
                                "{sym} , {space} . {enter}\n";

static const char EN_QWERTY[] = "[lower]\n"
                                "q w e r t y u i o p\n"
                                "a s d f g h j k l\n"
                                "{shift} z x c v b n m {bksp}\n"
                                "{sym} , {space} . {enter}\n"
                                "[upper]\n"
                                "Q W E R T Y U I O P\n"
                                "A S D F G H J K L\n"
                                "{shift} Z X C V B N M {bksp}\n"
                                "{sym} , {space} . {enter}\n";

static const struct {
    const char *code, *name, *text;
    size_t len;
} BUILTIN[] = {
    {"de-qwertz", "Deutsch (QWERTZ)", DE_QWERTZ, sizeof(DE_QWERTZ) - 1},
    {"en-qwerty", "English (US)", EN_QWERTY, sizeof(EN_QWERTY) - 1},
};
#define BUILTIN_N (sizeof(BUILTIN) / sizeof(BUILTIN[0]))

typedef struct {
    bool used;
    char code[MC_KBD_CODE_MAX];
    char name[MC_KBD_NAME_MAX];
    mc_kbd_source_t src;
    uint32_t gen;
    mc_kbd_layout_t *layout; /* parsed on first use; never freed (handed out) */
    bool failed;             /* layout.txt unusable */
} pack_t;

static mc_mutex_t s_mutex;
static bool s_ready;
static mc_mem_quota_t s_quota;
static mc_kbd_layout_t s_builtin[BUILTIN_N];
static pack_t s_packs[MC_KBD_PACKS_MAX];
static mc_kbd_layout_t *s_retired[MC_KBD_PACKS_MAX * 4]; /* replaced layouts, still referenced */
static size_t s_retired_n;
static char s_active[MC_KBD_ACTIVE_MAX][MC_KBD_CODE_MAX]; /* stored order; may name missing packs */
static char s_current[MC_KBD_CODE_MAX];
static uint32_t s_gen;
static bool s_changed;
static struct {
    mc_kbd_listener_t cb;
    void *ctx;
} s_listeners[LISTENERS_MAX];

static int builtin_index(const char *code)
{
    for (size_t i = 0; i < BUILTIN_N; i++) {
        if (strcmp(code, BUILTIN[i].code) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* Caller holds s_mutex. */
static pack_t *find_pack(const char *code)
{
    for (size_t i = 0; i < MC_KBD_PACKS_MAX; i++) {
        if (s_packs[i].used && strcmp(s_packs[i].code, code) == 0) {
            return &s_packs[i];
        }
    }
    return NULL;
}

static bool available(const char *code)
{
    return builtin_index(code) >= 0 || find_pack(code) != NULL;
}

static bool is_active(const char *code)
{
    for (int i = 0; i < MC_KBD_ACTIVE_MAX; i++) {
        if (strcmp(s_active[i], code) == 0) {
            return true;
        }
    }
    return false;
}

/* The current layout, or the first available active one, or German. */
static const char *effective(void)
{
    if (s_current[0] && is_active(s_current) && available(s_current)) {
        return s_current;
    }
    for (int i = 0; i < MC_KBD_ACTIVE_MAX; i++) {
        if (s_active[i][0] && available(s_active[i])) {
            return s_active[i];
        }
    }
    return MC_KBD_DEFAULT;
}

static void store(void)
{
    char list[MC_KBD_ACTIVE_MAX * MC_KBD_CODE_MAX] = "";
    for (int i = 0; i < MC_KBD_ACTIVE_MAX; i++) {
        if (s_active[i][0]) {
            snprintf(list + strlen(list), sizeof(list) - strlen(list), "%s%s", list[0] ? "," : "", s_active[i]);
        }
    }
    mc_err_t e1 = mc_settings_set(OWNER, "active", list, strlen(list));
    mc_err_t e2 = s_current[0] ? mc_settings_set(OWNER, "current", s_current, strlen(s_current)) : MC_OK;
    if (e1 != MC_OK || e2 != MC_OK) {
        MC_LOGW(TAG, "choice not stored: %s", mc_err_name(e1 != MC_OK ? e1 : e2));
    }
}

static void notify(void)
{
    mc_kbd_listener_t cbs[LISTENERS_MAX];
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

mc_err_t mc_kbd_init(void)
{
    if (s_ready) {
        return MC_OK;
    }
    for (size_t i = 0; i < BUILTIN_N; i++) {
        char err[64];
        if (mc_kbd_parse(BUILTIN[i].text, BUILTIN[i].len, &s_builtin[i], err, sizeof(err)) != MC_OK) {
            MC_LOGE(TAG, "%s: %s", BUILTIN[i].code, err); /* a bug: the tests parse them too */
            return MC_ERR_INVALID_STATE;
        }
    }
    mc_mutex_init(&s_mutex);
    mc_mem_quota_init(&s_quota, OWNER, 0, PSRAM_LIMIT);
    char list[MC_KBD_ACTIVE_MAX * MC_KBD_CODE_MAX] = "";
    size_t len = sizeof(list) - 1;
    if (mc_settings_get(OWNER, "active", list, &len) == MC_OK) {
        list[len] = '\0';
        int n = 0;
        for (char *tok = strtok(list, ","); tok && n < MC_KBD_ACTIVE_MAX; tok = strtok(NULL, ",")) {
            if (mc_kbd_code_valid(tok) && !is_active(tok)) {
                snprintf(s_active[n++], MC_KBD_CODE_MAX, "%s", tok);
            }
        }
    }
    if (!s_active[0][0]) {
        strcpy(s_active[0], MC_KBD_DEFAULT);
    }
    len = sizeof(s_current) - 1;
    if (mc_settings_get(OWNER, "current", s_current, &len) == MC_OK) {
        s_current[len] = '\0';
        if (!mc_kbd_code_valid(s_current)) {
            s_current[0] = '\0';
        }
    }
    s_ready = true;
    return MC_OK;
}

size_t mc_kbd_count(void)
{
    size_t n = BUILTIN_N;
    if (s_ready) {
        mc_mutex_lock(&s_mutex);
        for (size_t i = 0; i < MC_KBD_PACKS_MAX; i++) {
            n += s_packs[i].used;
        }
        mc_mutex_unlock(&s_mutex);
    }
    return n;
}

mc_err_t mc_kbd_info(size_t index, mc_kbd_info_t *out)
{
    if (!out || !s_ready) {
        return out ? MC_ERR_INVALID_STATE : MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_mutex_lock(&s_mutex);
    if (index < BUILTIN_N) {
        strcpy(out->code, BUILTIN[index].code);
        strcpy(out->name, BUILTIN[index].name);
        out->builtin = true;
        err = MC_OK;
    } else {
        index -= BUILTIN_N;
        for (size_t i = 0; i < MC_KBD_PACKS_MAX; i++) {
            if (s_packs[i].used && index-- == 0) {
                strcpy(out->code, s_packs[i].code);
                strcpy(out->name, s_packs[i].name);
                err = MC_OK;
                break;
            }
        }
    }
    if (err == MC_OK) {
        out->active = is_active(out->code);
        out->current = strcmp(effective(), out->code) == 0;
    }
    mc_mutex_unlock(&s_mutex);
    return err;
}

mc_err_t mc_kbd_set_active(const char *code, bool on)
{
    if (!mc_kbd_code_valid(code)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_err_t err = MC_OK;
    bool changed = false;
    mc_mutex_lock(&s_mutex);
    if (!available(code)) {
        err = MC_ERR_NOT_FOUND;
    } else if (on && !is_active(code)) {
        err = MC_ERR_FULL;
        for (int i = 0; i < MC_KBD_ACTIVE_MAX; i++) {
            /* a free slot, or one naming a pack that is gone */
            if (!s_active[i][0] || !available(s_active[i])) {
                strcpy(s_active[i], code);
                err = MC_OK;
                changed = true;
                break;
            }
        }
    } else if (!on && is_active(code)) {
        size_t usable = 0;
        for (int i = 0; i < MC_KBD_ACTIVE_MAX; i++) {
            usable += s_active[i][0] && available(s_active[i]);
        }
        if (usable <= 1) {
            err = MC_ERR_INVALID_STATE; /* one layout stays */
        } else {
            for (int i = 0; i < MC_KBD_ACTIVE_MAX; i++) {
                if (strcmp(s_active[i], code) == 0) {
                    s_active[i][0] = '\0';
                }
            }
            changed = true;
        }
    }
    if (changed) {
        store();
    }
    mc_mutex_unlock(&s_mutex);
    if (changed) {
        notify();
    }
    return err;
}

mc_err_t mc_kbd_select(const char *code)
{
    mc_err_t err = mc_kbd_set_active(code, true);
    if (err != MC_OK) {
        return err;
    }
    mc_mutex_lock(&s_mutex);
    bool changed = strcmp(effective(), code) != 0 || strcmp(s_current, code) != 0;
    snprintf(s_current, sizeof(s_current), "%s", code);
    if (changed) {
        store();
    }
    mc_mutex_unlock(&s_mutex);
    if (changed) {
        MC_LOGI(TAG, "layout %s", code);
        notify();
    }
    return MC_OK;
}

mc_err_t mc_kbd_next(void)
{
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_mutex_lock(&s_mutex);
    const char *cur = effective();
    int at = -1;
    for (int i = 0; i < MC_KBD_ACTIVE_MAX; i++) {
        if (strcmp(s_active[i], cur) == 0) {
            at = i;
        }
    }
    bool changed = false;
    for (int step = 1; step <= MC_KBD_ACTIVE_MAX; step++) {
        const char *c = s_active[(at + step + MC_KBD_ACTIVE_MAX) % MC_KBD_ACTIVE_MAX];
        if (c[0] && available(c) && strcmp(c, cur) != 0) {
            snprintf(s_current, sizeof(s_current), "%s", c);
            store();
            changed = true;
            break;
        }
    }
    mc_mutex_unlock(&s_mutex);
    if (changed) {
        notify();
    }
    return MC_OK;
}

size_t mc_kbd_active_count(void)
{
    size_t n = 0;
    if (s_ready) {
        mc_mutex_lock(&s_mutex);
        for (int i = 0; i < MC_KBD_ACTIVE_MAX; i++) {
            n += s_active[i][0] && available(s_active[i]);
        }
        mc_mutex_unlock(&s_mutex);
    }
    return n ? n : 1;
}

void mc_kbd_current(char out[MC_KBD_CODE_MAX])
{
    if (!s_ready) {
        strcpy(out, MC_KBD_DEFAULT);
        return;
    }
    mc_mutex_lock(&s_mutex);
    snprintf(out, MC_KBD_CODE_MAX, "%s", effective());
    mc_mutex_unlock(&s_mutex);
}

/* Reads and parses a pack's layout.txt; NULL if unusable. Without s_mutex. */
static mc_kbd_layout_t *pack_load(const mc_kbd_source_t *src, const char *code)
{
    uint32_t size = 0;
    char err[64] = "";
    mc_err_t e = src->size(src->ctx, code, "layout.txt", &size);
    if (e == MC_OK && (size == 0 || size > MC_KBD_TEXT_MAX)) {
        e = MC_ERR_INVALID_ARG;
    }
    char *txt = e == MC_OK ? mc_mem_alloc(&s_quota, MC_MEM_PSRAM, size) : NULL;
    mc_kbd_layout_t *l = e == MC_OK ? mc_mem_alloc(&s_quota, MC_MEM_PSRAM, sizeof(*l)) : NULL;
    if (e == MC_OK && (!txt || !l)) {
        e = MC_ERR_NO_MEM;
    }
    if (e == MC_OK) {
        e = src->read(src->ctx, code, "layout.txt", txt, size);
    }
    if (e == MC_OK) {
        e = mc_kbd_parse(txt, size, l, err, sizeof(err));
    }
    if (txt) {
        mc_mem_free(&s_quota, txt);
    }
    if (e != MC_OK) {
        MC_LOGE(TAG, "%s: layout not usable: %s %s", code, mc_err_name(e), err);
        if (l) {
            mc_mem_free(&s_quota, l);
        }
        return NULL;
    }
    return l;
}

static void retire(mc_kbd_layout_t *l)
{
    if (l && s_retired_n < sizeof(s_retired) / sizeof(s_retired[0])) {
        s_retired[s_retired_n++] = l; /* a reader may still hold it */
    }
}

const mc_kbd_layout_t *mc_kbd_layout(void)
{
    if (!s_ready) {
        return NULL;
    }
    mc_mutex_lock(&s_mutex);
    const char *code = effective();
    int b = builtin_index(code);
    const mc_kbd_layout_t *l = b >= 0 ? &s_builtin[b] : NULL;
    pack_t *p = b < 0 ? find_pack(code) : NULL;
    if (p && p->layout) {
        l = p->layout;
    } else if (p && !p->failed) {
        /* Load without the lock: the source reads through other services. */
        mc_kbd_source_t src = p->src;
        uint32_t gen = p->gen;
        char c[MC_KBD_CODE_MAX];
        strcpy(c, code);
        mc_mutex_unlock(&s_mutex);
        mc_kbd_layout_t *loaded = pack_load(&src, c);
        mc_mutex_lock(&s_mutex);
        p = find_pack(c);
        if (p && p->gen == gen && !p->layout) {
            p->layout = loaded;
            p->failed = !loaded;
        } else {
            retire(loaded);
        }
        l = p && p->layout ? p->layout : NULL;
    }
    mc_mutex_unlock(&s_mutex);
    return l ? l : &s_builtin[0];
}

mc_err_t mc_kbd_pack_add(const char *code, const char *name, const mc_kbd_source_t *src)
{
    if (!mc_kbd_code_valid(code) || builtin_index(code) >= 0 || !name || !name[0] ||
        strlen(name) >= MC_KBD_NAME_MAX || !mc_utf8_text_valid(name, strlen(name)) || strchr(name, '\n') || !src ||
        !src->size || !src->read) {
        return MC_ERR_INVALID_ARG;
    }
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    mc_err_t err = MC_ERR_FULL;
    mc_mutex_lock(&s_mutex);
    pack_t *p = find_pack(code);
    if (p && strcmp(p->name, name) == 0 && p->src.size == src->size && p->src.read == src->read &&
        p->src.ctx == src->ctx && p->src.stamp == src->stamp) {
        mc_mutex_unlock(&s_mutex);
        return MC_OK; /* the same pack again */
    }
    if (p) {
        retire(p->layout);
        p->layout = NULL;
        p->failed = false;
    }
    for (size_t i = 0; !p && i < MC_KBD_PACKS_MAX; i++) {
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
        p->gen = ++s_gen;
        s_changed |= is_active(code);
        err = MC_OK;
    }
    mc_mutex_unlock(&s_mutex);
    return err;
}

mc_err_t mc_kbd_pack_remove(const char *code)
{
    if (!s_ready || !code) {
        return MC_ERR_NOT_FOUND;
    }
    mc_err_t err = MC_ERR_NOT_FOUND;
    mc_mutex_lock(&s_mutex);
    pack_t *p = find_pack(code);
    if (p) {
        retire(p->layout);
        s_changed |= is_active(code); /* the choice stays stored */
        memset(p, 0, sizeof(*p));
        err = MC_OK;
    }
    mc_mutex_unlock(&s_mutex);
    return err;
}

void mc_kbd_restore(void)
{
    if (!s_ready) {
        return;
    }
    mc_mutex_lock(&s_mutex);
    bool changed = s_changed;
    mc_mutex_unlock(&s_mutex);
    if (changed) {
        notify();
    }
}

mc_err_t mc_kbd_file_load(const char *file, size_t max, void **out, size_t *len)
{
    if (!file || !out || !len) {
        return MC_ERR_INVALID_ARG;
    }
    *out = NULL;
    *len = 0;
    if (!s_ready) {
        return MC_ERR_INVALID_STATE;
    }
    char code[MC_KBD_CODE_MAX];
    mc_mutex_lock(&s_mutex);
    snprintf(code, sizeof(code), "%s", effective());
    pack_t *p = find_pack(code);
    mc_kbd_source_t src = p ? p->src : (mc_kbd_source_t){0};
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

void mc_kbd_file_free(void *buf)
{
    if (buf) {
        mc_mem_free(&s_quota, buf);
    }
}

mc_err_t mc_kbd_add_listener(mc_kbd_listener_t cb, void *ctx)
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
