// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/pipeline.h
//
// §18 receive-pipeline decision helpers and the in-place frame
// mutators used to forward.  Allocation-free; no helper here mutates a
// dedup table except `mark_seen`.
//
// The full §18 receive pipeline is part data-plane (frame validation,
// head-match, transport-scope filtering, dedup, forwarding rules) and
// part radio-timing policy (score delay, retransmit jitter, CSMA,
// duty cycle).  The timing parts depend on the host's radio stack and
// are left to the integrator; the data-plane parts are here.
//
// Helpers, in §18 order:
//
//   step 1   decode_frame (wire.h), then is_flood_trace_drop():
//            a non-direct TRACE is released silently (R3.Q2).
//   step 3   trace_role() / prepare_trace_forward(): a direct TRACE is
//            delivered (Destination), forwarded with this node's SNR
//            appended (Relay), or released (NotForMe / Invalid).
//   step 4   direct_route_role() returns Destination / Drop for a
//            zero-hop-only CONTROL (§11.14).
//   step 5   is_direct_ack_early_delivery(): an in-flight direct ACK
//            goes to the application unconditionally (R1.E1, R3.Q1).
//            direct_route_role() + mark_seen() + prepare_direct_forward():
//            pop self off the head of the path and retransmit.
//   step 6   matches_any_transport_scope(): scoped-flood filter.
//   step 7   payload dispatch (payload_*.h), gated on already_seen().
//   step 8   should_forward_flood() + prepare_flood_forward(): append
//            self to the path and retransmit.
//   step 9   mark_seen(): record the packet hash or ACK CRC.
//
// Intended receive sequence (`buf` a writable buffer of `cap` bytes,
// cap >= kMaxFrameSize, holding the `len` received bytes; `h` the
// packet hash; `seen`/`acks` the PacketHashDedup/AckCrcDedup; `fwd` the
// role's forwarding policy, §15):
//
//     Frame f;
//     if (decode_frame({buf, len}, f) != Status::Ok) return;        // 1
//     if (is_flood_trace_drop(f)) return;                           // 1, R3.Q2
//     std::uint8_t h[8];
//     if (packet_hash(f, h) != Status::Ok) return;                  // no hash, no dedup: drop
//     // (2: score-delay scheduling for floods, integrator's job)
//
//     if (f.payload_type == TRACE) {                                // 3
//         // Dedup by packet hash, which for TRACE includes the cursor
//         // (§7 step 3), so each hop position is a distinct packet.
//         switch (trace_role(f, self_pk)) {
//         case TraceRole::Destination:
//             if (!mark_seen(f, h, seen, acks)) deliver_trace(f);
//             break;
//         case TraceRole::Relay:
//             if (fwd && !mark_seen(f, h, seen, acks) &&
//                 prepare_trace_forward({buf, cap}, &len, self_pk, my_snr_x4)
//                     == Status::Ok) retransmit(buf, len);
//             break;
//         case TraceRole::NotForMe:
//         case TraceRole::Invalid:  break;                         // release
//         }
//         return;
//     }
//
//     const DirectRouteRole role = direct_route_role(f, self_pk);   // 4, 5
//     if (role == DirectRouteRole::Drop) return;                    // 4
//     if (role == DirectRouteRole::Relay || role == DirectRouteRole::OffPath) {
//         if (is_direct_ack_early_delivery(f)) deliver_ack(f);      // 5, no dedup
//         if (role == DirectRouteRole::Relay && fwd &&
//             !mark_seen(f, h, seen, acks) &&
//             prepare_direct_forward({buf, cap}, &len) == Status::Ok)
//             retransmit(buf, len);
//         return;                                                   // 5: release
//     }
//     // Destination and NotDirect continue to steps 6..9.
//
//     if (!matches_any_transport_scope(f, keys, n)) return;         // 6
//     if (!already_seen(f, h, seen, acks)) dispatch(f);             // 7
//     const bool flood_on =                                         // 8
//         should_forward_flood(f, fwd && !do_not_retransmit, h, seen, acks);
//     mark_seen(f, h, seen, acks);                                  // 9
//     if (flood_on &&
//         prepare_flood_forward({buf, cap}, &len, self_pk) == Status::Ok)
//         retransmit(buf, len);                                     // 8
//
// `f` points into `buf`; once a prepare_*_forward call succeeds the
// buffer holds the forwarded frame and `f` must not be used again.
// That is why step 9's mark_seen comes before the step-8 rewrite above:
// for an ACK it reads the CRC through `f.payload`, which the rewrite
// moves.
//
// The prepare_*_forward mutators validate the whole frame (by running
// decode_frame on it) before moving any byte, and leave the buffer and
// `*frame_len_io` untouched on every error.

