// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_chan_enc.h
//
// §11.1 "Channel-encrypted block" (CHAN-ENC) and §12 channel-key
// management.  Used by GRP_TXT and GRP_DATA.
//
// Wire envelope (§11.1):
//
//   channel_hash (1) | mac (2) | ciphertext (multiple of 16)
//
// The 32-byte channel "secret" is the PSK with 16-byte PSKs zero-
// padded to 32 (§12.1).  AES key = secret[0..16]; MAC key = full
// secret[0..32] (§12.3).  This is exactly the §3 composite under the
// hood.  The 1-byte channel_hash is the first byte of SHA-256 over
// the *original* PSK bytes (§12.2 -- not the zero-padded form).

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_CHAN_ENC_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_CHAN_ENC_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/composite.h"
#include "meshy/meshcore/detail/crypto_backend.h"
#include "meshy/meshcore/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

inline constexpr std::size_t kChanEncChannelHashSize = 1;
inline constexpr std::size_t kChanEncMacSize         = 2;
inline constexpr std::size_t kChanEncHeaderSize      =
    kChanEncChannelHashSize + kChanEncMacSize;     // 3

// Largest ciphertext, and therefore plaintext, a CHAN-ENC payload can
// carry: the 184-byte payload field (§6.6) minus the 3-byte header,
// rounded down to whole AES blocks.  176.
inline constexpr std::size_t kChanEncMaxCiphertext =
    ((kMaxPacketPayload - kChanEncHeaderSize) / 16u) * 16u;

// Channel "secret" is always 32 bytes in storage; for 16-byte PSKs
// the trailing 16 bytes are zero (§12.1).
inline constexpr std::size_t kChannelSecretSize = 32;

// View into a wire-form CHAN-ENC payload.  `ciphertext` points into
// the input buffer.
struct ChanEncEnvelope {
    std::uint8_t   channel_hash = 0;
    std::uint8_t   mac[2]       = {};
    const_byte_span ciphertext;
};

// Decode the envelope.  Returns Status::MalformedFrame if the payload is
// shorter than the 3-byte header or the ciphertext length isn't a
// multiple of 16.  `out` is fully reinitialised on entry.
inline Status decode_chan_enc_envelope(const_byte_span payload,
                                       ChanEncEnvelope& out) noexcept {
    out = ChanEncEnvelope{};
    if (payload.size < kChanEncHeaderSize) return Status::MalformedFrame;
    const std::size_t ct_len = payload.size - kChanEncHeaderSize;
    if ((ct_len & 15u) != 0u) return Status::MalformedFrame;
    out.channel_hash = payload.data[0];
    out.mac[0]       = payload.data[1];
    out.mac[1]       = payload.data[2];
    out.ciphertext = const_byte_span{ payload.data + kChanEncHeaderSize, ct_len };
    return Status::Ok;
}

// Encode the envelope into `out`.  Returns Status::InvalidArgument if
// `env.ciphertext.size` is not a multiple of 16 (decode would refuse it),
// Status::PayloadTooLong if the payload would exceed 184 bytes, and
// Status::BufferTooSmall if `out` cannot hold it.
inline Status encode_chan_enc_envelope(const ChanEncEnvelope& env,
                                       byte_span    out,
                                       std::size_t* out_len = nullptr) noexcept {
    if ((env.ciphertext.size & 15u) != 0u) return Status::InvalidArgument;
    if (env.ciphertext.size > kChanEncMaxCiphertext) return Status::PayloadTooLong;
    if (env.ciphertext.size > 0 && env.ciphertext.data == nullptr) return Status::InvalidArgument;
    const std::size_t need = kChanEncHeaderSize + env.ciphertext.size;
    if (out.size < need) return Status::BufferTooSmall;
    out.data[0] = env.channel_hash;
    out.data[1] = env.mac[0];
    out.data[2] = env.mac[1];
    if (env.ciphertext.size > 0) {
        std::memcpy(out.data + kChanEncHeaderSize,
                    env.ciphertext.data, env.ciphertext.size);
    }
    if (out_len) *out_len = need;
    return Status::Ok;
}

