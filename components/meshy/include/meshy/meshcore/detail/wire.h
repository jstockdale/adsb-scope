// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/wire.h
//
// Spec §6: on-air frame envelope.  Defines the constant limits, the
// route/payload-type enums, the header-byte and path-length-byte
// pack/unpack helpers, the Frame view struct, and the (de)serializer
// pair.  Allocation-free.  Decoded Frame views point back into the
// caller-owned input buffer; encode writes into a caller-owned output
// buffer.
//
// On-wire layout (§6):
//
//   header (1 B)
//   transport_codes (4 B, only when route_type ∈ {0, 3})
//   path_length_byte (1 B)
//   path (hop_count × hash_size B, up to 64; on TRACE, path_length_byte
//         SNR bytes, §11.12)
//   payload (up to 184 B)
//
// Total frame length is at most 255 (the radio MTU); a longer frame
// is malformed and dropped.  The field caps above already limit a
// legal frame to 254 bytes.

#ifndef MESHY_MESHCORE_DETAIL_WIRE_H
#define MESHY_MESHCORE_DETAIL_WIRE_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/crypto_backend.h"
#include "meshy/meshcore/detail/endian.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

// ---------------------------------------------------------------------------
// Size constants (§6, §21).
// ---------------------------------------------------------------------------

// Radio MTU, the upper bound on a complete frame including header,
// optional transport codes, path-length byte, path field, and payload.
inline constexpr std::size_t kMaxFrameSize = 255;

// Path field cap (§6.5).  hop_count × hash_size MUST NOT exceed this.
inline constexpr std::size_t kMaxPath = 64;

// Payload field cap (§6.6).  Frames whose payload exceeds this are dropped.
inline constexpr std::size_t kMaxPacketPayload = 184;

inline constexpr std::size_t kHeaderSize          = 1;
inline constexpr std::size_t kTransportCodesSize  = 4;
inline constexpr std::size_t kPathLengthByteSize  = 1;

// 6-bit hop_count field (§6.4) caps hops at 63.
inline constexpr std::uint8_t kMaxHopCount = 63;

// ---------------------------------------------------------------------------
// Route type (§6.2).
// ---------------------------------------------------------------------------

enum class RouteType : std::uint8_t {
    TransportFlood   = 0,   // flood, scoped by transport codes (4 B present)
    Flood            = 1,   // flood, unscoped
    Direct           = 2,   // source-routed via path field
    TransportDirect  = 3,   // source-routed, scoped (4 B present)
};

constexpr bool is_flood(RouteType rt) noexcept {
    return rt == RouteType::TransportFlood || rt == RouteType::Flood;
}
constexpr bool is_direct(RouteType rt) noexcept {
    return rt == RouteType::Direct || rt == RouteType::TransportDirect;
}
constexpr bool has_transport_codes(RouteType rt) noexcept {
    return rt == RouteType::TransportFlood || rt == RouteType::TransportDirect;
}

// ---------------------------------------------------------------------------
// Payload type (§11).  Numeric values are the on-wire codes.
// ---------------------------------------------------------------------------

enum class PayloadType : std::uint8_t {
    Req         = 0x00,
    Response    = 0x01,
    TxtMsg      = 0x02,
    Ack         = 0x03,
    Advert      = 0x04,
    GrpTxt      = 0x05,
    GrpData     = 0x06,
    AnonReq     = 0x07,
    Path        = 0x08,
    Trace       = 0x09,
    Multipart   = 0x0A,
    Control     = 0x0B,
    // 0x0C..0x0E reserved
    RawCustom   = 0x0F,
};

// ---------------------------------------------------------------------------
// Header byte (§6.1) helpers.
//
//   bit:   7 6 5 4 3 2 1 0
//          │ │ │ │ │ │ │ │
//          │ │ │ │ │ │ └─┴── route_type      (mask 0x03)
//          │ │ └─┴─┴─┴────── payload_type    (mask 0x3C, 4 bits)
//          └─┴────────────── payload_version (mask 0xC0, 2 bits)
// ---------------------------------------------------------------------------

