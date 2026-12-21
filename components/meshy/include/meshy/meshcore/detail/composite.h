// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/composite.h
//
// §3 encrypt-then-MAC composite helper.  Used by PAIR-ENC, CHAN-ENC,
// and ANON-ENC to scramble the inner payload before it goes on the
// wire.  The composition:
//
//   secret_32  : 32 bytes (the shared key material)
//   aes_key    = secret_32[ : 16]
//   mac_key    = secret_32           (full 32 bytes)
//   ct         = AES-128-ECB(aes_key, plaintext)   block-by-block,
//                final partial block zero-padded to 16 bytes,
//                NO extra block when plaintext is already aligned
//   mac        = HMAC-SHA-256(mac_key, ct)[ : 2]
//
// On the wire the composite is `ct || mac`.  Channel PSKs that are
// only 16 bytes are zero-padded to 32 by the caller before invoking
// composite_*; the protocol's HMAC-key derivation rule for short
// PSKs lives in the Channel object, not here.
//
// Allocation-free.  Caller owns every buffer.  No exceptions.

#ifndef MESHY_MESHCORE_DETAIL_COMPOSITE_H
#define MESHY_MESHCORE_DETAIL_COMPOSITE_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/crypto_backend.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

// Number of ciphertext bytes produced for a plaintext of `pt_len`
// bytes under the §3 composite.  Equal to plaintext-zero-padded-up-
// to-16; in particular, returns 0 for an empty plaintext (the empty
// MAC vector still produces a 2-byte tag) and never adds an extra
// block for an already-aligned plaintext.
constexpr std::size_t composite_ciphertext_size(std::size_t pt_len) noexcept {
    return ((pt_len + 15u) / 16u) * 16u;
}

namespace detail {

// Constant-time byte-range equality.  Returns true if `n` bytes match.
// Used for MAC verification; even at n=2 it's the right reflex.
inline bool constant_time_eq(const std::uint8_t* a,
                             const std::uint8_t* b,
                             std::size_t         n) noexcept {
    std::uint8_t diff = 0;
    for (std::size_t i = 0; i < n; ++i) {
        diff = static_cast<std::uint8_t>(diff |
            static_cast<std::uint8_t>(a[i] ^ b[i]));
    }
    return diff == 0;
}

// What a failed key agreement means.  x25519_ecdh_from_ed25519 returns
// false both for a peer key it will not use and for a backend that
// cannot do the arithmetic at all (the NULL backend, a PSA layer that
// did not initialise), and its result has one bit for the two.  A
// backend that cannot hash cannot agree on a key either, so hashing
// nothing tells them apart: the caller reports KeyRejected only when the
// backend is alive, and BackendNotAvailable otherwise.
inline Status ecdh_failure_status(const CryptoBackend* be) noexcept {
    static constexpr std::uint8_t kNothing[1] = { 0 };
    std::uint8_t digest[32];
    return be->sha256(kNothing, 0, digest) ? Status::KeyRejected
                                           : Status::BackendNotAvailable;
}

// Block-by-block ECB encrypt/decrypt with the §3 padding rule.
// Helper used by both composite_encrypt and composite_decrypt to
// keep the loop in one place.
//
// Returns false as soon as the backend fails a block.  Blocks already
// written stay in `out`; the caller wipes the whole of it.
[[nodiscard]] inline bool ecb_blocks(const CryptoBackend* be,
                                     const std::uint8_t   key[16],
                                     const_byte_span      in,
                                     byte_span            out,
                                     bool                 encrypt) noexcept {
    std::size_t off = 0;
    while (off + 16 <= in.size) {
        const bool ok = encrypt
            ? be->aes128_ecb_encrypt(key, in.data + off, out.data + off)
            : be->aes128_ecb_decrypt(key, in.data + off, out.data + off);
        if (!ok) return false;
        off += 16;
    }
    // Tail: encrypt path may have a partial block that gets zero-padded
    // up to 16 bytes; decrypt path never has a partial block (the
    // composite ciphertext is always a multiple of 16).
    const std::size_t rem = in.size - off;
    if (rem > 0) {
        std::uint8_t padded[16] = {};
        std::memcpy(padded, in.data + off, rem);
        // The decrypt arm should never run; the caller's size check
        // guards it.
        const bool ok = encrypt
            ? be->aes128_ecb_encrypt(key, padded, out.data + off)
            : be->aes128_ecb_decrypt(key, padded, out.data + off);
        // The tail block held the last plaintext bytes.
        secure_zero(padded, sizeof padded);
        if (!ok) return false;
    }
    return true;
}

}  // namespace detail

