// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/crypto_null.h
//
// Fail-closed no-crypto backend for meshy::kestrel. Reports every
// cryptographic primitive as unavailable without aborting.

#ifndef MESHY_KESTREL_DETAIL_CRYPTO_NULL_H
#define MESHY_KESTREL_DETAIL_CRYPTO_NULL_H

#include "meshy/kestrel/detail/crypto_backend.h"

#if defined(MESHY_KESTREL_IMPLEMENTATION) && defined(MESHY_KESTREL_CRYPTO_USE_NULL)

#include <cstring>

namespace meshy::kestrel {
namespace detail {
namespace null_be {

inline bool ed25519_pubkey_from_seed(const std::uint8_t[32], std::uint8_t pub[32]) noexcept {
    std::memset(pub, 0, 32);
    return false;
}

inline bool ed25519_sign(const std::uint8_t[32], const std::uint8_t*, std::size_t,
                         std::uint8_t sig[64]) noexcept {
    std::memset(sig, 0, 64);
    return false;
}

inline bool ed25519_verify(const std::uint8_t[32], const std::uint8_t[64],
                           const std::uint8_t*, std::size_t) noexcept {
    return false;
}

inline bool x25519_public(const std::uint8_t[32], std::uint8_t pub[32]) noexcept {
    std::memset(pub, 0, 32);
    return false;
}

inline bool x25519_dh(const std::uint8_t[32], const std::uint8_t[32],
                      std::uint8_t shared[32]) noexcept {
    std::memset(shared, 0, 32);
    return false;
}

inline bool aead_encrypt(const std::uint8_t[32], const std::uint8_t[12],
                         const std::uint8_t*, std::size_t,
                         const std::uint8_t*, std::size_t pt_len,
                         std::uint8_t* ct_out, std::uint8_t tag_out[16]) noexcept {
    if (ct_out != nullptr && pt_len > 0) std::memset(ct_out, 0, pt_len);
    std::memset(tag_out, 0, 16);
    return false;
}

inline bool aead_decrypt(const std::uint8_t[32], const std::uint8_t[12],
                         const std::uint8_t*, std::size_t,
                         const std::uint8_t*, std::size_t ct_len,
                         const std::uint8_t[16], std::uint8_t* pt_out) noexcept {
    if (pt_out != nullptr && ct_len > 0) std::memset(pt_out, 0, ct_len);
    return false;
}

inline bool random_secure(std::uint8_t* out, std::size_t n) noexcept {
    if (out != nullptr && n > 0) std::memset(out, 0, n);
    return false;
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

}  // namespace null_be

const CryptoBackend* default_backend() noexcept {
    return &null_be::kBackend;
}

}  // namespace detail
}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_IMPLEMENTATION && MESHY_KESTREL_CRYPTO_USE_NULL

#endif  // MESHY_KESTREL_DETAIL_CRYPTO_NULL_H