constexpr std::uint8_t pack_header(std::uint8_t route_type,
                                   std::uint8_t payload_type,
                                   std::uint8_t payload_version = 0) noexcept {
    return static_cast<std::uint8_t>(
        ((static_cast<std::uint8_t>(payload_version) & 0x03u) << 6) |
        ((static_cast<std::uint8_t>(payload_type)    & 0x0Fu) << 2) |
         (static_cast<std::uint8_t>(route_type)      & 0x03u));
}
constexpr std::uint8_t header_route_type     (std::uint8_t b) noexcept { return static_cast<std::uint8_t>(b & 0x03u); }
constexpr std::uint8_t header_payload_type   (std::uint8_t b) noexcept { return static_cast<std::uint8_t>((b >> 2) & 0x0Fu); }
constexpr std::uint8_t header_payload_version(std::uint8_t b) noexcept { return static_cast<std::uint8_t>((b >> 6) & 0x03u); }

// ---------------------------------------------------------------------------
// Path-length byte (§6.4) helpers.
//
//   bit:   7 6 5 4 3 2 1 0
//          │ │ │ │ │ │ │ │
//          │ │ └─┴─┴─┴─┴─┴── hop_count       (6 bits, 0..63)
//          └─┴────────────── path-hash-size  (2 bits, code 0..3)
//
// Hash-size code 0b11 is reserved; frames with that code MUST be dropped.
//
// On TRACE the byte is repurposed as a raw cursor and these helpers
// MUST NOT be used; the TRACE codec accesses the raw byte directly.
// ---------------------------------------------------------------------------

constexpr std::uint8_t pack_path_length_byte(std::uint8_t hop_count,
                                             std::uint8_t size_code) noexcept {
    return static_cast<std::uint8_t>(
        ((static_cast<std::uint8_t>(size_code) & 0x03u) << 6) |
         (static_cast<std::uint8_t>(hop_count) & 0x3Fu));
}
constexpr std::uint8_t hop_count_from_path_byte(std::uint8_t b) noexcept {
    return static_cast<std::uint8_t>(b & 0x3Fu);
}
constexpr std::uint8_t size_code_from_path_byte(std::uint8_t b) noexcept {
    return static_cast<std::uint8_t>((b >> 6) & 0x03u);
}

// Map a 2-bit size code to the per-hop hash byte count.  Code 3 is
// reserved and yields 0 (the caller is expected to reject the frame).
constexpr std::uint8_t hash_size_for_code(std::uint8_t size_code) noexcept {
    switch (size_code & 0x03u) {
        case 0: return 1;
        case 1: return 2;
        case 2: return 3;
        default: return 0;   // reserved; caller drops the frame
    }
}

// ---------------------------------------------------------------------------
// §9 Path-hash manipulation operations.
//
// These operate on a path field plus its path-length byte, and on
// nothing else; the caller is responsible for keeping the rest of the
// frame consistent.
//
//   path_append      grow path by one hop (flood-mode forwarding)
//   path_pop_first   shift path left by one hop, decrement count
//                    (direct-mode forwarding)
//   path_match_first compare path[0..hash_size] to the first
//                    hash_size bytes of `pubkey`
//
// Every helper derives the path length from the path-length byte and
// refuses a byte that decode_frame would refuse (size code 0b11, or
// hop_count × hash_size > 64) before touching the path buffer, so a
// hostile path-length byte cannot make it read or write past the
// 64-byte path field (§6.4, §6.5).  A null path or pubkey pointer is
// refused the same way.
//
// They interpret the byte as the bit-packed §6.4 form, so they do not
// apply to TRACE, whose path-length byte is a raw cursor and whose
// path field holds SNR bytes (§11.12; use trace_path_append).  They
// cannot detect a TRACE byte: the caller knows the payload type and
// must not pass one.
// ---------------------------------------------------------------------------

