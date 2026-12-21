// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_txt_msg.h
//
// §11.5 TXT_MSG plaintext codec and §11.5.1 / §14 ACK-CRC formulas.
//
// On wire (after PAIR-ENC decryption), TXT_MSG plaintext is:
//
//   timestamp (4 LE)
//   flags     (1)        attempt(2 low bits) | txt_type(6 high bits)
//   body      (rest)     UTF-8, NULL-terminated; for SIGNED_PLAIN
//                        the first 4 bytes of body are sender's
//                        pubkey[0..4] prefix.
//
// Attempt encoding (§11.5, R2.5a): an attempt of 0..3 travels in the
// flags byte's two low bits.  An attempt of 4..255 travels in the
// "extended" form: the flags byte's attempt bits are zero, and one
// byte holding the attempt follows the body's NULL terminator.  The
// encoder picks the form from the attempt value alone.
//
// The §14 ACK CRC depends on txt_type:
//
//   PLAIN / CLI_DATA:  SHA-256(ts || flags || body_no_null || sender_pk)[0..4]
//   SIGNED_PLAIN:      SHA-256(ts || flags || sender_prefix || body_no_null || receiver_pk)[0..4]
//
// `flags` there is the flags byte exactly as it went on the air.  For an
// extended-attempt message that byte carries attempt bits 0, not the
// attempt number, which is why the CRC of every attempt >= 4 of a
// message equals the CRC of attempt 0 (R2.5b).

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_TXT_MSG_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_TXT_MSG_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/crypto_backend.h"
#include "meshy/meshcore/detail/endian.h"
#include "meshy/meshcore/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

// txt_type values (low 6 bits of flags occupy bits 2..7; the values
// here are the *unshifted* type numbers).  Only 0..2 are defined.
enum class TxtType : std::uint8_t {
    Plain        = 0,
    CliData      = 1,
    SignedPlain  = 2,
};

inline constexpr std::uint8_t kTxtFlagsAttemptMask = 0x03u;   // bits 0..1
inline constexpr std::uint8_t kTxtFlagsTypeShift   = 2;

// txt_type is a 6-bit field (§11.5 flags decomposition).
inline constexpr std::uint8_t kTxtTypeMax = 0x3Fu;

// Largest attempt number that fits the flags byte's two attempt bits;
// anything above travels in the extended form (R2.5a).
inline constexpr std::uint8_t kTxtInlineAttemptMax = 3u;

inline constexpr std::size_t kTxtMsgPlaintextHeaderSize = 5;  // ts(4) + flags(1)
inline constexpr std::size_t kTxtSignedPrefixSize       = 4;  // sender pubkey[0..4]

// Largest TXT_MSG / GRP_TXT plaintext that still fits on the air.  The
// §3 ciphertext is the plaintext rounded up to 16 bytes, and it must fit
// the 184-byte payload field (§6.6) after the envelope header: 184 - 4
// for PAIR-ENC (TXT_MSG) and 184 - 3 for CHAN-ENC (GRP_TXT, §11.8).  Both
// round down to 176.
inline constexpr std::size_t kTxtMsgMaxPlaintext =
    ((kMaxPacketPayload - 4u) / 16u) * 16u;
static_assert(kTxtMsgMaxPlaintext == ((kMaxPacketPayload - 3u) / 16u) * 16u,
              "PAIR-ENC and CHAN-ENC must share the TXT plaintext limit");

// Low-level flags packer: (txt_type << 2) | (attempt_low & 3).  It does
// not validate txt_type (a value above 63 loses its high bits) and it
// does not apply the extended-attempt rule; to get the byte the encoder
// will actually write, use txt_wire_flags below.
inline std::uint8_t pack_txt_flags(std::uint8_t txt_type,
                                   std::uint8_t attempt_low) noexcept {
    return static_cast<std::uint8_t>(
        (static_cast<std::uint8_t>(txt_type) << kTxtFlagsTypeShift) |
        (attempt_low & kTxtFlagsAttemptMask));
}
inline std::uint8_t txt_flags_type   (std::uint8_t flags) noexcept {
    return static_cast<std::uint8_t>(flags >> kTxtFlagsTypeShift);
}
inline std::uint8_t txt_flags_attempt(std::uint8_t flags) noexcept {
    return static_cast<std::uint8_t>(flags & kTxtFlagsAttemptMask);
}

