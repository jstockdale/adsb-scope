// SPDX-License-Identifier: BSD-3-Clause
//
// src/kestrel_monocypher.cpp
//
// Monocypher 4.0.3 crypto backend implementation for meshy::kestrel.
// Compiles src/monocypher/monocypher.c and src/monocypher/monocypher-ed25519.c
// as C++ inside namespace `meshy_kestrel_monocypher` so there is zero symbol
// collision with either application-linked Monocypher or MeshCore's
// `meshy_meshcore_monocypher` namespace.
//
// Uses RFC 8032 SHA-512 Ed25519 (crypto_ed25519_*), RFC 7748 X25519
// (crypto_x25519_*), and RFC 8439 IETF ChaCha20-Poly1305
// (crypto_aead_init_ietf + crypto_aead_write/read).

#include "meshy/kestrel/detail/crypto_monocypher.h"

#include <cstring>

#if defined(ESP_PLATFORM)
  #include <esp_random.h>
#elif defined(_WIN32)
  #include <windows.h>
  #include <bcrypt.h>
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
  #include <stdlib.h>
#else
  #include <errno.h>
  #include <fcntl.h>
  #include <sys/random.h>
  #include <unistd.h>
#endif

#define MONOCYPHER_CPP_NAMESPACE meshy_kestrel_monocypher
#include "monocypher/monocypher.h"
#include "monocypher/monocypher-ed25519.h"