// Append the relay's hash to the path field (flood-mode forwarding, §9).
//
//   `path_buf`            writable buffer of `path_buf_capacity` bytes
//                         whose first hop_count × hash_size bytes are
//                         the current path.
//   `path_buf_capacity`   total bytes available at `path_buf`; must
//                         have room for one more hop.
//   `path_length_byte_io` in/out: increments the hop count, leaves
//                         the size code unchanged.
//   `pubkey[32]`          the relay's pubkey; the first hash_size
//                         bytes are written.
//
// Returns, writing nothing and leaving `path_length_byte_io` unchanged:
//
//   Status::InvalidArgument   `path_buf` or `pubkey` is null
//   Status::ReservedSizeCode  size code 0b11
//   Status::HopCountOverflow  hop_count is already 63 (6-bit field, §6.4)
//   Status::PathTooLong       (hop_count + 1) × hash_size > 64 (§6.5, §9)
//   Status::BufferTooSmall    the new path does not fit path_buf_capacity
inline Status path_append(std::uint8_t*       path_buf,
                          std::size_t         path_buf_capacity,
                          std::uint8_t&       path_length_byte_io,
                          const std::uint8_t  pubkey[32]) noexcept {
    if (path_buf == nullptr || pubkey == nullptr) return Status::InvalidArgument;

    const std::uint8_t hop_count = hop_count_from_path_byte(path_length_byte_io);
    const std::uint8_t size_code = size_code_from_path_byte(path_length_byte_io);
    const std::uint8_t hash_size = hash_size_for_code(size_code);
    if (hash_size == 0) return Status::ReservedSizeCode;
    if (hop_count >= kMaxHopCount) return Status::HopCountOverflow;

    const std::size_t new_path_bytes =
        (static_cast<std::size_t>(hop_count) + 1u) *
         static_cast<std::size_t>(hash_size);
    if (new_path_bytes > kMaxPath) return Status::PathTooLong;
    if (new_path_bytes > path_buf_capacity) return Status::BufferTooSmall;

    std::memcpy(path_buf + static_cast<std::size_t>(hop_count) * hash_size,
                pubkey, hash_size);
    path_length_byte_io = pack_path_length_byte(
        static_cast<std::uint8_t>(hop_count + 1u), size_code);
    return Status::Ok;
}

// Pop the first hash off the path field (direct-mode forwarding, §9).
//
// `path_buf` must hold the hop_count × hash_size bytes the path-length
// byte describes; that length is checked against the 64-byte path cap
// before any byte is moved, so a buffer of kMaxPath bytes is always
// enough.  Shifts the path left by hash_size and decrements the hop
// count in the path-length byte.
//
// Returns, moving nothing and leaving `path_length_byte_io` unchanged:
//
//   Status::InvalidArgument   `path_buf` is null
//   Status::ReservedSizeCode  size code 0b11
//   Status::MalformedFrame    hop_count is 0 (nothing to pop)
//   Status::PathTooLong       hop_count × hash_size > 64 (§6.4), so a
//                             hostile path-length byte (63 hops × 3
//                             bytes) cannot make this read past the
//                             64-byte path field
inline Status path_pop_first(std::uint8_t* path_buf,
                             std::uint8_t& path_length_byte_io) noexcept {
    if (path_buf == nullptr) return Status::InvalidArgument;

    const std::uint8_t hop_count = hop_count_from_path_byte(path_length_byte_io);
    const std::uint8_t size_code = size_code_from_path_byte(path_length_byte_io);
    const std::uint8_t hash_size = hash_size_for_code(size_code);
    if (hash_size == 0) return Status::ReservedSizeCode;
    if (hop_count == 0) return Status::MalformedFrame;
    if (static_cast<std::size_t>(hop_count) * static_cast<std::size_t>(hash_size) > kMaxPath) {
        return Status::PathTooLong;
    }

    const std::size_t remaining_bytes =
        (static_cast<std::size_t>(hop_count) - 1u) *
         static_cast<std::size_t>(hash_size);
    if (remaining_bytes > 0) {
        std::memmove(path_buf, path_buf + hash_size, remaining_bytes);
    }
    path_length_byte_io = pack_path_length_byte(
        static_cast<std::uint8_t>(hop_count - 1u), size_code);
    return Status::Ok;
}

// Match `pubkey`'s prefix against the first hop in the path (§9).
// `path` must hold the hop_count × hash_size bytes the path-length
// byte describes; only the first hash_size (1..3) of them are read.
//
// Returns true iff the path has at least one hop and its first
// hash_size bytes equal the first hash_size bytes of `pubkey`.
// Returns false, reading nothing, for a null `path` or `pubkey`, size
// code 0b11, or a path-length byte whose path would exceed 64 bytes:
// such a byte never comes out of decode_frame, so it is never "me".
inline bool path_match_first(const std::uint8_t* path,
                             std::uint8_t        path_length_byte,
                             const std::uint8_t  pubkey[32]) noexcept {
    if (path == nullptr || pubkey == nullptr) return false;

    const std::uint8_t hop_count = hop_count_from_path_byte(path_length_byte);
    const std::uint8_t size_code = size_code_from_path_byte(path_length_byte);
    const std::uint8_t hash_size = hash_size_for_code(size_code);
    if (hash_size == 0)  return false;
    if (hop_count == 0)  return false;
    if (static_cast<std::size_t>(hop_count) * static_cast<std::size_t>(hash_size) > kMaxPath) {
        return false;
    }
    return std::memcmp(path, pubkey, hash_size) == 0;
}

