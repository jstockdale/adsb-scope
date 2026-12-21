// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_trace.h
//
// §11.12 TRACE codec.  TRACE has an unusual wire format that differs
// from every other direct-routed packet -- naive analogy to TXT_MSG /
// ACK direct routing produces non-interoperable code.
//
// Wire layout (after a §6 envelope decode that yields path_length_byte
// = K and path = K bytes):
//
//   payload structure (NEVER mutated by relays):
//     tag           (4 LE)   uint32, originator-chosen (typically random)
//     auth_code     (4 LE)   uint32, originator-supplied opaque value
//     flags         (1)      bits 0..1 = path_hash_size_code; rest reserved
//     forward_path  (N × bytes_per_entry)
//
//   path field (in the §6 envelope, mutates per hop):
//     K signed `SNR × 4` bytes, one per processed hop
//
// Hash-size irregularity (§11.12): forward_path entries are
// 1 << path_hash_size_code bytes -- 1, 2, or 4.  This differs from
// §6.4's 1, 2, 3 sizing.  Code 3 is reserved here too.
//
// Mutation at a relay:
//   1. K = path_length_byte (raw)
//   2. bytes_per_entry = 1 << (flags & 0x03)
//   3. offset = K × bytes_per_entry
//   4. forward_path_total = payload_len - 9
//   5. If offset >= forward_path_total: trace complete; deliver locally,
//      do NOT forward.
//   6. Otherwise compare forward_path[offset .. offset + bytes_per_entry]
//      to relay's pubkey[0 .. bytes_per_entry].
//      - Match: append signed SNR×4 to path field, increment K, forward.
//      - No match: silently drop.
//
// TRACE always travels direct-routed (route_type 2 or 3); flood TRACE
// is not supported.

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_TRACE_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_TRACE_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/endian.h"
#include "meshy/meshcore/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

inline constexpr std::size_t kTracePayloadHeaderSize = 9;  // tag(4) + auth(4) + flags(1)
inline constexpr std::uint8_t kTraceFlagsHashSizeMask = 0x03u;
inline constexpr std::uint8_t kTraceFlagsReservedMask = 0xFCu;   // bits 2..7, "must be 0"

// §11.12: "The originator must therefore choose a forward path with at
// most 63 hops worth of forward-path entries".
inline constexpr std::size_t kTraceMaxForwardEntries = 63;

// Decoded view of a TRACE payload.  forward_path is a span into the
// original payload bytes.  hash_size_bytes is derived from the flags
// byte: code 0 -> 1, 1 -> 2, 2 -> 4 (note: NOT 3, that's §6.4's
// scheme).
//
// For encode_trace_payload the caller fills every field, and `flags`,
// `hash_size_code` and `hash_size_bytes` must agree with each other.
struct TracePayload {
    std::uint32_t   tag        = 0;
    std::uint32_t   auth_code  = 0;
    std::uint8_t    flags      = 0;
    std::uint8_t    hash_size_code = 0;   // bits 0..1 of flags
    std::uint8_t    hash_size_bytes = 0;  // 1 << hash_size_code
    const_byte_span forward_path;
};

// §11.12 hash size code -> bytes_per_entry: 1, 2, 4 (NOT 3).
constexpr std::uint8_t trace_hash_size_for_code(std::uint8_t code) noexcept {
    switch (code & 0x03u) {
        case 0: return 1;
        case 1: return 2;
        case 2: return 4;
        default: return 0;   // reserved
    }
}

// Decode a TRACE payload (bytes off the wire).
//
// Lenient about the reserved flag bits 2..7: they are reported in `flags`
// but not checked, so a future use of those bits does not make today's
// receivers drop the trace (forward compatibility).  Strict about
// everything that decides how the payload is read:
//
//   Status::MalformedFrame    shorter than the 9-byte tag/auth/flags
//                             header, or a forward path that is not a
//                             whole number of entries;
//   Status::ReservedSizeCode  hash-size code 3 (§11.12 "reserved and
//                             must not be used").
//
// The 63-entry limit is an originator rule (§11.12 "The originator must
// therefore choose ...") and is not applied here.  `out` is fully
// reinitialised on entry.
inline Status decode_trace_payload(const_byte_span payload,
                                   TracePayload& out) noexcept {
    out = TracePayload{};
    if (payload.size < kTracePayloadHeaderSize) return Status::MalformedFrame;

    const std::uint8_t flags = payload.data[8];
    const std::uint8_t code  = static_cast<std::uint8_t>(flags & kTraceFlagsHashSizeMask);
    const std::uint8_t hsb   = trace_hash_size_for_code(code);
    if (hsb == 0) return Status::ReservedSizeCode;
    const std::size_t fp_len = payload.size - kTracePayloadHeaderSize;
    if ((fp_len % hsb) != 0) return Status::MalformedFrame;

    out.tag             = load_le_u32(payload.data);
    out.auth_code       = load_le_u32(payload.data + 4);
    out.flags           = flags;
    out.hash_size_code  = code;
    out.hash_size_bytes = hsb;
    out.forward_path    = const_byte_span{ payload.data + kTracePayloadHeaderSize, fp_len };
    return Status::Ok;
}