#ifndef MESHY_MESHCORE_DETAIL_PIPELINE_H
#define MESHY_MESHCORE_DETAIL_PIPELINE_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/dedup.h"
#include "meshy/meshcore/detail/payload_ack.h"
#include "meshy/meshcore/detail/payload_control.h"
#include "meshy/meshcore/detail/payload_trace.h"
#include "meshy/meshcore/detail/transport_code.h"
#include "meshy/meshcore/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

namespace detail {

constexpr bool frame_is_type(const Frame& f, PayloadType t) noexcept {
    return f.payload_type == static_cast<std::uint8_t>(t);
}

// §11.14: a CONTROL frame that must never be relayed.  A CONTROL frame
// with an empty payload has no sub-type byte to classify; it is
// treated as zero-hop-only too, so it is never relayed either.
inline bool control_frame_is_zero_hop_only(const Frame& f) noexcept {
    if (!frame_is_type(f, PayloadType::Control)) return false;
    if (f.payload.size == 0 || f.payload.data == nullptr) return true;
    return control_is_zero_hop_only(f.payload.data[0]);
}

// §7: ACK frames whose payload carries a full CRC are keyed by it in
// the ACK-CRC ring.
inline bool frame_uses_ack_ring(const Frame& f) noexcept {
    return frame_is_type(f, PayloadType::Ack) &&
           f.payload.size >= kAckCrcSize && f.payload.data != nullptr;
}

// Common argument checks for the in-place mutators.  On success `f`
// holds a decode_frame view of the first *frame_len_io bytes of
// `frame_buf`.  Nothing is written to the buffer or the length.
inline Status validate_mutator_input(byte_span          frame_buf,
                                     const std::size_t* frame_len_io,
                                     Frame&             f) noexcept {
    if (frame_len_io == nullptr)           return Status::InvalidArgument;
    if (frame_buf.data == nullptr)         return Status::InvalidArgument;
    if (*frame_len_io > frame_buf.size)    return Status::InvalidArgument;
    if (*frame_len_io > kMaxFrameSize)     return Status::InvalidArgument;
    return decode_frame(const_byte_span{ frame_buf.data, *frame_len_io }, f);
}

// Offset of the path field in a frame decode_frame accepted.
inline std::size_t path_offset(const Frame& f) noexcept {
    return kHeaderSize +
           (f.has_transport_codes ? kTransportCodesSize : 0u) +
           kPathLengthByteSize;
}

}  // namespace detail

// -----------------------------------------------------------------------
// §18 step 1, R3.Q2: receivers MUST silently drop TRACE packets with a
// non-direct route type.
//
// Returns true iff this frame is a TRACE that is not direct-routed and
// must be released before any payload processing.
// -----------------------------------------------------------------------

inline bool is_flood_trace_drop(const Frame& f) noexcept {
    if (!detail::frame_is_type(f, PayloadType::Trace)) return false;
    return !is_direct(static_cast<RouteType>(f.route_type));
}

