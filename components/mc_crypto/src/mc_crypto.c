#include <string.h>

#include "mc_crypto.h"
#include "monocypher-ed25519.h"
#include "monocypher.h"

/* ---- SHA-256 (FIPS 180-4) ------------------------------------------------ */

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t ror(uint32_t x, int n)
{
    return (x >> n) | (x << (32 - n));
}

static void block(mc_sha256_t *c, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = cc;
        cc = b;
        b = a;
        a = t1 + t2;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
    c->h[4] += e;
    c->h[5] += f;
    c->h[6] += g;
    c->h[7] += h;
}

void mc_sha256_init(mc_sha256_t *ctx)
{
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(ctx->h, iv, sizeof(iv));
    ctx->bytes = 0;
    ctx->fill = 0;
}

void mc_sha256_update(mc_sha256_t *ctx, const void *data, size_t len)
{
    const uint8_t *p = data;
    ctx->bytes += len;
    while (len) {
        if (ctx->fill == 0 && len >= 64) {
            block(ctx, p);
            p += 64;
            len -= 64;
            continue;
        }
        size_t n = 64 - ctx->fill < len ? 64 - ctx->fill : len;
        memcpy(ctx->buf + ctx->fill, p, n);
        ctx->fill += n;
        p += n;
        len -= n;
        if (ctx->fill == 64) {
            block(ctx, ctx->buf);
            ctx->fill = 0;
        }
    }
}

void mc_sha256_final(mc_sha256_t *ctx, uint8_t out[MC_SHA256_LEN])
{
    uint64_t bits = ctx->bytes * 8;
    uint8_t pad = 0x80;
    uint64_t keep = ctx->bytes;
    mc_sha256_update(ctx, &pad, 1);
    pad = 0;
    while (ctx->fill != 56) {
        mc_sha256_update(ctx, &pad, 1);
    }
    uint8_t len[8];
    for (int i = 0; i < 8; i++) {
        len[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    mc_sha256_update(ctx, len, 8);
    ctx->bytes = keep;
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(ctx->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(ctx->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(ctx->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)ctx->h[i];
    }
}

void mc_sha256(const void *data, size_t len, uint8_t out[MC_SHA256_LEN])
{
    mc_sha256_t c;
    mc_sha256_init(&c);
    mc_sha256_update(&c, data, len);
    mc_sha256_final(&c, out);
}

/* ---- Ed25519 ----------------------------------------------------------- */

bool mc_ed25519_verify(const uint8_t sig[MC_ED25519_SIG_LEN], const uint8_t pk[MC_ED25519_PK_LEN], const void *msg,
                       size_t len)
{
    if (!sig || !pk || (!msg && len)) {
        return false;
    }
    return crypto_ed25519_check(sig, pk, msg, len) == 0;
}

void mc_ed25519_keypair(uint8_t seed[32], uint8_t sk[MC_ED25519_SK_LEN], uint8_t pk[MC_ED25519_PK_LEN])
{
    crypto_ed25519_key_pair(sk, pk, seed);
}

void mc_ed25519_sign(uint8_t sig[MC_ED25519_SIG_LEN], const uint8_t sk[MC_ED25519_SK_LEN], const void *msg, size_t len)
{
    crypto_ed25519_sign(sig, sk, msg, len);
}

void mc_x25519_public(uint8_t pub[MC_X25519_LEN], const uint8_t secret[MC_X25519_LEN])
{
    crypto_x25519_public_key(pub, secret);
}

bool mc_x25519(uint8_t shared[MC_X25519_LEN], const uint8_t secret[MC_X25519_LEN], const uint8_t their[MC_X25519_LEN])
{
    crypto_x25519(shared, secret, their);
    uint8_t any = 0;
    for (int i = 0; i < MC_X25519_LEN; i++) {
        any |= shared[i];
    }
    return any != 0;
}

bool mc_crypto_equal(const void *a, const void *b, size_t len)
{
    const uint8_t *x = a, *y = b;
    uint8_t d = 0;
    for (size_t i = 0; i < len; i++) {
        d |= x[i] ^ y[i];
    }
    return d == 0;
}

/* ---- hex --------------------------------------------------------------- */

static int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

mc_err_t mc_hex_decode(const char *hex, uint8_t *out, size_t len)
{
    if (!hex || !out || strlen(hex) != 2 * len) {
        return MC_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < len; i++) {
        int hi = nibble(hex[2 * i]), lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return MC_ERR_INVALID_ARG;
        }
        out[i] = (uint8_t)(hi << 4 | lo);
    }
    return MC_OK;
}

void mc_hex_encode(const uint8_t *data, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = digits[data[i] >> 4];
        out[2 * i + 1] = digits[data[i] & 15];
    }
    out[2 * len] = '\0';
}
