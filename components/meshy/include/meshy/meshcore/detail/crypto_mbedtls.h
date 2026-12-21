// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/crypto_mbedtls.h
//
// mbedTLS 3.x backend for the meshy-meshcore crypto vtable.  Selected
// at compile time via `#define MESHY_MESHCORE_CRYPTO_USE_MBEDTLS`.  Uses the
// PSA Crypto API for hashing, HMAC, AES, key agreement and random
// numbers, since PSA is the future-proof surface in mbedTLS 4.x.  Ed25519
// is the exception: mbedTLS has none, and it comes from Monocypher (see
// the Ed25519 section below).
//
// The wrapper requires mbedTLS 3.x.  On 2.x the compile stops with a
// clear `#error`.
//
// As with the OpenSSL backend, no function here calls abort.  A PSA call
// that fails (PSA not initialised, no key slot free, allocation failure,
// an algorithm the build was configured without) makes the primitive
// return false with its output zeroed, and the codec reports
// Status::BackendNotAvailable.  See the failure model in
// crypto_backend.h.  On a device this matters: an abort is a reboot.

#ifndef MESHY_MESHCORE_DETAIL_CRYPTO_MBEDTLS_H
#define MESHY_MESHCORE_DETAIL_CRYPTO_MBEDTLS_H

#include "meshy/meshcore/detail/crypto_backend.h"
#include "meshy/meshcore/detail/ed25519_monocypher.h"

// ---------------------------------------------------------------------------
// Implementation block.  Active only in the single TU that defined
// MESHY_MESHCORE_IMPLEMENTATION and MESHY_MESHCORE_CRYPTO_USE_MBEDTLS.
// ---------------------------------------------------------------------------

#if defined(MESHY_MESHCORE_IMPLEMENTATION) && defined(MESHY_MESHCORE_CRYPTO_USE_MBEDTLS)

#include <mbedtls/version.h>

#if !defined(MBEDTLS_VERSION_MAJOR) || (MBEDTLS_VERSION_MAJOR < 3)
  #error "meshy-meshcore mbedTLS backend requires mbedTLS 3.x. " \
         "The legacy 2.28 LTS branch lacks Ed25519 / X25519 support " \
         "(both via the legacy API and via PSA Crypto). Use the " \
         "OpenSSL backend on the desktop and target mbedTLS 3.x via " \
         "ESP-IDF >= v5.x for the embedded build."
#endif

// PSA's public macros (PSA_SUCCESS, PSA_ALG_*, PSA_KEY_TYPE_*, etc.)
// expand to C-style casts, and PSA structs use C99 flexible array
// members.  Both are accepted by every compiler we target but trip
// -Wold-style-cast / -Wpedantic / -Wsign-conversion.  Suppress for the
// duration of this header's includes and namespace scope so the wrapper
// can compile cleanly under our standard warning set.  User code that
// doesn't include <psa/crypto.h> never sees this relaxation.
#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wold-style-cast"
  #pragma GCC diagnostic ignored "-Wsign-conversion"
  #pragma GCC diagnostic ignored "-Wconversion"
  #pragma GCC diagnostic ignored "-Wpedantic"
#endif

#include <mbedtls/bignum.h>
#include <mbedtls/platform_util.h>
#include <psa/crypto.h>

#include <cstring>

namespace meshy::meshcore {
namespace detail {
namespace mbedtls_be {

// Zero an output the caller might go on to read, and report failure.
inline bool fail(std::uint8_t* out, std::size_t n) noexcept {
    if (out != nullptr && n != 0) mbedtls_platform_zeroize(out, n);
    return false;
}

// Initialise PSA Crypto exactly once per process.  The C++11 magic-static
// guarantee gives us a thread-safe one-shot.  psa_crypto_init() is
// idempotent (returns PSA_SUCCESS on a second call) so this is safe even
// if the embedding host calls it earlier in startup.
//
// Returns false if PSA did not initialise.  The answer is remembered, so
// a failed initialisation is not retried: every primitive then refuses.
inline bool psa_init_once() noexcept {
    static const psa_status_t st = psa_crypto_init();
    return st == PSA_SUCCESS;
}

// ---- SHA-256 -----------------------------------------------------------

inline bool sha256(const std::uint8_t* in, std::size_t in_len,
                   std::uint8_t out[32]) noexcept {
    if (!psa_init_once()) return fail(out, 32);
    std::size_t outlen = 0;
    const psa_status_t st = psa_hash_compute(
        PSA_ALG_SHA_256, in, in_len, out, 32, &outlen);
    if (st != PSA_SUCCESS || outlen != 32) return fail(out, 32);
    return true;
}

// ---- HMAC-SHA-256 ------------------------------------------------------

inline bool hmac_sha256(const std::uint8_t* key, std::size_t key_len,
                        const std::uint8_t* msg, std::size_t msg_len,
                        std::uint8_t out[32]) noexcept {
    if (!psa_init_once()) return fail(out, 32);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);

