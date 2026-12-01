/* Parser for layout.txt (see mc_kbd.h). Pure: also used by the spore tool. */
#include <stdio.h>
#include <string.h>

#include "mc_kbd.h"

#define LETTER_UNITS 2
#define SPECIAL_UNITS 3
#define SPACE_MIN_UNITS 4

static const char *const LAYER_NAMES[MC_KBD_LAYERS] = {"lower", "upper", "extra", "symbols"};

static const struct {
    const char *token;
    mc_kbd_key_kind_t kind;
} SPECIAL[] = {
    {"{shift}", MC_KBD_KEY_SHIFT}, {"{bksp}", MC_KBD_KEY_BKSP},   {"{sym}", MC_KBD_KEY_SYM},
    {"{abc}", MC_KBD_KEY_ABC},     {"{extra}", MC_KBD_KEY_EXTRA}, {"{space}", MC_KBD_KEY_SPACE},
    {"{enter}", MC_KBD_KEY_ENTER}, {"{gap}", MC_KBD_KEY_GAP},
};

/* Digits and signs, for layouts without their own [symbols]. */
static const char DEFAULT_SYMBOLS[] = "[symbols]\n"
                                      "1 2 3 4 5 6 7 8 9 0\n"
                                      "- / : ; ( ) € & @ \"\n"
                                      "_ + = # % ' ? ! {bksp}\n"
                                      "{abc} , {space} . {enter}\n";

static mc_err_t fail(char *err, size_t size, int line, const char *what)
{
    if (err && size) {
        snprintf(err, size, "line %d: %s", line, what);
    }
    return MC_ERR_INVALID_ARG;
}

