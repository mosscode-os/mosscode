#include <string.h>

#include "mc_base.h"

size_t mc_utf8_seq(const unsigned char *s, size_t avail)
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

bool mc_utf8_text_valid(const char *s, size_t len)
{
    const unsigned char *u = (const unsigned char *)s;
    for (size_t i = 0; i < len;) {
        if (u[i] < 0x20 && u[i] != '\n') {
            return false; /* control characters, also NUL; line breaks are text */
        }
        if (u[i] == 0x7F) {
            return false;
        }
        size_t n = mc_utf8_seq(u + i, len - i);
        if (!n) {
            return false;
        }
        i += n;
    }
    return true;
}

/* Index 1..9 if @p s starts with a placeholder "{i}", else 0. */
static int placeholder(const char *s)
{
    return s[0] == '{' && s[1] >= '1' && s[1] <= '9' && s[2] == '}' ? s[1] - '0' : 0;
}

/* Appends @p s to buf[*len], cut at a UTF-8 boundary; false once full. */
static bool append(char *buf, size_t size, size_t *len, const char *s, size_t n)
{
    size_t room = size - 1 - *len;
    bool fits = n <= room;
    if (!fits) {
        n = room;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) {
            n--; /* s[n] continues a sequence: do not split it */
        }
    }
    memcpy(buf + *len, s, n);
    *len += n;
    buf[*len] = '\0';
    return fits;
}

size_t mc_text_fmtv(char *buf, size_t size, const char *tmpl, const char *const *args, size_t n)
{
    if (!buf || !size) {
        return 0;
    }
    size_t len = 0;
    buf[0] = '\0';
    if (!tmpl) {
        return 0;
    }
    const char *p = tmpl;
    while (*p) {
        const char *brace = strchr(p, '{');
        while (brace && !placeholder(brace)) {
            brace = strchr(brace + 1, '{');
        }
        size_t lit = brace ? (size_t)(brace - p) : strlen(p);
        if (!append(buf, size, &len, p, lit) || !brace) {
            break;
        }
        int i = placeholder(brace);
        const char *a = (size_t)i <= n && args ? args[i - 1] : NULL;
        if (a && !append(buf, size, &len, a, strlen(a))) {
            break;
        }
        p = brace + 3;
    }
    return len;
}

size_t mc_text_copy(char *buf, size_t size, const char *s)
{
    if (!buf || !size) {
        return 0;
    }
    size_t len = 0;
    buf[0] = '\0';
    if (s) {
        append(buf, size, &len, s, strlen(s));
    }
    return len;
}

uint16_t mc_text_placeholders(const char *s)
{
    uint16_t mask = 0;
    for (; s && *s; s++) {
        int i = placeholder(s);
        if (i) {
            mask |= (uint16_t)(1u << (i - 1));
        }
    }
    return mask;
}
