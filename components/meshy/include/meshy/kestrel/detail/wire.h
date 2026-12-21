// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/wire.h
//
// Kestrel v1 RFC-0002 26-byte wire header framing, strict pre-crypto
// validation, AAD immutable-header slicing, and relay hop decrement.
// Header-only, zero crypto library dependency.

#ifndef MESHY_KESTREL_DETAIL_WIRE_H
#define MESHY_KESTREL_DETAIL_WIRE_H

#include "meshy/kestrel/detail/common.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {

inline constexpr std::uint8_t  kProtocolVersion     = 0x1u;
inline constexpr std::size_t   kMutablePrefixLen    = 6;
inline constexpr std::size_t   kImmutableHeaderLen  = 20;
inline constexpr std::size_t   kHeaderLen           = kMutablePrefixLen + kImmutableHeaderLen;
inline constexpr std::size_t   kAeadTagLen          = 16;
inline constexpr std::size_t   kMaxLoraFrameLen     = 255;
inline constexpr std::size_t   kMaxBleFrameLen      = 512;
inline constexpr std::uint8_t  kMaxLoraHops         = 7;

inline constexpr std::uint8_t  kTransitViaBridge     = 0x01u;
inline constexpr std::uint8_t  kTransitFallbackFlood = 0x02u;
inline constexpr std::uint8_t  kTransitValidMask     = kTransitViaBridge | kTransitFallbackFlood;

inline constexpr std::uint8_t  kImmHopStartMask   = 0x07u;
inline constexpr std::uint8_t  kImmWantAck        = 0x08u;
inline constexpr std::uint8_t  kImmOkToBridge     = 0x10u;
inline constexpr std::uint8_t  kImmIsBroadcast    = 0x20u;

enum class FrameType : std::uint8_t {
    GroupData      = 0x0u,
    DmHandshake    = 0x1u,
    DmData         = 0x2u,
    BeaconIdentity = 0x3u,
    AckReceipt     = 0x4u,
    LinkControl    = 0x5u,
};

constexpr bool frame_type_from_nibble(std::uint8_t nibble, FrameType& out) noexcept {
    switch (nibble) {
        case 0x0u: out = FrameType::GroupData;      return true;
        case 0x1u: out = FrameType::DmHandshake;    return true;
        case 0x2u: out = FrameType::DmData;         return true;
        case 0x3u: out = FrameType::BeaconIdentity; return true;
        case 0x4u: out = FrameType::AckReceipt;     return true;
        case 0x5u: out = FrameType::LinkControl;    return true;
        default:   return false;
    }
}

struct FrameHeader {
    std::uint8_t  hop_limit     = 0;
    std::uint8_t  transit_flags = 0;
    std::uint16_t next_hop      = 0;
    std::uint16_t relay_id      = 0;
    FrameType     frame_type    = FrameType::GroupData;
    std::uint8_t  hop_start     = 0;
    bool          want_ack      = false;
    bool          ok_to_bridge  = false;
    bool          is_broadcast  = false;
    std::uint8_t  qos_class     = 0;
    std::uint8_t  src_id[8]     = {};
    std::uint8_t  dst_tag[4]    = {};
    std::uint16_t epoch         = 0;
    std::uint32_t seq           = 0;
};

struct Frame {
    FrameHeader     header;
    const_byte_span raw;
    const_byte_span immutable_header;
    const_byte_span body;
};

constexpr std::uint16_t node_handle(const std::uint8_t node_id[8]) noexcept {
    const std::uint16_t raw = static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(node_id[0]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(node_id[1]) << 8));
    return (raw == 0u) ? static_cast<std::uint16_t>(1u) : raw;
}

inline Status validate_header(const FrameHeader& h) noexcept {
    if (h.hop_limit > kMaxLoraHops || h.hop_start > kMaxLoraHops) {
        return Status::InvalidHopCounts;
    }
    if (h.hop_limit > h.hop_start) {
        return Status::InvalidHopCounts;
    }
    if ((h.transit_flags & static_cast<std::uint8_t>(~kTransitValidMask)) != 0u) {
        return Status::ReservedBitsSet;
    }
    if (h.qos_class > 3u) {
        return Status::ReservedBitsSet;
    }
    bool all_zero = true;
    bool all_ff   = true;
    for (std::size_t i = 0; i < 8; ++i) {
        if (h.src_id[i] != 0x00u) all_zero = false;
        if (h.src_id[i] != 0xFFu) all_ff   = false;
    }
    if (all_zero || all_ff) {
        return Status::InvalidSourceId;
    }
    if (h.epoch == 0u || h.seq == 0u) {
        return Status::ZeroReplayCounter;
    }
    switch (h.frame_type) {
        case FrameType::GroupData:
        case FrameType::BeaconIdentity:
            if (!h.is_broadcast) return Status::InvalidFieldCombination;
            break;
        case FrameType::DmHandshake:
        case FrameType::DmData:
            if (h.is_broadcast) return Status::InvalidFieldCombination;
            break;
        case FrameType::AckReceipt:
            if (h.is_broadcast || h.want_ack) return Status::InvalidFieldCombination;
            break;
        case FrameType::LinkControl:
            if (h.hop_start != 0u || h.hop_limit != 0u) return Status::InvalidFieldCombination;
            break;
    }
    return Status::Ok;
}