// -----------------------------------------------------------------------
// §7 dedup: which ring, which key.
//
// An ACK frame whose payload is at least 4 bytes is keyed by its first
// 4 payload bytes (the CRC) in the ACK-CRC ring, so the 4-byte and the
// 5-byte form of the same ACK (R4.Q3) are one entry.  Every other
// frame, including an ACK shorter than 4 bytes and a MULTIPART, is
// keyed by its 8-byte packet hash in the packet-hash ring.  (A
// MULTIPART carrying an ACK is processed as a synthetic single ACK,
// §11.13: the caller gets its CRC from decode_multipart_ack and checks
// and marks that in the ACK-CRC ring directly.)
//
// `packet_hash` must point to the frame's 8-byte packet hash
// (packet_hash() in wire.h).  It is not read for an ACK-ring frame.  If
// it is null for a packet-ring frame there is no key, and both helpers
// answer "seen" so that nothing is processed or forwarded on its
// account; mark_seen then records nothing.
// -----------------------------------------------------------------------

inline bool already_seen(const Frame&           f,
                         const std::uint8_t     packet_hash[8],
                         const PacketHashDedup& seen,
                         const AckCrcDedup&     acks) noexcept {
    if (detail::frame_uses_ack_ring(f)) return acks.contains(f.payload.data);
    if (packet_hash == nullptr) return true;
    return seen.contains(packet_hash);
}

// §18 step 9 (and §19 step 4 for a node's own transmissions).  Records
// the frame's key in its ring.  Returns true if it was already present
// (in which case nothing changes), false if it was newly recorded.
inline bool mark_seen(const Frame&       f,
                      const std::uint8_t packet_hash[8],
                      PacketHashDedup&   seen,
                      AckCrcDedup&       acks) noexcept {
    if (detail::frame_uses_ack_ring(f)) return acks.check_and_mark(f.payload.data);
    if (packet_hash == nullptr) return true;
    return seen.check_and_mark(packet_hash);
}

// -----------------------------------------------------------------------
// §18 step 5, R1.E1, R3.Q1: ACK early delivery.
//
// True for a direct-routed ACK with hop_count > 0 and a payload of at
// least 4 bytes (R1.E1 "basic length validity").  Such an ACK is handed
// to the local application unconditionally: before, and regardless of,
// the ACK-CRC ring and this node's position on the path.  The handler
// must be idempotent on the CRC.  The ring governs only the forwarding
// decision.  A direct ACK with hop_count == 0 is not early-delivered;
// it goes through normal dispatch and is dedup-gated there (R1.E1).
// -----------------------------------------------------------------------

inline bool is_direct_ack_early_delivery(const Frame& f) noexcept {
    if (!detail::frame_is_type(f, PayloadType::Ack)) return false;
    if (!is_direct(static_cast<RouteType>(f.route_type))) return false;
    if (hop_count_from_path_byte(f.path_length_byte) == 0) return false;
    return f.payload.size >= kAckCrcSize;
}

// -----------------------------------------------------------------------
// §18 steps 4 and 5: direct-route head-match.
// -----------------------------------------------------------------------

enum class DirectRouteRole : std::uint8_t {
    Destination,   // hop_count == 0: this packet has reached its target
    Relay,         // first path entry matches self: pop & forward
    OffPath,       // first path entry doesn't match self: release
    NotDirect,     // not direct-routed, or TRACE (use trace_role)
    Drop,          // must be neither processed nor forwarded
};

// TRACE returns NotDirect: its path field is an SNR log, not a list of
// node hashes (§11.12); use trace_role() instead.
//
// A zero-hop-only CONTROL (§11.14, see payload_control.h) returns
// Destination when hop_count == 0 and Drop otherwise: §18 step 4
// "process locally only if hop_count == 0.  Never forward such CONTROL
// packets."
//
// `self_pk` null, or a path field too short for one entry (possible
// only for a hand-built Frame), is treated as "not me": OffPath.
inline DirectRouteRole direct_route_role(const Frame&        f,
                                          const std::uint8_t  self_pk[32]) noexcept {
    const RouteType rt = static_cast<RouteType>(f.route_type);
    if (!is_direct(rt)) return DirectRouteRole::NotDirect;
    if (detail::frame_is_type(f, PayloadType::Trace)) return DirectRouteRole::NotDirect;

    const std::uint8_t hop_count = hop_count_from_path_byte(f.path_length_byte);

    if (detail::control_frame_is_zero_hop_only(f)) {
        return hop_count == 0 ? DirectRouteRole::Destination : DirectRouteRole::Drop;
    }
    if (hop_count == 0) return DirectRouteRole::Destination;

    const std::uint8_t hash_size =
        hash_size_for_code(size_code_from_path_byte(f.path_length_byte));
    if (self_pk == nullptr || f.path.data == nullptr || hash_size == 0 ||
        f.path.size < hash_size) {
        return DirectRouteRole::OffPath;
    }
    if (path_match_first(f.path.data, f.path_length_byte, self_pk)) {
        return DirectRouteRole::Relay;
    }
    return DirectRouteRole::OffPath;
}

