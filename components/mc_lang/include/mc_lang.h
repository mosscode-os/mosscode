/*
 * Languages (L3). German and English are built in (tables from strings.tsv,
 * see mc_base.h); more languages come as language packs, whose texts and
 * fonts are read through a source given by the package service.
 *
 * The language is stored (owner "os.lang") and defaults to German. Texts
 * returned by mc_lang_text() stay valid until the restart: packs that were
 * loaded once are never freed, so a pointer held across a switch is safe.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_LANG_CODE_MAX 8   /* "de", "pt-br": [a-z]{2,3} with an optional -suffix */
#define MC_LANG_NAME_MAX 32  /* name in the language itself, "Français" */
#define MC_LANG_PACKS_MAX 8
#define MC_LANG_TEXT_MAX (128u * 1024u) /* strings.txt of a pack */
#define MC_LANG_FALLBACK "en"           /* when the active pack goes away */

#define MC_LANG_KEYBOARD_MAX 16 /* code of a keyboard layout, see mc_kbd.h */

typedef struct {
    char code[MC_LANG_CODE_MAX];
    char name[MC_LANG_NAME_MAX];
    bool builtin;
    char keyboard[MC_LANG_KEYBOARD_MAX]; /* layout the language suggests, "" = none */
} mc_lang_info_t;

/** Reads the files of language pack @p code ("strings.txt", "font-20.bin", ...). */
typedef struct {
    mc_err_t (*size)(void *ctx, const char *code, const char *file, uint32_t *size);
    mc_err_t (*read)(void *ctx, const char *code, const char *file, void *buf, size_t size);
    void *ctx;
    uint32_t stamp; /* changes with the content; adding the same stamp again keeps the loaded texts */
    const char *keyboard; /* optional: keyboard layout the pack suggests (copied) */
} mc_lang_source_t;

/** Loads the stored language. A pack language becomes active once its pack is added. */
mc_err_t mc_lang_init(void);

/** True for a valid language code. */
bool mc_lang_code_valid(const char *code);

/** Active language code. */
void mc_lang_code(char out[MC_LANG_CODE_MAX]);

/** Stored language code (the active one, or a pack language whose pack is not there yet). */
void mc_lang_stored(char out[MC_LANG_CODE_MAX]);

/** Text @p id of @p table in the active language: pack, then English, then German. Never NULL. */
const char *mc_lang_text(const mc_text_table_t *table, unsigned id);

/*
 * Plural forms (CLDR categories for whole numbers). Tables have KEY.one and
 * KEY.other (German and English need no more); a language pack may add
 * KEY.zero, KEY.two, KEY.few and KEY.many where its language needs them.
 */
typedef enum {
    MC_PLURAL_ZERO,
    MC_PLURAL_ONE,
    MC_PLURAL_TWO,
    MC_PLURAL_FEW,
    MC_PLURAL_MANY,
    MC_PLURAL_OTHER,
} mc_plural_t;

/** Category of @p n in language @p code ("pl": 1 one, 2 few, 5 many). */
mc_plural_t mc_lang_plural_of(const char *code, uint32_t n);

/** Category of @p n in the active language. */
mc_plural_t mc_lang_plural(uint32_t n);

/** Name of a category: "zero", "one", "two", "few", "many", "other". */
const char *mc_lang_plural_name(mc_plural_t p);

/**
 * Text for the number @p n: @p id_one or @p id_other of @p table (keys
 * KEY.one and KEY.other), or KEY.few etc. from the active pack where the
 * language has that category. Placeholders are those of the German KEY.other.
 */
const char *mc_lang_text_n(const mc_text_table_t *table, unsigned id_one, unsigned id_other, uint32_t n);

/** Text @p key of section @p owner in the active pack, NULL if there is none. */
const char *mc_lang_pack_text(const char *owner, const char *key);

/** Switches the language (built in or added pack) and stores it. Calls the listeners. */
mc_err_t mc_lang_set(const char *code);

/**
 * Activates the stored language again, or MC_LANG_FALLBACK while its pack is
 * missing. Call after adding, replacing or removing packs (outside other
 * services' locks): it loads a pack's texts and calls the listeners if
 * anything changed.
 */
mc_err_t mc_lang_restore(void);

/** Built-in languages, then the added packs. */
size_t mc_lang_count(void);
mc_err_t mc_lang_info(size_t index, mc_lang_info_t *out);

/**
 * Adds a pack ("de" and "en" are built in), or replaces a pack with this
 * code if name, source or stamp differ (an update). @p src->ctx must stay
 * valid until the pack is removed or replaced. Does not switch: see
 * mc_lang_restore().
 */
mc_err_t mc_lang_pack_add(const char *code, const char *name, const mc_lang_source_t *src);

/** Removes a pack; if it was active, texts fall back to MC_LANG_FALLBACK (listeners: mc_lang_restore()). */
mc_err_t mc_lang_pack_remove(const char *code);

/**
 * Reads file @p file of the active pack into a new buffer (PSRAM). Free it
 * with mc_lang_file_free(). MC_ERR_NOT_FOUND without a pack or file.
 */
mc_err_t mc_lang_file_load(const char *file, size_t max, void **out, size_t *len);
void mc_lang_file_free(void *buf);

typedef void (*mc_lang_listener_t)(void *ctx);

/** Called after the language changed (on the switching task, outside locks). Up to 4. */
mc_err_t mc_lang_add_listener(mc_lang_listener_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