// ---------------------------------------------------------------------------
// Frame view.
//
// `path` and `payload` are spans into the caller-owned input buffer.
// They remain valid as long as the source buffer does.  All sizes
// derived from the wire bytes have been validated by decode_frame
// against §6 limits before populating the view.
// ---------------------------------------------------------------------------

struct Frame {
    std::uint8_t  route_type      = 0;
    std::uint8_t  payload_type    = 0;
    std::uint8_t  payload_version = 0;

    bool          has_transport_codes = false;
    std::uint16_t transport_code_1 = 0;
    std::uint16_t transport_code_2 = 0;

    // Raw path-length byte as it appears on the wire.  For non-TRACE
    // frames the helpers above unpack this into hop_count / size_code;
    // for TRACE the byte is a raw cursor used by §11.12.
    std::uint8_t  path_length_byte = 0;

    const_byte_span path;       // hop_count × hash_size bytes
    const_byte_span payload;    // up to kMaxPacketPayload bytes
};

// ---------------------------------------------------------------------------
// Decode a frame from `input`.
//
// On success, writes every field of `out`, with `path` and `payload` as
// views into `input`; the payload is everything after the path, so
// there are never trailing bytes.  On failure `out` is an empty Frame
// (every field zero, both spans empty), never a partial decode.
// Possible failure modes (§6, §18 step 1):
//
//   Status::MalformedFrame    input longer than kMaxFrameSize (255), or
//                             the transport codes, path-length byte or
//                             path run past the end of the input
//   Status::UnsupportedVersion  payload_version != 0 (this includes the
//                             0xFF in-memory sentinel header, R3.Q5)
//   Status::ReservedSizeCode  path-hash size code 0b11 on a non-TRACE
//                             frame (TRACE repurposes the path byte).
//   Status::PathTooLong       hop_count × hash_size exceeds 64, or on
//                             TRACE the raw cursor exceeds 64 (§11.12).
//   Status::PayloadTooLong    payload exceeds 184 bytes.
//   Status::BufferTooSmall    input is shorter than the minimum
//                             possible frame (1 header byte + 1
//                             path-length byte + 0 payload = 2 bytes).
//   Status::InvalidArgument   `input` has a null pointer with a non-zero
//                             size.
//
// With every field at its cap the largest frame this accepts is
// 1 + 4 + 1 + 64 + 184 = 254 bytes.
// ---------------------------------------------------------------------------