    psa_key_id_t kid = 0;
    if (psa_import_key(&attr, key, key_len, &kid) != PSA_SUCCESS) return fail(out, 32);

    std::size_t outlen = 0;
    const psa_status_t st = psa_mac_compute(
        kid, PSA_ALG_HMAC(PSA_ALG_SHA_256),
        msg, msg_len, out, 32, &outlen);
    psa_destroy_key(kid);
    if (st != PSA_SUCCESS || outlen != 32) return fail(out, 32);
    return true;
}

// ---- AES-128-ECB single block -----------------------------------------
//
// PSA's psa_cipher_encrypt / decrypt one-shot accepts a 16-byte input
// and produces a 16-byte output for ECB-NO_PADDING (no IV is generated
// or consumed for ECB).  We import the key, run one block, destroy
// the key.

namespace aes_helpers {
inline bool aes128_ecb(const std::uint8_t key[16],
                       const std::uint8_t in [16],
                       std::uint8_t       out[16],
                       bool               encrypt) noexcept {
    if (!psa_init_once()) return fail(out, 16);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attr, encrypt ? PSA_KEY_USAGE_ENCRYPT
                                            : PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, PSA_ALG_ECB_NO_PADDING);
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);

    psa_key_id_t kid = 0;
    if (psa_import_key(&attr, key, 16, &kid) != PSA_SUCCESS) return fail(out, 16);

    std::size_t outlen = 0;
    const psa_status_t st = encrypt
        ? psa_cipher_encrypt(kid, PSA_ALG_ECB_NO_PADDING,
                             in, 16, out, 16, &outlen)
        : psa_cipher_decrypt(kid, PSA_ALG_ECB_NO_PADDING,
                             in, 16, out, 16, &outlen);
    psa_destroy_key(kid);
    if (st != PSA_SUCCESS || outlen != 16) return fail(out, 16);
    return true;
}
}  // namespace aes_helpers

inline bool aes128_ecb_encrypt(const std::uint8_t key[16],
                               const std::uint8_t in [16],
                               std::uint8_t       out[16]) noexcept {
    return aes_helpers::aes128_ecb(key, in, out, /*encrypt=*/true);
}

inline bool aes128_ecb_decrypt(const std::uint8_t key[16],
                               const std::uint8_t in [16],
                               std::uint8_t       out[16]) noexcept {
    return aes_helpers::aes128_ecb(key, in, out, /*encrypt=*/false);
}

// ---- Ed25519 sign / verify --------------------------------------------
//
// mbedTLS 3.6.x declares the PSA EdDSA identifiers and ships no
// implementation behind them, so there is no Ed25519 to call in the
// library.  These three go to Monocypher instead, a third-party library
// vendored unchanged in src/monocypher/ and compiled by
// src/meshcore_monocypher.cpp and src/meshcore_ed25519_monocypher.cpp
// (see detail/ed25519_monocypher.h for what it provides).  A build on
// this backend must compile those two files as well as the one that
// defines MESHY_MESHCORE_IMPLEMENTATION; forgetting them is a link error
// naming monocypher_ed25519_*.
//
// PSA is not tried first.  One path that is tested on every run is worth
// more here than a second that would only start to be taken, untested,
// the day a library update brings EdDSA with it.
//
// Up to 0.9.0 these returned false on stock mbedTLS, and a device could
// neither make an identity nor check an ADVERT.

inline bool ed25519_sign(const std::uint8_t  seed[32],
                         const std::uint8_t* msg, std::size_t msg_len,
                         std::uint8_t        sig[64]) noexcept {
    return monocypher_ed25519_sign(seed, msg, msg_len, sig);
}

