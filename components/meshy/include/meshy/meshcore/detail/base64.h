// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/base64.h
//
// RFC 4648 section 4 base64 codec, standard alphabet, with '=' padding.
// Used for the channel PSK provisioning flow (§12.1, §16); useful as a
// general utility for application-layer keys and identifiers.
//
// Decoding is strict and canonical: every byte string has exactly one
// accepted encoding, the one base64_encode produces.  The decoder
// rejects
//
//   * an input length that is not a multiple of 4 (so unpadded input
//     is rejected; §12.1 does not ask for it),
//   * '=' anywhere except as the last one or two characters,
//   * any character outside the alphabet (including whitespace),
//   * non-zero unused bits in the last character before the padding
//     (RFC 4648 section 3.5), so "QR==" is not a second spelling of
//     "QQ==".
//
// A channel PSK is key material, so a lenient decoder would let two
// different strings provision the same channel, and partial output on
// error could leave half a key in the caller's buffer.  The decoder
// therefore validates the whole input before it writes anything.
//
// No alternative ("URL-safe") alphabet is supported; channel PSKs use
// the standard alphabet.

#ifndef MESHY_MESHCORE_DETAIL_BASE64_H
#define MESHY_MESHCORE_DETAIL_BASE64_H

#include "meshy/meshcore/detail/common.h"

#include <cstddef>
#include <cstdint>

namespace meshy::meshcore {

namespace detail {

inline constexpr char b64_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Returns 0..63 on a valid base64 character, -1 otherwise ('=' included).
inline int b64_index(std::uint8_t c) noexcept {
    if (c >= 'A' && c <= 'Z') return static_cast<int>(c - 'A');
    if (c >= 'a' && c <= 'z') return static_cast<int>(c - 'a' + 26);
    if (c >= '0' && c <= '9') return static_cast<int>(c - '0' + 52);
    if (c == '+')             return 62;
    if (c == '/')             return 63;
    return -1;
}

// Largest byte count whose encoded size fits in std::size_t:
// base64_encoded_size(n) = ceil(n / 3) * 4 <= SIZE_MAX.
inline constexpr std::size_t kBase64MaxEncodable =
    (static_cast<std::size_t>(-1) / 4u) * 3u;

}  // namespace detail

// Required output length (characters) for encoding `n` bytes with
// padding.  Meaningful for n <= detail::kBase64MaxEncodable; larger
// counts cannot be encoded (base64_encode refuses them).
constexpr std::size_t base64_encoded_size(std::size_t n) noexcept {
    return (n / 3u) * 4u + ((n % 3u) != 0u ? 4u : 0u);
}

// Encode `bytes` to canonical base64 with '=' padding.  `out.size` must
// be at least `base64_encoded_size(bytes.size)`.  On success, `*written`
// is set to the number of characters emitted.  On failure nothing is
// written to `out` and `*written` is set to 0:
//
//   Status::InvalidArgument  a span has a null pointer with a non-zero
//                            size, or bytes.size > kBase64MaxEncodable
//   Status::BufferTooSmall   `out` is too small
inline Status base64_encode(const_byte_span bytes,
                            byte_span       out,
                            std::size_t*    written = nullptr) noexcept {
    if (written) *written = 0;
    if (bytes.size > detail::kBase64MaxEncodable) return Status::InvalidArgument;
    if (bytes.data == nullptr && bytes.size != 0)  return Status::InvalidArgument;
    const std::size_t need = base64_encoded_size(bytes.size);
    if (out.size < need) return Status::BufferTooSmall;
    if (out.data == nullptr && need != 0) return Status::InvalidArgument;

    std::size_t o = 0;
    std::size_t i = 0;
    // Encode full 3-byte groups.
    while (bytes.size - i >= 3) {
        const std::uint32_t triple =
            (static_cast<std::uint32_t>(bytes[i + 0]) << 16) |
            (static_cast<std::uint32_t>(bytes[i + 1]) <<  8) |
            (static_cast<std::uint32_t>(bytes[i + 2]));
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[(triple >> 18) & 0x3F]);
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[(triple >> 12) & 0x3F]);
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[(triple >>  6) & 0x3F]);
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[ triple        & 0x3F]);
        i += 3;
    }
    // Tail: 0, 1, or 2 bytes remaining.
    const std::size_t rem = bytes.size - i;
    if (rem == 1) {
        const std::uint32_t v = static_cast<std::uint32_t>(bytes[i]) << 16;
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[(v >> 18) & 0x3F]);
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[(v >> 12) & 0x3F]);
        out[o++] = static_cast<std::uint8_t>('=');
        out[o++] = static_cast<std::uint8_t>('=');
    } else if (rem == 2) {
        const std::uint32_t v =
            (static_cast<std::uint32_t>(bytes[i + 0]) << 16) |
            (static_cast<std::uint32_t>(bytes[i + 1]) <<  8);
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[(v >> 18) & 0x3F]);
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[(v >> 12) & 0x3F]);
        out[o++] = static_cast<std::uint8_t>(detail::b64_alphabet[(v >>  6) & 0x3F]);
        out[o++] = static_cast<std::uint8_t>('=');
    }

    if (written) *written = o;
    return Status::Ok;
}

