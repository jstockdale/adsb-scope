// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/crypto_openssl.h
//
// OpenSSL 3.x backend for the meshy-meshcore crypto vtable.  Selected
// at compile time via `#define MESHY_MESHCORE_CRYPTO_USE_OPENSSL`.  All
// OpenSSL types and headers are kept strictly inside the
// implementation block so that this header is harmless to include
// from any TU.

#ifndef MESHY_MESHCORE_DETAIL_CRYPTO_OPENSSL_H
#define MESHY_MESHCORE_DETAIL_CRYPTO_OPENSSL_H

#include "meshy/meshcore/detail/crypto_backend.h"

// ---------------------------------------------------------------------------
// Implementation block.  Active only in the single TU that defined
// MESHY_MESHCORE_IMPLEMENTATION and MESHY_MESHCORE_CRYPTO_USE_OPENSSL.
// ---------------------------------------------------------------------------

#if defined(MESHY_MESHCORE_IMPLEMENTATION) && defined(MESHY_MESHCORE_CRYPTO_USE_OPENSSL)

#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <cstring>

namespace meshy::meshcore {
namespace detail {
namespace openssl_be {

// No function here calls abort.  A primitive that OpenSSL refuses to
// perform (allocation failure, a provider that is not loaded, a FIPS
// policy that forbids the algorithm) returns false with its output
// zeroed, and the codec reports Status::BackendNotAvailable.  See the
// failure model in crypto_backend.h.
//
// Each failure path also drains OpenSSL's error queue, so a refusal here
// leaves nothing behind for the host application's own OpenSSL calls to
// trip over.
inline bool fail(std::uint8_t* out, std::size_t n) noexcept {
    if (out != nullptr && n != 0) OPENSSL_cleanse(out, n);
    ERR_clear_error();
    return false;
}

// ---- SHA-256 -----------------------------------------------------------

inline bool sha256(const std::uint8_t* in, std::size_t in_len,
                   std::uint8_t out[32]) noexcept {
    std::size_t outlen = 32;
    if (EVP_Q_digest(nullptr, "SHA256", nullptr,
                     in, in_len, out, &outlen) != 1 || outlen != 32) {
        return fail(out, 32);
    }
    return true;
}

// ---- HMAC-SHA-256 ------------------------------------------------------

inline bool hmac_sha256(const std::uint8_t* key, std::size_t key_len,
                        const std::uint8_t* msg, std::size_t msg_len,
                        std::uint8_t out[32]) noexcept {
    std::size_t outlen = 32;
    // EVP_Q_mac returns the output pointer on success, NULL on failure.
    if (EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA256", nullptr,
                  key, key_len, msg, msg_len,
                  out, 32, &outlen) == nullptr || outlen != 32) {
        return fail(out, 32);
    }
    return true;
}

// ---- AES-128-ECB single block -----------------------------------------
//
// The codec only ever operates on single 16-byte blocks (the §3
// composite drives the chaining itself).  We disable PKCS#7 padding
// explicitly so OpenSSL doesn't try to add or strip a block.
//
// The block is produced in a local buffer and copied out only when every
// step has succeeded, so `out` never holds part of a block.

namespace aes_helpers {
inline bool aes128_ecb(const std::uint8_t key[16],
                       const std::uint8_t in[16],
                       std::uint8_t       out[16],
                       int                enc) noexcept {
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    // One block of slack: EVP_CipherUpdate may write up to a block more
    // than it reports when padding is in play, and padding is only off
    // once set_padding has succeeded.
    std::uint8_t block[32];
    int outl = 0, outl2 = 0;

    bool ok = ctx != nullptr;
    ok = ok && EVP_CipherInit_ex(ctx, EVP_aes_128_ecb(), nullptr, key, nullptr, enc) == 1;
    ok = ok && EVP_CIPHER_CTX_set_padding(ctx, 0) == 1;
    ok = ok && EVP_CipherUpdate(ctx, block, &outl, in, 16) == 1 && outl == 16;
    ok = ok && EVP_CipherFinal_ex(ctx, block + 16, &outl2) == 1 && outl2 == 0;
    EVP_CIPHER_CTX_free(ctx);          // accepts nullptr

    if (ok) std::memcpy(out, block, 16);
    OPENSSL_cleanse(block, sizeof block);
    return ok ? true : fail(out, 16);
}
}  // namespace aes_helpers

inline bool aes128_ecb_encrypt(const std::uint8_t key[16],
                               const std::uint8_t in [16],
                               std::uint8_t       out[16]) noexcept {
    return aes_helpers::aes128_ecb(key, in, out, 1);
}

inline bool aes128_ecb_decrypt(const std::uint8_t key[16],
                               const std::uint8_t in [16],
                               std::uint8_t       out[16]) noexcept {
    return aes_helpers::aes128_ecb(key, in, out, 0);
}

// ---- Ed25519 sign / verify --------------------------------------------

inline bool ed25519_sign(const std::uint8_t  seed[32],
                         const std::uint8_t* msg, std::size_t msg_len,
                         std::uint8_t        sig[64]) noexcept {
    EVP_PKEY* pkey = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, seed, 32);
    if (!pkey) return false;