inline Status decode_header(const_byte_span frame, FrameHeader& out,
                            std::size_t max_mtu = kMaxLoraFrameLen) noexcept {
    if (frame.data == nullptr || frame.size < kHeaderLen || frame.size > max_mtu) {
        return Status::InvalidLength;
    }
    const std::uint8_t* b = frame.data;
    const std::uint8_t raw_hop = b[0];
    if ((raw_hop & 0xF0u) != 0u) {
        return Status::ReservedBitsSet;
    }
    const std::uint8_t ver_type = b[6];
    if (static_cast<std::uint8_t>(ver_type >> 4) != kProtocolVersion) {
        return Status::UnsupportedVersion;
    }
    FrameType ftype = FrameType::GroupData;
    if (!frame_type_from_nibble(static_cast<std::uint8_t>(ver_type & 0x0Fu), ftype)) {
        return Status::UnknownFrameType;
    }

    const std::uint8_t imm = b[7];
    FrameHeader parsed{};
    parsed.hop_limit     = raw_hop;
    parsed.transit_flags = b[1];
    parsed.next_hop      = read_le16(b + 2);
    parsed.relay_id      = read_le16(b + 4);
    parsed.frame_type    = ftype;
    parsed.hop_start     = static_cast<std::uint8_t>(imm & kImmHopStartMask);
    parsed.want_ack      = (imm & kImmWantAck) != 0u;
    parsed.ok_to_bridge  = (imm & kImmOkToBridge) != 0u;
    parsed.is_broadcast  = (imm & kImmIsBroadcast) != 0u;
    parsed.qos_class     = static_cast<std::uint8_t>((imm >> 6) & 0x03u);
    std::memcpy(parsed.src_id,  b + 8,  8);
    std::memcpy(parsed.dst_tag, b + 16, 4);
    parsed.epoch         = read_le16(b + 20);
    parsed.seq           = read_le32(b + 22);

    const Status st = validate_header(parsed);
    if (st != Status::Ok) return st;
    out = parsed;
    return Status::Ok;
}

inline Status encode_header(const FrameHeader& h, byte_span out) noexcept {
    const Status st = validate_header(h);
    if (st != Status::Ok) return st;
    if (out.data == nullptr || out.size < kHeaderLen) {
        return Status::BufferTooSmall;
    }
    const std::uint8_t imm = static_cast<std::uint8_t>(
        (h.hop_start & kImmHopStartMask) |
        (h.want_ack     ? kImmWantAck     : 0u) |
        (h.ok_to_bridge ? kImmOkToBridge  : 0u) |
        (h.is_broadcast ? kImmIsBroadcast : 0u) |
        static_cast<std::uint8_t>((h.qos_class & 0x03u) << 6));
    const std::uint8_t ver_type = static_cast<std::uint8_t>(
        (kProtocolVersion << 4) | static_cast<std::uint8_t>(h.frame_type));

    std::uint8_t* dst = out.data;
    dst[0] = h.hop_limit;
    dst[1] = h.transit_flags;
    write_le16(dst + 2, h.next_hop);
    write_le16(dst + 4, h.relay_id);
    dst[6] = ver_type;
    dst[7] = imm;
    std::memcpy(dst + 8,  h.src_id,  8);
    std::memcpy(dst + 16, h.dst_tag, 4);
    write_le16(dst + 20, h.epoch);
    write_le32(dst + 22, h.seq);
    return Status::Ok;
}

inline Status decode_frame(const_byte_span input, Frame& out,
                           std::size_t max_mtu = kMaxLoraFrameLen) noexcept {
    FrameHeader hdr{};
    const Status st = decode_header(input, hdr, max_mtu);
    if (st != Status::Ok) return st;
    out.header           = hdr;
    out.raw              = input;
    out.immutable_header = input.subspan(kMutablePrefixLen, kImmutableHeaderLen);
    out.body             = input.subspan(kHeaderLen, input.size - kHeaderLen);
    return Status::Ok;
}

inline Status build_relay(const_byte_span inbound, std::uint16_t my_relay_id,
                          std::uint16_t next_hop, std::uint8_t add_transit_flags,
                          byte_span out, std::size_t* out_len) noexcept {
    if (out_len != nullptr) *out_len = 0;
    FrameHeader hdr{};
    const Status st = decode_header(inbound, hdr, kMaxBleFrameLen);
    if (st != Status::Ok) return st;
    if (hdr.hop_limit == 0u) return Status::InvalidHopCounts;
    if ((add_transit_flags & static_cast<std::uint8_t>(~kTransitValidMask)) != 0u) {
        return Status::ReservedBitsSet;
    }
    if (out.data == nullptr || out.size < inbound.size) {
        return Status::BufferTooSmall;
    }
    std::memmove(out.data, inbound.data, inbound.size);
    out.data[0] = static_cast<std::uint8_t>(hdr.hop_limit - 1u);
    out.data[1] = static_cast<std::uint8_t>(hdr.transit_flags | add_transit_flags);
    write_le16(out.data + 2, next_hop);
    write_le16(out.data + 4, my_relay_id);
    if (out_len != nullptr) *out_len = inbound.size;
    return Status::Ok;
}

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_WIRE_H
