/*
 * Crypto helpers (L0): SHA-256 and Ed25519 signatures (Monocypher) for
 * signed catalogs and app packages, hex coding; AES (CTR, CCM) and X25519
 * key exchange (Monocypher) for Meshtastic.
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
/* ---- AES-128/256 (forward cipher), CTR and CCM ---- */
typedef struct {
    uint8_t rk[240]; /* round keys */
    uint8_t rounds;
} mc_aes_t;

/** @p len 16 or 32 bytes. */
mc_err_t mc_aes_init(mc_aes_t *ctx, const uint8_t *key, size_t len);
void mc_aes_encrypt_block(const mc_aes_t *ctx, const uint8_t in[16], uint8_t out[16]);
/** CTR mode (encrypts and decrypts): the 16-byte counter block @p iv counts up
 *  big-endian per block. @p in and @p out may be the same. */
mc_err_t mc_aes_ctr(const uint8_t *key, size_t key_len, const uint8_t iv[16], const uint8_t *in, uint8_t *out,
                    size_t len);
/** CCM (SP 800-38C): nonce 7..13 bytes, tag 4..16 bytes (even), associated
 *  data shorter than 0xFF00 bytes. */
mc_err_t mc_aes_ccm_encrypt(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len,
                            const uint8_t *aad, size_t aad_len, const uint8_t *in, uint8_t *out, size_t len,
                            uint8_t *tag, size_t tag_len);
/** MC_ERR_INVALID_ARG if the tag does not match (then @p out is zeroed). */
mc_err_t mc_aes_ccm_decrypt(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len,
                            const uint8_t *aad, size_t aad_len, const uint8_t *in, uint8_t *out, size_t len,
                            const uint8_t *tag, size_t tag_len);

/* ---- X25519 ---- */
#define MC_X25519_LEN 32
/** Public key of a secret key (any 32 random bytes; clamped inside). */
void mc_x25519_public(uint8_t pub[MC_X25519_LEN], const uint8_t secret[MC_X25519_LEN]);
/** Shared secret; false if it is all zeros (a weak public key). */
bool mc_x25519(uint8_t shared[MC_X25519_LEN], const uint8_t secret[MC_X25519_LEN], const uint8_t their[MC_X25519_LEN]);

bool mc_crypto_equal(const void *a, const void *b, size_t len);

/** Decodes exactly @p len bytes from 2*len hex digits (and nothing more). */
mc_err_t mc_hex_decode(const char *hex, uint8_t *out, size_t len);

/** Writes 2*len lowercase hex digits and a NUL. */
void mc_hex_encode(const uint8_t *data, size_t len, char *out);

#ifdef __cplusplus
}
#endif
