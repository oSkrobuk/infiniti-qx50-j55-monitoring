#pragma once

#include <openssl/evp.h>

using mbedtls_sha256_context = EVP_MD_CTX *;

inline void mbedtls_sha256_init(mbedtls_sha256_context *ctx) { *ctx = EVP_MD_CTX_new(); }
inline void mbedtls_sha256_free(mbedtls_sha256_context *ctx) { EVP_MD_CTX_free(*ctx); *ctx = nullptr; }
inline int mbedtls_sha256_starts_ret(mbedtls_sha256_context *ctx, int)
{
    return *ctx && EVP_DigestInit_ex(*ctx, EVP_sha256(), nullptr) == 1 ? 0 : -1;
}
inline int mbedtls_sha256_update_ret(mbedtls_sha256_context *ctx, const uint8_t *data, size_t length)
{
    return EVP_DigestUpdate(*ctx, data, length) == 1 ? 0 : -1;
}
inline int mbedtls_sha256_finish_ret(mbedtls_sha256_context *ctx, uint8_t *hash)
{
    return EVP_DigestFinal_ex(*ctx, hash, nullptr) == 1 ? 0 : -1;
}