namespace detail {

// decode_frame's parser.  Writes `out` as it goes and may return early
// with it half filled; decode_frame is the public entry point and never
// lets a half-filled Frame escape.
inline Status decode_frame_fields(const_byte_span input, Frame& out) noexcept {
    if (input.size > kMaxFrameSize) return Status::MalformedFrame;
    if (input.size < kHeaderSize + kPathLengthByteSize) {
        return Status::BufferTooSmall;
    }

    std::size_t off = 0;

    // Header byte.
    const std::uint8_t hdr = input.data[off++];
    out.route_type      = header_route_type(hdr);
    out.payload_type    = header_payload_type(hdr);
    out.payload_version = header_payload_version(hdr);
    if (out.payload_version != 0) return Status::UnsupportedVersion;

    const RouteType rt = static_cast<RouteType>(out.route_type);

    // Optional transport codes.
    if (has_transport_codes(rt)) {
        if (off + kTransportCodesSize > input.size) return Status::MalformedFrame;
        out.has_transport_codes = true;
        out.transport_code_1 = load_le_u16(input.data + off);
        out.transport_code_2 = load_le_u16(input.data + off + 2);
        off += kTransportCodesSize;
    } else {
        out.has_transport_codes = false;
        out.transport_code_1 = 0;
        out.transport_code_2 = 0;
    }

    // Path-length byte.
    if (off + kPathLengthByteSize > input.size) return Status::MalformedFrame;
    out.path_length_byte = input.data[off++];

    // For non-TRACE frames, unpack and validate the path-length byte.
    // TRACE (payload_type 0x09) repurposes the byte as a raw uint8
    // cursor and the path field is K signed SNR bytes, one per
    // hop already processed (§11.12).  The forward-path inside the
    // payload uses its own size code in the `flags` byte, but that
    // doesn't affect the path field's size.
    std::size_t path_bytes;
    if (out.payload_type == static_cast<std::uint8_t>(PayloadType::Trace)) {
        path_bytes = static_cast<std::size_t>(out.path_length_byte);
        if (path_bytes > kMaxPath) return Status::PathTooLong;
    } else {
        const std::uint8_t hop_count = hop_count_from_path_byte(out.path_length_byte);
        const std::uint8_t size_code = size_code_from_path_byte(out.path_length_byte);
        const std::uint8_t hash_size = hash_size_for_code(size_code);
        if (hash_size == 0) return Status::ReservedSizeCode;
        path_bytes = static_cast<std::size_t>(hop_count) * static_cast<std::size_t>(hash_size);
        if (path_bytes > kMaxPath) return Status::PathTooLong;
    }

    if (off + path_bytes > input.size) return Status::MalformedFrame;
    out.path = const_byte_span{ input.data + off, path_bytes };
    off += path_bytes;

    // Payload: everything that's left.
    const std::size_t payload_bytes = input.size - off;
    if (payload_bytes > kMaxPacketPayload) return Status::PayloadTooLong;
    out.payload = const_byte_span{ input.data + off, payload_bytes };

    return Status::Ok;
}

}  // namespace detail

inline Status decode_frame(const_byte_span input, Frame& out) noexcept {
    out = Frame{};
    if (input.data == nullptr && input.size != 0) return Status::InvalidArgument;
    Frame f{};
    const Status s = detail::decode_frame_fields(input, f);
    if (s == Status::Ok) out = f;
    return s;
}

// ---------------------------------------------------------------------------
// Encode a frame to `out`.  Writes header → transport codes → path-
// length byte → path → payload, in that order.  On success `out_len`
// holds the number of bytes written.
//
// encode_frame refuses any Frame that decode_frame would not hand back
// unchanged, so the two can never disagree about what is on the air:
//
//   Status::InvalidArgument     route_type > 3, payload_type > 15, or
//                               `path.size` is not what `path_length_byte`
//                               says it is (hop_count × hash_size, or for
//                               TRACE the raw cursor value)
//                               or a span is a null pointer with a
//                               non-zero size
//   Status::UnsupportedVersion  payload_version != 0
//   Status::ReservedSizeCode    path-hash size code 0b11 on a non-TRACE frame
//   Status::PathTooLong         path longer than 64 bytes
//   Status::PayloadTooLong      payload longer than 184 bytes
//   Status::BufferTooSmall      `out` cannot hold the frame
//
// `has_transport_codes` in the Frame is an output of decode_frame and is
// ignored here; whether the codes are written follows from route_type.
// ---------------------------------------------------------------------------

