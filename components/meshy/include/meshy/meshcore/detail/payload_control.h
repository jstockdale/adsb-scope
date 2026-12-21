// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_control.h
//
// §11.14 CONTROL packet codecs.  Two well-known sub-types:
//
//   DISCOVER_REQ   (sub_type 0x8)  zero-hop direct probe for neighbors
//   DISCOVER_RESP  (sub_type 0x9)  reply to DISCOVER_REQ
//
// CONTROL's first byte packs the sub-type and per-sub-type flags:
//
//   bit 7..4: sub_type (4 bits)
//   bit 3..0: per-sub-type flags (4 bits)
//
// Zero-hop-only sub-types (§11.14): a CONTROL packet whose sub-type
// has its high bit set (first byte & 0x80, i.e. sub_type >= 8, which
// includes both DISCOVER sub-types) "MUST be sent zero-hop direct;
// relays MUST drop them rather than forward".  `control_is_zero_hop_only`
// tests that bit; the forwarding helpers in pipeline.h apply it.
//
// DISCOVER_REQ's `since` field is detected purely by total payload
// length (§11.14):
//
//   payload_len == 6   no since (treat as 0)
//   payload_len == 10  since = uint32 LE at offset 6
//   anything else      malformed, drop
//
// Bit 1 of the flags nibble is NOT a has_since indicator -- it's
// currently unused.  Implementers who treat it as such will get
// interop bugs.

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_CONTROL_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_CONTROL_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/endian.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

inline constexpr std::uint8_t kControlSubTypeDiscoverReq  = 0x8;
inline constexpr std::uint8_t kControlSubTypeDiscoverResp = 0x9;

inline constexpr std::size_t kDiscoverReqLenNoSince   = 6;
inline constexpr std::size_t kDiscoverReqLenWithSince = 10;
inline constexpr std::size_t kDiscoverRespFixedBytes  = 6;    // flags, snr, tag
inline constexpr std::size_t kDiscoverRespPrefixBytes = 8;
inline constexpr std::size_t kDiscoverRespFullBytes   = 32;

// First-byte helpers: high nibble = sub_type, low nibble = flags.
constexpr std::uint8_t pack_control_first_byte(std::uint8_t sub_type,
                                                std::uint8_t flags_low_nibble) noexcept {
    return static_cast<std::uint8_t>(
        ((sub_type & 0x0Fu) << 4) | (flags_low_nibble & 0x0Fu));
}
constexpr std::uint8_t control_sub_type(std::uint8_t b) noexcept {
    return static_cast<std::uint8_t>((b >> 4) & 0x0Fu);
}
constexpr std::uint8_t control_flags_low_nibble(std::uint8_t b) noexcept {
    return static_cast<std::uint8_t>(b & 0x0Fu);
}

// §11.14: true when the sub-type's high bit is set (`first_byte & 0x80`,
// sub_type 8..15).  Such a packet must travel zero-hop direct only and
// is never relayed.  A CONTROL frame with an empty payload has no first
// byte; pipeline.h treats it as zero-hop-only as well (the conservative
// reading: never relay what cannot be classified).
constexpr bool control_is_zero_hop_only(std::uint8_t first_byte) noexcept {
    return (first_byte & 0x80u) != 0;
}

// ---- DISCOVER_REQ ---------------------------------------------------------

struct DiscoverReq {
    bool          prefix_only   = false;   // bit 0 of flags nibble
    std::uint8_t  type_filter   = 0;       // 1 byte at offset 1: bitmask of advert types
    std::uint32_t tag           = 0;       // 4 bytes at offset 2
    bool          has_since     = false;   // length-based, NOT flag-based
    std::uint32_t since         = 0;       // 4 bytes at offset 6 if present
};

// Accepts exactly 6 or 10 bytes with sub_type 0x8; anything else is
// MalformedFrame.  `out` is reset first.
//
// Lengths: spec §11.14 says "Other payload lengths: malformed, drop",
// and that is what is implemented.  Ruling R1.D1 worded the presence
// test as `payload_length >= 10`, which would accept 11+ bytes; the
// discrepancy has been raised with the spec author and the stricter
// spec text stands until it is resolved.  (R1.D1 itself goes on to
// say a strict receiver "should require payload_length to be exactly
// 6 or exactly 10".)
//
// Only `prefix_only` (flags bit 0) is kept from the low nibble.  The
// other three flag bits are unused today (§11.14) and are dropped, so
// re-encoding a decoded request whose reserved bits were set yields a
// different first byte (e.g. 0x8F decodes, then encodes as 0x81).
inline Status decode_discover_req(const_byte_span payload,
                                   DiscoverReq& out) noexcept {
    out = DiscoverReq{};
    if (payload.size != kDiscoverReqLenNoSince &&
        payload.size != kDiscoverReqLenWithSince) {
        return Status::MalformedFrame;
    }
    if (payload.data == nullptr) return Status::InvalidArgument;

    const std::uint8_t b0 = payload.data[0];
    if (control_sub_type(b0) != kControlSubTypeDiscoverReq) return Status::MalformedFrame;
    const std::uint8_t flags = control_flags_low_nibble(b0);

    out.prefix_only = (flags & 0x01u) != 0;
    out.type_filter = payload.data[1];
    out.tag         = load_le_u32(payload.data + 2);

    if (payload.size == kDiscoverReqLenWithSince) {
        out.has_since = true;
        out.since     = load_le_u32(payload.data + 6);
    }
    return Status::Ok;
}