// -----------------------------------------------------------------------
// §18 step 6: transport-scope filtering.
// -----------------------------------------------------------------------

// Iterate over a list of 16-byte transport keys; return true iff any
// of them produces a transport_code_1 matching the frame's.  Caller
// passes a contiguous array of `key_count` keys, each `kTransportKeySize`
// bytes long, packed back-to-back.
//
// Returns true for unscoped frames (route_type 1 or 2): transport scope
// never filters those.  For a scoped frame, a null `keys` matches
// nothing, and a derived code of 0x0000 (which compute_transport_code
// returns only for an oversize payload, never as a real code, §10.2)
// never matches, even a frame whose transport_code_1 is 0x0000.
inline bool matches_any_transport_scope(const Frame&        f,
                                         const std::uint8_t* keys,
                                         std::size_t         key_count) noexcept {
    if (!has_transport_codes(static_cast<RouteType>(f.route_type))) return true;
    if (keys == nullptr) return false;
    for (std::size_t i = 0; i < key_count; ++i) {
        const std::uint16_t code = compute_transport_code(
            keys + i * kTransportKeySize,
            f.payload_type,
            f.payload);
        if (code == kTransportCodeReservedLow) continue;
        if (code == f.transport_code_1) return true;
    }
    return false;
}

// -----------------------------------------------------------------------
// §18 step 8: flood-forwarding decision.
// -----------------------------------------------------------------------

// Returns true iff this flood packet should be re-broadcast.  The
// caller passes the frame's packet hash and both dedup rings; this
// function reads them and does not mark anything (that is step 9,
// mark_seen).
//
// False when any of these holds:
//   - not a flood route type (§18 step 8 is flood-only, R1.E2);
//   - `forwarding_allowed` is false.  Pass false for a role that does
//     not forward (§15, e.g. a companion) and also when the packet
//     carries the reference's in-memory "do not retransmit" marker
//     (§18 step 8, §21: set after the node consumed a packet addressed
//     to itself);
//   - TRACE (R3.Q2: a flood TRACE is silently dropped);
//   - RAW_CUSTOM (§11.15: "relays do not flood RAW_CUSTOM packets");
//   - zero-hop-only CONTROL, or CONTROL with an empty payload (§11.14:
//     "MUST be sent zero-hop direct; relays MUST drop them rather than
//     forward");
//   - an ACK shorter than 4 bytes (no CRC to deduplicate on, §7);
//   - already_seen(): the packet hash, or for an ACK the CRC, is in its
//     ring (§7, §8.1), so a 4-byte and a 5-byte ACK with the same CRC
//     are one ACK;
//   - the path has no room for one more hop: reserved size code,
//     hop_count already 63, or (hop_count + 1) × hash_size > 64 (§8.1).
inline bool should_forward_flood(const Frame&            f,
                                  bool                    forwarding_allowed,
                                  const std::uint8_t      packet_hash[8],
                                  const PacketHashDedup&  seen,
                                  const AckCrcDedup&      acks) noexcept {
    const RouteType rt = static_cast<RouteType>(f.route_type);
    if (!is_flood(rt)) return false;
    if (!forwarding_allowed) return false;

    if (detail::frame_is_type(f, PayloadType::Trace))     return false;
    if (detail::frame_is_type(f, PayloadType::RawCustom)) return false;
    if (detail::control_frame_is_zero_hop_only(f))        return false;
    if (detail::frame_is_type(f, PayloadType::Ack) &&
        f.payload.size < kAckCrcSize) {
        return false;
    }

    if (already_seen(f, packet_hash, seen, acks)) return false;

    const std::uint8_t hop_count = hop_count_from_path_byte(f.path_length_byte);
    const std::uint8_t hash_size =
        hash_size_for_code(size_code_from_path_byte(f.path_length_byte));
    if (hash_size == 0) return false;
    if (hop_count >= kMaxHopCount) return false;
    const std::size_t need = (static_cast<std::size_t>(hop_count) + 1u) *
                              static_cast<std::size_t>(hash_size);
    if (need > kMaxPath) return false;

    return true;
}

