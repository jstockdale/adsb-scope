// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_ack.h
//
// §11.6 ACK payload codec.
//
// Standard ACK (used by repeater, sensor, regular text-message ACKs):
// a 4-byte payload that is the expected CRC the sender pre-computed
// (or the receiver re-computed) per §11.5.1 / §14.  No encryption.
//
// Room-server KEEP_ALIVE response (R4.Q3, to be added to spec v1.2
// §11.6): the payload is extended to 5 bytes:
//
//     ack_payload = ack_crc(4) || unsynced_count(1)
//
// where `unsynced_count` is the room server's count of messages the
// requesting client hasn't yet synced.  uint8 saturating at 0xFF
// (≥255 messages → 0xFF, semantically "you should sync soon").
//
// On the wire, receivers distinguish between the two forms by
// `payload_len`, NOT by any type tag.  R4.Q3: "Receivers MUST accept
// ACK payloads of 4 or 5 bytes ... Receivers ignore bytes past
// `payload_len = 5`", and "a node that doesn't understand
// `unsynced_count` simply doesn't read past byte 4".
//
// Dedup of ACKs (§7) is by raw 4-byte CRC value (the first four bytes
// of the payload), not by §7 packet hash, in a separate ring.  Both
// 4-byte and 5-byte ACK forms dedup against the same 4-byte CRC.  The
// ring and key are chosen by `already_seen()` / `mark_seen()` in
// pipeline.h.
//
// The CRC formulas live in payload_txt_msg.h since they're keyed by
// the originating TXT_MSG / KEEP_ALIVE fields.  This header just
// wraps the wire payload form.
//
// ---------------------------------------------------------------------------
// Receive flow for an ACK frame (§18, R1.E1, R3.Q1).  `f` came from
// decode_frame, `h` is its packet_hash, `seen` / `acks` are the node's
// PacketHashDedup / AckCrcDedup, `fwd` is the node's forwarding policy
// (§15; false for a companion).
//
//     AckDecoded a;
//     if (decode_ack_lenient(f.payload, a) != Status::Ok) drop;   // < 4 bytes
//
//     // §18 step 5, direct-routed with hop_count > 0: hand the CRC to
//     // the application UNCONDITIONALLY, whether or not this node is on
//     // the path and whether or not the CRC has been seen before.  The
//     // handler must be idempotent on the CRC (R1.E1, R3.Q1).
//     if (is_direct_ack_early_delivery(f)) {
//         app.on_ack(a);                                   // not dedup-gated
//         if (fwd && direct_route_role(f, self_pk) == DirectRouteRole::Relay
//                 && !mark_seen(f, h, seen, acks)) {       // ACK-CRC ring
//             prepare_direct_forward(buf, &len);  ...retransmit...
//         }
//         return;                                          // §18 step 5 ends here
//     }
//
//     // Every other ACK (flood, or direct with hop_count == 0) goes
//     // through the normal dispatch, where the ACK-CRC ring gates
//     // local delivery once (R1.E1 last paragraph):
//     if (!already_seen(f, h, seen, acks)) app.on_ack(a);
//     if (should_forward_flood(f, fwd, h, seen, acks)) {
//         prepare_flood_forward(buf, &len, self_pk);  ...retransmit...
//     }
//     mark_seen(f, h, seen, acks);                         // §18 step 9
//
// The ACK-CRC ring governs only whether this node delivers a terminal
// ACK a second time and whether it re-transmits; it never suppresses
// the early delivery of an in-flight direct ACK.
// ---------------------------------------------------------------------------

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_ACK_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_ACK_H

#include "meshy/meshcore/detail/common.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

inline constexpr std::size_t kAckCrcSize             = 4;
inline constexpr std::size_t kAckPayloadMinBytes     = 4;
inline constexpr std::size_t kAckPayloadMaxBytes     = 5;   // largest form with defined content
inline constexpr std::size_t kAckUnsyncedCountOffset = 4;   // 5-byte form

// ---------------------------------------------------------------------------
// Strict 4-byte API.
//
// For callers building the standard 4-byte form, or checking that a
// payload is exactly that form.  Receive paths should use
// `decode_ack_lenient` instead: a receiver MUST accept the 5-byte
// room-server form and ignore anything past byte 5 (R4.Q3), which
// `decode_ack` deliberately rejects.
// ---------------------------------------------------------------------------

