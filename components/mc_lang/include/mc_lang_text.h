/*
 * Reader for strings.txt (language packs and store apps):
 *
 *     # comment
 *     [section]            pack: owner ("os.shell", app id); app: language ("de")
 *     key=text             escapes \n and \\ ; placeholders {1} .. {9}
 *
 * Sections: [A-Za-z0-9._-]; keys: [a-z0-9_.]. Lines that break a rule
 * (also text with invalid UTF-8 or control characters) are skipped.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char *p;
    const char *end;
    const char *section; /* current, NULL before the first valid one */
} mc_lang_text_iter_t;

typedef struct {
    const char *section, *key, *value;
} mc_lang_text_entry_t;

/** Upper bound for the entries in @p txt. */
size_t mc_lang_text_count(const char *txt, size_t len);

/** Iterates @p txt (@p len bytes, txt[len] must be writable, it becomes NUL). */
void mc_lang_text_iter_init(mc_lang_text_iter_t *it, char *txt, size_t len);

/** Next valid entry; terminates and unescapes it in place. False at the end. */
bool mc_lang_text_next_inplace(mc_lang_text_iter_t *it, mc_lang_text_entry_t *out);

/**
 * Finds @p key in @p section of @p txt (read only) and copies the unescaped
 * text to @p out (cut at a UTF-8 boundary). MC_ERR_NOT_FOUND if missing or invalid.
 */
mc_err_t mc_lang_text_find(const char *txt, size_t len, const char *section, const char *key, char *out,
                           size_t size);

#ifdef __cplusplus
}
#endif