// The flags byte encode_txt_msg_plaintext writes for (txt_type, attempt):
// txt_type in bits 2..7, and the attempt in bits 0..1 when it is 0..3,
// or zero bits when it is 4..255 (extended form, R2.5a).  A sender
// computes the §14 ACK CRC of a message it is about to send from this
// byte.  `txt_type` must be 0..63 (the encoder refuses anything else);
// this helper masks it to 6 bits so it stays constexpr.
constexpr std::uint8_t txt_wire_flags(std::uint8_t txt_type,
                                      std::uint8_t attempt) noexcept {
    return static_cast<std::uint8_t>(
        ((static_cast<unsigned>(txt_type) & kTxtTypeMax) << kTxtFlagsTypeShift) |
        (attempt <= kTxtInlineAttemptMax ? static_cast<unsigned>(attempt) : 0u));
}

// Plaintext fields.
//
// Encoder inputs: timestamp, txt_type (0..63), attempt (0..255),
// sender_prefix (SIGNED_PLAIN only) and body.  `flags` and
// `extended_attempt` are decode-only outputs and the encoder ignores
// them: the wire form of the attempt follows from `attempt` alone.
//
// Decoder outputs: every field.  `flags` is the raw flags byte exactly
// as received; the §14 ACK CRC covers it verbatim, and for an extended
// message it cannot be rebuilt from the decoded attempt.  `body`
// excludes the NULL terminator and, for SIGNED_PLAIN, the 4-byte
// sender prefix (surfaced in `sender_prefix`).
struct TxtMsgPlaintext {
    std::uint32_t   timestamp     = 0;
    std::uint8_t    txt_type      = 0;
    std::uint8_t    attempt       = 0;
    std::uint8_t    flags         = 0;       // decode-only: raw flags byte
    bool            extended_attempt = false; // decode-only
    std::uint8_t    sender_prefix[4] = {};   // SIGNED_PLAIN only
    const_byte_span body;                    // UTF-8, no NULL, no prefix
};

// Decode a TXT_MSG plaintext (the zero-padded output of
// composite_decrypt).  The caller passes the *padded* plaintext
// because the §3 composite doesn't carry the original length; we
// recover the body length by walking to the NULL terminator inside.
//
// Attempt: the inline attempt comes from the flags byte.  When those
// bits are zero and the byte right after the NULL is non-zero, that
// byte is reported as the attempt and `extended_attempt` is set.  This
// recovery is best-effort and receivers do not need it: "Don't try to
// recover the actual high attempt number; nothing on the receive side
// needs it" (R2.5b).  Note that ANY non-zero byte after the NULL is read
// as an attempt, whether or not the sender meant one.  Messages are
// identified by (timestamp, sender, text) and acknowledged through the
// raw `flags` byte, neither of which depends on this field.
//
// `out` is fully reinitialised on entry, so a reused struct carries no
// stale fields on any return path.
//
// Returns Status::MalformedFrame on bad framing (plaintext shorter
// than the 5-byte header, or than 9 bytes for SIGNED_PLAIN, or no NULL
// terminator after the body).
inline Status decode_txt_msg_plaintext(const_byte_span padded_pt,
                                       TxtMsgPlaintext& out) noexcept {
    out = TxtMsgPlaintext{};
    if (padded_pt.size < kTxtMsgPlaintextHeaderSize) return Status::MalformedFrame;

    const std::uint8_t flags = padded_pt.data[4];
    std::size_t body_off = kTxtMsgPlaintextHeaderSize;
    const bool is_signed =
        txt_flags_type(flags) == static_cast<std::uint8_t>(TxtType::SignedPlain);
    if (is_signed && padded_pt.size < body_off + kTxtSignedPrefixSize) {
        return Status::MalformedFrame;
    }

    // Find the NULL terminator inside the padded plaintext.  Anything
    // past the NULL is either zero-pad bytes from §3 or the extended-
    // attempt byte.
    std::size_t null_pos = body_off + (is_signed ? kTxtSignedPrefixSize : 0u);
    while (null_pos < padded_pt.size && padded_pt.data[null_pos] != 0u) ++null_pos;
    if (null_pos >= padded_pt.size) return Status::MalformedFrame;

    out.timestamp = load_le_u32(padded_pt.data);
    out.flags     = flags;
    out.txt_type  = txt_flags_type(flags);
    if (is_signed) {
        std::memcpy(out.sender_prefix, padded_pt.data + body_off, kTxtSignedPrefixSize);
        body_off += kTxtSignedPrefixSize;
    }
    out.body = const_byte_span{ padded_pt.data + body_off, null_pos - body_off };

    const std::uint8_t inline_attempt = txt_flags_attempt(flags);
    if (inline_attempt == 0u &&
        null_pos + 1u < padded_pt.size &&
        padded_pt.data[null_pos + 1u] != 0u) {
        out.attempt          = padded_pt.data[null_pos + 1u];
        out.extended_attempt = true;
    } else {
        out.attempt          = inline_attempt;
        out.extended_attempt = false;
    }
    return Status::Ok;
}

