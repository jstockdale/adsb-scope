// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/crypto_backend.h
//
// Opaque C-ABI crypto backend vtable for meshy::kestrel so public headers
// never transitively include OpenSSL, mbedTLS, or Monocypher headers.
// Every primitive fails closed (returns false and zeroes outputs; never aborts).

#ifndef MESHY_KESTREL_DETAIL_CRYPTO_BACKEND_H
#define MESHY_KESTREL_DETAIL_CRYPTO_BACKEND_H

#include "meshy/kestrel/detail/blake2s.h"
#include "meshy/kestrel/detail/common.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {
namespace detail {

struct CryptoBackend {
    bool (*ed25519_pubkey_from_seed)(const std::uint8_t seed[32],
                                     std::uint8_t       pubkey[32]);
    bool (*ed25519_sign)(const std::uint8_t  seed[32],
                         const std::uint8_t* msg,
                         std::size_t         msg_len,
                         std::uint8_t        sig[64]);
    bool (*ed25519_verify)(const std::uint8_t  pubkey[32],
                           const std::uint8_t  sig[64],
                           const std::uint8_t* msg,
                           std::size_t         msg_len);

    bool (*x25519_public)(const std::uint8_t priv[32],
                          std::uint8_t       pub[32]);
    bool (*x25519_dh)(const std::uint8_t priv[32],
                      const std::uint8_t peer_pub[32],
                      std::uint8_t       shared[32]);

    // RFC 8439 IETF ChaCha20-Poly1305 (12-byte nonce, 16-byte tag).
    // `ct_out` may alias `pt` (in-place encryption).
    bool (*aead_encrypt)(const std::uint8_t  key[32],
                         const std::uint8_t  nonce[12],
                         const std::uint8_t* aad,
                         std::size_t         aad_len,
                         const std::uint8_t* pt,
                         std::size_t         pt_len,
                         std::uint8_t*       ct_out,
                         std::uint8_t        tag_out[16]);
    bool (*aead_decrypt)(const std::uint8_t  key[32],
                         const std::uint8_t  nonce[12],
                         const std::uint8_t* aad,
                         std::size_t         aad_len,
                         const std::uint8_t* ct,
                         std::size_t         ct_len,
                         const std::uint8_t  tag[16],
                         std::uint8_t*       pt_out);

    bool (*random_secure)(std::uint8_t* out, std::size_t n);
};

const CryptoBackend* default_backend() noexcept;
const CryptoBackend* current_backend() noexcept;
void set_backend_for_testing(const CryptoBackend* backend) noexcept;

#if defined(MESHY_KESTREL_IMPLEMENTATION)
namespace {
const CryptoBackend* g_override_backend = nullptr;
}  // namespace

const CryptoBackend* current_backend() noexcept {
    return (g_override_backend != nullptr) ? g_override_backend : default_backend();
}

void set_backend_for_testing(const CryptoBackend* backend) noexcept {
    g_override_backend = backend;
}
#endif

}  // namespace detail

