/* AES (FIPS-197, SP 800-38A CTR, SP 800-38C / RFC 3610 CCM) and X25519 (RFC 7748). */
#include "mc_crypto.h"
#include "mc_test.h"

static void unhex(const char *h, uint8_t *out, size_t n)
{
    CHECK(mc_hex_decode(h, out, n) == MC_OK);
}

static void aes_block(void)
{
    uint8_t key[32], pt[16], ct[16], want[16];
    mc_aes_t aes;
    unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key, 32);
    unhex("00112233445566778899aabbccddeeff", pt, 16);
    CHECK(mc_aes_init(&aes, key, 16) == MC_OK);
    mc_aes_encrypt_block(&aes, pt, ct);
    unhex("69c4e0d86a7b0430d8cdb78070b4c55a", want, 16);
    CHECK(memcmp(ct, want, 16) == 0);
    CHECK(mc_aes_init(&aes, key, 32) == MC_OK);
    mc_aes_encrypt_block(&aes, pt, ct);
    unhex("8ea2b7ca516745bfeafc49904b496089", want, 16);
    CHECK(memcmp(ct, want, 16) == 0);
    CHECK(mc_aes_init(&aes, key, 24) == MC_ERR_INVALID_ARG);
}

static void aes_ctr(void)
{
    uint8_t key[16], iv[16], pt[32], ct[32], want[32];
    unhex("2b7e151628aed2a6abf7158809cf4f3c", key, 16);
    unhex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", iv, 16);
    unhex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51", pt, 32);
    unhex("874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff", want, 32);
    CHECK(mc_aes_ctr(key, 16, iv, pt, ct, 32) == MC_OK);
    CHECK(memcmp(ct, want, 32) == 0);
    /* in place, and a part of a block */
    CHECK(mc_aes_ctr(key, 16, iv, ct, ct, 20) == MC_OK);
    CHECK(memcmp(ct, pt, 20) == 0);
}

static void aes_ccm(void)
{
    /* SP 800-38C, example 1 and 2 */
    uint8_t key[16], nonce[13], aad[20], pt[24], out[24], tag[16], want[32];
    unhex("404142434445464748494a4b4c4d4e4f", key, 16);
    unhex("10111213141516", nonce, 7);
    unhex("0001020304050607", aad, 8);
    unhex("20212223", pt, 4);
    CHECK(mc_aes_ccm_encrypt(key, 16, nonce, 7, aad, 8, pt, out, 4, tag, 4) == MC_OK);
    unhex("7162015b4dac255d", want, 8);
    CHECK(memcmp(out, want, 4) == 0 && memcmp(tag, want + 4, 4) == 0);
    unhex("1011121314151617", nonce, 8);
    unhex("000102030405060708090a0b0c0d0e0f", aad, 16);
    unhex("202122232425262728292a2b2c2d2e2f", pt, 16);
    CHECK(mc_aes_ccm_encrypt(key, 16, nonce, 8, aad, 16, pt, out, 16, tag, 6) == MC_OK);
    unhex("d2a1f0e051ea5f62081a7792073d593d1fc64fbfaccd", want, 22);
    CHECK(memcmp(out, want, 16) == 0 && memcmp(tag, want + 16, 6) == 0);

    /* RFC 3610, packet vector 1: 13-byte nonce, 8-byte tag (as Meshtastic) */
    unhex("c0c1c2c3c4c5c6c7c8c9cacbcccdcecf", key, 16);
    unhex("00000003020100a0a1a2a3a4a5", nonce, 13);
    unhex("0001020304050607", aad, 8);
    unhex("08090a0b0c0d0e0f101112131415161718191a1b1c1d1e", pt, 23);
    CHECK(mc_aes_ccm_encrypt(key, 16, nonce, 13, aad, 8, pt, out, 23, tag, 8) == MC_OK);
    unhex("588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0", want, 31);
    CHECK(memcmp(out, want, 23) == 0 && memcmp(tag, want + 23, 8) == 0);
    uint8_t back[24];
    CHECK(mc_aes_ccm_decrypt(key, 16, nonce, 13, aad, 8, out, back, 23, tag, 8) == MC_OK);
    CHECK(memcmp(back, pt, 23) == 0);
    tag[0] ^= 1;
    CHECK(mc_aes_ccm_decrypt(key, 16, nonce, 13, aad, 8, out, back, 23, tag, 8) == MC_ERR_INVALID_ARG);

    /* without associated data, 256-bit key, round trip */
    uint8_t k32[32] = {1, 2, 3};
    CHECK(mc_aes_ccm_encrypt(k32, 32, nonce, 13, NULL, 0, pt, out, 23, tag, 8) == MC_OK);
    CHECK(mc_aes_ccm_decrypt(k32, 32, nonce, 13, NULL, 0, out, back, 23, tag, 8) == MC_OK);
    CHECK(memcmp(back, pt, 23) == 0);
    CHECK(mc_aes_ccm_encrypt(k32, 32, nonce, 13, NULL, 0, pt, out, 23, tag, 3) == MC_ERR_INVALID_ARG);
}

static void x25519(void)
{
    uint8_t a[32], b[32], a_pub[32], b_pub[32], s1[32], s2[32], want[32];
    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a, 32);
    unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b, 32);
    mc_x25519_public(a_pub, a);
    mc_x25519_public(b_pub, b);
    unhex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", want, 32);
    CHECK(memcmp(a_pub, want, 32) == 0);
    unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", want, 32);
    CHECK(memcmp(b_pub, want, 32) == 0);
    CHECK(mc_x25519(s1, a, b_pub));
    CHECK(mc_x25519(s2, b, a_pub));
    unhex("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", want, 32);
    CHECK(memcmp(s1, want, 32) == 0 && memcmp(s2, want, 32) == 0);
    uint8_t zero[32] = {0};
    CHECK(!mc_x25519(s1, a, zero));
}

void test_crypto(void)
{
    aes_block();
    aes_ctr();
    aes_ccm();
    x25519();
}