// Encode a TXT_MSG plaintext (NOT yet encrypted).  Writes:
//
//   ts(4) || txt_wire_flags(txt_type, attempt) || [sender_prefix(4) for SIGNED]
//   || body(N) || \0 [|| attempt(1) when attempt >= 4]
//
// and returns the unpadded plaintext length in `out_len`.  The caller
// then composite-encrypts that length, which round-up-pads to 16.
//
// Returns:
//   Status::InvalidArgument  txt_type > 63 (it would not fit its 6-bit
//                            field), or `body` contains a 0x00 byte (the
//                            receiver's strlen walk would stop there and
//                            read the rest as an attempt or as padding);
//   Status::PayloadTooLong   the plaintext would exceed kTxtMsgMaxPlaintext
//                            (176) bytes, so its ciphertext could not fit
//                            the payload field;
//   Status::BufferTooSmall   `out` cannot hold it.
inline Status encode_txt_msg_plaintext(const TxtMsgPlaintext& pt,
                                       byte_span    out,
                                       std::size_t* out_len = nullptr) noexcept {
    if (pt.txt_type > kTxtTypeMax) return Status::InvalidArgument;
    // Bound the caller's length on its own before it enters any sum.
    if (pt.body.size > kTxtMsgMaxPlaintext) return Status::PayloadTooLong;
    if (pt.body.size > 0) {
        if (pt.body.data == nullptr) return Status::InvalidArgument;
        if (std::memchr(pt.body.data, 0, pt.body.size) != nullptr) {
            return Status::InvalidArgument;
        }
    }

    const bool is_signed = pt.txt_type == static_cast<std::uint8_t>(TxtType::SignedPlain);
    const bool extended  = pt.attempt > kTxtInlineAttemptMax;
    const std::size_t need =
        kTxtMsgPlaintextHeaderSize +
        (is_signed ? kTxtSignedPrefixSize : 0u) +
        pt.body.size +
        1u +                        // NULL terminator
        (extended ? 1u : 0u);       // extended-attempt byte
    if (need > kTxtMsgMaxPlaintext) return Status::PayloadTooLong;
    if (out.size < need) return Status::BufferTooSmall;

    std::size_t off = 0;
    store_le_u32(out.data + off, pt.timestamp); off += 4;
    out.data[off++] = txt_wire_flags(pt.txt_type, pt.attempt);
    if (is_signed) {
        std::memcpy(out.data + off, pt.sender_prefix, kTxtSignedPrefixSize);
        off += kTxtSignedPrefixSize;
    }
    if (pt.body.size > 0) {
        std::memcpy(out.data + off, pt.body.data, pt.body.size);
        off += pt.body.size;
    }
    out.data[off++] = 0u;   // NULL terminator
    if (extended) {
        out.data[off++] = pt.attempt;
    }

    if (out_len) *out_len = off;
    return Status::Ok;
}

// ---------------------------------------------------------------------------
// §14 ACK CRC computation.
//
// All three helpers below return Status, write `out` only on success
// and zero it on failure, and wipe their stack copy of the plaintext
// before returning.  None of them can overrun its stack buffer: each
// buffer is sized to the largest input the helper accepts, and longer
// inputs are refused.
// ---------------------------------------------------------------------------

namespace detail {
inline void take_first_4(const std::uint8_t digest[32],
                         std::uint8_t       out[4]) noexcept {
    out[0] = digest[0];
    out[1] = digest[1];
    out[2] = digest[2];
    out[3] = digest[3];
}
}  // namespace detail

