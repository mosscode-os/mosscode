/* ZIP container of app packages: stored entries only, strictly checked. */
#include <string.h>

#include "mc_log.h"
#include "mc_spore.h"

static const char *TAG = "mc_spore";

#define SIG_LOCAL 0x04034b50u
#define SIG_CENTRAL 0x02014b50u
#define SIG_END 0x06054b50u
#define LOCAL_LEN 30
#define CENTRAL_LEN 46
#define END_LEN 22
#define FLAG_UTF8 0x0800u

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

uint32_t mc_crc32(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

/* Entry names: one or two segments of [A-Za-z0-9._-], not "." or "..". */
static bool entry_name_valid(const char *s, size_t n)
{
    if (n == 0 || n >= MC_SPORE_NAME_MAX) {
        return false;
    }
    int segments = 0;
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || s[i] == '/') {
            size_t len = i - start;
            if (len == 0 || (len == 1 && s[start] == '.') || (len == 2 && s[start] == '.' && s[start + 1] == '.') ||
                ++segments > 2) {
                return false;
            }
            start = i + 1;
            continue;
        }
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == '-')) {
            return false;
        }
    }
    return true;
}

static mc_err_t bad(const char *why)
{
    MC_LOGE(TAG, "package rejected: %s", why);
    return MC_ERR_INVALID_ARG;
}