// Decode canonical padded base64 `text` into `out` (rules in the file
// comment).  The empty string decodes to zero bytes.  On Status::Ok,
// `*written` is the number of bytes produced.  On any failure nothing
// has been written to `out` and `*written` is 0:
//
//   Status::InvalidBase64    the text is not canonical padded base64
//   Status::BufferTooSmall   the text is valid but `out` cannot hold
//                            the decoded bytes
//   Status::InvalidArgument  a span has a null pointer with a non-zero
//                            size
inline Status base64_decode(const_byte_span text,
                            byte_span       out,
                            std::size_t*    written = nullptr) noexcept {
    if (written) *written = 0;
    const std::size_t n = text.size;
    if (n == 0) return Status::Ok;
    if (text.data == nullptr) return Status::InvalidArgument;
    if ((n % 4u) != 0u) return Status::InvalidBase64;

    // n >= 4 from here.  Padding is the last one or two characters only.
    std::size_t pad = 0;
    if (text[n - 1] == '=') {
        pad = (text[n - 2] == '=') ? 2u : 1u;
    }
    const std::size_t data_chars = n - pad;

    // Pass 1: validate every character before writing anything.  A '='
    // before the padding is not in the alphabet and is rejected here.
    for (std::size_t i = 0; i < data_chars; ++i) {
        if (detail::b64_index(text[i]) < 0) return Status::InvalidBase64;
    }
    // The last data character carries bits beyond the final byte: 4 of
    // them with "xx==", 2 with "xxx=".  RFC 4648 section 3.5 lets a
    // decoder reject non-zero ones; we do, so the encoding is unique.
    if (pad != 0) {
        const int last = detail::b64_index(text[data_chars - 1]);
        const int unused_mask = (pad == 2) ? 0x0F : 0x03;
        if ((last & unused_mask) != 0) return Status::InvalidBase64;
    }

    const std::size_t need = (n / 4u) * 3u - pad;
    if (out.size < need) return Status::BufferTooSmall;
    if (out.data == nullptr) return Status::InvalidArgument;   // need >= 1 here

    // Pass 2: decode.  Every index is known valid, so each b64_index()
    // result is in 0..63; a '=' position contributes zero bits and its
    // output byte is not stored.
    std::size_t o = 0;
    for (std::size_t i = 0; i < n; i += 4) {
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const std::size_t pos = i + k;
            const std::uint32_t sextet = (pos < data_chars)
                ? static_cast<std::uint32_t>(detail::b64_index(text[pos]))
                : 0u;
            v = (v << 6) | sextet;
        }
        const std::size_t group_bytes = (i + 4 == n) ? 3u - pad : 3u;
        out[o++] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
        if (group_bytes > 1) out[o++] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
        if (group_bytes > 2) out[o++] = static_cast<std::uint8_t>( v       & 0xFFu);
    }

    if (written) *written = o;
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_BASE64_H