// PLAIN / CLI_DATA: SHA-256(ts || flags || body_no_null || sender_pk)[0..4].
//
// `flags` is the raw flags byte as sent (TxtMsgPlaintext::flags on the
// receive side, txt_wire_flags() on the send side).  `body` MUST
// exclude the NULL terminator (§11.5.1: "without the trailing null");
// for an extended-attempt message it is still just the text, and the
// post-NULL attempt byte is not part of the CRC input.
//
// Returns Status::PayloadTooLong if `body` is longer than the 184-byte
// payload field (no such message can exist on the air), or
// Status::InvalidArgument for a non-empty body with a null pointer.
// Status::BackendNotAvailable means the crypto backend could not hash;
// `out` is zero then, as on every failure, and is not a CRC.
inline Status compute_ack_crc_txt_plain(std::uint32_t      timestamp,
                                        std::uint8_t       flags,
                                        const_byte_span    body,
                                        const std::uint8_t sender_pk[32],
                                        std::uint8_t       out[4]) noexcept {
    std::memset(out, 0, 4);
    if (body.size > kMaxPacketPayload) return Status::PayloadTooLong;
    if (body.size > 0 && body.data == nullptr) return Status::InvalidArgument;

    std::uint8_t buf[4 + 1 + kMaxPacketPayload + 32];
    std::size_t  off = 0;
    store_le_u32(buf + off, timestamp); off += 4;
    buf[off++] = flags;
    if (body.size > 0) {
        std::memcpy(buf + off, body.data, body.size);
        off += body.size;
    }
    std::memcpy(buf + off, sender_pk, 32);
    off += 32;

    std::uint8_t digest[32];
    const bool hashed = detail::current_backend()->sha256(buf, off, digest);
    if (hashed) detail::take_first_4(digest, out);
    secure_zero(buf, sizeof buf);
    secure_zero(digest, sizeof digest);
    return hashed ? Status::Ok : Status::BackendNotAvailable;   // `out` stays zero on failure
}

// SIGNED_PLAIN: SHA-256(ts || flags || sender_prefix(4) || body_no_null || receiver_pk)[0..4].
//
// Note the asymmetry with PLAIN (§14): this one hashes the RECEIVER's
// public key.  Same `flags` and `body` conventions and the same return
// codes as compute_ack_crc_txt_plain.
inline Status compute_ack_crc_txt_signed(std::uint32_t      timestamp,
                                         std::uint8_t       flags,
                                         const std::uint8_t sender_prefix[4],
                                         const_byte_span    body,
                                         const std::uint8_t receiver_pk[32],
                                         std::uint8_t       out[4]) noexcept {
    std::memset(out, 0, 4);
    if (body.size > kMaxPacketPayload) return Status::PayloadTooLong;
    if (body.size > 0 && body.data == nullptr) return Status::InvalidArgument;

    std::uint8_t buf[4 + 1 + kTxtSignedPrefixSize + kMaxPacketPayload + 32];
    std::size_t  off = 0;
    store_le_u32(buf + off, timestamp); off += 4;
    buf[off++] = flags;
    std::memcpy(buf + off, sender_prefix, kTxtSignedPrefixSize);
    off += kTxtSignedPrefixSize;
    if (body.size > 0) {
        std::memcpy(buf + off, body.data, body.size);
        off += body.size;
    }
    std::memcpy(buf + off, receiver_pk, 32);
    off += 32;

    std::uint8_t digest[32];
    const bool hashed = detail::current_backend()->sha256(buf, off, digest);
    if (hashed) detail::take_first_4(digest, out);
    secure_zero(buf, sizeof buf);
    secure_zero(digest, sizeof digest);
    return hashed ? Status::Ok : Status::BackendNotAvailable;   // `out` stays zero on failure
}

