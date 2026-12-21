// SPDX-License-Identifier: BSD-3-Clause
//
// src/meshcore_ed25519_monocypher.cpp
//
// Ed25519 for the MeshCore side's mbedTLS backend, by way of Monocypher
// (src/monocypher/, third-party, vendored unchanged; see the README there).
//
// Two things are in this file: Monocypher's RFC 8032 Ed25519,
// monocypher-ed25519.c, compiled as C++ in namespace
// meshy_meshcore_monocypher like the core in meshcore_monocypher.cpp, and
// the three functions the backend calls
// (meshy/meshcore/detail/ed25519_monocypher.h), which are thin: they turn a
// 32-byte seed into the 64-byte key form Monocypher signs with, call it,
// and wipe what they built.
//
// No signature arithmetic is written here. The functions used are
// crypto_ed25519_key_pair, crypto_ed25519_sign and crypto_ed25519_check,
// the SHA-512 ones. Monocypher's crypto_eddsa_sign and crypto_eddsa_check
// use BLAKE2b and are a different, incompatible scheme.

#include "meshy/meshcore/detail/ed25519_monocypher.h"

#include <cstring>

#define MONOCYPHER_CPP_NAMESPACE meshy_meshcore_monocypher
#include "monocypher/monocypher-ed25519.h"

namespace meshy::meshcore {
namespace detail {

namespace {

namespace mono = ::meshy_meshcore_monocypher;

// Monocypher's secret key is the seed followed by the public key. Build it
// from a seed. crypto_ed25519_key_pair wipes the seed buffer it is given,
// so it gets a copy.
void expand_seed(const std::uint8_t seed[32],
                 std::uint8_t       secret_key[64],
                 std::uint8_t       pubkey[32]) noexcept {
    std::uint8_t seed_copy[32];
    std::memcpy(seed_copy, seed, 32);
    mono::crypto_ed25519_key_pair(secret_key, pubkey, seed_copy);
    mono::crypto_wipe(seed_copy, sizeof seed_copy);
}

}  // namespace

bool monocypher_ed25519_pubkey_from_seed(const std::uint8_t seed[32],
                                         std::uint8_t       pubkey[32]) noexcept {
    std::uint8_t secret_key[64];
    std::uint8_t pub[32];
    expand_seed(seed, secret_key, pub);
    std::memcpy(pubkey, pub, 32);
    mono::crypto_wipe(secret_key, sizeof secret_key);
    return true;
}

bool monocypher_ed25519_sign(const std::uint8_t  seed[32],
                             const std::uint8_t* msg,
                             std::size_t         msg_len,
                             std::uint8_t        sig[64]) noexcept {
    std::uint8_t secret_key[64];
    std::uint8_t pub[32];
    expand_seed(seed, secret_key, pub);
    // The public key the signature commits to is the one just derived from
    // this seed, never one supplied from elsewhere.
    mono::crypto_ed25519_sign(sig, secret_key, msg, msg_len);
    mono::crypto_wipe(secret_key, sizeof secret_key);
    return true;
}

bool monocypher_ed25519_verify(const std::uint8_t  pubkey[32],
                               const std::uint8_t  sig[64],
                               const std::uint8_t* msg,
                               std::size_t         msg_len) noexcept {
    return mono::crypto_ed25519_check(sig, pubkey, msg, msg_len) == 0;
}

}  // namespace detail
}  // namespace meshy::meshcore

// Monocypher's Ed25519 itself. Last, so the helper macros it defines for
// its own use do not reach the code above.
#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wold-style-cast"
  #pragma GCC diagnostic ignored "-Wconversion"
  #pragma GCC diagnostic ignored "-Wsign-conversion"
  #pragma GCC diagnostic ignored "-Wshadow"
  #pragma GCC diagnostic ignored "-Wcast-align"
  #pragma GCC diagnostic ignored "-Wpedantic"
#endif

#include "monocypher/monocypher-ed25519.c"

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif
