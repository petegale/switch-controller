#pragma once
#include <stdint.h>
#include <stddef.h>
struct mbedtls_aes_context {};
inline void mbedtls_aes_init(void *) {}
inline void mbedtls_aes_free(void *) {}
inline void mbedtls_aes_setkey_enc(void *, const uint8_t *, int) {}
inline void mbedtls_aes_crypt_ctr(void *, size_t, size_t *, uint8_t *, uint8_t *, const uint8_t *, uint8_t *) {}
