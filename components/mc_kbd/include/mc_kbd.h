/*
 * Keyboard layouts (L3). German QWERTZ and English (US) QWERTY are built in,
 * more come as keyboard packs. Several layouts can be active; the OS
 * keyboard shows the current one and cycles through the active ones with a
 * globe key. Stored under owner "os.keyboard".
 *
 * Layout file (layout.txt, also the built-in ones):
 *
 *     # comment
 *     extra=ąę                   label of the {extra} key (needs [extra])
 *     [lower]                    layers: lower (required), upper, extra, symbols
 *     q w e r t z u i o p ü      keys separated by spaces, UTF-8, up to 11 bytes
 *     {shift} y x c v b n m {bksp}
 *     {sym} , {space} . {enter}
 *
 * Special keys: {shift} {bksp} {sym} {abc} {extra} {space} {enter} {gap}.
 * A letter is 2 units wide, special keys 3, {gap} 1 (invisible), {space}
 * fills its row; shorter rows are centred with invisible padding, so letters
 * have the same width in every row of a layer. Without [symbols] the
 * built-in layer of digits and signs is used.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_KBD_CODE_MAX 16     /* "de-qwertz": [a-z0-9-] */
#define MC_KBD_NAME_MAX 32
#define MC_KBD_KEY_MAX 12      /* bytes of a key label incl. NUL */
#define MC_KBD_ROWS 5
#define MC_KBD_ROW_KEYS 14
#define MC_KBD_ACTIVE_MAX 4
#define MC_KBD_PACKS_MAX 8
#define MC_KBD_TEXT_MAX (8u * 1024u) /* layout.txt */
#define MC_KBD_DEFAULT "de-qwertz"

typedef enum { MC_KBD_LOWER = 0, MC_KBD_UPPER, MC_KBD_EXTRA, MC_KBD_SYMBOLS, MC_KBD_LAYERS } mc_kbd_layer_id_t;

typedef enum {
    MC_KBD_KEY_CHAR = 0,
    MC_KBD_KEY_SHIFT,
    MC_KBD_KEY_BKSP,
    MC_KBD_KEY_SYM,
    MC_KBD_KEY_ABC,
    MC_KBD_KEY_EXTRA,
    MC_KBD_KEY_SPACE,
    MC_KBD_KEY_ENTER,
    MC_KBD_KEY_GLOBE,
    MC_KBD_KEY_GAP,
} mc_kbd_key_kind_t;

typedef struct {
    uint8_t kind;  /* mc_kbd_key_kind_t */
    uint8_t units; /* width */
    char text[MC_KBD_KEY_MAX];
} mc_kbd_key_t;

typedef struct {
    uint8_t count;
    uint8_t pad_left, pad_right; /* invisible units that centre the row */
    mc_kbd_key_t keys[MC_KBD_ROW_KEYS];
} mc_kbd_row_t;

typedef struct {
    uint8_t rows;
    uint8_t units; /* width of every row incl. padding */
    mc_kbd_row_t row[MC_KBD_ROWS];
} mc_kbd_layer_t;

typedef struct {
    bool has[MC_KBD_LAYERS];
    char extra_label[MC_KBD_KEY_MAX];
    mc_kbd_layer_t layer[MC_KBD_LAYERS];
} mc_kbd_layout_t;

/** Parses a layout file. MC_ERR_INVALID_ARG with a reason in @p err (optional). */
mc_err_t mc_kbd_parse(const char *txt, size_t len, mc_kbd_layout_t *out, char *err, size_t err_size);

bool mc_kbd_code_valid(const char *code);

typedef struct {
    char code[MC_KBD_CODE_MAX];
    char name[MC_KBD_NAME_MAX];
    bool builtin;
    bool active;
    bool current;
} mc_kbd_info_t;

/** Loads the stored choice. Pack layouts count once their pack is added. */
mc_err_t mc_kbd_init(void);

/** Built-in layouts, then the added packs. */
size_t mc_kbd_count(void);
mc_err_t mc_kbd_info(size_t index, mc_kbd_info_t *out);

/** Switches a layout on or off (the last active one stays on). Stored. */
mc_err_t mc_kbd_set_active(const char *code, bool on);

/** Makes a layout active and current (e.g. the one a language suggests). Stored. */
mc_err_t mc_kbd_select(const char *code);

/** The next active layout becomes current (globe key). */
mc_err_t mc_kbd_next(void);

/** Active layouts that are available now. */
size_t mc_kbd_active_count(void);

/** Code of the current layout. */
void mc_kbd_current(char out[MC_KBD_CODE_MAX]);

/** The current layout, parsed; never NULL (falls back to German). Valid until the restart. */
const mc_kbd_layout_t *mc_kbd_layout(void);

/** Reads the files of keyboard pack @p code ("layout.txt", "font-20.bin", ...). */
typedef struct {
    mc_err_t (*size)(void *ctx, const char *code, const char *file, uint32_t *size);
    mc_err_t (*read)(void *ctx, const char *code, const char *file, void *buf, size_t size);
    void *ctx;
    uint32_t stamp; /* changes with the content */
} mc_kbd_source_t;

/** Adds or replaces a keyboard pack (see mc_lang_pack_add). */
mc_err_t mc_kbd_pack_add(const char *code, const char *name, const mc_kbd_source_t *src);
mc_err_t mc_kbd_pack_remove(const char *code);

/** Calls the listeners if packs or the choice changed without them being told. */
void mc_kbd_restore(void);

/** File @p file of the current layout's pack (fonts); MC_ERR_NOT_FOUND for built-in layouts. */
mc_err_t mc_kbd_file_load(const char *file, size_t max, void **out, size_t *len);
void mc_kbd_file_free(void *buf);

typedef void (*mc_kbd_listener_t)(void *ctx);

/** Called after the current layout or the set of active ones changed. Up to 4. */
mc_err_t mc_kbd_add_listener(mc_kbd_listener_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
