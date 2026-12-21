// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/crypto_null.h
//
// The "null" crypto backend: a build with no crypto library.  Every
// primitive returns false and zero-fills its output, so every part of the
// codec that needs crypto reports Status::BackendNotAvailable and
// produces nothing.  It is what lets the purely structural parts of the
// codec (wire envelope, TRACE, CONTROL, MULTIPART) build and be tested
// with no crypto library present.
//
// Up to 0.9.0 every primitive here called std::abort().  A refusal the
// caller can see does the same job without taking the process, or the
// device, down with it.
//
// Selecting this backend at compile time is done via
// `#define MESHY_MESHCORE_CRYPTO_USE_NULL` before including <meshcore.h>.

#ifndef MESHY_MESHCORE_DETAIL_CRYPTO_NULL_H
#define MESHY_MESHCORE_DETAIL_CRYPTO_NULL_H

#include "meshy/meshcore/detail/crypto_backend.h"

#include <cstddef>
#include <cstdint>

namespace meshy::meshcore {
namespace detail {
namespace null_be {

// Zero an output buffer the caller might go on to read.  A null pointer
// is tolerated: these functions must be safe to call with anything.
inline void zero_out(std::uint8_t* out, std::size_t n) noexcept {
    if (out == nullptr) return;
    for (std::size_t i = 0; i < n; ++i) out[i] = 0;
}

inline bool sha256(const std::uint8_t*, std::size_t, std::uint8_t out[32]) {
    zero_out(out, 32);
    return false;
}

inline bool hmac_sha256(const std::uint8_t*, std::size_t,
                        const std::uint8_t*, std::size_t,
                        std::uint8_t out[32]) {
    zero_out(out, 32);
    return false;
}

inline bool aes128_ecb_encrypt(const std::uint8_t[16],
                               const std::uint8_t[16],
                               std::uint8_t out[16]) {
    zero_out(out, 16);
    return false;
}

inline bool aes128_ecb_decrypt(const std::uint8_t[16],
                               const std::uint8_t[16],
                               std::uint8_t out[16]) {
    zero_out(out, 16);
    return false;
}

inline bool ed25519_sign(const std::uint8_t[32],
                         const std::uint8_t*, std::size_t,
                         std::uint8_t sig[64]) {
    zero_out(sig, 64);
    return false;
}

inline bool ed25519_verify(const std::uint8_t[32],
                           const std::uint8_t[64],
                           const std::uint8_t*, std::size_t) {
    return false;
}

inline bool ed25519_pubkey_from_seed(const std::uint8_t[32],
                                     std::uint8_t pubkey[32]) {
    zero_out(pubkey, 32);
    return false;
}

inline bool x25519_ecdh_from_ed25519(const std::uint8_t[32],
                                     const std::uint8_t[32],
                                     std::uint8_t shared_secret[32]) {
    zero_out(shared_secret, 32);
    return false;
}

inline bool random_secure(std::uint8_t* out, std::size_t n) {
    zero_out(out, n);
    return false;
}

inline bool random_fast(std::uint8_t* out, std::size_t n) {
    zero_out(out, n);
    return false;
}

}  // namespace null_be

// Returns the singleton null-backend vtable.  inline so that the storage
// is a single COMDAT across translation units (no ODR drama).
inline const CryptoBackend* null_backend_vtable() noexcept {
    static const CryptoBackend vt = {
        &null_be::sha256,
        &null_be::hmac_sha256,
        &null_be::aes128_ecb_encrypt,
        &null_be::aes128_ecb_decrypt,
        &null_be::ed25519_sign,
        &null_be::ed25519_verify,
        &null_be::ed25519_pubkey_from_seed,
        &null_be::x25519_ecdh_from_ed25519,
        &null_be::random_secure,
        &null_be::random_fast,
    };
    return &vt;
}

}  // namespace detail
}  // namespace meshy::meshcore

// ---------------------------------------------------------------------------
// stb-style implementation block: bind `default_backend()` to the null
// vtable when this backend is the chosen one for the current build.
// ---------------------------------------------------------------------------

#if defined(MESHY_MESHCORE_IMPLEMENTATION) && defined(MESHY_MESHCORE_CRYPTO_USE_NULL)

namespace meshy::meshcore {
namespace detail {

const CryptoBackend* default_backend() noexcept {
    return null_backend_vtable();
}

}  // namespace detail
}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_IMPLEMENTATION && MESHY_MESHCORE_CRYPTO_USE_NULL

#endif  // MESHY_MESHCORE_DETAIL_CRYPTO_NULL_H