inline bool ed25519_verify(const std::uint8_t  pubkey[32],
                           const std::uint8_t  sig[64],
                           const std::uint8_t* msg, std::size_t msg_len) noexcept {
    return monocypher_ed25519_verify(pubkey, sig, msg, msg_len);
}

inline bool ed25519_pubkey_from_seed(const std::uint8_t seed[32],
                                     std::uint8_t       pubkey[32]) noexcept {
    return monocypher_ed25519_pubkey_from_seed(seed, pubkey);
}

// ---- X25519 ECDH from Ed25519 (the load-bearing transposition) --------
//
// Same two-piece composition as the OpenSSL backend, but using PSA for
// the SHA-512 + ECDH and mbedTLS's mbedtls_mpi for the field arithmetic
// in the birational map.  See crypto_openssl.h for the full algebra.

inline bool ed25519_seed_to_x25519_secret(const std::uint8_t seed[32],
                                          std::uint8_t       x_sk[32]) noexcept {
    if (!psa_init_once()) return false;
    std::uint8_t h[64];
    std::size_t outlen = 0;
    const psa_status_t st = psa_hash_compute(
        PSA_ALG_SHA_512, seed, 32, h, 64, &outlen);
    if (st != PSA_SUCCESS || outlen != 64) {
        mbedtls_platform_zeroize(h, sizeof h);
        return false;
    }
    h[0]  &= 0xF8u;
    h[31] &= 0x7Fu;
    h[31] |= 0x40u;
    std::memcpy(x_sk, h, 32);
    mbedtls_platform_zeroize(h, sizeof h);
    return true;
}

// Returns false when `ed_pk` has no Curve25519 image (y = 1 mod p, so
// 1 - y has no inverse) or when mbedTLS's bignum layer cannot allocate.
// Both are ordinary rejections: the key comes from a peer, and
// mbedtls_mpi draws from the heap, which a constrained device can
// exhaust.  Neither may abort.
inline bool ed25519_pubkey_to_x25519_pubkey(const std::uint8_t ed_pk[32],
                                            std::uint8_t       x_pk[32]) noexcept {
    // Strip sign-of-x bit; the remaining 255 bits encode y in LE.
    std::uint8_t y_le[32];
    std::memcpy(y_le, ed_pk, 32);
    y_le[31] &= 0x7Fu;

    mbedtls_mpi p, one, y, num, den, den_inv, u;
    mbedtls_mpi_init(&p);
    mbedtls_mpi_init(&one);
    mbedtls_mpi_init(&y);
    mbedtls_mpi_init(&num);
    mbedtls_mpi_init(&den);
    mbedtls_mpi_init(&den_inv);
    mbedtls_mpi_init(&u);

    // Every step is chained through `ok`; the first failure skips the
    // rest and falls through to the single cleanup block.
    bool ok = true;

    // p = 2^255 - 19.
    ok = ok && mbedtls_mpi_lset(&p, 1) == 0;
    ok = ok && mbedtls_mpi_shift_l(&p, 255) == 0;
    ok = ok && mbedtls_mpi_sub_int(&p, &p, 19) == 0;
    ok = ok && mbedtls_mpi_lset(&one, 1) == 0;

    // mbedTLS 3.x supports little-endian binary I/O directly.
    ok = ok && mbedtls_mpi_read_binary_le(&y, y_le, 32) == 0;

    // num = (1 + y) mod p
    ok = ok && mbedtls_mpi_add_mpi(&num, &one, &y) == 0;
    ok = ok && mbedtls_mpi_mod_mpi(&num, &num, &p) == 0;

    // den = (1 - y) mod p
    ok = ok && mbedtls_mpi_sub_mpi(&den, &one, &y) == 0;
    ok = ok && mbedtls_mpi_mod_mpi(&den, &den, &p) == 0;

    // den == 0 has no inverse: the hostile-key case.
    ok = ok && mbedtls_mpi_cmp_int(&den, 0) != 0;
    ok = ok && mbedtls_mpi_inv_mod(&den_inv, &den, &p) == 0;

    // u = num * den_inv mod p
    ok = ok && mbedtls_mpi_mul_mpi(&u, &num, &den_inv) == 0;
    ok = ok && mbedtls_mpi_mod_mpi(&u, &u, &p) == 0;
    ok = ok && mbedtls_mpi_write_binary_le(&u, x_pk, 32) == 0;

    mbedtls_mpi_free(&p);
    mbedtls_mpi_free(&one);
    mbedtls_mpi_free(&y);
    mbedtls_mpi_free(&num);
    mbedtls_mpi_free(&den);
    mbedtls_mpi_free(&den_inv);
    mbedtls_mpi_free(&u);
    mbedtls_platform_zeroize(y_le, sizeof y_le);
    return ok;
}