bool mc_kbd_code_valid(const char *code)
{
    size_t n = code ? strnlen(code, MC_KBD_CODE_MAX) : 0;
    if (n < 2 || n >= MC_KBD_CODE_MAX || code[0] == '-' || code[n - 1] == '-') {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = code[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

static bool layer_has(const mc_kbd_layer_t *l, mc_kbd_key_kind_t kind)
{
    for (int r = 0; r < l->rows; r++) {
        for (int k = 0; k < l->row[r].count; k++) {
            if (l->row[r].keys[k].kind == kind) {
                return true;
            }
        }
    }
    return false;
}

/* Widths: letters 2, special keys 3, gaps 1; spaces fill, short rows are centred. */
static void lay_out(mc_kbd_layer_t *l)
{
    unsigned width = 0;
    for (int r = 0; r < l->rows; r++) {
        mc_kbd_row_t *row = &l->row[r];
        unsigned units = 0, spaces = 0;
        for (int k = 0; k < row->count; k++) {
            mc_kbd_key_t *key = &row->keys[k];
            key->units = key->kind == MC_KBD_KEY_CHAR ? LETTER_UNITS : key->kind == MC_KBD_KEY_GAP ? 1 : SPECIAL_UNITS;
            if (key->kind == MC_KBD_KEY_SPACE) {
                spaces++;
            } else {
                units += key->units;
            }
        }
        unsigned need = units + spaces * SPACE_MIN_UNITS;
        width = need > width ? need : width;
    }
    l->units = (uint8_t)width;
    for (int r = 0; r < l->rows; r++) {
        mc_kbd_row_t *row = &l->row[r];
        unsigned units = 0, spaces = 0;
        for (int k = 0; k < row->count; k++) {
            if (row->keys[k].kind == MC_KBD_KEY_SPACE) {
                spaces++;
            } else {
                units += row->keys[k].units;
            }
        }
        row->pad_left = row->pad_right = 0;
        if (spaces) {
            unsigned left = width - units, each = left / spaces, extra = left % spaces;
            for (int k = 0; k < row->count; k++) {
                if (row->keys[k].kind == MC_KBD_KEY_SPACE) {
                    row->keys[k].units = (uint8_t)(each + (extra ? 1 : 0));
                    extra -= extra ? 1 : 0;
                }
            }
        } else {
            row->pad_left = (uint8_t)((width - units) / 2);
            row->pad_right = (uint8_t)(width - units - row->pad_left);
        }
    }
}

/* One row of keys separated by spaces. */
static mc_err_t parse_row(const char *s, size_t n, mc_kbd_row_t *row, char *err, size_t err_size, int line)
{
    memset(row, 0, sizeof(*row));
    size_t i = 0;
    while (i < n) {
        while (i < n && s[i] == ' ') {
            i++;
        }
        size_t start = i;
        while (i < n && s[i] != ' ') {
            i++;
        }
        size_t len = i - start;
        if (!len) {
            break;
        }
        if (row->count == MC_KBD_ROW_KEYS) {
            return fail(err, err_size, line, "more than 14 keys in a row");
        }
        mc_kbd_key_t *key = &row->keys[row->count++];
        key->kind = MC_KBD_KEY_CHAR;
        for (size_t t = 0; t < sizeof(SPECIAL) / sizeof(SPECIAL[0]); t++) {
            if (strlen(SPECIAL[t].token) == len && memcmp(SPECIAL[t].token, s + start, len) == 0) {
                key->kind = (uint8_t)SPECIAL[t].kind;
            }
        }
        if (key->kind != MC_KBD_KEY_CHAR) {
            continue;
        }
        if (len >= MC_KBD_KEY_MAX || !mc_utf8_text_valid(s + start, len) || memchr(s + start, '\n', len)) {
            return fail(err, err_size, line, "key too long or not valid UTF-8 text");
        }
        memcpy(key->text, s + start, len);
        key->text[len] = '\0';
    }
    return row->count ? MC_OK : fail(err, err_size, line, "empty row");
}

static mc_err_t parse_text(const char *txt, size_t len, mc_kbd_layout_t *out, char *err, size_t err_size)
{
    int layer = -1, line = 0;
    const char *p = txt, *end = txt + len;
    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        size_t n = eol ? (size_t)(eol - p) : (size_t)(end - p);
        const char *s = p;
        p = eol ? eol + 1 : end;
        line++;
        if (n && s[n - 1] == '\r') {
            n--;
        }
        if (!n || s[0] == '#') {
            continue;
        }
        if (s[0] == '[') {
            layer = -1;
            for (int l = 0; l < MC_KBD_LAYERS; l++) {
                size_t ln = strlen(LAYER_NAMES[l]);
                if (n == ln + 2 && s[n - 1] == ']' && memcmp(s + 1, LAYER_NAMES[l], ln) == 0) {
                    layer = l;
                }
            }
            if (layer < 0) {
                return fail(err, err_size, line, "unknown layer");
            }
            if (out->has[layer]) {
                return fail(err, err_size, line, "layer twice");
            }
            out->has[layer] = true;
            continue;
        }
        if (layer < 0) {
            if (n > 6 && memcmp(s, "extra=", 6) == 0) {
                if (n - 6 >= MC_KBD_KEY_MAX || !mc_utf8_text_valid(s + 6, n - 6)) {
                    return fail(err, err_size, line, "bad extra label");
                }
                memcpy(out->extra_label, s + 6, n - 6);
                out->extra_label[n - 6] = '\0';
                continue;
            }
            return fail(err, err_size, line, "keys outside a layer");
        }
        mc_kbd_layer_t *l = &out->layer[layer];
        if (l->rows == MC_KBD_ROWS) {
            return fail(err, err_size, line, "more than 5 rows");
        }
        mc_err_t e = parse_row(s, n, &l->row[l->rows], err, err_size, line);
        if (e != MC_OK) {
            return e;
        }
        l->rows++;
    }
    return MC_OK;
}

mc_err_t mc_kbd_parse(const char *txt, size_t len, mc_kbd_layout_t *out, char *err, size_t err_size)
{
    if (!txt || !out || len > MC_KBD_TEXT_MAX) {
        return fail(err, err_size, 0, "no text or too large");
    }
    memset(out, 0, sizeof(*out));
    mc_err_t e = parse_text(txt, len, out, err, err_size);
    if (e != MC_OK) {
        return e;
    }
    if (!out->has[MC_KBD_SYMBOLS]) {
        e = parse_text(DEFAULT_SYMBOLS, sizeof(DEFAULT_SYMBOLS) - 1, out, err, err_size);
        if (e != MC_OK) {
            return e;
        }
    }
    const mc_kbd_layer_t *lower = &out->layer[MC_KBD_LOWER];
    if (!out->has[MC_KBD_LOWER] || !layer_has(lower, MC_KBD_KEY_BKSP) || !layer_has(lower, MC_KBD_KEY_ENTER)) {
        return fail(err, err_size, 0, "[lower] with {bksp} and {enter} is required");
    }
    bool shift = false, extra = false;
    for (int l = 0; l < MC_KBD_LAYERS; l++) {
        if (!out->has[l]) {
            continue;
        }
        if (!out->layer[l].rows) {
            return fail(err, err_size, 0, "empty layer");
        }
        shift |= layer_has(&out->layer[l], MC_KBD_KEY_SHIFT);
        extra |= layer_has(&out->layer[l], MC_KBD_KEY_EXTRA);
        if ((l == MC_KBD_EXTRA || l == MC_KBD_SYMBOLS) && !layer_has(&out->layer[l], MC_KBD_KEY_ABC)) {
            return fail(err, err_size, 0, "[extra] and [symbols] need {abc} to go back");
        }
    }
    if (shift && !out->has[MC_KBD_UPPER]) {
        return fail(err, err_size, 0, "{shift} needs [upper]");
    }
    if (extra && (!out->has[MC_KBD_EXTRA] || !out->extra_label[0])) {
        return fail(err, err_size, 0, "{extra} needs [extra] and extra=label");
    }
    for (int l = 0; l < MC_KBD_LAYERS; l++) {
        if (out->has[l]) {
            lay_out(&out->layer[l]);
        }
    }
    return MC_OK;
}