    bool ok = false;
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (ctx && EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, pkey) == 1) {
        std::size_t siglen = 64;
        ok = EVP_DigestSign(ctx, sig, &siglen, msg, msg_len) == 1 && siglen == 64;
    }
    EVP_MD_CTX_free(ctx);      // both accept nullptr
    EVP_PKEY_free(pkey);
    return ok;
}

inline bool ed25519_verify(const std::uint8_t  pubkey[32],
                           const std::uint8_t  sig[64],
                           const std::uint8_t* msg, std::size_t msg_len) noexcept {
    EVP_PKEY* pkey = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_ED25519, nullptr, pubkey, 32);
    if (!pkey) return false;

    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) {
        EVP_PKEY_free(pkey);
        return false;
    }
    bool ok = false;
    if (EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, pkey) == 1) {
        const int rc = EVP_DigestVerify(ctx, sig, 64, msg, msg_len);
        ok = (rc == 1);
    }
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    return ok;
}

inline bool ed25519_pubkey_from_seed(const std::uint8_t seed[32],
                                     std::uint8_t       pubkey[32]) noexcept {
    EVP_PKEY* pkey = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, seed, 32);
    if (!pkey) return false;

    std::size_t outlen = 32;
    const bool ok =
        EVP_PKEY_get_raw_public_key(pkey, pubkey, &outlen) == 1 && outlen == 32;
    EVP_PKEY_free(pkey);
    return ok;
}

// ---- X25519 ECDH from Ed25519 (the load-bearing transposition) ---------
//
// Two halves:
//
//  (a) my side: the X25519 secret scalar is the first 32 bytes of
//      SHA-512(my_ed25519_seed), with the standard RFC 7748 clamp
//      (clear bits 0..2 of byte 0; set bit 6 of byte 31; clear bit 7
//      of byte 31).  This is what libsodium's
//      crypto_sign_ed25519_sk_to_curve25519 produces.
//
//  (b) peer side: the X25519 public u-coordinate is recovered from
//      the Ed25519 public y-coordinate via the birational map
//          u = (1 + y) / (1 - y)  mod p,    p = 2^255 - 19.
//      The Ed25519 pubkey encoding stores y in little-endian over
//      bytes [0..31] with the sign of x in the high bit of byte 31;
//      we mask that bit off before using it as y.
//
// Once both pieces are derived we hand them to OpenSSL's standard
// X25519 (EVP_PKEY_X25519) for the scalar multiplication.

inline bool ed25519_seed_to_x25519_secret(const std::uint8_t seed[32],
                                          std::uint8_t       x_sk[32]) noexcept {
    std::uint8_t h[64];
    std::size_t hlen = 64;
    if (EVP_Q_digest(nullptr, "SHA512", nullptr, seed, 32, h, &hlen) != 1 ||
        hlen != 64) {
        OPENSSL_cleanse(h, sizeof h);
        return false;
    }
    // RFC 7748 clamp on the first 32 bytes.
    h[0]  &= 0xF8u;
    h[31] &= 0x7Fu;
    h[31] |= 0x40u;

    std::memcpy(x_sk, h, 32);
    OPENSSL_cleanse(h, sizeof h);
    return true;
}

// Returns false when `ed_pk` has no Curve25519 image: y = 1 (mod p)
// makes the denominator (1 - y) zero.  No honestly generated Ed25519
// key has y = 1, but the bytes come from a peer, so this is an ordinary
// rejection and not an error in the library.
inline bool ed25519_pubkey_to_x25519_pubkey(const std::uint8_t ed_pk[32],
                                            std::uint8_t       x_pk[32]) noexcept {
    // Strip the sign-of-x bit; the remaining 255 bits encode y in LE.
    std::uint8_t y_le[32];
    std::memcpy(y_le, ed_pk, 32);
    y_le[31] &= 0x7Fu;

    BN_CTX* ctx = BN_CTX_new();
    BIGNUM* p   = BN_new();
    BIGNUM* one = BN_new();
    BIGNUM* y   = BN_new();
    BIGNUM* num = BN_new();   // 1 + y
    BIGNUM* den = BN_new();   // 1 - y
    BIGNUM* den_inv = BN_new();
    BIGNUM* u   = BN_new();

    // Every step below is chained through `ok`; the first failure skips
    // the rest and falls through to the single cleanup block.
    bool ok = ctx && p && one && y && num && den && den_inv && u;

    // p = 2^255 - 19.
    ok = ok && BN_set_bit(p, 255) == 1 && BN_sub_word(p, 19) == 1;
    ok = ok && BN_one(one) == 1;
    ok = ok && BN_lebin2bn(y_le, 32, y) != nullptr;
    ok = ok && BN_mod_add(num, one, y, p, ctx) == 1;
    ok = ok && BN_mod_sub(den, one, y, p, ctx) == 1;
    // (1 - y) == 0 has no inverse: this is the hostile-key case.
    // BN_mod_inverse would also report it, but only by pushing an error
    // on OpenSSL's queue; testing first keeps the queue clean.
    ok = ok && !BN_is_zero(den);
    ok = ok && BN_mod_inverse(den_inv, den, p, ctx) != nullptr;
    ok = ok && BN_mod_mul(u, num, den_inv, p, ctx) == 1;
    ok = ok && BN_bn2lebinpad(u, x_pk, 32) == 32;

    // The *_free functions all accept nullptr.
    BN_clear_free(y);
    BN_clear_free(num);
    BN_clear_free(den);
    BN_clear_free(den_inv);
    BN_clear_free(u);
    BN_free(one);
    BN_free(p);
    BN_CTX_free(ctx);

    // Symmetric with ed25519_seed_to_x25519_secret, which wipes its
    // SHA-512 scratch buffer.  The pubkey is public, so this is
    // defensive only.
    OPENSSL_cleanse(y_le, sizeof y_le);
    return ok;
}