// Writes 6 bytes, or 10 when `has_since`.  When `has_since` is false
// `since` is not written (and must be 0 for decode to read the same
// struct back; a non-zero `since` without `has_since` is
// InvalidArgument).
inline Status encode_discover_req(const DiscoverReq& req,
                                   byte_span    out,
                                   std::size_t* out_len = nullptr) noexcept {
    if (!req.has_since && req.since != 0) return Status::InvalidArgument;
    const std::size_t need = req.has_since ? kDiscoverReqLenWithSince
                                           : kDiscoverReqLenNoSince;
    if (out.size < need)     return Status::BufferTooSmall;
    if (out.data == nullptr) return Status::InvalidArgument;

    const std::uint8_t flags = static_cast<std::uint8_t>(req.prefix_only ? 0x01u : 0x00u);
    out.data[0] = pack_control_first_byte(kControlSubTypeDiscoverReq, flags);
    out.data[1] = req.type_filter;
    store_le_u32(out.data + 2, req.tag);
    if (req.has_since) {
        store_le_u32(out.data + 6, req.since);
    }
    if (out_len) *out_len = need;
    return Status::Ok;
}

// ---- DISCOVER_RESP --------------------------------------------------------

struct DiscoverResp {
    std::uint8_t    node_type = 0;     // low nibble of flags byte; 1..4 per §13
    std::int8_t     snr_x4    = 0;     // observed SNR of the request × 4
    std::uint32_t   tag       = 0;     // echoed from the corresponding REQ
    bool            is_prefix = false; // false -> 32-byte pubkey, true -> 8-byte prefix
    const_byte_span pubkey;            // 8 or 32 bytes; points into payload
};

// Accepts exactly 14 (8-byte prefix) or 38 (full pubkey) bytes with
// sub_type 0x9; anything else is MalformedFrame.  `out` is reset first.
inline Status decode_discover_resp(const_byte_span payload,
                                    DiscoverResp& out) noexcept {
    out = DiscoverResp{};
    if (payload.size != kDiscoverRespFixedBytes + kDiscoverRespPrefixBytes &&
        payload.size != kDiscoverRespFixedBytes + kDiscoverRespFullBytes) {
        return Status::MalformedFrame;
    }
    if (payload.data == nullptr) return Status::InvalidArgument;

    const std::uint8_t b0 = payload.data[0];
    if (control_sub_type(b0) != kControlSubTypeDiscoverResp) return Status::MalformedFrame;

    out.node_type = control_flags_low_nibble(b0);
    out.snr_x4    = static_cast<std::int8_t>(payload.data[1]);
    out.tag       = load_le_u32(payload.data + 2);

    // payload.size is one of the two values checked above, so this
    // cannot wrap.
    const std::size_t pk_len = payload.size - kDiscoverRespFixedBytes;
    out.is_prefix = (pk_len == kDiscoverRespPrefixBytes);
    out.pubkey    = const_byte_span{ payload.data + kDiscoverRespFixedBytes, pk_len };
    return Status::Ok;
}

// Refuses (InvalidArgument) a struct that decode_discover_resp would
// not read back unchanged: `pubkey.size` not 8 or 32, `is_prefix` not
// matching it, `node_type` above 15, or a null `pubkey.data`.
inline Status encode_discover_resp(const DiscoverResp& resp,
                                    byte_span    out,
                                    std::size_t* out_len = nullptr) noexcept {
    if (resp.pubkey.size != kDiscoverRespPrefixBytes &&
        resp.pubkey.size != kDiscoverRespFullBytes) {
        return Status::InvalidArgument;
    }
    if (resp.is_prefix != (resp.pubkey.size == kDiscoverRespPrefixBytes)) {
        return Status::InvalidArgument;
    }
    if (resp.node_type > 0x0Fu)      return Status::InvalidArgument;
    if (resp.pubkey.data == nullptr) return Status::InvalidArgument;
    const std::size_t need = kDiscoverRespFixedBytes + resp.pubkey.size;
    if (out.size < need)     return Status::BufferTooSmall;
    if (out.data == nullptr) return Status::InvalidArgument;

    out.data[0] = pack_control_first_byte(kControlSubTypeDiscoverResp, resp.node_type);
    out.data[1] = static_cast<std::uint8_t>(resp.snr_x4);
    store_le_u32(out.data + 2, resp.tag);
    std::memcpy(out.data + kDiscoverRespFixedBytes, resp.pubkey.data, resp.pubkey.size);
    if (out_len) *out_len = need;
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_CONTROL_H
