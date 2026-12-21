// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/piconet.h
//
// Kestrel v1 RFC-0006 §3 encrypted BLE piconet wire framing (`KS-BLE-1`):
// deterministic BLAKE2s-128 GATT UUIDs, 40-byte KS_PICONET_INFO discovery
// record codec, and 4-byte chunk framer / reassembler. Header-only, zero heap.

#ifndef MESHY_KESTREL_DETAIL_PICONET_H
#define MESHY_KESTREL_DETAIL_PICONET_H

#include "meshy/kestrel/detail/common.h"
#include "meshy/kestrel/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {

inline constexpr std::uint8_t  kBleProtoVersion        = 0x01u;
inline constexpr std::size_t   kBleChunkHdrLen         = 4u;
inline constexpr std::size_t   kBleMinAttPayload       = 20u;
inline constexpr std::uint64_t kBleReassemblyTimeoutMs = 2000u;
inline constexpr std::size_t   kPiconetInfoLen         = 40u;

inline constexpr std::uint8_t kBleServiceUuid[16] = {
    0x61, 0x00, 0x6c, 0x13, 0xf5, 0xe0, 0x44, 0x62,
    0xa5, 0xb0, 0x41, 0x42, 0x25, 0x8f, 0x33, 0x3c,
};
inline constexpr std::uint8_t kBleTxUuid[16] = {
    0x20, 0x68, 0x04, 0xd9, 0x4d, 0xff, 0x42, 0x67,
    0xb2, 0x3b, 0x33, 0xdb, 0xa0, 0x03, 0xc9, 0xa5,
};
inline constexpr std::uint8_t kBleRxUuid[16] = {
    0x19, 0x6f, 0xb5, 0xe0, 0x40, 0x54, 0x44, 0x60,
    0x8d, 0x73, 0x85, 0x57, 0x0c, 0x63, 0xfe, 0xed,
};
inline constexpr std::uint8_t kBleInfoUuid[16] = {
    0x0e, 0x58, 0x73, 0xc9, 0xe0, 0x74, 0x4d, 0xa4,
    0x95, 0xf1, 0x91, 0x96, 0x45, 0x64, 0x9b, 0x10,
};

inline constexpr std::uint16_t kRoleFlagHandheld      = static_cast<std::uint16_t>(1u << 0);
inline constexpr std::uint16_t kRoleFlagRouter        = static_cast<std::uint16_t>(1u << 1);
inline constexpr std::uint16_t kRoleFlagGateway       = static_cast<std::uint16_t>(1u << 2);
inline constexpr std::uint16_t kRoleFlagBridgeEnabled = static_cast<std::uint16_t>(1u << 3);
inline constexpr std::uint16_t kRoleFlagLescRequired  = static_cast<std::uint16_t>(1u << 4);

enum class BleChannel : std::uint8_t {
    KestrelWire    = 0u,
    CompanionNoise = 1u,
};

struct PiconetInfoRecord {
    std::uint8_t  proto_ver      = kBleProtoVersion;
    std::uint8_t  node_id[8]     = {};
    std::uint16_t role_flags     = 0u;
    std::uint32_t gw_family_mask = 0u;
    std::uint16_t max_frame_len  = static_cast<std::uint16_t>(kMaxLoraFrameLen);
};

inline Status encode_piconet_info(const PiconetInfoRecord& rec, byte_span out) noexcept {
    if (out.data == nullptr || out.size < kPiconetInfoLen) return Status::BufferTooSmall;
    if (rec.max_frame_len < kHeaderLen || rec.max_frame_len > kMaxBleFrameLen) {
        return Status::InvalidLength;
    }
    std::memset(out.data, 0, kPiconetInfoLen);
    out.data[0] = rec.proto_ver;
    std::memcpy(out.data + 1, rec.node_id, 8);
    write_le16(out.data + 9,  rec.role_flags);
    write_le32(out.data + 11, rec.gw_family_mask);
    write_le16(out.data + 15, rec.max_frame_len);
    return Status::Ok;
}

inline Status decode_piconet_info(const_byte_span raw, PiconetInfoRecord& out) noexcept {
    if (raw.data == nullptr || raw.size != kPiconetInfoLen) return Status::InvalidLength;
    if (raw[0] != kBleProtoVersion) return Status::UnsupportedVersion;
    const std::uint16_t max_len = read_le16(raw.data + 15);
    if (max_len < kHeaderLen || max_len > kMaxBleFrameLen) return Status::InvalidLength;
    PiconetInfoRecord parsed{};
    parsed.proto_ver = raw[0];
    std::memcpy(parsed.node_id, raw.data + 1, 8);
    parsed.role_flags     = read_le16(raw.data + 9);
    parsed.gw_family_mask = read_le32(raw.data + 11);
    parsed.max_frame_len  = max_len;
    out = parsed;
    return Status::Ok;
}

class BleChunkFramer {
public:
    Status init(BleChannel chan, std::uint8_t msg_seq, const_byte_span frame,
                std::size_t att_payload_cap) noexcept {
        if (att_payload_cap < kBleMinAttPayload) return Status::BleMtuTooSmall;
        if (frame.data == nullptr || frame.size == 0 || frame.size > kMaxBleFrameLen) {
            return Status::InvalidLength;
        }
        chan_        = chan;
        msg_seq_     = msg_seq;
        frame_       = frame;
        offset_      = 0;
        max_payload_ = att_payload_cap - kBleChunkHdrLen;
        ready_       = true;
        return Status::Ok;
    }