inline Status encode_frame(const Frame& frame,
                           byte_span    out,
                           std::size_t* out_len = nullptr) noexcept {
    if (frame.route_type   > 0x03u) return Status::InvalidArgument;
    if (frame.payload_type > 0x0Fu) return Status::InvalidArgument;
    if (frame.payload_version != 0) return Status::UnsupportedVersion;
    if ((frame.path.data    == nullptr && frame.path.size    != 0) ||
        (frame.payload.data == nullptr && frame.payload.size != 0)) {
        return Status::InvalidArgument;
    }
    if (frame.path.size > kMaxPath) return Status::PathTooLong;
    if (frame.payload.size > kMaxPacketPayload) return Status::PayloadTooLong;

    // The path-length byte and the path field must agree, by the same
    // rule decode_frame uses to slice them apart.
    std::size_t expect_path;
    if (frame.payload_type == static_cast<std::uint8_t>(PayloadType::Trace)) {
        expect_path = static_cast<std::size_t>(frame.path_length_byte);
    } else {
        const std::uint8_t hash_size =
            hash_size_for_code(size_code_from_path_byte(frame.path_length_byte));
        if (hash_size == 0) return Status::ReservedSizeCode;
        expect_path = static_cast<std::size_t>(
                          hop_count_from_path_byte(frame.path_length_byte)) *
                      static_cast<std::size_t>(hash_size);
    }
    if (expect_path > kMaxPath)          return Status::PathTooLong;
    if (expect_path != frame.path.size)  return Status::InvalidArgument;

    const RouteType rt = static_cast<RouteType>(frame.route_type);
    const bool need_tc = has_transport_codes(rt);

    const std::size_t need =
        kHeaderSize +
        (need_tc ? kTransportCodesSize : 0) +
        kPathLengthByteSize +
        frame.path.size +
        frame.payload.size;

    // Unreachable given the limits above (the largest legal frame is
    // 1 + 4 + 1 + 64 + 184 = 254 bytes); kept as a guard on the radio MTU.
    if (need > kMaxFrameSize) return Status::InvalidArgument;
    if (out.size < need) return Status::BufferTooSmall;
    if (out.data == nullptr) return Status::InvalidArgument;   // need >= 2 here

    std::size_t off = 0;
    out.data[off++] = pack_header(frame.route_type,
                                  frame.payload_type,
                                  frame.payload_version);

    if (need_tc) {
        store_le_u16(out.data + off,     frame.transport_code_1);
        store_le_u16(out.data + off + 2, frame.transport_code_2);
        off += kTransportCodesSize;
    }

    out.data[off++] = frame.path_length_byte;

    if (frame.path.size > 0) {
        std::memcpy(out.data + off, frame.path.data, frame.path.size);
        off += frame.path.size;
    }
    if (frame.payload.size > 0) {
        std::memcpy(out.data + off, frame.payload.data, frame.payload.size);
        off += frame.payload.size;
    }

    if (out_len) *out_len = off;
    return Status::Ok;
}

// ---------------------------------------------------------------------------
// Packet hash (§7).
//
// The 8-byte canonical identifier used for dedup.  Computed as the
// first 8 bytes of:
//
//     SHA-256(  payload_type_byte
//             [ ‖ path_length_byte if payload_type == TRACE ]
//             ‖ payload_field )
//
// The TRACE special case is necessary because TRACE re-uses the path-
// length byte as a hop cursor that legitimately mutates as the same
// packet traverses different relays; including it in the hash means
// dedup distinguishes the same TRACE at different cursor positions
// (§7 step 3).
//
// Note this is *not* the dedup key for ACK packets -- ACKs are
// deduplicated on their 4-byte CRC payload (§7).  That is a higher-
// layer concern and not handled here.
//
// Allocation-free.  Goes through the active crypto backend, so it
// honours set_test_backend overrides.
//
// Returns Status::Ok for any Frame produced by decode_frame.  A
// hand-built Frame whose payload exceeds 184 bytes (PayloadTooLong),
// whose payload_type does not fit the 4-bit header field, or whose
// payload span is a null pointer with a non-zero size (InvalidArgument)
// is refused, with `out` zeroed, instead of being hashed into a
// fixed-size stack buffer it would overflow.  Status::BackendNotAvailable,
// also with `out` zeroed, means the crypto backend could not hash: the
// frame has no hash, so do not feed the zeros to a seen-table.
inline Status packet_hash(const Frame& frame, std::uint8_t out[8]) noexcept {
    if (out == nullptr) return Status::InvalidArgument;
    std::memset(out, 0, 8);
    if (frame.payload_type > 0x0Fu)             return Status::InvalidArgument;
    if (frame.payload.size > kMaxPacketPayload) return Status::PayloadTooLong;
    if (frame.payload.data == nullptr && frame.payload.size != 0) {
        return Status::InvalidArgument;
    }

    // SHA-256 input on the stack: 1 byte payload_type, optionally 1 byte
    // path_length_byte, then the payload: at most 1 + 1 + 184 bytes.
    std::uint8_t buf[1 + 1 + kMaxPacketPayload];
    std::size_t  n = 0;

    buf[n++] = frame.payload_type;
    if (frame.payload_type == static_cast<std::uint8_t>(PayloadType::Trace)) {
        buf[n++] = frame.path_length_byte;
    }
    if (frame.payload.size > 0) {
        std::memcpy(buf + n, frame.payload.data, frame.payload.size);
        n += frame.payload.size;
    }

    std::uint8_t digest[32];
    if (!detail::current_backend()->sha256(buf, n, digest)) {
        return Status::BackendNotAvailable;     // `out` is already zero
    }

    std::memcpy(out, digest, 8);
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_WIRE_H