inline bool x25519_ecdh_from_ed25519(const std::uint8_t my_seed              [32],
                                     const std::uint8_t peer_pubkey_ed25519  [32],
                                     std::uint8_t       shared_secret        [32]) noexcept {
    std::uint8_t my_x_sk[32];
    std::uint8_t peer_x_pk[32];
    std::memset(shared_secret, 0, 32);

    bool ok = ed25519_seed_to_x25519_secret(my_seed, my_x_sk) &&
              ed25519_pubkey_to_x25519_pubkey(peer_pubkey_ed25519, peer_x_pk);

    EVP_PKEY*     sk  = nullptr;
    EVP_PKEY*     pk  = nullptr;
    EVP_PKEY_CTX* ctx = nullptr;
    if (ok) {
        sk = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, my_x_sk, 32);
        pk = EVP_PKEY_new_raw_public_key (EVP_PKEY_X25519, nullptr, peer_x_pk, 32);
        ok = sk && pk;
    }
    if (ok) {
        ctx = EVP_PKEY_CTX_new(sk, nullptr);
        ok = ctx != nullptr;
    }
    ok = ok && EVP_PKEY_derive_init(ctx) == 1;
    ok = ok && EVP_PKEY_derive_set_peer(ctx, pk) == 1;
    if (ok) {
        // OpenSSL refuses a low-order peer point (the result would be
        // all zero) by failing the derive.  That is a rejection of the
        // peer key, not a library fault.
        std::size_t shared_len = 32;
        ok = EVP_PKEY_derive(ctx, shared_secret, &shared_len) == 1 &&
             shared_len == 32;
    }
    if (ok) {
        // Belt and braces, independent of the library's own check: an
        // all-zero secret means the peer chose the key, not ECDH.
        std::uint8_t acc = 0;
        for (std::size_t i = 0; i < 32; ++i) acc = static_cast<std::uint8_t>(acc | shared_secret[i]);
        ok = acc != 0;
    }

    EVP_PKEY_CTX_free(ctx);    // all three accept nullptr
    EVP_PKEY_free(sk);
    EVP_PKEY_free(pk);
    OPENSSL_cleanse(my_x_sk, sizeof my_x_sk);
    if (!ok) OPENSSL_cleanse(shared_secret, 32);
    // Draining the error queue keeps a rejected peer key from leaving
    // stale entries for the host application's own OpenSSL calls.
    if (!ok) ERR_clear_error();
    return ok;
}

// ---- RNGs -------------------------------------------------------------

// RAND_bytes takes an int length.  Nothing in the codec asks for more
// than a few dozen bytes; a request that does not fit an int is refused
// instead of being truncated by a cast.
inline bool random_secure(std::uint8_t* out, std::size_t n) noexcept {
    // Crypto-strength source.  RAND_priv_bytes is the documented
    // entry point for material that must be kept secret (the
    // "private DRBG"); we use it for keypair generation.
    if (n > 0x7FFFFFFFu) return fail(out, n);
    if (RAND_priv_bytes(out, static_cast<int>(n)) != 1) return fail(out, n);
    return true;
}

inline bool random_fast(std::uint8_t* out, std::size_t n) noexcept {
    // Identical source as random_secure on desktop. Spec
    // §17.6 splits these so embedded targets can swap in a cheaper
    // PRNG; on a desktop CI host the difference doesn't matter.  The
    // on-the-wire RNG outputs that flow through random_fast (PATH
    // dummy random4, TRACE tag, DISCOVER_REQ tag) are pinned by the
    // synthetic vectors anyway.
    if (n > 0x7FFFFFFFu) return fail(out, n);
    if (RAND_bytes(out, static_cast<int>(n)) != 1) return fail(out, n);
    return true;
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

}  // namespace openssl_be

const CryptoBackend* default_backend() noexcept {
    return openssl_be::vtable();
}

}  // namespace detail
}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_IMPLEMENTATION && MESHY_MESHCORE_CRYPTO_USE_OPENSSL

#endif  // MESHY_MESHCORE_DETAIL_CRYPTO_OPENSSL_H
