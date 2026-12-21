// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_multipart.h
//
// §11.13 MULTIPART codec.  A MULTIPART payload starts with a single
// "sub-header" byte:
//
//   bit 7..4: remaining_count (0..15)
//   bit 3..0: inner_payload_type (4 bits)
//
// The remainder of the payload is the body of `inner_payload_type`.
// The only defined inner type is ACK (`0x03`); its body is itself an
// ACK payload in one of the R4.Q3 forms (4-byte CRC, or 5-byte CRC ||
// unsynced_count).  §11.13: the receive path "reconstructs a synthetic
// 'single ACK' packet ... for purposes of dedup-table lookup, then
// processes it as a normal ACK".  `decode_multipart_ack` produces that
// synthetic ACK; its `crc` is the key the caller checks and marks in
// the ACK-CRC ring (AckCrcDedup), exactly as for a standalone ACK.
//
// MULTIPART ACKs are sent direct (with the path from the original
// flood packet's accumulated path), spaced ~300 ms apart, and serve
// as redundant ACKs to improve delivery reliability over lossy
// routes.  They are opt-in on the sending side (R4.Q6).

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_MULTIPART_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_MULTIPART_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/payload_ack.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

// The inner type that §11.13 defines: PAYLOAD_TYPE_ACK.  (Same value
// as PayloadType::Ack in wire.h; spelled here so this header does not
// need the envelope codec.)
inline constexpr std::uint8_t kMultipartInnerTypeAck = 0x03;

// §6.6 payload cap less the sub-header byte.  (184 is
// kMaxPacketPayload in wire.h.)
inline constexpr std::size_t kMultipartMaxInnerBytes = 184 - 1;

// Low-level sub-header packer.  Masks each argument to 4 bits; it does
// not validate.  encode_multipart refuses out-of-range fields instead.
constexpr std::uint8_t pack_multipart_sub_header(std::uint8_t remaining_count,
                                                  std::uint8_t inner_payload_type) noexcept {
    return static_cast<std::uint8_t>(
        ((remaining_count    & 0x0Fu) << 4) |
         (inner_payload_type & 0x0Fu));
}
constexpr std::uint8_t multipart_remaining(std::uint8_t b) noexcept {
    return static_cast<std::uint8_t>((b >> 4) & 0x0Fu);
}
constexpr std::uint8_t multipart_inner_type(std::uint8_t b) noexcept {
    return static_cast<std::uint8_t>(b & 0x0Fu);
}

struct MultipartHeader {
    std::uint8_t    remaining          = 0;
    std::uint8_t    inner_payload_type = 0;
    const_byte_span inner_payload;     // bytes after the sub-header byte
};

// Splits the sub-header from the body.  Empty payload is
// MalformedFrame.  `out` is reset first; on success `inner_payload`
// points into `payload`.
inline Status decode_multipart(const_byte_span payload,
                               MultipartHeader& out) noexcept {
    out = MultipartHeader{};
    if (payload.size < 1)        return Status::MalformedFrame;
    if (payload.data == nullptr) return Status::InvalidArgument;
    const std::uint8_t sub = payload.data[0];
    out.remaining          = multipart_remaining(sub);
    out.inner_payload_type = multipart_inner_type(sub);
    out.inner_payload = const_byte_span{ payload.data + 1, payload.size - 1 };
    return Status::Ok;
}

// Refuses (InvalidArgument) a header that decode_multipart would not
// read back unchanged: `remaining` or `inner_payload_type` above 15, or
// a non-empty `inner_payload` with a null pointer.  An inner payload
// longer than 183 bytes would not fit the §6.6 payload field:
// PayloadTooLong.
inline Status encode_multipart(const MultipartHeader& mh,
                               byte_span    out,
                               std::size_t* out_len = nullptr) noexcept {
    if (mh.remaining > 0x0Fu || mh.inner_payload_type > 0x0Fu) {
        return Status::InvalidArgument;
    }
    if (mh.inner_payload.size > kMultipartMaxInnerBytes) return Status::PayloadTooLong;
    if (mh.inner_payload.size > 0 && mh.inner_payload.data == nullptr) {
        return Status::InvalidArgument;
    }
    const std::size_t need = 1 + mh.inner_payload.size;
    if (out.size < need)     return Status::BufferTooSmall;
    if (out.data == nullptr) return Status::InvalidArgument;
    out.data[0] = pack_multipart_sub_header(mh.remaining, mh.inner_payload_type);
    if (mh.inner_payload.size > 0) {
        std::memcpy(out.data + 1, mh.inner_payload.data, mh.inner_payload.size);
    }
    if (out_len) *out_len = need;
    return Status::Ok;
}

// §11.13 synthetic single ACK.  For a MULTIPART whose inner type is
// ACK, decodes the inner bytes as an ACK payload with
// decode_ack_lenient (R4.Q3: the inner ACK "is itself one of the
// above", 4 or 5 bytes; bytes past the fifth are ignored).
//
//   InvalidArgument  `mh.inner_payload_type` is not ACK (0x03).  §11.13
//                    defines no other inner type; the caller should not
//                    have routed this header here.
//   MalformedFrame   inner body shorter than 4 bytes.
//
// `out` is reset first.  On success `out.crc` is the ACK-CRC ring key.
inline Status decode_multipart_ack(const MultipartHeader& mh,
                                   AckDecoded&            out) noexcept {
    out = AckDecoded{};
    if (mh.inner_payload_type != kMultipartInnerTypeAck) return Status::InvalidArgument;
    return decode_ack_lenient(mh.inner_payload, out);
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_MULTIPART_H