// Encode a TRACE payload in its originator form (§11.12).  Refuses
// anything a decoder would reject or read back differently, and anything
// §11.12 forbids an originator to send:
//
//   Status::InvalidArgument  reserved flag bits 2..7 set ("reserved, must
//                            be 0"); `flags & 3` != hash_size_code;
//                            hash_size_bytes != 1 << hash_size_code; a
//                            forward path that is not a whole number of
//                            entries; more than 63 entries ("at most 63
//                            hops").
//   Status::ReservedSizeCode hash_size_code 3 ("reserved and must not be
//                            used"), the same status decode gives it.
//   Status::PayloadTooLong   9 + forward path > 184 bytes (§6.6).
//   Status::BufferTooSmall   `out` cannot hold the payload.
//
// Not enforced: the tighter budget that the forward path plus the SNR
// log the trace will accumulate must fit in 64 bytes.  The spec states
// that budget inconsistently (the §11.12 hop figures and changelog item
// 14 do not agree with each other); the question is with the spec author.
inline Status encode_trace_payload(const TracePayload& tp,
                                   byte_span    out,
                                   std::size_t* out_len = nullptr) noexcept {
    if ((tp.flags & kTraceFlagsReservedMask) != 0u) return Status::InvalidArgument;
    if ((tp.flags & kTraceFlagsHashSizeMask) != tp.hash_size_code) return Status::InvalidArgument;
    const std::uint8_t hsb = trace_hash_size_for_code(tp.hash_size_code);
    if (hsb == 0) return Status::ReservedSizeCode;  // code 3, as decode reports it
    if (tp.hash_size_bytes != hsb) return Status::InvalidArgument;
    if ((tp.forward_path.size % hsb) != 0) return Status::InvalidArgument;
    if (tp.forward_path.size / hsb > kTraceMaxForwardEntries) return Status::InvalidArgument;
    if (tp.forward_path.size > kMaxPacketPayload - kTracePayloadHeaderSize) {
        return Status::PayloadTooLong;
    }
    if (tp.forward_path.size > 0 && tp.forward_path.data == nullptr) {
        return Status::InvalidArgument;
    }

    const std::size_t need = kTracePayloadHeaderSize + tp.forward_path.size;
    if (out.size < need) return Status::BufferTooSmall;
    store_le_u32(out.data,     tp.tag);
    store_le_u32(out.data + 4, tp.auth_code);
    out.data[8] = tp.flags;
    if (tp.forward_path.size > 0) {
        std::memcpy(out.data + kTracePayloadHeaderSize,
                    tp.forward_path.data, tp.forward_path.size);
    }
    if (out_len) *out_len = need;
    return Status::Ok;
}

// True if the trace has reached its destination per §11.12 step 5:
// `K × bytes_per_entry >= forward_path_total_bytes`.
inline bool trace_at_destination(std::uint8_t        path_length_byte_raw,
                                 const TracePayload& tp) noexcept {
    if (tp.hash_size_bytes == 0) return false;
    const std::size_t offset =
        static_cast<std::size_t>(path_length_byte_raw) *
        static_cast<std::size_t>(tp.hash_size_bytes);
    return offset >= tp.forward_path.size;
}

// Match the next forward-path entry against the relay's pubkey prefix.
// Returns true if forward_path[K * bytes_per_entry .. + bytes_per_entry]
// equals pubkey[0 .. bytes_per_entry].  False if at-destination or
// mismatch.
inline bool trace_match_next(std::uint8_t        path_length_byte_raw,
                             const TracePayload& tp,
                             const std::uint8_t  pubkey[32]) noexcept {
    if (tp.hash_size_bytes == 0) return false;
    const std::size_t offset =
        static_cast<std::size_t>(path_length_byte_raw) *
        static_cast<std::size_t>(tp.hash_size_bytes);
    if (offset + tp.hash_size_bytes > tp.forward_path.size) return false;
    return std::memcmp(tp.forward_path.data + offset, pubkey,
                       tp.hash_size_bytes) == 0;
}

// Append a signed SNR×4 byte to a STANDALONE path buffer and increment
// the path_length_byte (raw cursor).
//
// WARNING: do not point `path_buf` into an on-air frame buffer.  In a
// serialized TRACE frame the payload sits directly after the path field
// (§11.12), so writing path[K] there overwrites the first payload byte
// (the tag) instead of growing the frame.  To forward a received TRACE
// frame, use prepare_trace_forward() in pipeline.h, which performs the
// §11.12 relay step on a whole frame buffer.  This helper is for
// callers that keep the path in its own buffer and re-serialize the
// frame with encode_frame afterwards.
//
// `snr_x4_byte` is the relay's measured SNR multiplied by 4, clamped
// to int8 (caller responsibility; we just write the byte).
//
// Returns Status::PathTooLong if appending would push the path field
// past kMaxPath (§6.5), or BufferTooSmall if the buffer is shorter
// than the new path length.
inline Status trace_path_append(std::uint8_t* path_buf,
                                std::size_t   path_buf_capacity,
                                std::uint8_t& path_length_byte_io,
                                std::int8_t   snr_x4_byte) noexcept {
    const std::size_t cur = static_cast<std::size_t>(path_length_byte_io);
    const std::size_t nxt = cur + 1u;
    if (nxt > kMaxPath) return Status::PathTooLong;
    if (nxt > path_buf_capacity) return Status::BufferTooSmall;
    path_buf[cur] = static_cast<std::uint8_t>(snr_x4_byte);
    path_length_byte_io = static_cast<std::uint8_t>(nxt);
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_TRACE_H
