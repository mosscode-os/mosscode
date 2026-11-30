/*
 * Mosscode base types (L0). Usable by every layer, including apps.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Maximum length of an app id including the terminating NUL. */
#define MC_APP_ID_MAX 64

typedef enum {
    MC_OK = 0,
    MC_ERR_INVALID_ARG = -1,
    MC_ERR_INVALID_STATE = -2,
    MC_ERR_NO_MEM = -3,
    MC_ERR_DENIED = -4,        /**< capability missing */
    MC_ERR_QUOTA = -5,         /**< quota exceeded */
    MC_ERR_NOT_FOUND = -6,
    MC_ERR_NOT_SUPPORTED = -7, /**< operation not provided by this build */
    MC_ERR_BUF_TOO_SMALL = -8,
    MC_ERR_FULL = -9,
    MC_ERR_IO = -10,
    MC_ERR_TIMEOUT = -11,
    MC_ERR_CRASHED = -12, /**< an app ended with a trap or was stopped by force */
} mc_err_t;

/** Local date and time. */
typedef struct {
    int16_t year;   /* e.g. 2026 */
    int8_t month;   /* 1..12 */
    int8_t day;     /* 1..31 */
    int8_t hour;    /* 0..23 */
    int8_t minute;  /* 0..59 */
    int8_t second;  /* 0..59 */
    int8_t weekday; /* 0 = Monday .. 6 = Sunday */
} mc_datetime_t;

/** Name of an error code, e.g. "MC_ERR_DENIED". */
const char *mc_err_name(mc_err_t err);

/** Fills @p buf with random bytes from the hardware (device) or the OS (host). */
void mc_random(void *buf, size_t len);

/** 32-bit FNV-1a hash of a NUL-terminated string. */
uint32_t mc_hash_fnv1a(const char *s);

/**
 * Checks an app id: 1..63 characters from [a-z0-9._-], starting with a
 * letter, no empty segments ("a..b", trailing dot). Example: "de.example.weather".
 */
bool mc_app_id_valid(const char *id);

/** Length of the UTF-8 sequence at @p s (at most @p avail bytes), 0 if invalid. */
size_t mc_utf8_seq(const unsigned char *s, size_t avail);

/** True if @p s (@p len bytes) is valid UTF-8 without control characters. */
bool mc_utf8_text_valid(const char *s, size_t len);

/* ---- texts in several languages ------------------------------------------
 * Built-in texts come from a strings.tsv per component or app; the generator
 * tools/lang/gen_strings.py turns it into one table. Texts never contain
 * printf formats: placeholders are {1} .. {9}, in any order. */

typedef struct {
    const char *owner;        /**< "os.shell", app id, ...: section in language packs */
    uint16_t count;
    const char *const *keys;  /**< stable keys, e.g. "home.notifications" */
    const char *const *de;
    const char *const *en;
} mc_text_table_t;

/**
 * Copies @p tmpl to @p buf and replaces {1} .. {9} with @p args (an index
 * past @p n gives nothing). Everything else, also '%', is copied as is. Cuts
 * at a UTF-8 boundary if @p buf is too small. Returns the length written.
 */
size_t mc_text_fmtv(char *buf, size_t size, const char *tmpl, const char *const *args, size_t n);

/** mc_text_fmtv with the arguments listed: mc_text_fmt(buf, sizeof(buf), tmpl, a, b). */
#define mc_text_fmt(buf, size, tmpl, ...)                                          \
    mc_text_fmtv((buf), (size), (tmpl), (const char *const[]){__VA_ARGS__},        \
                 sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *))

/** Copies @p s (placeholders included), cut at a UTF-8 boundary. Returns the length. */
size_t mc_text_copy(char *buf, size_t size, const char *s);

/** Bit i-1 set for every placeholder {i} in @p s. */
uint16_t mc_text_placeholders(const char *s);

#ifdef __cplusplus
}
#endif
