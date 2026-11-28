/*
 * Small strict JSON reader (L0) for manifests and catalogs. Parses into a
 * caller-supplied token array without allocating. Rejects what an attacker
 * could use to confuse two readers: duplicate keys, invalid UTF-8, control
 * characters in strings, nesting deeper than MC_JSON_MAX_DEPTH, trailing data.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_JSON_MAX_DEPTH 16

typedef enum {
    MC_JSON_OBJECT = 1,
    MC_JSON_ARRAY,
    MC_JSON_STRING,
    MC_JSON_NUMBER,
    MC_JSON_TRUE,
    MC_JSON_FALSE,
    MC_JSON_NULL,
} mc_json_type_t;

typedef struct {
    uint8_t type;    /* mc_json_type_t */
    uint32_t start;  /* first byte (strings: after the quote) */
    uint32_t end;    /* one past the last byte (strings: the closing quote) */
    uint32_t size;   /* objects: members, arrays: elements */
    uint32_t next;   /* index of the first token after this value */
} mc_json_tok_t;

typedef struct {
    const char *text;
    size_t len;
    mc_json_tok_t *toks;
    size_t count;
} mc_json_t;

/**
 * Parses @p text. In an object, a member is a string token followed by its
 * value. MC_ERR_INVALID_ARG on a syntax error, MC_ERR_FULL if @p max_toks is
 * too small.
 */
mc_err_t mc_json_parse(mc_json_t *doc, const char *text, size_t len, mc_json_tok_t *toks, size_t max_toks);

/** Type of token @p tok, 0 if @p tok is out of range. */
mc_json_type_t mc_json_type(const mc_json_t *doc, int tok);

/** Value of member @p key in object @p obj, or -1. */
int mc_json_get(const mc_json_t *doc, int obj, const char *key);

/** Element @p n of array @p arr, or -1. */
int mc_json_elem(const mc_json_t *doc, int arr, size_t n);

/** Unescaped string. MC_ERR_BUF_TOO_SMALL if it does not fit (incl. NUL). */
mc_err_t mc_json_string(const mc_json_t *doc, int tok, char *buf, size_t size);

/** Integer within [min, max]; fractions and exponents are rejected. */
mc_err_t mc_json_int(const mc_json_t *doc, int tok, int64_t min, int64_t max, int64_t *out);

/* Shortcuts for object members: MC_ERR_NOT_FOUND if the key is missing,
 * MC_ERR_INVALID_ARG if the value has the wrong type or range. */
mc_err_t mc_json_get_string(const mc_json_t *doc, int obj, const char *key, char *buf, size_t size);
mc_err_t mc_json_get_int(const mc_json_t *doc, int obj, const char *key, int64_t min, int64_t max, int64_t *out);

#ifdef __cplusplus
}
#endif