// §12.2: derive the 1-byte channel hash from the PSK.  Hash the
// original PSK bytes -- 16 or 32 -- not the zero-padded 32-byte
// storage representation.  The rest of the digest is wiped.
//
// Returns Status::BackendNotAvailable, with `out_hash` set to 0, if the
// crypto backend could not hash.  0 is also a hash a real channel can
// have, so look at the status, not the byte.  (Up to 0.9.0 this function
// returned the byte and had no way to report a failure.)
[[nodiscard]] inline Status channel_hash_from_psk(const_byte_span psk,
                                                  std::uint8_t&   out_hash) noexcept {
    out_hash = 0;
    std::uint8_t digest[32];
    if (!detail::current_backend()->sha256(psk.data, psk.size, digest)) {
        secure_zero(digest, sizeof digest);
        return Status::BackendNotAvailable;
    }
    out_hash = digest[0];
    secure_zero(digest, sizeof digest);
    return Status::Ok;
}

// §12.1 helper: derive the 32-byte "secret" from a 16- or 32-byte PSK.
// 16-byte PSK -> psk[0..16] || zero[16..32].  32-byte PSK -> as-is.
// Returns Status::MalformedFrame for any other length.
inline Status channel_secret_from_psk(const_byte_span psk,
                                      std::uint8_t    secret[32]) noexcept {
    if (psk.size == 16) {
        std::memcpy(secret, psk.data, 16);
        std::memset(secret + 16, 0, 16);
        return Status::Ok;
    }
    if (psk.size == 32) {
        std::memcpy(secret, psk.data, 32);
        return Status::Ok;
    }
    return Status::MalformedFrame;
}

// One-shot encrypt: take the channel `secret` (32 bytes) and a
// plaintext, produce the CHAN-ENC wire payload bytes.  Caller passes
// `channel_hash` explicitly; conventionally that's the cached
// SHA-256(PSK)[0] value.
//
// Returns Status::PayloadTooLong if the payload would exceed 184 bytes
// (a plaintext over 176 bytes), Status::BufferTooSmall if `out_wire`
// cannot hold it.
inline Status chan_enc_encrypt(const std::uint8_t channel_secret[32],
                               std::uint8_t       channel_hash,
                               const_byte_span    plaintext,
                               byte_span          out_wire,
                               std::size_t*       out_len = nullptr) noexcept {
    // Bound the caller's length on its own before any arithmetic on it.
    if (plaintext.size > kChanEncMaxCiphertext) return Status::PayloadTooLong;
    const std::size_t ct_len = composite_ciphertext_size(plaintext.size);
    const std::size_t need   = kChanEncHeaderSize + ct_len;
    if (out_wire.size < need) return Status::BufferTooSmall;

    std::uint8_t mac[2] = {};
    std::size_t  written = 0;
    const Status s = composite_encrypt(
        channel_secret,
        plaintext,
        byte_span{ out_wire.data + kChanEncHeaderSize, ct_len },
        mac,
        &written);
    if (s != Status::Ok) return s;

    out_wire.data[0] = channel_hash;
    out_wire.data[1] = mac[0];
    out_wire.data[2] = mac[1];
    if (out_len) *out_len = need;
    return Status::Ok;
}

// One-shot decrypt: verify+decrypt the CHAN-ENC payload using the
// supplied `channel_secret`.  Caller does the iteration over
// candidate channels with matching channel_hash (§12.2 collision
// rule); this entry point handles a single secret.  Returns
// Status::MacMismatch on tag failure.
inline Status chan_enc_decrypt(const std::uint8_t channel_secret[32],
                               const_byte_span    wire_payload,
                               byte_span          out_padded_plaintext,
                               std::size_t*       out_pt_len = nullptr) noexcept {
    ChanEncEnvelope env;
    Status s = decode_chan_enc_envelope(wire_payload, env);
    if (s != Status::Ok) return s;

    return composite_decrypt(
        channel_secret,
        env.ciphertext,
        env.mac,
        out_padded_plaintext,
        out_pt_len);
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_CHAN_ENC_H
