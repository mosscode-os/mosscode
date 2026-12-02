/*
 * NDEF messages (L0): reading and building the records NFC tags carry
 * (NFC Forum NDEF 1.0, RTD Text and URI). A pure library without OS access;
 * apps may use it too (layers.conf, app_libs).
 *
 * A message is the plain record sequence, without the TLV around it that a
 * tag stores (the NFC service adds and removes that).
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Type name formats */
#define MC_NDEF_TNF_EMPTY     0
#define MC_NDEF_TNF_WELL_KNOWN 1 /* type "T" (text), "U" (URI), ... */
#define MC_NDEF_TNF_MIME      2 /* type is a MIME type, e.g. "text/vcard" */
#define MC_NDEF_TNF_URI       3
#define MC_NDEF_TNF_EXTERNAL  4
#define MC_NDEF_TNF_UNKNOWN   5
#define MC_NDEF_TNF_UNCHANGED 6

typedef enum {
    MC_NDEF_OTHER = 0,
    MC_NDEF_TEXT,  /* well-known "T" */
    MC_NDEF_URI,   /* well-known "U" */
    MC_NDEF_VCARD, /* MIME text/vcard or text/x-vcard */
    MC_NDEF_MIME,  /* another MIME type */
    MC_NDEF_EMPTY,
} mc_ndef_kind_t;

typedef struct {
    uint8_t tnf;
    uint8_t type_len;
    uint8_t id_len;
    uint32_t payload_len;
    const uint8_t *type; /* point into the message */
    const uint8_t *id;
    const uint8_t *payload;
} mc_ndef_record_t;

/**
 * Next record of @p msg from *@p pos on; advances *@p pos. Start with 0.
 * MC_ERR_NOT_FOUND after the last record, MC_ERR_INVALID_ARG for a broken
 * message, MC_ERR_NOT_SUPPORTED for chunked records.
 */
mc_err_t mc_ndef_next(const uint8_t *msg, size_t len, size_t *pos, mc_ndef_record_t *out);

/** Number of records, or a negative error as mc_ndef_next() returns it. */
int mc_ndef_count(const uint8_t *msg, size_t len);

mc_ndef_kind_t mc_ndef_kind(const mc_ndef_record_t *rec);

/** Text of a text record (UTF-8 only) and its language code (may be NULL).
 *  MC_ERR_NOT_SUPPORTED for UTF-16, MC_ERR_BUF_TOO_SMALL cuts the text. */
mc_err_t mc_ndef_text(const mc_ndef_record_t *rec, char *lang, size_t lang_size, char *text, size_t size);

/** Full URI of a URI record (the prefix code expanded). */
mc_err_t mc_ndef_uri(const mc_ndef_record_t *rec, char *out, size_t size);

/* ---- building ------------------------------------------------------------ */

typedef struct {
    uint8_t *buf;
    size_t size;
    size_t len;
    size_t last; /* offset of the last record's header */
    bool any;
} mc_ndef_writer_t;

void mc_ndef_writer_init(mc_ndef_writer_t *w, uint8_t *buf, size_t size);

/** Appends a record (short form below 256 bytes of payload). MC_ERR_FULL if it does not fit. */
mc_err_t mc_ndef_add(mc_ndef_writer_t *w, uint8_t tnf, const void *type, size_t type_len, const void *payload,
                     size_t payload_len);
/** Text record, UTF-8, with a language code such as "de" ("en" if NULL). */
mc_err_t mc_ndef_add_text(mc_ndef_writer_t *w, const char *lang, const char *text);
/** URI record; a known prefix ("https://www." ...) is stored as its code. */
mc_err_t mc_ndef_add_uri(mc_ndef_writer_t *w, const char *uri);
mc_err_t mc_ndef_add_mime(mc_ndef_writer_t *w, const char *mime, const void *data, size_t len);

/* ---- TLV on tags (NFC Forum Type 2 and Type 5) ---------------------------
 * The user memory of a tag holds TLV blocks: NULL (0x00), lock and memory
 * control (0x01, 0x02), the NDEF message (0x03) and the terminator (0xFE). */
#define MC_NDEF_TLV_NULL 0x00
#define MC_NDEF_TLV_MESSAGE 0x03
#define MC_NDEF_TLV_END 0xFE

/** Finds the NDEF message TLV in @p area: offset and length of the message.
 *  MC_ERR_NOT_FOUND if there is none (an empty tag), MC_ERR_INVALID_ARG if broken. */
mc_err_t mc_ndef_tlv_find(const uint8_t *area, size_t len, size_t *msg_off, size_t *msg_len);

/** Wraps @p msg as an NDEF message TLV plus terminator into @p out; *@p out_len
 *  is the length written. MC_ERR_FULL if it does not fit. */
mc_err_t mc_ndef_tlv_wrap(const uint8_t *msg, size_t len, uint8_t *out, size_t size, size_t *out_len);

#ifdef __cplusplus
}
#endif