// -----------------------------------------------------------------------
// In-place frame mutators used when forwarding.
//
// Each takes the received frame as `frame_buf` (the writable buffer,
// `frame_buf.size` its capacity) plus `*frame_len_io` (how many leading
// bytes are the frame).  On success the buffer holds the forwarded
// frame and `*frame_len_io` its new length.
//
// Every one first checks its arguments and runs decode_frame over the
// first *frame_len_io bytes; the route type, transport codes and
// offsets all come from that decode, never from the caller.  On any
// error the buffer and *frame_len_io are left exactly as they were.
//
// Common errors:
//   InvalidArgument  frame_len_io or frame_buf.data null,
//                    *frame_len_io > frame_buf.size, or
//                    *frame_len_io > 255
//   (decode_frame's status, unchanged)
//                    the bytes are not a valid frame: MalformedFrame,
//                    BufferTooSmall (< 2 bytes), UnsupportedVersion,
//                    ReservedSizeCode, PathTooLong, PayloadTooLong
// -----------------------------------------------------------------------

// §8.2 / §9 pop-first, §18 step 5: remove this relay's entry (the
// first hash_size bytes of the path) and decrement hop_count.  The
// frame shrinks by hash_size bytes.  The caller has already decided,
// with direct_route_role() == Relay, that the head entry is its own.
//
// Further errors (all InvalidArgument):
//   - not direct-routed (route type 0 or 1)
//   - TRACE: its path-length byte is a raw cursor and its path field is
//     an SNR log; use prepare_trace_forward
//   - zero-hop-only or empty CONTROL (§11.14: never forwarded)
//   - hop_count == 0: the frame is at its destination, nothing to pop
inline Status prepare_direct_forward(byte_span    frame_buf,
                                     std::size_t* frame_len_io) noexcept {
    Frame f;
    const Status vs = detail::validate_mutator_input(frame_buf, frame_len_io, f);
    if (vs != Status::Ok) return vs;

    if (detail::frame_is_type(f, PayloadType::Trace))          return Status::InvalidArgument;
    if (!is_direct(static_cast<RouteType>(f.route_type)))      return Status::InvalidArgument;
    if (detail::control_frame_is_zero_hop_only(f))             return Status::InvalidArgument;

    const std::uint8_t plb       = f.path_length_byte;
    const std::uint8_t hop_count = hop_count_from_path_byte(plb);
    const std::uint8_t size_code = size_code_from_path_byte(plb);
    const std::size_t  hash_size = hash_size_for_code(size_code);
    if (hop_count == 0) return Status::InvalidArgument;

    // decode_frame proved: path_off + hop_count × hash_size <= len, and
    // hash_size is 1..3 (code 3 was refused).  With hop_count >= 1 the
    // bytes after the popped entry, len - path_off - hash_size, are
    // therefore non-negative.
    const std::size_t len      = *frame_len_io;
    const std::size_t path_off = detail::path_offset(f);
    const std::size_t tail     = len - path_off - hash_size;

    if (tail > 0) {
        std::memmove(frame_buf.data + path_off,
                     frame_buf.data + path_off + hash_size,
                     tail);
    }
    frame_buf.data[path_off - kPathLengthByteSize] = pack_path_length_byte(
        static_cast<std::uint8_t>(hop_count - 1u), size_code);
    *frame_len_io = len - hash_size;
    return Status::Ok;
}