namespace meshy::kestrel {
namespace detail {

namespace {

namespace mono = ::meshy_kestrel_monocypher;

void expand_ed25519_seed(const std::uint8_t seed[32],
                         std::uint8_t       secret_key[64],
                         std::uint8_t       pub[32]) noexcept {
    std::uint8_t seed_copy[32];
    std::memcpy(seed_copy, seed, 32);
    mono::crypto_ed25519_key_pair(secret_key, pub, seed_copy);
    mono::crypto_wipe(seed_copy, sizeof seed_copy);
}

}  // namespace

bool monocypher_ed25519_pubkey_from_seed(const std::uint8_t seed[32],
                                         std::uint8_t       pub[32]) noexcept {
    std::uint8_t secret_key[64];
    expand_ed25519_seed(seed, secret_key, pub);
    mono::crypto_wipe(secret_key, sizeof secret_key);
    return true;
}

bool monocypher_ed25519_sign(const std::uint8_t  seed[32],
                             const std::uint8_t* msg,
                             std::size_t         msg_len,
                             std::uint8_t        sig[64]) noexcept {
    std::uint8_t secret_key[64];
    std::uint8_t pub[32];
    expand_ed25519_seed(seed, secret_key, pub);
    const std::uint8_t empty = 0;
    const std::uint8_t* m = (msg != nullptr) ? msg : &empty;
    mono::crypto_ed25519_sign(sig, secret_key, m, msg_len);
    mono::crypto_wipe(secret_key, sizeof secret_key);
    return true;
}

bool monocypher_ed25519_verify(const std::uint8_t  pubkey[32],
                               const std::uint8_t  sig[64],
                               const std::uint8_t* msg,
                               std::size_t         msg_len) noexcept {
    const std::uint8_t empty = 0;
    const std::uint8_t* m = (msg != nullptr) ? msg : &empty;
    return mono::crypto_ed25519_check(sig, pubkey, m, msg_len) == 0;
}

bool monocypher_x25519_public(const std::uint8_t priv[32],
                              std::uint8_t       pub[32]) noexcept {
    mono::crypto_x25519_public_key(pub, priv);
    return true;
}

bool monocypher_x25519_dh(const std::uint8_t priv[32],
                          const std::uint8_t peer_pub[32],
                          std::uint8_t       shared[32]) noexcept {
    mono::crypto_x25519(shared, priv, peer_pub);
    return true;
}

bool monocypher_aead_encrypt(const std::uint8_t  key[32],
                             const std::uint8_t  nonce[12],
                             const std::uint8_t* aad,
                             std::size_t         aad_len,
                             const std::uint8_t* pt,
                             std::size_t         pt_len,
                             std::uint8_t*       ct_out,
                             std::uint8_t        tag_out[16]) noexcept {
    if (pt_len > 0u && (ct_out == nullptr || pt == nullptr)) {
        std::memset(tag_out, 0, 16);
        return false;
    }
    const std::uint8_t empty = 0;
    std::uint8_t dummy_out = 0;
    mono::crypto_aead_ctx ctx;
    mono::crypto_aead_init_ietf(&ctx, key, nonce);
    mono::crypto_aead_write(&ctx,
                            (ct_out != nullptr) ? ct_out : &dummy_out,
                            tag_out,
                            (aad != nullptr) ? aad : &empty, aad_len,
                            (pt != nullptr)  ? pt  : &empty, pt_len);
    mono::crypto_wipe(&ctx, sizeof ctx);
    return true;
}

bool monocypher_aead_decrypt(const std::uint8_t  key[32],
                             const std::uint8_t  nonce[12],
                             const std::uint8_t* aad,
                             std::size_t         aad_len,
                             const std::uint8_t* ct,
                             std::size_t         ct_len,
                             const std::uint8_t  tag[16],
                             std::uint8_t*       pt_out) noexcept {
    if (ct_len > 0u && (pt_out == nullptr || ct == nullptr)) {
        return false;
    }
    const std::uint8_t empty = 0;
    std::uint8_t dummy_out = 0;
    mono::crypto_aead_ctx ctx;
    mono::crypto_aead_init_ietf(&ctx, key, nonce);
    const int rc = mono::crypto_aead_read(&ctx,
                                          (pt_out != nullptr) ? pt_out : &dummy_out,
                                          tag,
                                          (aad != nullptr) ? aad : &empty, aad_len,
                                          (ct != nullptr)  ? ct  : &empty, ct_len);
    mono::crypto_wipe(&ctx, sizeof ctx);
    if (rc != 0) {
        if (pt_out != nullptr && ct_len > 0u) {
            mono::crypto_wipe(pt_out, ct_len);
        }
        return false;
    }
    return true;
}

bool monocypher_random_secure(std::uint8_t* out, std::size_t n) noexcept {
    if (n == 0u) return true;
    if (out == nullptr) return false;
#if defined(ESP_PLATFORM)
    esp_fill_random(out, n);
    return true;
#elif defined(_WIN32)
    if (BCryptGenRandom(nullptr, out, static_cast<ULONG>(n),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        mono::crypto_wipe(out, n);
        return false;
    }
    return true;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(out, n);
    return true;
#else
    std::size_t done = 0;
    while (done < n) {
        const ssize_t r = getrandom(out + done, n - done, 0);
        if (r > 0) {
            done += static_cast<std::size_t>(r);
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        // Fallback to /dev/urandom if getrandom is unavailable.
        const int fd = open("/dev/urandom", O_RDONLY);
        if (fd < 0) {
            mono::crypto_wipe(out, n);
            return false;
        }
        while (done < n) {
            const ssize_t u = read(fd, out + done, n - done);
            if (u > 0) {
                done += static_cast<std::size_t>(u);
            } else if (u < 0 && errno == EINTR) {
                continue;
            } else {
                close(fd);
                mono::crypto_wipe(out, n);
                return false;
            }
        }
        close(fd);
    }
    return true;
#endif
}

}  // namespace detail
}  // namespace meshy::kestrel

// Compile vendored Monocypher core + RFC 8032 Ed25519 last so its internal
// helper macros cannot leak into our code above.
#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wold-style-cast"
  #pragma GCC diagnostic ignored "-Wconversion"
  #pragma GCC diagnostic ignored "-Wsign-conversion"
  #pragma GCC diagnostic ignored "-Wshadow"
  #pragma GCC diagnostic ignored "-Wcast-align"
  #pragma GCC diagnostic ignored "-Wpedantic"
  #pragma GCC diagnostic ignored "-Wunused-function"
#endif

#include "monocypher/monocypher-ed25519.c"

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif
