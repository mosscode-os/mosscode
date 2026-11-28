/*
 * Crypto helpers (L0): SHA-256 and Ed25519 signatures (Monocypher) for
 * signed catalogs and app packages, hex coding.
 */
#pragma once

#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MC_SHA256_LEN 32
#define MC_ED25519_PK_LEN 32
#define MC_ED25519_SK_LEN 64
#define MC_ED25519_SIG_LEN 64

typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t buf[64];
    size_t fill;
} mc_sha256_t;

void mc_sha256_init(mc_sha256_t *ctx);
void mc_sha256_update(mc_sha256_t *ctx, const void *data, size_t len);
void mc_sha256_final(mc_sha256_t *ctx, uint8_t out[MC_SHA256_LEN]);
void mc_sha256(const void *data, size_t len, uint8_t out[MC_SHA256_LEN]);

/** True if @p sig is a valid signature of @p msg by @p pk. */
bool mc_ed25519_verify(const uint8_t sig[MC_ED25519_SIG_LEN], const uint8_t pk[MC_ED25519_PK_LEN], const void *msg,
                       size_t len);

/* Signing, for tools and tests (devices only verify). The seed is wiped. */
void mc_ed25519_keypair(uint8_t seed[32], uint8_t sk[MC_ED25519_SK_LEN], uint8_t pk[MC_ED25519_PK_LEN]);
void mc_ed25519_sign(uint8_t sig[MC_ED25519_SIG_LEN], const uint8_t sk[MC_ED25519_SK_LEN], const void *msg, size_t len);

/** Constant-time comparison. */
bool mc_crypto_equal(const void *a, const void *b, size_t len);

/** Decodes exactly @p len bytes from 2*len hex digits (and nothing more). */
mc_err_t mc_hex_decode(const char *hex, uint8_t *out, size_t len);

/** Writes 2*len lowercase hex digits and a NUL. */
void mc_hex_encode(const uint8_t *data, size_t len, char *out);

#ifdef __cplusplus
}
#endif