// §8.1 / §9 append, §18 step 8: write the first hash_size bytes of
// `self_pk` after the last path entry, increment hop_count (keeping the
// size code, §6.5) and move the payload right.  The frame grows by
// hash_size bytes.
//
// Further errors:
//   InvalidArgument   `self_pk` null; not flood-routed (route type 2
//                     or 3); or a frame should_forward_flood never
//                     forwards for what it is: TRACE (R3.Q2), RAW_CUSTOM
//                     (§11.15), zero-hop-only or empty CONTROL
//                     (§11.14), ACK shorter than 4 bytes
//   HopCountOverflow  hop_count is already 63 (§6.4 6-bit field)
//   PathTooLong       (hop_count + 1) × hash_size > 64 (§6.5, §8.1)
//   BufferTooSmall    frame_buf.size cannot hold the longer frame
inline Status prepare_flood_forward(byte_span          frame_buf,
                                    std::size_t*       frame_len_io,
                                    const std::uint8_t self_pk[32]) noexcept {
    if (self_pk == nullptr) return Status::InvalidArgument;
    Frame f;
    const Status vs = detail::validate_mutator_input(frame_buf, frame_len_io, f);
    if (vs != Status::Ok) return vs;

    if (!is_flood(static_cast<RouteType>(f.route_type)))  return Status::InvalidArgument;
    if (detail::frame_is_type(f, PayloadType::Trace))     return Status::InvalidArgument;
    if (detail::frame_is_type(f, PayloadType::RawCustom)) return Status::InvalidArgument;
    if (detail::control_frame_is_zero_hop_only(f))        return Status::InvalidArgument;
    if (detail::frame_is_type(f, PayloadType::Ack) &&
        f.payload.size < kAckCrcSize) {
        return Status::InvalidArgument;
    }

    const std::uint8_t plb       = f.path_length_byte;
    const std::uint8_t hop_count = hop_count_from_path_byte(plb);
    const std::uint8_t size_code = size_code_from_path_byte(plb);
    const std::size_t  hash_size = hash_size_for_code(size_code);
    if (hop_count >= kMaxHopCount) return Status::HopCountOverflow;

    const std::size_t old_path_bytes = f.path.size;   // hop_count × hash_size
    if (old_path_bytes + hash_size > kMaxPath) return Status::PathTooLong;

    const std::size_t len     = *frame_len_io;
    const std::size_t new_len = len + hash_size;
    // Unreachable given the limits above (header 1 + codes 4 + path-length
    // byte 1 + path <= 64 + payload <= 184 = 254); kept as a guard on the
    // radio MTU.
    if (new_len > kMaxFrameSize)  return Status::InvalidArgument;
    if (new_len > frame_buf.size) return Status::BufferTooSmall;

    const std::size_t tail_off   = detail::path_offset(f) + old_path_bytes;
    const std::size_t tail_bytes = f.payload.size;    // == len - tail_off
    if (tail_bytes > 0) {
        std::memmove(frame_buf.data + tail_off + hash_size,
                     frame_buf.data + tail_off,
                     tail_bytes);
    }
    std::memcpy(frame_buf.data + tail_off, self_pk, hash_size);
    frame_buf.data[detail::path_offset(f) - kPathLengthByteSize] =
        pack_path_length_byte(static_cast<std::uint8_t>(hop_count + 1u), size_code);
    *frame_len_io = new_len;
    return Status::Ok;
}

// -----------------------------------------------------------------------
// §18 step 3, §11.12: TRACE relay step.
// -----------------------------------------------------------------------

enum class TraceRole : std::uint8_t {
    Destination,   // cursor has reached the end of the forward path: deliver
    Relay,         // next forward-path entry is this node: append SNR, forward
    NotForMe,      // next entry is someone else: release silently
    Invalid,       // not a direct TRACE with a valid TRACE payload: release
};