// Encrypt-then-MAC composite (§3).
//
// Inputs:
//   secret_32     -- 32-byte shared key material.
//   plaintext     -- variable-length plaintext.
//
// Outputs (caller-owned):
//   out_ciphertext  -- must have capacity >= composite_ciphertext_size(plaintext.size).
//                      On success its first `*out_ct_len` bytes hold the ciphertext.
//   out_mac[2]      -- 2-byte truncated HMAC tag.
//   out_ct_len      -- optional: receives the actual ciphertext length.
//
// Returns Status::BufferTooSmall if `out_ciphertext` is too short;
// Status::InvalidArgument for a plaintext so long its padded size would
// not fit in a size_t; Status::BackendNotAvailable if the crypto backend
// could not encrypt or authenticate (the NULL backend, or a failure
// inside the crypto library); Status::Ok on success.  Never aborts.
//
// On BackendNotAvailable the ciphertext area and `out_mac` are zeroed:
// nothing partly encrypted, and no ciphertext without its tag, is left
// for a caller to send.
inline Status composite_encrypt(const std::uint8_t  secret_32[32],
                                const_byte_span     plaintext,
                                byte_span           out_ciphertext,
                                std::uint8_t        out_mac[2],
                                std::size_t*        out_ct_len = nullptr) noexcept {
    // composite_ciphertext_size(n) wraps for n within 15 of SIZE_MAX.
    if (plaintext.size > static_cast<std::size_t>(-1) - 15u) return Status::InvalidArgument;
    const std::size_t need = composite_ciphertext_size(plaintext.size);
    if (out_ciphertext.size < need) return Status::BufferTooSmall;

    const auto* be = detail::current_backend();
    if (!be) return Status::BackendNotAvailable;

    // aes_key is the first 16 bytes of secret_32.  mac_key is the full
    // 32 bytes.  The HMAC is computed over the ciphertext only -- no AAD.
    std::uint8_t full_mac[32];
    const bool ok =
        detail::ecb_blocks(be, secret_32,
                           plaintext,
                           byte_span{ out_ciphertext.data, need },
                           /*encrypt=*/true) &&
        be->hmac_sha256(secret_32, 32, out_ciphertext.data, need, full_mac);
    if (!ok) {
        secure_zero(full_mac, sizeof full_mac);
        secure_zero(out_ciphertext.data, need);
        out_mac[0] = 0;
        out_mac[1] = 0;
        return Status::BackendNotAvailable;
    }
    out_mac[0] = full_mac[0];
    out_mac[1] = full_mac[1];
    secure_zero(full_mac, sizeof full_mac);

    if (out_ct_len) *out_ct_len = need;
    return Status::Ok;
}

// Encrypt-then-MAC inverse.  Verifies the MAC first, then decrypts.
//
// Inputs:
//   secret_32     -- 32-byte shared key material (same as encrypt side).
//   ciphertext    -- size must be a multiple of 16; otherwise
//                    Status::MalformedFrame.
//   mac[2]        -- 2-byte tag from the wire.
//
// Output (caller-owned):
//   out_padded_plaintext -- must have capacity >= ciphertext.size.
//                            On success holds the zero-padded plaintext;
//                            the caller recovers the original plaintext
//                            length from the payload's framing (the
//                            §3 composite itself does not carry the
//                            unpadded length).
//
// Returns Status::MacMismatch on tag verification failure, and
// Status::BackendNotAvailable if the crypto backend could not compute the
// tag or decrypt.  A backend failure is never reported as MacMismatch (the
// frame may be genuine) and never as Ok: the output area is zeroed.
inline Status composite_decrypt(const std::uint8_t  secret_32[32],
                                const_byte_span     ciphertext,
                                const std::uint8_t  mac[2],
                                byte_span           out_padded_plaintext,
                                std::size_t*        out_pt_len = nullptr) noexcept {
    if ((ciphertext.size & 15u) != 0u) return Status::MalformedFrame;
    if (out_padded_plaintext.size < ciphertext.size) return Status::BufferTooSmall;

    const auto* be = detail::current_backend();
    if (!be) return Status::BackendNotAvailable;

    // Verify MAC before doing any decryption work.  Constant-time
    // compare so a per-byte timing oracle cannot be built up.
    std::uint8_t full_mac[32];
    if (!be->hmac_sha256(secret_32, 32, ciphertext.data, ciphertext.size, full_mac)) {
        secure_zero(full_mac, sizeof full_mac);
        return Status::BackendNotAvailable;
    }
    const bool mac_ok = detail::constant_time_eq(full_mac, mac, 2);
    secure_zero(full_mac, sizeof full_mac);
    if (!mac_ok) return Status::MacMismatch;

    if (!detail::ecb_blocks(be, secret_32,
                            ciphertext,
                            byte_span{ out_padded_plaintext.data, ciphertext.size },
                            /*encrypt=*/false)) {
        // Some blocks may have been decrypted before the failure.
        secure_zero(out_padded_plaintext.data, ciphertext.size);
        return Status::BackendNotAvailable;
    }

    if (out_pt_len) *out_pt_len = ciphertext.size;
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_COMPOSITE_H
