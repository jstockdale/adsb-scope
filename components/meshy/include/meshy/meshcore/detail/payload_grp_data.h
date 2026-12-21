// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_grp_data.h
//
// §11.9 GRP_DATA plaintext codec.  GRP_DATA travels inside a CHAN-ENC
// envelope (§11.1, see payload_chan_enc.h).  After channel decryption
// the inner plaintext is:
//
//   data_type  (2 LE)   uint16 -- application-defined identifier
//   data_len   (1)      length of the `data` field
//   data       (N)      raw bytes
//
// Plaintext length is therefore 3 + data_len bytes, padded to a
// multiple of 16 by the §3 composite.  The decoder recovers the
// logical length from `data_len`; bytes past that are zero-pad.
//
// `data_type` allocations (informational; not enforced):
//
//   0x0000 .. 0x00FF   reserved for protocol-internal use
//   0x0100 .. 0xFEFF   application-allocated by the MeshCore project
//   0xFF00 .. 0xFFFF   free for development and proof-of-concept use

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_GRP_DATA_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_GRP_DATA_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/endian.h"
#include "meshy/meshcore/detail/payload_chan_enc.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

inline constexpr std::size_t kGrpDataHeaderSize = 3;   // type(2) + len(1)

// Largest `data` a GRP_DATA can carry: the CHAN-ENC ciphertext limit
// (184 - 3 header bytes, rounded down to a multiple of 16 = 176) minus
// the 3-byte plaintext header.  173, well under the 255 that the 1-byte
// data_len field could express.
inline constexpr std::size_t kGrpDataMaxData = kChanEncMaxCiphertext - kGrpDataHeaderSize;

struct GrpDataPlaintext {
    std::uint16_t   data_type = 0;
    const_byte_span data;     // logical length comes from `data_len` on the wire
};

// Decode; Status::MalformedFrame if the plaintext is shorter than the
// 3-byte header or than the header plus data_len.  `out` is fully
// reinitialised on entry.
inline Status decode_grp_data_plaintext(const_byte_span padded_pt,
                                        GrpDataPlaintext& out) noexcept {
    out = GrpDataPlaintext{};
    if (padded_pt.size < kGrpDataHeaderSize) return Status::MalformedFrame;

    const std::uint8_t data_len = padded_pt.data[2];
    if (padded_pt.size - kGrpDataHeaderSize < data_len) return Status::MalformedFrame;
    out.data_type = load_le_u16(padded_pt.data);
    out.data = const_byte_span{ padded_pt.data + kGrpDataHeaderSize, data_len };
    return Status::Ok;
}

// Encode the plaintext (NOT yet encrypted).  Writes type(2 LE) | len(1)
// | data bytes; returns the unpadded length in `out_len`.
//
// Returns Status::PayloadTooLong for more than kGrpDataMaxData (173)
// bytes of data, which could not be sent in one CHAN-ENC payload, and
// Status::BufferTooSmall if `out` cannot hold the plaintext.
inline Status encode_grp_data_plaintext(const GrpDataPlaintext& pt,
                                        byte_span    out,
                                        std::size_t* out_len = nullptr) noexcept {
    if (pt.data.size > kGrpDataMaxData) return Status::PayloadTooLong;
    if (pt.data.size > 0 && pt.data.data == nullptr) return Status::InvalidArgument;
    const std::size_t need = kGrpDataHeaderSize + pt.data.size;
    if (out.size < need) return Status::BufferTooSmall;
    store_le_u16(out.data, pt.data_type);
    out.data[2] = static_cast<std::uint8_t>(pt.data.size);
    if (pt.data.size > 0) {
        std::memcpy(out.data + kGrpDataHeaderSize, pt.data.data, pt.data.size);
    }
    if (out_len) *out_len = need;
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_GRP_DATA_H