// Invalid unless the frame is TRACE, direct-routed (§11.12 "TRACE
// packets always travel direct-routed"), its path field holds exactly
// `path_length_byte` bytes (always true after decode_frame), and its
// payload is accepted by decode_trace_payload.  Then, in §11.12 order:
// Destination when trace_at_destination (step 5), Relay when
// trace_match_next matches `self_pk` (step 6), otherwise NotForMe.  A
// null `self_pk` matches nothing.
inline TraceRole trace_role(const Frame&        f,
                            const std::uint8_t  self_pk[32]) noexcept {
    if (!detail::frame_is_type(f, PayloadType::Trace))      return TraceRole::Invalid;
    if (!is_direct(static_cast<RouteType>(f.route_type)))   return TraceRole::Invalid;
    if (f.path.size != static_cast<std::size_t>(f.path_length_byte)) return TraceRole::Invalid;

    TracePayload tp;
    if (decode_trace_payload(f.payload, tp) != Status::Ok) return TraceRole::Invalid;

    if (trace_at_destination(f.path_length_byte, tp)) return TraceRole::Destination;
    if (self_pk != nullptr && trace_match_next(f.path_length_byte, tp, self_pk)) {
        return TraceRole::Relay;
    }
    return TraceRole::NotForMe;
}

// §11.12 mutation at a relay, R1.C2: append `snr_x4` (this node's SNR
// of the received packet × 4, clamped to int8 by the caller) as one
// byte at the end of the SNR log and increment the raw path-length
// cursor.  The SNR log is the path field, which sits *before* the
// payload, so the payload moves right by one byte; the payload bytes
// themselves are unchanged.  The frame grows by exactly one byte.
//
// Further errors:
//   DropAsNotForMe   trace_role is NotForMe
//   InvalidArgument  `self_pk` null; trace_role is Destination (deliver,
//                    do not forward) or Invalid (not a direct TRACE with
//                    a valid TRACE payload, which includes every
//                    non-TRACE frame)
//   PathTooLong      the SNR log would exceed 64 bytes (§6.5, §11.12)
//   BufferTooSmall   frame_buf.size cannot hold the longer frame
inline Status prepare_trace_forward(byte_span          frame_buf,
                                    std::size_t*       frame_len_io,
                                    const std::uint8_t self_pk[32],
                                    std::int8_t        snr_x4) noexcept {
    if (self_pk == nullptr) return Status::InvalidArgument;
    Frame f;
    const Status vs = detail::validate_mutator_input(frame_buf, frame_len_io, f);
    if (vs != Status::Ok) return vs;

    switch (trace_role(f, self_pk)) {
        case TraceRole::Relay:       break;
        case TraceRole::NotForMe:    return Status::DropAsNotForMe;
        case TraceRole::Destination: return Status::InvalidArgument;
        case TraceRole::Invalid:     return Status::InvalidArgument;
    }

    const std::size_t cursor = f.path_length_byte;      // == f.path.size
    if (cursor + 1u > kMaxPath) return Status::PathTooLong;

    const std::size_t len     = *frame_len_io;
    const std::size_t new_len = len + 1u;
    // Unreachable given the limit above (header 1 + codes 4 + cursor 1 +
    // SNR log <= 63 + payload <= 184 = 253 before the append); kept as a
    // guard on the radio MTU.
    if (new_len > kMaxFrameSize)  return Status::InvalidArgument;
    if (new_len > frame_buf.size) return Status::BufferTooSmall;

    const std::size_t path_off  = detail::path_offset(f);
    const std::size_t insert_at = path_off + cursor;    // end of SNR log
    const std::size_t tail      = f.payload.size;       // == len - insert_at
    if (tail > 0) {
        std::memmove(frame_buf.data + insert_at + 1u,
                     frame_buf.data + insert_at,
                     tail);
    }
    frame_buf.data[insert_at] = static_cast<std::uint8_t>(snr_x4);
    frame_buf.data[path_off - kPathLengthByteSize] =
        static_cast<std::uint8_t>(cursor + 1u);
    *frame_len_io = new_len;
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PIPELINE_H
