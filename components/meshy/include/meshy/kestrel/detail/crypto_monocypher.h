// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/crypto_monocypher.h
//
// Monocypher 4.0.3 fail-closed crypto backend for meshy::kestrel.
// Provides RFC 8032 Ed25519 (SHA-512), RFC 7748 X25519, and RFC 8439 IETF
// ChaCha20-Poly1305 on ESP-IDF, embedded targets, and desktops without
// requiring OpenSSL or mbedTLS.

#ifndef MESHY_KESTREL_DETAIL_CRYPTO_MONOCYPHER_H
#define MESHY_KESTREL_DETAIL_CRYPTO_MONOCYPHER_H

#include "meshy/kestrel/detail/crypto_backend.h"

namespace meshy::kestrel {
namespace detail {

bool monocypher_ed25519_pubkey_from_seed(const std::uint8_t seed[32],
                                         std::uint8_t       pub[32]) noexcept;
bool monocypher_ed25519_sign(const std::uint8_t  seed[32],
                             const std::uint8_t* msg,
                             std::size_t         msg_len,
                             std::uint8_t        sig[64]) noexcept;
bool monocypher_ed25519_verify(const std::uint8_t  pubkey[32],
                               const std::uint8_t  sig[64],
                               const std::uint8_t* msg,
                               std::size_t         msg_len) noexcept;
bool monocypher_x25519_public(const std::uint8_t priv[32],
                              std::uint8_t       pub[32]) noexcept;
bool monocypher_x25519_dh(const std::uint8_t priv[32],
                          const std::uint8_t peer_pub[32],
                          std::uint8_t       shared[32]) noexcept;
bool monocypher_aead_encrypt(const std::uint8_t  key[32],
                             const std::uint8_t  nonce[12],
                             const std::uint8_t* aad,
                             std::size_t         aad_len,
                             const std::uint8_t* pt,
                             std::size_t         pt_len,
                             std::uint8_t*       ct_out,
                             std::uint8_t        tag_out[16]) noexcept;
bool monocypher_aead_decrypt(const std::uint8_t  key[32],
                             const std::uint8_t  nonce[12],
                             const std::uint8_t* aad,
                             std::size_t         aad_len,
                             const std::uint8_t* ct,
                             std::size_t         ct_len,
                             const std::uint8_t  tag[16],
                             std::uint8_t*       pt_out) noexcept;
bool monocypher_random_secure(std::uint8_t* out, std::size_t n) noexcept;

#if defined(MESHY_KESTREL_IMPLEMENTATION) && defined(MESHY_KESTREL_CRYPTO_USE_MONOCYPHER)

namespace monocypher_be {

inline const CryptoBackend kBackend = {
    &monocypher_ed25519_pubkey_from_seed,
    &monocypher_ed25519_sign,
    &monocypher_ed25519_verify,
    &monocypher_x25519_public,
    &monocypher_x25519_dh,
    &monocypher_aead_encrypt,
    &monocypher_aead_decrypt,
    &monocypher_random_secure,
};

}  // namespace monocypher_be

const CryptoBackend* default_backend() noexcept {
    return &monocypher_be::kBackend;
}

#endif  // MESHY_KESTREL_IMPLEMENTATION && MESHY_KESTREL_CRYPTO_USE_MONOCYPHER

}  // namespace detail
}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_CRYPTO_MONOCYPHER_H
