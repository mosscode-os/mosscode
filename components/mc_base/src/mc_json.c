#include <string.h>

#include "mc_json.h"

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
    mc_json_tok_t *toks;
    size_t max;
    size_t n;
    bool full;
} parser_t;

static void skip_ws(parser_t *p)
{
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        p->pos++;
    }
}

static int new_tok(parser_t *p, mc_json_type_t type)
{
    if (p->n >= p->max) {
        p->full = true;
        return -1;
    }
    mc_json_tok_t *t = &p->toks[p->n];
    memset(t, 0, sizeof(*t));
    t->type = (uint8_t)type;
    t->start = (uint32_t)p->pos;
    return (int)p->n++;
}

static int hex4(const char *s)
{
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= c - '0';
        } else if (c >= 'a' && c <= 'f') {
            v |= c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            v |= c - 'A' + 10;
        } else {
            return -1;
        }
    }
    return v;
}

/* Length of the UTF-8 sequence at @p s (at most @p avail bytes), 0 if invalid. */
static size_t utf8_seq(const unsigned char *s, size_t avail)
{
    unsigned c = s[0];
    size_t n;
    uint32_t cp;
    if (c < 0x80) {
        return 1;
    } else if (c >= 0xC2 && c <= 0xDF) {
        n = 2;
        cp = c & 0x1F;
    } else if (c >= 0xE0 && c <= 0xEF) {
        n = 3;
        cp = c & 0x0F;
    } else if (c >= 0xF0 && c <= 0xF4) {
        n = 4;
        cp = c & 0x07;
    } else {
        return 0;
    }
    if (avail < n) {
        return 0;
    }
    for (size_t i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            return 0;
        }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    if ((n == 3 && cp < 0x800) || (n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return 0; /* overlong, out of range or surrogate */
    }
    return n;
}

/* p->pos at the opening quote. Keys may not contain escapes. */
static bool parse_string(parser_t *p, bool is_key)
{
    p->pos++;
    int t = new_tok(p, MC_JSON_STRING);
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos];
        if (c == '"') {
            if (t >= 0) {
                p->toks[t].end = (uint32_t)p->pos;
                p->toks[t].next = (uint32_t)p->n;
            }
            p->pos++;
            return true;
        }
        if (c < 0x20) {
            return false;
        }
        if (c == '\\') {
            if (is_key || p->pos + 1 >= p->len) {
                return false;
            }
            char e = p->s[p->pos + 1];
            if (e == 'u') {
                if (p->pos + 6 > p->len) {
                    return false;
                }
                int u = hex4(p->s + p->pos + 2);
                if (u <= 0 || (u >= 0xDC00 && u <= 0xDFFF)) {
                    return false; /* invalid, NUL or lone low surrogate */
                }
                p->pos += 6;
                if (u >= 0xD800 && u <= 0xDBFF) {
                    if (p->pos + 6 > p->len || p->s[p->pos] != '\\' || p->s[p->pos + 1] != 'u') {
                        return false;
                    }
                    int lo = hex4(p->s + p->pos + 2);
                    if (lo < 0xDC00 || lo > 0xDFFF) {
                        return false;
                    }
                    p->pos += 6;
                }
                continue;
            }
            if (!strchr("\"\\/bfnrt", e) || e == 0) {
                return false;
            }
            p->pos += 2;
            continue;
        }
        size_t n = utf8_seq((const unsigned char *)p->s + p->pos, p->len - p->pos);
        if (!n) {
            return false;
        }
        p->pos += n;
    }
    return false;
}

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool parse_number(parser_t *p)
{
    int t = new_tok(p, MC_JSON_NUMBER);
    if (p->pos < p->len && p->s[p->pos] == '-') {
        p->pos++;
    }
    if (p->pos >= p->len || !is_digit(p->s[p->pos])) {
        return false;
    }
    if (p->s[p->pos] == '0') {
        p->pos++;
    } else {
        while (p->pos < p->len && is_digit(p->s[p->pos])) {
            p->pos++;
        }
    }
    if (p->pos < p->len && p->s[p->pos] == '.') {
        p->pos++;
        if (p->pos >= p->len || !is_digit(p->s[p->pos])) {
            return false;
        }
        while (p->pos < p->len && is_digit(p->s[p->pos])) {
            p->pos++;
        }
    }
    if (p->pos < p->len && (p->s[p->pos] == 'e' || p->s[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len && (p->s[p->pos] == '+' || p->s[p->pos] == '-')) {
            p->pos++;
        }
        if (p->pos >= p->len || !is_digit(p->s[p->pos])) {
            return false;
        }
        while (p->pos < p->len && is_digit(p->s[p->pos])) {
            p->pos++;
        }
    }
    if (t >= 0) {
        p->toks[t].end = (uint32_t)p->pos;
        p->toks[t].next = (uint32_t)p->n;
    }
    return true;
}

static bool parse_literal(parser_t *p, const char *word, mc_json_type_t type)
{
    size_t n = strlen(word);
    if (p->pos + n > p->len || memcmp(p->s + p->pos, word, n) != 0) {
        return false;
    }
    int t = new_tok(p, type);
    p->pos += n;
    if (t >= 0) {
        p->toks[t].end = (uint32_t)p->pos;
        p->toks[t].next = (uint32_t)p->n;
    }
    return true;
}

static bool parse_value(parser_t *p, int depth);

/* True if object @p obj already has a key equal to token @p key. */
static bool duplicate_key(const parser_t *p, int obj, int key)
{
    const mc_json_tok_t *k = &p->toks[key];
    size_t klen = k->end - k->start;
    for (size_t i = (size_t)obj + 1; i < (size_t)key; i = p->toks[i + 1].next) {
        const mc_json_tok_t *o = &p->toks[i];
        if (o->end - o->start == klen && memcmp(p->s + o->start, p->s + k->start, klen) == 0) {
            return true;
        }
    }
    return false;
}

static bool parse_container(parser_t *p, int depth, bool object)
{
    if (depth >= MC_JSON_MAX_DEPTH) {
        return false;
    }
    int t = new_tok(p, object ? MC_JSON_OBJECT : MC_JSON_ARRAY);
    char close = object ? '}' : ']';
    uint32_t size = 0;
    p->pos++;
    skip_ws(p);
    if (p->pos < p->len && p->s[p->pos] == close) {
        p->pos++;
    } else {
        for (;;) {
            skip_ws(p);
            if (object) {
                if (p->pos >= p->len || p->s[p->pos] != '"') {
                    return false;
                }
                int key = (int)p->n;
                if (!parse_string(p, true)) {
                    return false;
                }
                if (!p->full && t >= 0 && duplicate_key(p, t, key)) {
                    return false;
                }
                skip_ws(p);
                if (p->pos >= p->len || p->s[p->pos] != ':') {
                    return false;
                }
                p->pos++;
                skip_ws(p);
            }
            if (!parse_value(p, depth + 1)) {
                return false;
            }
            size++;
            skip_ws(p);
            if (p->pos >= p->len) {
                return false;
            }
            if (p->s[p->pos] == ',') {
                p->pos++;
                continue;
            }
            if (p->s[p->pos] != close) {
                return false;
            }
            p->pos++;
            break;
        }
    }
    if (t >= 0) {
        p->toks[t].end = (uint32_t)p->pos;
        p->toks[t].size = size;
        p->toks[t].next = (uint32_t)p->n;
    }
    return true;
}

static bool parse_value(parser_t *p, int depth)
{
    if (p->pos >= p->len) {
        return false;
    }
    switch (p->s[p->pos]) {
    case '{':
        return parse_container(p, depth, true);
    case '[':
        return parse_container(p, depth, false);
    case '"':
        return parse_string(p, false);
    case 't':
        return parse_literal(p, "true", MC_JSON_TRUE);
    case 'f':
        return parse_literal(p, "false", MC_JSON_FALSE);
    case 'n':
        return parse_literal(p, "null", MC_JSON_NULL);
    default:
        return parse_number(p);
    }
}

mc_err_t mc_json_parse(mc_json_t *doc, const char *text, size_t len, mc_json_tok_t *toks, size_t max_toks)
{
    if (!doc || !text || !toks || !max_toks || len > UINT32_MAX - 1) {
        return MC_ERR_INVALID_ARG;
    }
    parser_t p = {.s = text, .len = len, .toks = toks, .max = max_toks};
    memset(doc, 0, sizeof(*doc));
    skip_ws(&p);
    bool ok = parse_value(&p, 0);
    skip_ws(&p);
    if (p.full) {
        return MC_ERR_FULL;
    }
    if (!ok || p.pos != p.len) {
        return MC_ERR_INVALID_ARG;
    }
    doc->text = text;
    doc->len = len;
    doc->toks = toks;
    doc->count = p.n;
    return MC_OK;
}

mc_json_type_t mc_json_type(const mc_json_t *doc, int tok)
{
    if (!doc || tok < 0 || (size_t)tok >= doc->count) {
        return 0;
    }
    return (mc_json_type_t)doc->toks[tok].type;
}

int mc_json_get(const mc_json_t *doc, int obj, const char *key)
{
    if (mc_json_type(doc, obj) != MC_JSON_OBJECT || !key) {
        return -1;
    }
    size_t klen = strlen(key);
    size_t i = (size_t)obj + 1;
    for (uint32_t m = 0; m < doc->toks[obj].size; m++) {
        const mc_json_tok_t *k = &doc->toks[i];
        if (k->end - k->start == klen && memcmp(doc->text + k->start, key, klen) == 0) {
            return (int)i + 1;
        }
        i = doc->toks[i + 1].next;
    }
    return -1;
}

int mc_json_elem(const mc_json_t *doc, int arr, size_t n)
{
    if (mc_json_type(doc, arr) != MC_JSON_ARRAY || n >= doc->toks[arr].size) {
        return -1;
    }
    size_t i = (size_t)arr + 1;
    while (n--) {
        i = doc->toks[i].next;
    }
    return (int)i;
}

static size_t put_utf8(char *out, uint32_t cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

mc_err_t mc_json_string(const mc_json_t *doc, int tok, char *buf, size_t size)
{
    if (mc_json_type(doc, tok) != MC_JSON_STRING || !buf || !size) {
        return MC_ERR_INVALID_ARG;
    }
    const mc_json_tok_t *t = &doc->toks[tok];
    const char *s = doc->text;
    size_t o = 0;
    for (size_t i = t->start; i < t->end;) {
        char tmp[4];
        size_t n;
        if (s[i] != '\\') {
            tmp[0] = s[i];
            n = 1;
            i++;
        } else if (s[i + 1] == 'u') {
            /* validated by the parser */
            uint32_t cp = (uint32_t)hex4(s + i + 2);
            i += 6;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                uint32_t lo = (uint32_t)hex4(s + i + 2);
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                i += 6;
            }
            n = put_utf8(tmp, cp);
        } else {
            char e = s[i + 1];
            tmp[0] = e == 'b' ? '\b' : e == 'f' ? '\f' : e == 'n' ? '\n' : e == 'r' ? '\r' : e == 't' ? '\t' : e;
            n = 1;
            i += 2;
        }
        if (o + n >= size) {
            buf[o] = '\0';
            return MC_ERR_BUF_TOO_SMALL;
        }
        memcpy(buf + o, tmp, n);
        o += n;
    }
    buf[o] = '\0';
    return MC_OK;
}

mc_err_t mc_json_int(const mc_json_t *doc, int tok, int64_t min, int64_t max, int64_t *out)
{
    if (mc_json_type(doc, tok) != MC_JSON_NUMBER || !out) {
        return MC_ERR_INVALID_ARG;
    }
    const mc_json_tok_t *t = &doc->toks[tok];
    size_t i = t->start;
    bool neg = doc->text[i] == '-';
    if (neg) {
        i++;
    }
    uint64_t v = 0;
    for (; i < t->end; i++) {
        char c = doc->text[i];
        if (!is_digit(c)) {
            return MC_ERR_INVALID_ARG; /* fraction or exponent */
        }
        if (v > (UINT64_MAX - 9) / 10) {
            return MC_ERR_INVALID_ARG;
        }
        v = v * 10 + (uint64_t)(c - '0');
    }
    if (v > (uint64_t)INT64_MAX) {
        return MC_ERR_INVALID_ARG;
    }
    int64_t r = neg ? -(int64_t)v : (int64_t)v;
    if (r < min || r > max) {
        return MC_ERR_INVALID_ARG;
    }
    *out = r;
    return MC_OK;
}

mc_err_t mc_json_get_string(const mc_json_t *doc, int obj, const char *key, char *buf, size_t size)
{
    int v = mc_json_get(doc, obj, key);
    if (v < 0) {
        return MC_ERR_NOT_FOUND;
    }
    mc_err_t err = mc_json_string(doc, v, buf, size);
    return err == MC_OK ? MC_OK : MC_ERR_INVALID_ARG;
}

mc_err_t mc_json_get_int(const mc_json_t *doc, int obj, const char *key, int64_t min, int64_t max, int64_t *out)
{
    int v = mc_json_get(doc, obj, key);
    if (v < 0) {
        return MC_ERR_NOT_FOUND;
    }
    return mc_json_int(doc, v, min, max, out);
}
