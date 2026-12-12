#pragma once

#include <openssl/evp.h>

constexpr int MBEDTLS_CIPHER_ID_AES = 1;
using mbedtls_gcm_context = EVP_CIPHER_CTX *;

inline void mbedtls_gcm_init(mbedtls_gcm_context *ctx) { *ctx = EVP_CIPHER_CTX_new(); }
inline void mbedtls_gcm_free(mbedtls_gcm_context *ctx) { EVP_CIPHER_CTX_free(*ctx); }

inline int mbedtls_gcm_setkey(mbedtls_gcm_context *ctx, int, const unsigned char *key, unsigned bits)
{
    return bits == 128 && EVP_DecryptInit_ex(*ctx, EVP_aes_128_gcm(), nullptr, key, nullptr) == 1 ? 0 : -1;
}

inline int mbedtls_gcm_auth_decrypt(mbedtls_gcm_context *ctx, size_t length, const unsigned char *iv,
                                  size_t iv_length, const unsigned char *, size_t,
                                  const unsigned char *tag, size_t tag_length,
                                  const unsigned char *input, unsigned char *output)
{
    int written = 0, final = 0;
    return EVP_CIPHER_CTX_ctrl(*ctx, EVP_CTRL_GCM_SET_IVLEN, iv_length, nullptr) == 1 &&
           EVP_DecryptInit_ex(*ctx, nullptr, nullptr, nullptr, iv) == 1 &&
           EVP_DecryptUpdate(*ctx, output, &written, input, length) == 1 &&
           EVP_CIPHER_CTX_ctrl(*ctx, EVP_CTRL_GCM_SET_TAG, tag_length, const_cast<unsigned char *>(tag)) == 1 &&
           EVP_DecryptFinal_ex(*ctx, output + written, &final) == 1 ? 0 : -1;
}
