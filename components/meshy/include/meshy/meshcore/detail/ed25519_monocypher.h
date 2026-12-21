// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/ed25519_monocypher.h
//
// Ed25519 for a backend whose crypto library has none: the mbedTLS backend
// (mbedTLS 3.6, the one in ESP-IDF v5.4 included, declares the PSA EdDSA
// interface and has nothing behind it).
//
// The three functions below are implemented in
// src/meshcore_ed25519_monocypher.cpp with Monocypher, a third-party
// library vendored unchanged in src/monocypher/ under its 2-clause BSD
// licence (see the README there). This header declares them and includes
// nothing of Monocypher's, so no public header of meshy pulls in a
// third-party one.
//
// A build that selects the mbedTLS backend must compile, besides the file
// that defines MESHY_MESHCORE_IMPLEMENTATION:
//
//     src/meshcore_monocypher.cpp
//     src/meshcore_ed25519_monocypher.cpp
//
// meshy's CMake targets and its ESP-IDF component do. The OpenSSL backend
// uses OpenSSL's Ed25519 and needs neither file.
//
// What the implementation provides, in Monocypher's own words: it "runs in
// constant time", with "no flow from secrets to timings", "no secret
// dependent indices, no secret dependent branches", and it adds that
// processors that do not multiply in constant time are outside that claim.
// Verification refuses a signature whose S is not below the group order
// and a public key or R that is not on the curve; it accepts non-canonical
// encodings of the public key and of R, which name the same points.
// Small-order public keys are refused before the backend is asked
// (is_small_order_pubkey, identity.h).

#ifndef MESHY_MESHCORE_DETAIL_ED25519_MONOCYPHER_H
#define MESHY_MESHCORE_DETAIL_ED25519_MONOCYPHER_H

#include <cstddef>
#include <cstdint>

namespace meshy::meshcore {
namespace detail {

// RFC 8032 public key for a 32-byte seed. Always succeeds.
bool monocypher_ed25519_pubkey_from_seed(const std::uint8_t seed[32],
                                         std::uint8_t       pubkey[32]) noexcept;

// RFC 8032 signature of `msg` under `seed`. Deterministic. Always succeeds.
// `msg` may be null only when `msg_len` is 0.
bool monocypher_ed25519_sign(const std::uint8_t  seed[32],
                             const std::uint8_t* msg,
                             std::size_t         msg_len,
                             std::uint8_t        sig[64]) noexcept;

// True only for a signature that verifies.
bool monocypher_ed25519_verify(const std::uint8_t  pubkey[32],
                               const std::uint8_t  sig[64],
                               const std::uint8_t* msg,
                               std::size_t         msg_len) noexcept;

}  // namespace detail
}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_ED25519_MONOCYPHER_H
