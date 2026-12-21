// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/crypto_openssl.h
//
// OpenSSL 3.x fail-closed crypto backend for meshy::kestrel.

#ifndef MESHY_KESTREL_DETAIL_CRYPTO_OPENSSL_H
#define MESHY_KESTREL_DETAIL_CRYPTO_OPENSSL_H

#include "meshy/kestrel/detail/crypto_backend.h"

#if defined(MESHY_KESTREL_IMPLEMENTATION) && defined(MESHY_KESTREL_CRYPTO_USE_OPENSSL)

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <cstring>

namespace meshy::kestrel {
namespace detail {
namespace openssl_be {

inline bool fail(std::uint8_t* out, std::size_t n) noexcept {
    if (out != nullptr && n != 0) OPENSSL_cleanse(out, n);
    ERR_clear_error();
    return false;
}

inline bool ed25519_pubkey_from_seed(const std::uint8_t seed[32],
                                     std::uint8_t       pub[32]) noexcept {
    EVP_PKEY* pkey = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed, 32);
    if (pkey == nullptr) return fail(pub, 32);
    std::size_t pub_len = 32;
    const bool ok = (EVP_PKEY_get_raw_public_key(pkey, pub, &pub_len) == 1 && pub_len == 32);
    EVP_PKEY_free(pkey);
    return ok ? true : fail(pub, 32);
}

inline bool ed25519_sign(const std::uint8_t  seed[32],
                         const std::uint8_t* msg,
                         std::size_t         msg_len,
                         std::uint8_t        sig[64]) noexcept {
    EVP_PKEY* pkey = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed, 32);
    if (pkey == nullptr) return fail(sig, 64);
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    std::size_t sig_len = 64;
    const std::uint8_t empty = 0;
    const std::uint8_t* m = (msg != nullptr) ? msg : &empty;
    bool ok = ctx != nullptr;
    ok = ok && EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, pkey) == 1;
    ok = ok && EVP_DigestSign(ctx, sig, &sig_len, m, msg_len) == 1 && sig_len == 64;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    return ok ? true : fail(sig, 64);
}

inline bool ed25519_verify(const std::uint8_t  pubkey[32],
                           const std::uint8_t  sig[64],
                           const std::uint8_t* msg,
                           std::size_t         msg_len) noexcept {
    EVP_PKEY* pkey = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, pubkey, 32);
    if (pkey == nullptr) {
        ERR_clear_error();
        return false;
    }
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    const std::uint8_t empty = 0;
    const std::uint8_t* m = (msg != nullptr) ? msg : &empty;
    bool ok = ctx != nullptr;
    ok = ok && EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, pkey) == 1;
    ok = ok && EVP_DigestVerify(ctx, sig, 64, m, msg_len) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    if (!ok) ERR_clear_error();
    return ok;
}

inline bool x25519_public(const std::uint8_t priv[32], std::uint8_t pub[32]) noexcept {
    EVP_PKEY* pkey = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, priv, 32);
    if (pkey == nullptr) return fail(pub, 32);
    std::size_t pub_len = 32;
    const bool ok = (EVP_PKEY_get_raw_public_key(pkey, pub, &pub_len) == 1 && pub_len == 32);
    EVP_PKEY_free(pkey);
    return ok ? true : fail(pub, 32);
}

inline bool x25519_dh(const std::uint8_t priv[32],
                      const std::uint8_t peer_pub[32],
                      std::uint8_t       shared[32]) noexcept {
    EVP_PKEY* sk = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, priv, 32);
    EVP_PKEY* pk = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, peer_pub, 32);
    EVP_PKEY_CTX* ctx = (sk != nullptr && pk != nullptr) ? EVP_PKEY_CTX_new(sk, nullptr) : nullptr;
    std::size_t outlen = 32;
    bool ok = ctx != nullptr;
    ok = ok && EVP_PKEY_derive_init(ctx) == 1;
    ok = ok && EVP_PKEY_derive_set_peer(ctx, pk) == 1;
    ok = ok && EVP_PKEY_derive(ctx, shared, &outlen) == 1 && outlen == 32;
    EVP_PKEY_CTX_free(ctx);
    EVP_PKEY_free(pk);
    EVP_PKEY_free(sk);
    return ok ? true : fail(shared, 32);
}

