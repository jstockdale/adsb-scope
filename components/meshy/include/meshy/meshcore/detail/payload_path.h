// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_path.h
//
// §11.11 PATH plaintext codec.  PATH travels inside a PAIR-ENC
// envelope (see payload_pair_enc.h).  After decryption the inner
// plaintext is:
//
//   path_length_byte (1)    Same packing as §6.4
//   path             (N)    hop_count × hash_size bytes
//   extra_type       (1)    Real piggyback type code, OR 0xFF sentinel
//   extra_data       (M)    For real piggyback: the inner payload's
//                           bytes (e.g. ACK's 4-byte CRC).
//                           For the 0xFF sentinel: 4 random bytes
//                           that perturb the §7 packet hash so this
//                           PATH-return doesn't dedup against a
//                           previous one (§11.11 Round-1 correction).
//
// On receive, parsers MUST mask `extra_type & 0x0F` before dispatching
// (§11.11):
//
//   real ACK       extra_type = 0x03 -> mask = 0x03 (Ack)
//   no piggyback   extra_type = 0xFF -> mask = 0x0F (RawCustom)
//
// `extra_data` length on receive is whatever's left in the decrypted
// padded plaintext after the path bytes and extra_type byte; this
// includes any §3 zero-padding tail.  The caller dispatches based on
// the masked extra_type and the inner payload's own length convention
// (ACK = always 4 bytes; further bytes are pad).

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_PATH_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_PATH_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

// Sentinel value the originator writes when there's no real
// piggyback.  Followed by 4 random bytes per §11.11.
inline constexpr std::uint8_t kPathDummyExtraType = 0xFFu;

// 4 dummy bytes follow when extra_type == 0xFF.
inline constexpr std::size_t  kPathDummyExtraDataSize = 4;

// §11.11 size constraint, R1.F1: 1 + path + 1 + extra_data <= 169 for a
// PATH plaintext the sender composes.  The receiver does not enforce it
// (R3.Q4, R4.Q2: "Encoder strict, decoder lenient").
inline constexpr std::size_t  kPathReturnMaxPlaintext = 169;

struct PathReturnPlaintext {
    std::uint8_t    path_length_byte = 0;   // §6.4 packing rules
    const_byte_span path;                    // hop_count × hash_size bytes
    std::uint8_t    extra_type = 0;          // raw, NOT masked
    const_byte_span extra_data;              // remainder of plaintext (incl. pad)
};

// Convenience: the masked extra_type as a PayloadType-style nibble.
constexpr std::uint8_t path_extra_type_masked(std::uint8_t extra_type) noexcept {
    return static_cast<std::uint8_t>(extra_type & 0x0Fu);
}

constexpr bool path_extra_is_dummy(std::uint8_t extra_type) noexcept {
    return extra_type == kPathDummyExtraType;
}

// Decode a PATH plaintext (the zero-padded output of composite_decrypt).
//
// Strict about the §6.4 path packing (it decides where extra_type sits):
// Status::ReservedSizeCode for size code 3, Status::PathTooLong for a
// path over 64 bytes, Status::MalformedFrame if the plaintext ends before
// the extra_type byte.  Lenient about length: a plaintext over the
// 169-byte sending limit decodes normally, with everything after
// extra_type in `extra_data` (R3.Q4, R4.Q2).  `out` is fully
// reinitialised on entry.
inline Status decode_path_return_plaintext(const_byte_span padded_pt,
                                           PathReturnPlaintext& out) noexcept {
    out = PathReturnPlaintext{};
    if (padded_pt.size < 2) return Status::MalformedFrame;
    const std::uint8_t plb = padded_pt.data[0];

    // Compute path bytes from the §6.4 packing.
    const std::uint8_t hop_count = hop_count_from_path_byte(plb);
    const std::uint8_t size_code = size_code_from_path_byte(plb);
    const std::uint8_t hash_size = hash_size_for_code(size_code);
    if (hash_size == 0) return Status::ReservedSizeCode;
    const std::size_t path_bytes =
        static_cast<std::size_t>(hop_count) * static_cast<std::size_t>(hash_size);
    if (path_bytes > kMaxPath) return Status::PathTooLong;
    if (padded_pt.size < 1 + path_bytes + 1) return Status::MalformedFrame;

    out.path_length_byte = plb;
    out.path = const_byte_span{ padded_pt.data + 1, path_bytes };
    out.extra_type = padded_pt.data[1 + path_bytes];

    // extra_data is whatever's left.  For real piggyback this is the
    // inner payload's body (ACK = 4 bytes + zero-pad tail).  For the
    // 0xFF sentinel this is 4 random bytes + zero-pad tail.
    out.extra_data = const_byte_span{
        padded_pt.data + 1 + path_bytes + 1,
        padded_pt.size - (1 + path_bytes + 1)
    };
    return Status::Ok;
}

// Encode a PATH plaintext (NOT yet encrypted):
//
//   path_length_byte || path || extra_type || extra_data
//
// The path must be packed by the same rules as §6.4 (§11.11 "Same
// packing rules as §6.4"), so the receiver slices it back exactly:
//
//   Status::ReservedSizeCode  size code 3 in path_length_byte;
//   Status::PathTooLong       more than 64 path bytes, by either the
//                             path_length_byte or path.size;
//   Status::InvalidArgument   path.size != hop_count × hash_size;
//   Status::PayloadTooLong    the plaintext would exceed 169 bytes
//                             (§11.11 size constraint);
//   Status::BufferTooSmall    `out` cannot hold it.
inline Status encode_path_return_plaintext(const PathReturnPlaintext& pt,
                                           byte_span    out,
                                           std::size_t* out_len = nullptr) noexcept {
    const std::uint8_t hop_count = hop_count_from_path_byte(pt.path_length_byte);
    const std::uint8_t hash_size =
        hash_size_for_code(size_code_from_path_byte(pt.path_length_byte));
    if (hash_size == 0) return Status::ReservedSizeCode;
    const std::size_t expect_path =
        static_cast<std::size_t>(hop_count) * static_cast<std::size_t>(hash_size);
    if (expect_path > kMaxPath || pt.path.size > kMaxPath) return Status::PathTooLong;
    if (pt.path.size != expect_path) return Status::InvalidArgument;
    // Bound extra_data on its own before it enters the sum.
    if (pt.extra_data.size > kPathReturnMaxPlaintext) return Status::PayloadTooLong;
    if ((pt.path.size > 0 && pt.path.data == nullptr) ||
        (pt.extra_data.size > 0 && pt.extra_data.data == nullptr)) {
        return Status::InvalidArgument;
    }

    const std::size_t need = 1 + pt.path.size + 1 + pt.extra_data.size;
    if (need > kPathReturnMaxPlaintext) return Status::PayloadTooLong;
    if (out.size < need) return Status::BufferTooSmall;

    out.data[0] = pt.path_length_byte;
    if (pt.path.size > 0) {
        std::memcpy(out.data + 1, pt.path.data, pt.path.size);
    }
    out.data[1 + pt.path.size] = pt.extra_type;
    if (pt.extra_data.size > 0) {
        std::memcpy(out.data + 1 + pt.path.size + 1,
                    pt.extra_data.data, pt.extra_data.size);
    }
    if (out_len) *out_len = need;
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_PATH_H