mc_err_t mc_spore_open(mc_spore_read_t read, void *ctx, uint32_t size, mc_spore_dir_t *out)
{
    if (!read || !out) {
        return MC_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (size < END_LEN) {
        return bad("too short");
    }
    uint8_t end[END_LEN];
    mc_err_t err = read(ctx, size - END_LEN, end, END_LEN);
    if (err != MC_OK) {
        return err;
    }
    /* No archive comment, so the end record is exactly at the end. */
    if (rd32(end) != SIG_END || rd16(end + 20) != 0) {
        return bad("no end record (or a comment)");
    }
    uint16_t disk = rd16(end + 4), cd_disk = rd16(end + 6);
    uint16_t n_here = rd16(end + 8), n_total = rd16(end + 10);
    uint32_t cd_size = rd32(end + 12), cd_off = rd32(end + 16);
    if (disk || cd_disk || n_here != n_total || n_total == 0 || n_total > MC_SPORE_MAX_ENTRIES) {
        return bad("entry count");
    }
    if (cd_off > size - END_LEN || cd_size != size - END_LEN - cd_off) {
        return bad("central directory position");
    }

    uint32_t pos = cd_off;
    uint32_t data_end[MC_SPORE_MAX_ENTRIES];
    uint32_t local_at[MC_SPORE_MAX_ENTRIES];
    for (uint16_t i = 0; i < n_total; i++) {
        uint8_t h[CENTRAL_LEN];
        if (pos > size - END_LEN || size - END_LEN - pos < CENTRAL_LEN) {
            return bad("central directory truncated");
        }
        if ((err = read(ctx, pos, h, CENTRAL_LEN)) != MC_OK) {
            return err;
        }
        uint16_t flags = rd16(h + 8), method = rd16(h + 10);
        uint32_t crc = rd32(h + 16), csize = rd32(h + 20), usize = rd32(h + 24);
        uint16_t nlen = rd16(h + 28), xlen = rd16(h + 30), clen = rd16(h + 32);
        uint16_t dstart = rd16(h + 34);
        uint32_t local = rd32(h + 42);
        if (rd32(h) != SIG_CENTRAL || (flags & ~FLAG_UTF8) || method != 0 || csize != usize || dstart ||
            usize == UINT32_MAX || local == UINT32_MAX) {
            return bad("unsupported entry (compressed, encrypted or ZIP64)");
        }
        if (nlen >= MC_SPORE_NAME_MAX || (uint64_t)pos + CENTRAL_LEN + nlen + xlen + clen > size - END_LEN) {
            return bad("entry name");
        }
        mc_spore_entry_t *e = &out->entries[i];
        if ((err = read(ctx, pos + CENTRAL_LEN, e->name, nlen)) != MC_OK) {
            return err;
        }
        e->name[nlen] = '\0';
        if (!entry_name_valid(e->name, nlen) || memchr(e->name, '\0', nlen)) {
            return bad("entry name");
        }
        for (uint16_t j = 0; j < i; j++) {
            if (strcmp(out->entries[j].name, e->name) == 0) {
                return bad("duplicate entry");
            }
        }

        /* The local header must agree with the central one. */
        uint8_t l[LOCAL_LEN];
        if ((uint64_t)local + LOCAL_LEN + nlen > cd_off) {
            return bad("local header position");
        }
        if ((err = read(ctx, local, l, LOCAL_LEN)) != MC_OK) {
            return err;
        }
        char lname[MC_SPORE_NAME_MAX];
        if (rd32(l) != SIG_LOCAL || rd16(l + 6) != flags || rd16(l + 8) != method || rd32(l + 14) != crc ||
            rd32(l + 18) != csize || rd32(l + 22) != usize || rd16(l + 26) != nlen) {
            return bad("local header differs");
        }
        if ((err = read(ctx, local + LOCAL_LEN, lname, nlen)) != MC_OK) {
            return err;
        }
        if (memcmp(lname, e->name, nlen) != 0) {
            return bad("local name differs");
        }
        uint64_t data = (uint64_t)local + LOCAL_LEN + nlen + rd16(l + 28);
        if (data + usize > cd_off) {
            return bad("entry data outside the package");
        }
        e->offset = (uint32_t)data;
        e->size = usize;
        e->crc32 = crc;
        local_at[i] = local;
        data_end[i] = (uint32_t)(data + usize);
        pos += CENTRAL_LEN + nlen + xlen + clen;
    }
    if (pos != size - END_LEN) {
        return bad("central directory size");
    }
    /* Entries must not overlap (one byte, two meanings). */
    for (uint16_t i = 0; i < n_total; i++) {
        for (uint16_t j = 0; j < n_total; j++) {
            if (i != j && local_at[i] < data_end[j] && local_at[j] < data_end[i]) {
                return bad("overlapping entries");
            }
        }
    }
    out->count = n_total;
    return MC_OK;
}

const mc_spore_entry_t *mc_spore_find(const mc_spore_dir_t *dir, const char *name)
{
    for (size_t i = 0; dir && name && i < dir->count; i++) {
        if (strcmp(dir->entries[i].name, name) == 0) {
            return &dir->entries[i];
        }
    }
    return NULL;
}

mc_err_t mc_spore_read_entry(mc_spore_read_t read, void *ctx, const mc_spore_entry_t *e, void *buf, size_t size)
{
    if (!read || !e || (!buf && e->size)) {
        return MC_ERR_INVALID_ARG;
    }
    if (e->size > size) {
        return MC_ERR_BUF_TOO_SMALL;
    }
    mc_err_t err = e->size ? read(ctx, e->offset, buf, e->size) : MC_OK;
    if (err != MC_OK) {
        return err;
    }
    if (mc_crc32(0, buf, e->size) != e->crc32) {
        return bad("CRC mismatch");
    }
    return MC_OK;
}

mc_err_t mc_spore_build(const mc_spore_file_t *files, size_t count, uint8_t *out, size_t cap, size_t *len)
{
    if (!files || !count || count > MC_SPORE_MAX_ENTRIES || !out || !len) {
        return MC_ERR_INVALID_ARG;
    }
    size_t pos = 0;
    uint32_t local[MC_SPORE_MAX_ENTRIES];
    uint32_t crc[MC_SPORE_MAX_ENTRIES];
    for (size_t i = 0; i < count; i++) {
        size_t n = strlen(files[i].name);
        if (!entry_name_valid(files[i].name, n) || files[i].size > UINT32_MAX - 1 || (!files[i].data && files[i].size)) {
            return MC_ERR_INVALID_ARG;
        }
        if (cap - pos < LOCAL_LEN + n + files[i].size || pos > UINT32_MAX) {
            return MC_ERR_BUF_TOO_SMALL;
        }
        crc[i] = mc_crc32(0, files[i].data, files[i].size);
        local[i] = (uint32_t)pos;
        uint8_t *h = out + pos;
        memset(h, 0, LOCAL_LEN);
        wr32(h, SIG_LOCAL);
        wr16(h + 4, 10); /* version needed: 1.0 */
        wr16(h + 12, 0x21); /* fixed DOS date 1980-01-01, so builds are reproducible */
        wr32(h + 14, crc[i]);
        wr32(h + 18, (uint32_t)files[i].size);
        wr32(h + 22, (uint32_t)files[i].size);
        wr16(h + 26, (uint16_t)n);
        memcpy(h + LOCAL_LEN, files[i].name, n);
        if (files[i].size) {
            memcpy(h + LOCAL_LEN + n, files[i].data, files[i].size);
        }
        pos += LOCAL_LEN + n + files[i].size;
    }
    size_t cd_off = pos;
    for (size_t i = 0; i < count; i++) {
        size_t n = strlen(files[i].name);
        if (cap - pos < CENTRAL_LEN + n) {
            return MC_ERR_BUF_TOO_SMALL;
        }
        uint8_t *h = out + pos;
        memset(h, 0, CENTRAL_LEN);
        wr32(h, SIG_CENTRAL);
        wr16(h + 4, 20);
        wr16(h + 6, 10);
        wr16(h + 14, 0x21);
        wr32(h + 16, crc[i]);
        wr32(h + 20, (uint32_t)files[i].size);
        wr32(h + 24, (uint32_t)files[i].size);
        wr16(h + 28, (uint16_t)n);
        wr32(h + 42, local[i]);
        memcpy(h + CENTRAL_LEN, files[i].name, n);
        pos += CENTRAL_LEN + n;
    }
    if (cap - pos < END_LEN || pos > UINT32_MAX - END_LEN) {
        return MC_ERR_BUF_TOO_SMALL;
    }
    uint8_t *h = out + pos;
    memset(h, 0, END_LEN);
    wr32(h, SIG_END);
    wr16(h + 8, (uint16_t)count);
    wr16(h + 10, (uint16_t)count);
    wr32(h + 12, (uint32_t)(pos - cd_off));
    wr32(h + 16, (uint32_t)cd_off);
    *len = pos + END_LEN;
    return MC_OK;
}
