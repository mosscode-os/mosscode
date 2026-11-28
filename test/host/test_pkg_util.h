/* Helpers to make signed packages in tests. */
#pragma once

#include "mc_base.h"

/* Deterministic test key pair number @p n (not for real use). */
void test_pkg_keys(int n, uint8_t sk[64], uint8_t pk[32]);

/* Package bytes for an app with the given manifest fields; caps "NOTIFY". */
mc_err_t test_pkg_build(const char *id, const char *version, const char *os_min, const void *wasm, size_t wasm_len,
                        uint8_t *out, size_t cap, size_t *len);

/* Hex signature (128 digits + NUL) of the package bytes. */
void test_pkg_sign(const void *pkg, size_t len, const uint8_t sk[64], char hex[129]);

/* Writes <dir>/app.spore and, with @p sk, <dir>/app.sig (else removes it). */
mc_err_t test_pkg_write_signed(const char *dir, const void *pkg, size_t len, const uint8_t *sk);

/* Builds and writes /sd/apps/<id>/. */
mc_err_t test_pkg_install_dir(const char *id, const char *version, const char *os_min, const void *wasm,
                              size_t wasm_len, const uint8_t *sk);