    // Writes the next chunk into `out`. Sets `*written = 0` when complete.
    Status next_chunk(byte_span out, std::size_t* written) noexcept {
        if (written != nullptr) *written = 0;
        if (!ready_ || offset_ >= frame_.size) return Status::Ok;
        const std::size_t rem  = frame_.size - offset_;
        const std::size_t take = (rem < max_payload_) ? rem : max_payload_;
        const std::size_t need = kBleChunkHdrLen + take;
        if (out.data == nullptr || out.size < need) return Status::BufferTooSmall;

        const bool is_start = (offset_ == 0);
        const bool is_end   = (offset_ + take >= frame_.size);
        const std::uint8_t flags = static_cast<std::uint8_t>(
            (is_start ? 0x01u : 0x00u) |
            (is_end   ? 0x02u : 0x00u) |
            static_cast<std::uint8_t>((static_cast<std::uint8_t>(chan_) & 0x03u) << 2));
        const std::uint16_t field = is_start
            ? static_cast<std::uint16_t>(frame_.size)
            : static_cast<std::uint16_t>(offset_);

        out.data[0] = flags;
        out.data[1] = msg_seq_;
        write_le16(out.data + 2, field);
        std::memcpy(out.data + kBleChunkHdrLen, frame_.data + offset_, take);
        offset_ += take;
        if (written != nullptr) *written = need;
        return Status::Ok;
    }

private:
    BleChannel      chan_        = BleChannel::KestrelWire;
    std::uint8_t    msg_seq_     = 0;
    const_byte_span frame_{};
    std::size_t     offset_      = 0;
    std::size_t     max_payload_ = 0;
    bool            ready_       = false;
};

struct BleCompletedFrame {
    BleChannel  chan    = BleChannel::KestrelWire;
    std::uint8_t msg_seq = 0;
    std::size_t len     = 0;
};

class BleChunkReassembler {
public:
    BleChunkReassembler() noexcept = default;
    ~BleChunkReassembler() noexcept { reset(); }

    void reset() noexcept {
        active_ = false;
        expected_len_ = 0;
        received_len_ = 0;
        started_ms_ = 0;
        secure_zero(buf_, sizeof buf_);
    }

    // Push a single `KS-BLE-1` chunk. If a full frame completes, copies it
    // into `out_frame`, sets `*completed = true`, and fills `meta`.
    Status push_chunk(const_byte_span chunk, std::uint64_t now_ms,
                      byte_span out_frame, bool* completed,
                      BleCompletedFrame* meta) noexcept {
        if (completed != nullptr) *completed = false;
        if (chunk.data == nullptr || chunk.size <= kBleChunkHdrLen) {
            return Status::InvalidLength;
        }
        const std::uint8_t flags = chunk[0];
        if ((flags & 0xF0u) != 0u) return Status::BleInvalidFlags;
        const std::uint8_t chan_bits = static_cast<std::uint8_t>((flags >> 2) & 0x03u);
        if (chan_bits > 1u) return Status::BleInvalidFlags;
        const BleChannel chan = (chan_bits == 0u) ? BleChannel::KestrelWire : BleChannel::CompanionNoise;
        const bool is_start = (flags & 0x01u) != 0u;
        const bool is_end   = (flags & 0x02u) != 0u;
        const std::uint8_t seq   = chunk[1];
        const std::uint16_t val  = read_le16(chunk.data + 2);
        const const_byte_span payload = chunk.subspan(kBleChunkHdrLen, chunk.size - kBleChunkHdrLen);

        if (is_start) {
            reset();
            if (val == 0u || val > kMaxBleFrameLen || payload.size > val) {
                return Status::InvalidLength;
            }
            active_       = true;
            chan_         = chan;
            msg_seq_      = seq;
            expected_len_ = val;
            received_len_ = payload.size;
            started_ms_   = now_ms;
            std::memcpy(buf_, payload.data, payload.size);
        } else {
            if (!active_) return Status::BleUnexpectedChunk;
            if (now_ms >= started_ms_ && (now_ms - started_ms_) > kBleReassemblyTimeoutMs) {
                reset();
                return Status::BleReassemblyTimeout;
            }
            if (chan != chan_ || seq != msg_seq_ || val != received_len_) {
                reset();
                return Status::BleUnexpectedChunk;
            }
            if (payload.size > expected_len_ - received_len_) {
                reset();
                return Status::InvalidLength;
            }
            std::memcpy(buf_ + received_len_, payload.data, payload.size);
            received_len_ += payload.size;
        }

        if (is_end) {
            if (received_len_ != expected_len_) {
                reset();
                return Status::InvalidLength;
            }
            if (out_frame.data == nullptr || out_frame.size < expected_len_) {
                reset();
                return Status::BufferTooSmall;
            }
            std::memcpy(out_frame.data, buf_, expected_len_);
            if (meta != nullptr) {
                meta->chan    = chan_;
                meta->msg_seq = msg_seq_;
                meta->len     = expected_len_;
            }
            if (completed != nullptr) *completed = true;
            reset();
        }
        return Status::Ok;
    }

private:
    bool         active_       = false;
    BleChannel   chan_         = BleChannel::KestrelWire;
    std::uint8_t msg_seq_      = 0;
    std::size_t  expected_len_ = 0;
    std::size_t  received_len_ = 0;
    std::uint64_t started_ms_  = 0;
    std::uint8_t buf_[kMaxBleFrameLen] = {};
};

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_PICONET_H