// ---------------------------------------------------------------------------
// §14 KEEP_ALIVE ACK CRC.
//
// REQ sub-type 0x02 (KEEP_ALIVE) has a 9-byte inner plaintext:
//
//   timestamp  (4 LE)   sender wall-clock
//   req_type   (1)      = 0x02
//   sync_since (4 LE)   "keep contacts since this timestamp"
//
// Total inner plaintext: exactly 9 bytes.  PAIR-ENC encrypts this to
// one 16-byte AES block (with 7 bytes of zero padding).
//
// The expected ACK CRC is symmetric across sender/receiver:
//
//     ack_crc = SHA-256(plaintext_9 || sender_pubkey_32)[0..4]
//
// where `plaintext_9` is the inner REQ plaintext (NOT the ciphertext)
// and `sender_pubkey` is the originator's 32-byte Ed25519 long-term
// public key.  Both ends derive the same value: the receiver, having
// successfully decrypted under the shared secret it derived from the
// sender's pubkey, knows that pubkey and can recompute the CRC to
// ship back as the ACK payload.
//
// The protocol-level KEEP_ALIVE plaintext layout is the only REQ
// sub-type with a load-bearing ACK formula in the codec layer; the
// other sub-types (GET_STATUS, regions, owner-info, clock-and-status)
// are application-layer concerns that don't ride on a protocol-defined
// CRC.  See spec §14 / §11.3.
// ---------------------------------------------------------------------------

inline constexpr std::uint8_t kReqTypeKeepAlive = 0x02;
inline constexpr std::size_t  kKeepAliveReqPlaintextSize = 9;

struct KeepAliveReqPlaintext {
    std::uint32_t timestamp  = 0;   // sender wall-clock
    std::uint8_t  req_type   = kReqTypeKeepAlive;
    std::uint32_t sync_since = 0;   // "keep contacts since"
};

inline Status decode_keepalive_req_plaintext(const_byte_span padded_pt,
                                             KeepAliveReqPlaintext& out) noexcept {
    // The PAIR-ENC plaintext is zero-padded to 16 bytes; the logical
    // payload is the first 9 bytes regardless of the buffer's size.
    // `out` is fully reinitialised, and filled only on success.
    out = KeepAliveReqPlaintext{};
    if (padded_pt.size < kKeepAliveReqPlaintextSize) return Status::MalformedFrame;
    if (padded_pt.data[4] != kReqTypeKeepAlive) return Status::MalformedFrame;
    out.timestamp  = load_le_u32(padded_pt.data);
    out.req_type   = padded_pt.data[4];
    out.sync_since = load_le_u32(padded_pt.data + 5);
    return Status::Ok;
}

inline Status encode_keepalive_req_plaintext(const KeepAliveReqPlaintext& pt,
                                             byte_span    out,
                                             std::size_t* out_len = nullptr) noexcept {
    if (out.size < kKeepAliveReqPlaintextSize) return Status::BufferTooSmall;
    store_le_u32(out.data,     pt.timestamp);
    out.data[4] = pt.req_type;
    store_le_u32(out.data + 5, pt.sync_since);
    if (out_len) *out_len = kKeepAliveReqPlaintextSize;
    return Status::Ok;
}

// SHA-256(first 9 bytes of the plaintext || sender_pubkey_32)[0..4].
//
// §14: "first 9 bytes of the inner REQ plaintext".  Pass either the
// logical 9-byte plaintext (encode_keepalive_req_plaintext output) or
// the zero-padded 16-byte buffer a decrypt produces; exactly the first
// 9 bytes are hashed when more are given.  A span shorter than 9 bytes
// (including an empty one) cannot be a KEEP_ALIVE plaintext and is
// refused with Status::InvalidArgument and `out` zeroed, rather than
// hashing a shorter input that no peer would ever compute.
inline Status compute_ack_crc_keepalive(const_byte_span    plaintext_9,
                                        const std::uint8_t sender_pk[32],
                                        std::uint8_t       out[4]) noexcept {
    std::memset(out, 0, 4);
    if (plaintext_9.size < kKeepAliveReqPlaintextSize) return Status::InvalidArgument;
    if (plaintext_9.data == nullptr) return Status::InvalidArgument;

    // Hash input is exactly 9 + 32 = 41 bytes.
    std::uint8_t buf[kKeepAliveReqPlaintextSize + 32];
    std::memcpy(buf, plaintext_9.data, kKeepAliveReqPlaintextSize);
    std::memcpy(buf + kKeepAliveReqPlaintextSize, sender_pk, 32);

    std::uint8_t digest[32];
    const bool hashed = detail::current_backend()->sha256(buf, sizeof buf, digest);
    if (hashed) detail::take_first_4(digest, out);
    secure_zero(buf, sizeof buf);
    secure_zero(digest, sizeof digest);
    return hashed ? Status::Ok : Status::BackendNotAvailable;   // `out` stays zero on failure
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_TXT_MSG_H