// Canonical RFC 7748 Curve25519 low-order u-coordinates (mod 2^255 - 19).
inline bool is_low_order_x25519(const std::uint8_t pub_bytes[32]) noexcept {
    static constexpr std::uint8_t kLowOrder[7][32] = {
        { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 },
        { 1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 },
        { 0xe0,0xeb,0x7a,0x7c,0x3b,0x41,0xb8,0xae,0x16,0x56,0xe3,0xfa,0xf1,0x9f,0xc4,0x6a,
          0xda,0x09,0x8d,0xeb,0x9c,0x32,0xb1,0xfd,0x86,0x62,0x05,0x16,0x5f,0x49,0xb8,0x00 },
        { 0x5f,0x9c,0x95,0xbc,0xa3,0x50,0x8c,0x24,0xb1,0xd0,0xb1,0x55,0x9c,0x83,0xef,0x5b,
          0x04,0x44,0x5c,0xc4,0x58,0x1c,0x8e,0x86,0xd8,0x22,0x4e,0xdd,0xd0,0x9f,0x11,0x57 },
        { 0xec,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
        { 0xed,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
        { 0xee,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
    };
    std::uint8_t masked[32];
    std::memcpy(masked, pub_bytes, 32);
    masked[31] = static_cast<std::uint8_t>(masked[31] & 0x7Fu);
    bool weak = false;
    for (std::size_t i = 0; i < 7; ++i) {
        if (ct_equal(masked, kLowOrder[i], 32)) {
            weak = true;
        }
    }
    return weak;
}

inline void build_nonce(std::uint16_t domain_id,
                        std::uint16_t sub_key_dir,
                        std::uint16_t epoch,
                        std::uint32_t seq,
                        std::uint8_t  out[12]) noexcept {
    write_le16(out + 0, domain_id);
    write_le16(out + 2, sub_key_dir);
    write_le16(out + 4, epoch);
    write_le32(out + 6, seq);
    out[10] = 0u;
    out[11] = 0u;
}

inline bool is_small_order_ed25519_pubkey(const std::uint8_t pubkey[32]) noexcept {
    // Every 32-byte encoding of an Ed25519 point P with 8*P = identity:
    // the 8 canonical small-order points, the sign-bit-set encodings for x = 0,
    // and the non-canonical y + p encodings for y < 19.
    static constexpr std::uint8_t kSmallOrder[14][32] = {
        // order 1, y = 1, sign 0 (canonical & y + p)
        { 0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
          0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 },
        { 0xee,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
        // order 1, y = 1, sign 1 (non-canonical x = 0)
        { 0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
          0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80 },
        { 0xee,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff },
        // order 2, y = p - 1, sign 0 & 1
        { 0xec,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
        { 0xec,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff },
        // order 4, y = 0, sign 0 & 1 (canonical & y + p)
        { 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
          0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00 },
        { 0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
          0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80 },
        { 0xed,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0x7f },
        { 0xed,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
          0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff },
        // order 8 (4 canonical encodings)
        { 0x26,0xe8,0x95,0x8f,0xc2,0xb2,0x27,0xb0,0x45,0xc3,0xf4,0x89,0xf2,0xef,0x98,0xf0,
          0xd5,0xdf,0xac,0x05,0xd3,0xc6,0x33,0x39,0xb1,0x38,0x02,0x88,0x6d,0x53,0xfc,0x05 },
        { 0xc7,0x17,0x6a,0x70,0x3d,0x4d,0xd8,0x4f,0xba,0x3c,0x0b,0x76,0x0d,0x10,0x67,0x0f,
          0x2a,0x20,0x53,0xfa,0x2c,0x39,0xcc,0xc6,0x4e,0xc7,0xfd,0x77,0x92,0xac,0x03,0x7a },
        { 0x26,0xe8,0x95,0x8f,0xc2,0xb2,0x27,0xb0,0x45,0xc3,0xf4,0x89,0xf2,0xef,0x98,0xf0,
          0xd5,0xdf,0xac,0x05,0xd3,0xc6,0x33,0x39,0xb1,0x38,0x02,0x88,0x6d,0x53,0xfc,0x85 },
        { 0xc7,0x17,0x6a,0x70,0x3d,0x4d,0xd8,0x4f,0xba,0x3c,0x0b,0x76,0x0d,0x10,0x67,0x0f,
          0x2a,0x20,0x53,0xfa,0x2c,0x39,0xcc,0xc6,0x4e,0xc7,0xfd,0x77,0x92,0xac,0x03,0xfa },
    };
    bool weak = false;
    for (std::size_t i = 0; i < 14u; ++i) {
        if (ct_equal(pubkey, kSmallOrder[i], 32u)) {
            weak = true;
        }
    }
    return weak;
}

inline Status ed25519_verify_checked(const std::uint8_t pubkey[32],
                                     const std::uint8_t sig[64],
                                     const_byte_span    msg) noexcept {
    if (is_small_order_ed25519_pubkey(pubkey)) {
        return Status::InvalidSignature;
    }
    const detail::CryptoBackend* be = detail::current_backend();
    if (be == nullptr || be->ed25519_verify == nullptr) {
        return Status::BackendNotAvailable;
    }
    return be->ed25519_verify(pubkey, sig, msg.data, msg.size)
        ? Status::Ok
        : Status::InvalidSignature;
}

inline Status random_bytes(byte_span out) noexcept {
    const detail::CryptoBackend* be = detail::current_backend();
    if (be == nullptr || be->random_secure == nullptr) {
        if (out.data != nullptr && out.size > 0u) {
            secure_zero(out.data, out.size);
        }
        return Status::BackendNotAvailable;
    }
    if (out.size == 0u) return Status::Ok;
    if (out.data == nullptr) return Status::InvalidArgument;
    if (!be->random_secure(out.data, out.size)) {
        secure_zero(out.data, out.size);
        return Status::BackendNotAvailable;
    }
    return Status::Ok;
}

inline Status derive_node_id(const std::uint8_t ed_pub[32], std::uint8_t out[8]) noexcept {
    static constexpr std::uint8_t kDomain[17] = {
        'k','e','s','t','r','e','l','-','v','1','-','n','o','d','e','i','d'
    };
    const const_byte_span parts[2] = {
        const_byte_span{ kDomain, sizeof kDomain },
        const_byte_span{ ed_pub, 32 },
    };
    std::uint8_t digest[32];
    blake2s_256_parts(parts, 2, digest);
    bool all_zero = true;
    bool all_ff   = true;
    for (std::size_t i = 0; i < 8; ++i) {
        if (digest[i] != 0x00u) all_zero = false;
        if (digest[i] != 0xFFu) all_ff   = false;
    }
    if (all_zero || all_ff) {
        std::memset(out, 0, 8);
        return Status::DegenerateNodeId;
    }
    std::memcpy(out, digest, 8);
    return Status::Ok;
}

inline void derive_group_tag(const std::uint8_t group_id[32], std::uint8_t out[4]) noexcept {
    static constexpr std::uint8_t kDomain[20] = {
        'k','e','s','t','r','e','l','-','v','1','-','g','r','o','u','p','-','t','a','g'
    };
    const const_byte_span parts[2] = {
        const_byte_span{ kDomain, sizeof kDomain },
        const_byte_span{ group_id, 32 },
    };
    std::uint8_t digest[32];
    blake2s_256_parts(parts, 2, digest);
    std::memcpy(out, digest, 4);
}

inline Status x25519_public_checked(const std::uint8_t priv[32], std::uint8_t pub[32]) noexcept {
    const detail::CryptoBackend* be = detail::current_backend();
    if (be == nullptr || be->x25519_public == nullptr) {
        std::memset(pub, 0, 32);
        return Status::BackendNotAvailable;
    }
    if (!be->x25519_public(priv, pub)) {
        std::memset(pub, 0, 32);
        return Status::BackendNotAvailable;
    }
    if (is_low_order_x25519(pub)) {
        std::memset(pub, 0, 32);
        return Status::WeakX25519Key;
    }
    return Status::Ok;
}

inline Status x25519_dh_checked(const std::uint8_t priv[32],
                                const std::uint8_t peer_pub[32],
                                std::uint8_t       shared[32]) noexcept {
    if (is_low_order_x25519(peer_pub)) {
        std::memset(shared, 0, 32);
        return Status::WeakX25519Key;
    }
    const detail::CryptoBackend* be = detail::current_backend();
    if (be == nullptr || be->x25519_dh == nullptr) {
        std::memset(shared, 0, 32);
        return Status::BackendNotAvailable;
    }
    if (!be->x25519_dh(priv, peer_pub, shared)) {
        secure_zero(shared, 32);
        return Status::BackendNotAvailable;
    }
    if (ct_is_zero(shared, 32)) {
        secure_zero(shared, 32);
        return Status::AllZeroSharedSecret;
    }
    return Status::Ok;
}

inline Status aead_encrypt_detached(const std::uint8_t  key[32],
                                    const std::uint8_t  nonce[12],
                                    const_byte_span     aad,
                                    const_byte_span     pt,
                                    byte_span           ct_and_tag_out,
                                    std::size_t*        written) noexcept {
    if (written != nullptr) *written = 0;
    const std::size_t need = pt.size + 16u;
    if (ct_and_tag_out.data == nullptr || ct_and_tag_out.size < need) {
        return Status::FrameTooLarge;
    }
    const detail::CryptoBackend* be = detail::current_backend();
    if (be == nullptr || be->aead_encrypt == nullptr) {
        return Status::BackendNotAvailable;
    }
    if (!be->aead_encrypt(key, nonce, aad.data, aad.size, pt.data, pt.size,
                          ct_and_tag_out.data, ct_and_tag_out.data + pt.size)) {
        secure_zero(ct_and_tag_out.data, need);
        return Status::BackendNotAvailable;
    }
    if (written != nullptr) *written = need;
    return Status::Ok;
}

inline Status aead_decrypt_detached(const std::uint8_t key[32],
                                    const std::uint8_t nonce[12],
                                    const_byte_span    aad,
                                    const_byte_span    ct_and_tag,
                                    byte_span          pt_out,
                                    std::size_t*       written) noexcept {
    if (written != nullptr) *written = 0;
    if (ct_and_tag.data == nullptr || ct_and_tag.size < 16u) {
        return Status::TruncatedFrame;
    }
    const std::size_t pt_len = ct_and_tag.size - 16u;
    if (pt_len > 0u && (pt_out.data == nullptr || pt_out.size < pt_len)) {
        return Status::FrameTooLarge;
    }
    const detail::CryptoBackend* be = detail::current_backend();
    if (be == nullptr || be->aead_decrypt == nullptr) {
        return Status::BackendNotAvailable;
    }
    if (!be->aead_decrypt(key, nonce, aad.data, aad.size,
                          ct_and_tag.data, pt_len, ct_and_tag.data + pt_len,
                          pt_out.data)) {
        if (pt_out.data != nullptr && pt_len > 0u) {
            secure_zero(pt_out.data, pt_len);
        }
        return Status::AuthFailed;
    }
    if (written != nullptr) *written = pt_len;
    return Status::Ok;
}

struct NodeIdentity {
    std::uint8_t ed_priv[32] = {};
    std::uint8_t ed_pub[32]  = {};
    std::uint8_t x_priv[32]  = {};
    std::uint8_t x_pub[32]   = {};
    std::uint8_t node_id[8]  = {};

    NodeIdentity() noexcept = default;
    ~NodeIdentity() noexcept {
        secure_zero(ed_priv, sizeof ed_priv);
        secure_zero(x_priv, sizeof x_priv);
    }

    static Status from_seeds(const std::uint8_t ed_seed[32],
                             const std::uint8_t x_seed[32],
                             NodeIdentity&      out) noexcept {
        if (ct_equal(ed_seed, x_seed, 32)) {
            return Status::KeyReuseForbidden;
        }
        const detail::CryptoBackend* be = detail::current_backend();
        if (be == nullptr || be->ed25519_pubkey_from_seed == nullptr) {
            return Status::BackendNotAvailable;
        }
        NodeIdentity tmp{};
        std::memcpy(tmp.ed_priv, ed_seed, 32);
        std::memcpy(tmp.x_priv,  x_seed,  32);
        if (!be->ed25519_pubkey_from_seed(tmp.ed_priv, tmp.ed_pub)) {
            return Status::BackendNotAvailable;
        }
        Status st = x25519_public_checked(tmp.x_priv, tmp.x_pub);
        if (st != Status::Ok) return st;
        st = derive_node_id(tmp.ed_pub, tmp.node_id);
        if (st != Status::Ok) return st;
        std::memcpy(out.ed_priv, tmp.ed_priv, 32);
        std::memcpy(out.ed_pub,  tmp.ed_pub,  32);
        std::memcpy(out.x_priv,  tmp.x_priv,  32);
        std::memcpy(out.x_pub,   tmp.x_pub,   32);
        std::memcpy(out.node_id, tmp.node_id, 8);
        return Status::Ok;
    }

    Status sign(const_byte_span msg, std::uint8_t sig_out[64]) const noexcept {
        const detail::CryptoBackend* be = detail::current_backend();
        if (be == nullptr || be->ed25519_sign == nullptr) {
            std::memset(sig_out, 0, 64);
            return Status::BackendNotAvailable;
        }
        if (!be->ed25519_sign(ed_priv, msg.data, msg.size, sig_out)) {
            std::memset(sig_out, 0, 64);
            return Status::BackendNotAvailable;
        }
        return Status::Ok;
    }
};

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_CRYPTO_BACKEND_H