inline bool aead_encrypt(const std::uint8_t  key[32],
                         const std::uint8_t  nonce[12],
                         const std::uint8_t* aad,
                         std::size_t         aad_len,
                         const std::uint8_t* pt,
                         std::size_t         pt_len,
                         std::uint8_t*       ct_out,
                         std::uint8_t        tag_out[16]) noexcept {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    int outl = 0, finl = 0;
    const std::uint8_t empty = 0;
    bool ok = ctx != nullptr;
    ok = ok && EVP_EncryptInit_ex(ctx, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) == 1;
    ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) == 1;
    ok = ok && EVP_EncryptInit_ex(ctx, nullptr, nullptr, key, nonce) == 1;
    if (ok && aad_len > 0) {
        int aad_out = 0;
        ok = EVP_EncryptUpdate(ctx, nullptr, &aad_out,
                               (aad != nullptr) ? aad : &empty,
                               static_cast<int>(aad_len)) == 1;
    }
    if (ok && pt_len > 0) {
        ok = EVP_EncryptUpdate(ctx, ct_out, &outl,
                               (pt != nullptr) ? pt : &empty,
                               static_cast<int>(pt_len)) == 1 &&
             static_cast<std::size_t>(outl) == pt_len;
    }
    ok = ok && EVP_EncryptFinal_ex(ctx, (ct_out != nullptr ? ct_out + outl : nullptr), &finl) == 1 && finl == 0;
    ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, tag_out) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) {
        if (ct_out != nullptr && pt_len > 0) OPENSSL_cleanse(ct_out, pt_len);
        return fail(tag_out, 16);
    }
    return true;
}

inline bool aead_decrypt(const std::uint8_t  key[32],
                         const std::uint8_t  nonce[12],
                         const std::uint8_t* aad,
                         std::size_t         aad_len,
                         const std::uint8_t* ct,
                         std::size_t         ct_len,
                         const std::uint8_t  tag[16],
                         std::uint8_t*       pt_out) noexcept {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    int outl = 0, finl = 0;
    const std::uint8_t empty = 0;
    std::uint8_t tag_copy[16];
    std::memcpy(tag_copy, tag, 16);
    bool ok = ctx != nullptr;
    ok = ok && EVP_DecryptInit_ex(ctx, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) == 1;
    ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) == 1;
    ok = ok && EVP_DecryptInit_ex(ctx, nullptr, nullptr, key, nonce) == 1;
    if (ok && aad_len > 0) {
        int aad_out = 0;
        ok = EVP_DecryptUpdate(ctx, nullptr, &aad_out,
                               (aad != nullptr) ? aad : &empty,
                               static_cast<int>(aad_len)) == 1;
    }
    if (ok && ct_len > 0) {
        ok = EVP_DecryptUpdate(ctx, pt_out, &outl,
                               (ct != nullptr) ? ct : &empty,
                               static_cast<int>(ct_len)) == 1 &&
             static_cast<std::size_t>(outl) == ct_len;
    }
    ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, 16, tag_copy) == 1;
    ok = ok && EVP_DecryptFinal_ex(ctx, (pt_out != nullptr ? pt_out + outl : nullptr), &finl) == 1 && finl == 0;
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(tag_copy, sizeof tag_copy);
    if (!ok) {
        return fail(pt_out, ct_len);
    }
    return true;
}

inline bool random_secure(std::uint8_t* out, std::size_t n) noexcept {
    if (n == 0) return true;
    if (out == nullptr) return false;
    if (RAND_bytes(out, static_cast<int>(n)) != 1) {
        return fail(out, n);
    }
    return true;
}

inline const CryptoBackend kBackend = {
    &ed25519_pubkey_from_seed,
    &ed25519_sign,
    &ed25519_verify,
    &x25519_public,
    &x25519_dh,
    &aead_encrypt,
    &aead_decrypt,
    &random_secure,
};

}  // namespace openssl_be

const CryptoBackend* default_backend() noexcept {
    return &openssl_be::kBackend;
}

}  // namespace detail
}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_IMPLEMENTATION && MESHY_KESTREL_CRYPTO_USE_OPENSSL

#endif  // MESHY_KESTREL_DETAIL_CRYPTO_OPENSSL_H
