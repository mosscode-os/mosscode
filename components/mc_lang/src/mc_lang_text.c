#include <string.h>

#include "mc_lang_text.h"

typedef enum { LINE_SKIP, LINE_SECTION, LINE_BAD_SECTION, LINE_ENTRY } line_kind_t;

static bool section_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
           c == '-';
}

static bool key_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_';
}

static bool all(const char *s, size_t n, bool (*ok)(char))
{
    if (n == 0) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!ok(s[i])) {
            return false;
        }
    }
    return true;
}

/* Escapes are \n and \\ only; anything else makes the text invalid. */
static bool escapes_ok(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\') {
            if (i + 1 >= n || (s[i + 1] != 'n' && s[i + 1] != '\\')) {
                return false;
            }
            i++;
        }
    }
    return true;
}

/* Splits one line (without '\n'): section name or key and raw text. */
static line_kind_t classify(const char *line, size_t *n, const char **a, size_t *an, const char **b, size_t *bn)
{
    if (*n && line[*n - 1] == '\r') {
        (*n)--;
    }
    size_t len = *n;
    if (len == 0 || line[0] == '#') {
        return LINE_SKIP;
    }
    if (line[0] == '[') {
        if (len < 3 || line[len - 1] != ']' || !all(line + 1, len - 2, section_char)) {
            return LINE_BAD_SECTION;
        }
        *a = line + 1;
        *an = len - 2;
        return LINE_SECTION;
    }
    const char *eq = memchr(line, '=', len);
    if (!eq || !all(line, (size_t)(eq - line), key_char)) {
        return LINE_SKIP;
    }
    *a = line;
    *an = (size_t)(eq - line);
    *b = eq + 1;
    *bn = len - *an - 1;
    if (!mc_utf8_text_valid(*b, *bn) || !escapes_ok(*b, *bn)) {
        return LINE_SKIP;
    }
    return LINE_ENTRY;
}

/* Unescapes @p n bytes of @p in to @p out (may be @p in), at most size-1
 * bytes, cut at a UTF-8 boundary. Returns the length. */
static size_t unescape(const char *in, size_t n, char *out, size_t size)
{
    size_t o = 0, start = 0;
    for (size_t i = 0; i < n; i++) {
        char c = in[i];
        if (c == '\\') {
            c = in[++i] == 'n' ? '\n' : '\\';
        }
        if (((unsigned char)c & 0xC0) != 0x80) {
            start = o; /* a character begins here */
        }
        if (o + 1 >= size) {
            o = ((unsigned char)c & 0xC0) == 0x80 ? start : o; /* drop a cut character */
            break;
        }
        out[o++] = c;
    }
    out[o] = '\0';
    return o;
}

size_t mc_lang_text_count(const char *txt, size_t len)
{
    size_t n = 1;
    for (size_t i = 0; txt && i < len; i++) {
        n += txt[i] == '\n';
    }
    return n;
}

void mc_lang_text_iter_init(mc_lang_text_iter_t *it, char *txt, size_t len)
{
    it->p = txt;
    it->end = txt + len;
    it->section = NULL;
    txt[len] = '\0';
}

bool mc_lang_text_next_inplace(mc_lang_text_iter_t *it, mc_lang_text_entry_t *out)
{
    while (it->p < it->end) {
        char *line = it->p;
        char *eol = memchr(line, '\n', (size_t)(it->end - line));
        size_t n = eol ? (size_t)(eol - line) : (size_t)(it->end - line);
        it->p = eol ? eol + 1 : (char *)it->end;
        const char *a, *b;
        size_t an, bn;
        switch (classify(line, &n, &a, &an, &b, &bn)) {
        case LINE_SECTION:
            line[1 + an] = '\0';
            it->section = a;
            break;
        case LINE_BAD_SECTION:
            it->section = NULL; /* skip its entries */
            break;
        case LINE_ENTRY:
            if (!it->section) {
                break;
            }
            line[an] = '\0';
            char *value = line + an + 1;
            unescape(value, bn, value, bn + 1);
            out->section = it->section;
            out->key = line;
            out->value = value;
            return true;
        case LINE_SKIP:
            break;
        }
    }
    return false;
}

mc_err_t mc_lang_text_find(const char *txt, size_t len, const char *section, const char *key, char *out,
                           size_t size)
{
    if (!txt || !section || !key || !out || !size) {
        return MC_ERR_INVALID_ARG;
    }
    size_t sl = strlen(section), kl = strlen(key);
    bool in_section = false;
    const char *p = txt, *end = txt + len;
    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        size_t n = eol ? (size_t)(eol - p) : (size_t)(end - p);
        const char *line = p;
        p = eol ? eol + 1 : end;
        const char *a, *b;
        size_t an, bn;
        switch (classify(line, &n, &a, &an, &b, &bn)) {
        case LINE_SECTION:
            in_section = an == sl && memcmp(a, section, sl) == 0;
            break;
        case LINE_BAD_SECTION:
            in_section = false;
            break;
        case LINE_ENTRY:
            if (in_section && an == kl && memcmp(a, key, kl) == 0) {
                unescape(b, bn, out, size);
                return MC_OK;
            }
            break;
        case LINE_SKIP:
            break;
        }
    }
    out[0] = '\0';
    return MC_ERR_NOT_FOUND;
}
