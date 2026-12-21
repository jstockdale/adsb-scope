// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/cbor.h
//
// Strict Deterministic CBOR (RFC 8949 §4.2, Kestrel RFC-0002 §4) reader,
// writer, and validator: minimal integer encoding, strictly increasing
// unique unsigned-integer map keys, max nesting depth 4, strict UTF-8,
// no indefinite lengths, no floats, zero trailing bytes.

#ifndef MESHY_KESTREL_DETAIL_CBOR_H
#define MESHY_KESTREL_DETAIL_CBOR_H

#include "meshy/kestrel/detail/common.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {

inline constexpr std::uint8_t kMaxCborDepth = 4u;

inline constexpr std::uint64_t kAppPortText            = 0u;
inline constexpr std::uint64_t kAppPortPosition        = 1u;
inline constexpr std::uint64_t kAppPortTelemetry       = 2u;
inline constexpr std::uint64_t kAppPortSenderKeyDist   = 3u;
inline constexpr std::uint64_t kAppPortAdmin           = 4u;
inline constexpr std::uint64_t kAppPortFileChunk       = 5u;
inline constexpr std::uint64_t kAppPortGatewayEnvelope = 6u;
inline constexpr std::uint64_t kAppPortGatewayControl  = 7u;

inline bool is_valid_utf8(const std::uint8_t* s, std::size_t len) noexcept {
    if (len == 0) return true;
    if (s == nullptr) return false;
    std::size_t i = 0;
    while (i < len) {
        const std::uint8_t b0 = s[i];
        if (b0 <= 0x7Fu) {
            ++i;
        } else if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 >= len) return false;
            if ((s[i + 1] & 0xC0u) != 0x80u) return false;
            i += 2;
        } else if (b0 == 0xE0u) {
            if (i + 2 >= len) return false;
            if (s[i + 1] < 0xA0u || s[i + 1] > 0xBFu || (s[i + 2] & 0xC0u) != 0x80u) return false;
            i += 3;
        } else if ((b0 >= 0xE1u && b0 <= 0xECu) || (b0 >= 0xEEu && b0 <= 0xEFu)) {
            if (i + 2 >= len) return false;
            if ((s[i + 1] & 0xC0u) != 0x80u || (s[i + 2] & 0xC0u) != 0x80u) return false;
            i += 3;
        } else if (b0 == 0xEDu) {
            if (i + 2 >= len) return false;
            if (s[i + 1] < 0x80u || s[i + 1] > 0x9Fu || (s[i + 2] & 0xC0u) != 0x80u) return false;
            i += 3;
        } else if (b0 == 0xF0u) {
            if (i + 3 >= len) return false;
            if (s[i + 1] < 0x90u || s[i + 1] > 0xBFu ||
                (s[i + 2] & 0xC0u) != 0x80u || (s[i + 3] & 0xC0u) != 0x80u) return false;
            i += 4;
        } else if (b0 >= 0xF1u && b0 <= 0xF3u) {
            if (i + 3 >= len) return false;
            if ((s[i + 1] & 0xC0u) != 0x80u ||
                (s[i + 2] & 0xC0u) != 0x80u || (s[i + 3] & 0xC0u) != 0x80u) return false;
            i += 4;
        } else if (b0 == 0xF4u) {
            if (i + 3 >= len) return false;
            if (s[i + 1] < 0x80u || s[i + 1] > 0x8Fu ||
                (s[i + 2] & 0xC0u) != 0x80u || (s[i + 3] & 0xC0u) != 0x80u) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

class CborReader {
public:
    explicit constexpr CborReader(const_byte_span buf) noexcept : buf_(buf), pos_(0) {}

    constexpr std::size_t remaining() const noexcept {
        return (pos_ <= buf_.size) ? (buf_.size - pos_) : 0;
    }

    constexpr Status finish() const noexcept {
        return remaining() == 0 ? Status::Ok : Status::CborTrailingBytes;
    }

    Status read_head(std::uint8_t& major, std::uint64_t& arg) noexcept {
        std::uint8_t initial = 0;
        Status st = read_u8(initial);
        if (st != Status::Ok) return st;
        major = static_cast<std::uint8_t>(initial >> 5);
        const std::uint8_t ai = static_cast<std::uint8_t>(initial & 0x1Fu);
        if (ai <= 23u) {
            arg = ai;
            return Status::Ok;
        }
        if (ai == 24u) {
            std::uint8_t v = 0;
            st = read_u8(v);
            if (st != Status::Ok) return st;
            if (v < 24u) return Status::CborNonMinimalInteger;
            arg = v;
            return Status::Ok;
        }
        if (ai == 25u) {
            const_byte_span s{};
            st = read_slice(2, s);
            if (st != Status::Ok) return st;
            const std::uint16_t v = static_cast<std::uint16_t>(
                (static_cast<std::uint16_t>(s[0]) << 8) | static_cast<std::uint16_t>(s[1]));
            if (v <= 0xFFu) return Status::CborNonMinimalInteger;
            arg = v;
            return Status::Ok;
        }
        if (ai == 26u) {
            const_byte_span s{};
            st = read_slice(4, s);
            if (st != Status::Ok) return st;
            const std::uint32_t v = (static_cast<std::uint32_t>(s[0]) << 24) |
                                    (static_cast<std::uint32_t>(s[1]) << 16) |
                                    (static_cast<std::uint32_t>(s[2]) << 8) |
                                    static_cast<std::uint32_t>(s[3]);
            if (v <= 0xFFFFu) return Status::CborNonMinimalInteger;
            arg = v;
            return Status::Ok;
        }
        if (ai == 27u) {
            const_byte_span s{};
            st = read_slice(8, s);
            if (st != Status::Ok) return st;
            std::uint64_t v = 0;
            for (std::size_t i = 0; i < 8; ++i) {
                v = (v << 8) | static_cast<std::uint64_t>(s[i]);
            }
            if (v <= 0xFFFFFFFFull) return Status::CborNonMinimalInteger;
            arg = v;
            return Status::Ok;
        }
        if (ai == 31u) return Status::CborIndefiniteForbidden;
        return Status::CborInvalidAddInfo;
    }

    Status read_uint(std::uint64_t& out) noexcept {
        std::uint8_t major = 0;
        std::uint64_t val = 0;
        const Status st = read_head(major, val);
        if (st != Status::Ok) return st;
        if (major != 0u) return Status::CborUnsupportedType;
        out = val;
        return Status::Ok;
    }

    Status read_int(std::int64_t& out) noexcept {
        std::uint8_t major = 0;
        std::uint64_t val = 0;
        const Status st = read_head(major, val);
        if (st != Status::Ok) return st;
        if (major == 0u) {
            if (val > 0x7FFFFFFFFFFFFFFFull) return Status::CborUnsupportedType;
            out = static_cast<std::int64_t>(val);
            return Status::Ok;
        }
        if (major == 1u) {
            if (val > 0x7FFFFFFFFFFFFFFFull) return Status::CborUnsupportedType;
            out = -1 - static_cast<std::int64_t>(val);
            return Status::Ok;
        }
        return Status::CborUnsupportedType;
    }

    Status read_bytes(const_byte_span& out) noexcept {
        std::uint8_t major = 0;
        std::uint64_t len = 0;
        const Status st = read_head(major, len);
        if (st != Status::Ok) return st;
        if (major != 2u) return Status::CborUnsupportedType;
        if (len > remaining()) return Status::CborTruncated;
        return read_slice(static_cast<std::size_t>(len), out);
    }

    Status read_text(const_byte_span& out) noexcept {
        std::uint8_t major = 0;
        std::uint64_t len = 0;
        const Status st = read_head(major, len);
        if (st != Status::Ok) return st;
        if (major != 3u) return Status::CborUnsupportedType;
        if (len > remaining()) return Status::CborTruncated;
        const Status s2 = read_slice(static_cast<std::size_t>(len), out);
        if (s2 != Status::Ok) return s2;
        if (!is_valid_utf8(out.data, out.size)) return Status::CborInvalidUtf8;
        return Status::Ok;
    }

    Status read_map_len(std::size_t& out) noexcept {
        std::uint8_t major = 0;
        std::uint64_t count = 0;
        const Status st = read_head(major, count);
        if (st != Status::Ok) return st;
        if (major != 5u) return Status::CborUnsupportedType;
        if (count > remaining() / 2) return Status::CborTruncated;
        out = static_cast<std::size_t>(count);
        return Status::Ok;
    }

    Status validate_item(std::uint8_t depth) noexcept {
        if (depth > kMaxCborDepth) return Status::CborDepthExceeded;
        std::uint8_t major = 0;
        std::uint64_t arg = 0;
        Status st = read_head(major, arg);
        if (st != Status::Ok) return st;
        switch (major) {
            case 0u:
            case 1u:
                return Status::Ok;
            case 2u: {
                if (arg > remaining()) return Status::CborTruncated;
                const_byte_span dummy{};
                return read_slice(static_cast<std::size_t>(arg), dummy);
            }
            case 3u: {
                if (arg > remaining()) return Status::CborTruncated;
                const_byte_span raw{};
                st = read_slice(static_cast<std::size_t>(arg), raw);
                if (st != Status::Ok) return st;
                return is_valid_utf8(raw.data, raw.size) ? Status::Ok : Status::CborInvalidUtf8;
            }
            case 4u: {
                if (depth >= kMaxCborDepth) return Status::CborDepthExceeded;
                if (arg > remaining()) return Status::CborTruncated;
                const std::size_t count = static_cast<std::size_t>(arg);
                for (std::size_t i = 0; i < count; ++i) {
                    st = validate_item(static_cast<std::uint8_t>(depth + 1u));
                    if (st != Status::Ok) return st;
                }
                return Status::Ok;
            }
            case 5u: {
                if (depth >= kMaxCborDepth) return Status::CborDepthExceeded;
                if (arg > remaining() / 2) return Status::CborTruncated;
                const std::size_t count = static_cast<std::size_t>(arg);
                bool has_prev = false;
                std::uint64_t prev_key = 0;
                for (std::size_t i = 0; i < count; ++i) {
                    std::uint8_t km = 0;
                    std::uint64_t kv = 0;
                    st = read_head(km, kv);
                    if (st != Status::Ok) return st;
                    if (km != 0u) return Status::CborNonUintMapKey;
                    if (has_prev) {
                        if (kv == prev_key) return Status::CborDuplicateMapKey;
                        if (kv < prev_key)  return Status::CborUnsortedMapKeys;
                    }
                    has_prev = true;
                    prev_key = kv;
                    st = validate_item(static_cast<std::uint8_t>(depth + 1u));
                    if (st != Status::Ok) return st;
                }
                return Status::Ok;
            }
            case 7u:
                // Only simple false (20), true (21), null (22) are permitted (no floats).
                if (arg == 20u || arg == 21u || arg == 22u) return Status::Ok;
                return Status::CborUnsupportedType;
            default:
                return Status::CborUnsupportedType;
        }
    }

private:
    Status read_slice(std::size_t n, const_byte_span& out) noexcept {
        if (n > remaining()) return Status::CborTruncated;
        if (n > 0 && buf_.data == nullptr) return Status::CborTruncated;
        out = const_byte_span{ (n == 0) ? nullptr : (buf_.data + pos_), n };
        pos_ += n;
        return Status::Ok;
    }

    Status read_u8(std::uint8_t& out) noexcept {
        const_byte_span s{};
        const Status st = read_slice(1, s);
        if (st != Status::Ok) return st;
        out = s[0];
        return Status::Ok;
    }

    const_byte_span buf_;
    std::size_t     pos_;
};

class CborWriter {
public:
    explicit constexpr CborWriter(byte_span buf) noexcept : buf_(buf), pos_(0) {}

    constexpr std::size_t len() const noexcept { return pos_; }

    Status write_uint(std::uint64_t val) noexcept { return write_head(0u, val); }

    Status write_int(std::int64_t val) noexcept {
        if (val >= 0) {
            return write_head(0u, static_cast<std::uint64_t>(val));
        }
        // Negative integer n is encoded as major 1 with argument (-1 - n).
        const std::uint64_t mag = static_cast<std::uint64_t>(-(val + 1));
        return write_head(1u, mag);
    }

    Status write_bytes(const_byte_span data) noexcept {
        const Status st = write_head(2u, data.size);
        if (st != Status::Ok) return st;
        return push_slice(data);
    }

    Status write_text(const char* s, std::size_t n) noexcept {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(s);
        if (!is_valid_utf8(bytes, n)) return Status::CborInvalidUtf8;
        const Status st = write_head(3u, n);
        if (st != Status::Ok) return st;
        return push_slice(const_byte_span{ bytes, n });
    }

    Status write_map_header(std::size_t pairs) noexcept { return write_head(5u, pairs); }

    Status write_bool(bool v) noexcept { return push_byte(v ? 0xF5u : 0xF4u); }

private:
    Status push_byte(std::uint8_t b) noexcept {
        if (buf_.data == nullptr || pos_ >= buf_.size) return Status::BufferTooSmall;
        buf_.data[pos_++] = b;
        return Status::Ok;
    }

    Status push_slice(const_byte_span s) noexcept {
        if (s.size == 0) return Status::Ok;
        if (buf_.data == nullptr || s.data == nullptr || s.size > buf_.size - pos_) {
            return Status::BufferTooSmall;
        }
        std::memcpy(buf_.data + pos_, s.data, s.size);
        pos_ += s.size;
        return Status::Ok;
    }

    Status write_head(std::uint8_t major, std::uint64_t val) noexcept {
        const std::uint8_t m = static_cast<std::uint8_t>(major << 5);
        if (val <= 23u) {
            return push_byte(static_cast<std::uint8_t>(m | static_cast<std::uint8_t>(val)));
        }
        if (val <= 0xFFu) {
            Status st = push_byte(static_cast<std::uint8_t>(m | 24u));
            if (st != Status::Ok) return st;
            return push_byte(static_cast<std::uint8_t>(val));
        }
        if (val <= 0xFFFFu) {
            Status st = push_byte(static_cast<std::uint8_t>(m | 25u));
            if (st != Status::Ok) return st;
            const std::uint8_t b[2] = {
                static_cast<std::uint8_t>((val >> 8) & 0xFFu),
                static_cast<std::uint8_t>(val & 0xFFu),
            };
            return push_slice(const_byte_span{ b, 2 });
        }
        if (val <= 0xFFFFFFFFull) {
            Status st = push_byte(static_cast<std::uint8_t>(m | 26u));
            if (st != Status::Ok) return st;
            const std::uint8_t b[4] = {
                static_cast<std::uint8_t>((val >> 24) & 0xFFu),
                static_cast<std::uint8_t>((val >> 16) & 0xFFu),
                static_cast<std::uint8_t>((val >> 8) & 0xFFu),
                static_cast<std::uint8_t>(val & 0xFFu),
            };
            return push_slice(const_byte_span{ b, 4 });
        }
        Status st = push_byte(static_cast<std::uint8_t>(m | 27u));
        if (st != Status::Ok) return st;
        std::uint8_t b[8];
        for (std::size_t i = 0; i < 8; ++i) {
            b[i] = static_cast<std::uint8_t>((val >> ((7u - i) * 8u)) & 0xFFu);
        }
        return push_slice(const_byte_span{ b, 8 });
    }

    byte_span   buf_;
    std::size_t pos_;
};

inline Status validate_deterministic_cbor(const_byte_span buf) noexcept {
    if (buf.data == nullptr || buf.size == 0) return Status::CborTruncated;
    CborReader r(buf);
    const Status st = r.validate_item(0u);
    if (st != Status::Ok) return st;
    return r.finish();
}

// Encode `{ 0: 0 (APP_PORT_TEXT), 1: <utf-8 text> }`.
inline Status encode_text_payload(const char* text, std::size_t text_len,
                                  byte_span out, std::size_t* out_len) noexcept {
    if (out_len != nullptr) *out_len = 0;
    CborWriter w(out);
    Status st = w.write_map_header(2);
    if (st != Status::Ok) return st;
    st = w.write_uint(0u);
    if (st != Status::Ok) return st;
    st = w.write_uint(kAppPortText);
    if (st != Status::Ok) return st;
    st = w.write_uint(1u);
    if (st != Status::Ok) return st;
    st = w.write_text(text, text_len);
    if (st != Status::Ok) return st;
    if (out_len != nullptr) *out_len = w.len();
    return Status::Ok;
}

// Decode `{ 0: 0, 1: <utf-8 text> }` into a non-owning view of `buf`.
inline Status decode_text_payload(const_byte_span buf, const_byte_span& text_out) noexcept {
    Status st = validate_deterministic_cbor(buf);
    if (st != Status::Ok) return st;
    CborReader r(buf);
    std::size_t pairs = 0;
    st = r.read_map_len(pairs);
    if (st != Status::Ok) return st;
    if (pairs < 2) return Status::CborUnsupportedType;
    std::uint64_t k0 = 0, port = 0, k1 = 0;
    st = r.read_uint(k0);
    if (st != Status::Ok || k0 != 0u) return Status::CborUnsupportedType;
    st = r.read_uint(port);
    if (st != Status::Ok || port != kAppPortText) return Status::CborUnsupportedType;
    st = r.read_uint(k1);
    if (st != Status::Ok || k1 != 1u) return Status::CborUnsupportedType;
    return r.read_text(text_out);
}

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_CBOR_H