struct Ack {
    std::uint8_t crc[kAckCrcSize] = {};
};

// Exactly 4 bytes, else MalformedFrame.  `out` is reset first, so on
// failure it holds an all-zero CRC rather than a previous value.
inline Status decode_ack(const_byte_span payload, Ack& out) noexcept {
    out = Ack{};
    if (payload.size != kAckCrcSize) return Status::MalformedFrame;
    if (payload.data == nullptr)     return Status::InvalidArgument;
    std::memcpy(out.crc, payload.data, kAckCrcSize);
    return Status::Ok;
}

inline Status encode_ack(const Ack&   ack,
                         byte_span    out,
                         std::size_t* out_len = nullptr) noexcept {
    if (out.size < kAckCrcSize) return Status::BufferTooSmall;
    if (out.data == nullptr)    return Status::InvalidArgument;
    std::memcpy(out.data, ack.crc, kAckCrcSize);
    if (out_len) *out_len = kAckCrcSize;
    return Status::Ok;
}

// ---------------------------------------------------------------------------
// Length-aware decode for the receive path (R4.Q3).
//
// Accepts any payload of 4 bytes or more:
//
//   bytes 0..3   the ACK CRC (the §7 dedup key)
//   byte  4      unsynced_count, present iff payload_len >= 5
//   bytes 5..    ignored (R4.Q3 "Receivers ignore bytes past
//                payload_len = 5")
//
// Fewer than 4 bytes is MalformedFrame.  `out` is fully reset first,
// so a reused struct carries nothing from a previous decode.
//
// See the receive-flow example at the top of this header for where the
// call sits relative to early delivery and dedup.
// ---------------------------------------------------------------------------

struct AckDecoded {
    std::uint8_t  crc[kAckCrcSize]    = {};
    bool          has_unsynced_count  = false;   // true iff payload_len >= 5
    std::uint8_t  unsynced_count      = 0;       // valid only when above true
};

inline Status decode_ack_lenient(const_byte_span payload,
                                 AckDecoded&     out) noexcept {
    out = AckDecoded{};
    if (payload.size < kAckPayloadMinBytes) return Status::MalformedFrame;
    if (payload.data == nullptr)            return Status::InvalidArgument;
    std::memcpy(out.crc, payload.data, kAckCrcSize);
    if (payload.size > kAckUnsyncedCountOffset) {
        out.has_unsynced_count = true;
        out.unsynced_count     = payload.data[kAckUnsyncedCountOffset];
    }
    return Status::Ok;
}

// ---------------------------------------------------------------------------
// Encode helpers for the two ACK forms.
//
// `build_ack_payload`           — 4-byte standard ACK (CRC only).
// `build_keepalive_ack_payload` — 5-byte room-server KEEP_ALIVE ACK
//                                  (CRC || unsynced_count).
//
// Both write to a caller-owned span; both report bytes-written via
// out_len.  Use the right one for the use case; the codec layer does
// not auto-pick.
// ---------------------------------------------------------------------------

inline Status build_ack_payload(const std::uint8_t crc[kAckCrcSize],
                                byte_span          out,
                                std::size_t*       out_len = nullptr) noexcept {
    if (out.size < kAckCrcSize)                return Status::BufferTooSmall;
    if (out.data == nullptr || crc == nullptr) return Status::InvalidArgument;
    std::memcpy(out.data, crc, kAckCrcSize);
    if (out_len) *out_len = kAckCrcSize;
    return Status::Ok;
}

inline Status build_keepalive_ack_payload(const std::uint8_t crc[kAckCrcSize],
                                          std::uint8_t       unsynced_count,
                                          byte_span          out,
                                          std::size_t*       out_len = nullptr) noexcept {
    if (out.size < kAckPayloadMaxBytes)        return Status::BufferTooSmall;
    if (out.data == nullptr || crc == nullptr) return Status::InvalidArgument;
    std::memcpy(out.data, crc, kAckCrcSize);
    out.data[kAckUnsyncedCountOffset] = unsynced_count;
    if (out_len) *out_len = kAckPayloadMaxBytes;
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_ACK_H
