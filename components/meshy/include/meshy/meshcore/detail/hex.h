// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/hex.h
//
// Strict, allocation-free hex codec.  Used for QR-code provisioning
// (§16) and as a debug aid.  Encode emits lowercase per spec §16:
// "32 lowercase hex characters".  Decode accepts upper- or lowercase.
//
// Both functions check everything before writing: on any failure the
// output buffer is untouched and `*written` is 0, so a caller decoding
// a key never sees part of it.

#ifndef MESHY_MESHCORE_DETAIL_HEX_H
#define MESHY_MESHCORE_DETAIL_HEX_H

#include "meshy/meshcore/detail/common.h"

#include <cstddef>
#include <cstdint>

namespace meshy::meshcore {

namespace detail {

// Returns 0..15 on success, -1 on a non-hex character.  Inline so it
// participates in -O2 constant folding when the input is constexpr.
inline int hex_nibble(std::uint8_t c) noexcept {
    if (c >= '0' && c <= '9') return static_cast<int>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<int>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return static_cast<int>(c - 'A' + 10);
    return -1;
}

}  // namespace detail

// Encode `bytes` as 2*N lowercase hex characters into `out`.  `out.size`
// must be at least `2 * bytes.size`.  On Status::Ok, `*written` is set
// to the number of characters produced (which equals `2 * bytes.size`).
// Passing a null pointer for `written` is permitted.  On failure nothing
// is written and `*written` is 0:
//
//   Status::InvalidArgument  a span has a null pointer with a non-zero
//                            size, or 2 * bytes.size overflows size_t
//   Status::BufferTooSmall   `out` is too small
inline Status hex_encode(const_byte_span bytes,
                         byte_span       out,
                         std::size_t*    written = nullptr) noexcept {
    constexpr char kDigits[] = "0123456789abcdef";
    if (written) *written = 0;
    if (bytes.size > static_cast<std::size_t>(-1) / 2u) return Status::InvalidArgument;
    if (bytes.data == nullptr && bytes.size != 0)        return Status::InvalidArgument;
    const std::size_t need = bytes.size * 2u;
    if (out.size < need) return Status::BufferTooSmall;
    if (out.data == nullptr && need != 0) return Status::InvalidArgument;
    for (std::size_t i = 0; i < bytes.size; ++i) {
        const std::uint8_t b = bytes[i];
        out[2 * i + 0] = static_cast<std::uint8_t>(kDigits[(b >> 4) & 0x0F]);
        out[2 * i + 1] = static_cast<std::uint8_t>(kDigits[ b       & 0x0F]);
    }
    if (written) *written = need;
    return Status::Ok;
}

// Decode `hex` into `out`.  `hex.size` must be even.  `out.size` must be
// at least `hex.size / 2`.  On Status::Ok, `*written` is set to the
// number of bytes produced.  Both upper- and lowercase hex digits are
// accepted.  On failure nothing is written and `*written` is 0:
//
//   Status::OddLengthHex     `hex.size` is odd
//   Status::InvalidHex       a character is not a hex digit
//   Status::BufferTooSmall   the input is valid but `out` is too small
//   Status::InvalidArgument  a span has a null pointer with a non-zero
//                            size
inline Status hex_decode(const_byte_span hex,
                         byte_span       out,
                         std::size_t*    written = nullptr) noexcept {
    if (written) *written = 0;
    if ((hex.size & 1u) != 0u) {
        return Status::OddLengthHex;
    }
    if (hex.size == 0) return Status::Ok;
    if (hex.data == nullptr) return Status::InvalidArgument;

    // Validate every character first so an error leaves `out` untouched.
    for (std::size_t i = 0; i < hex.size; ++i) {
        if (detail::hex_nibble(hex[i]) < 0) return Status::InvalidHex;
    }
    const std::size_t need = hex.size / 2;
    if (out.size < need) {
        return Status::BufferTooSmall;
    }
    if (out.data == nullptr) return Status::InvalidArgument;   // need >= 1 here
    for (std::size_t i = 0; i < need; ++i) {
        const int hi = detail::hex_nibble(hex[2 * i + 0]);
        const int lo = detail::hex_nibble(hex[2 * i + 1]);
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    if (written) *written = need;
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_HEX_H