inline bool x25519_ecdh_from_ed25519(const std::uint8_t my_seed              [32],
                                     const std::uint8_t peer_pubkey_ed25519  [32],
                                     std::uint8_t       shared_secret        [32]) noexcept {
    std::uint8_t my_x_sk [32];
    std::uint8_t peer_x_pk[32];
    std::memset(shared_secret, 0, 32);
    if (!psa_init_once()) return false;

    bool ok = ed25519_seed_to_x25519_secret(my_seed, my_x_sk) &&
              ed25519_pubkey_to_x25519_pubkey(peer_pubkey_ed25519, peer_x_pk);

    if (ok) {
        psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
        psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DERIVE);
        psa_set_key_algorithm(&attr, PSA_ALG_ECDH);
        psa_set_key_type(&attr,
            PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_MONTGOMERY));
        psa_set_key_bits(&attr, 255);

        psa_key_id_t kid = 0;
        ok = psa_import_key(&attr, my_x_sk, 32, &kid) == PSA_SUCCESS;
        if (ok) {
            // PSA refuses a low-order peer point (all-zero result) with
            // PSA_ERROR_INVALID_ARGUMENT: a rejection of the peer key.
            std::size_t outlen = 0;
            const psa_status_t st = psa_raw_key_agreement(
                PSA_ALG_ECDH, kid, peer_x_pk, 32, shared_secret, 32, &outlen);
            psa_destroy_key(kid);
            ok = st == PSA_SUCCESS && outlen == 32;
        }
    }
    if (ok) {
        // Independent of the library's own check: an all-zero secret
        // means the peer chose the key, not ECDH.
        std::uint8_t acc = 0;
        for (std::size_t i = 0; i < 32; ++i) acc = static_cast<std::uint8_t>(acc | shared_secret[i]);
        ok = acc != 0;
    }

    mbedtls_platform_zeroize(my_x_sk, sizeof my_x_sk);
    if (!ok) mbedtls_platform_zeroize(shared_secret, 32);
    return ok;
}

// ---- RNGs -------------------------------------------------------------

inline bool random_secure(std::uint8_t* out, std::size_t n) noexcept {
    if (!psa_init_once()) return fail(out, n);
    if (psa_generate_random(out, n) != PSA_SUCCESS) return fail(out, n);
    return true;
}

inline bool random_fast(std::uint8_t* out, std::size_t n) noexcept {
    // Same source as random_secure on this backend; the embedded host
    // is free to substitute a cheaper non-crypto PRNG (a single-seed
    // LCG, xorshift, etc.) for the fast surface to satisfy spec §17.6
    // without burning the CSPRNG budget.  See README.md.
    return random_secure(out, n);
}

// ---- vtable singleton --------------------------------------------------

inline const CryptoBackend* vtable() noexcept {
    static const CryptoBackend vt = {
        &sha256,
        &hmac_sha256,
        &aes128_ecb_encrypt,
        &aes128_ecb_decrypt,
        &ed25519_sign,
        &ed25519_verify,
        &ed25519_pubkey_from_seed,
        &x25519_ecdh_from_ed25519,
        &random_secure,
        &random_fast,
    };
    return &vt;
}

}  // namespace mbedtls_be

const CryptoBackend* default_backend() noexcept {
    return mbedtls_be::vtable();
}

}  // namespace detail
}  // namespace meshy::meshcore

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif

#endif  // MESHY_MESHCORE_IMPLEMENTATION && MESHY_MESHCORE_CRYPTO_USE_MBEDTLS

#endif  // MESHY_MESHCORE_DETAIL_CRYPTO_MBEDTLS_H
