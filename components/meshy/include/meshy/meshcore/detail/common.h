// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/common.h
//
// Foundational POD types shared across the codec core: byte_span,
// const_byte_span (substitutes for C++20 std::span), and the Status enum.

#ifndef MESHY_MESHCORE_DETAIL_COMMON_H
#define MESHY_MESHCORE_DETAIL_COMMON_H

#include <cstddef>
#include <cstdint>

#define MESHY_MESHCORE_VERSION_MAJOR 0
#define MESHY_MESHCORE_VERSION_MINOR 9
#define MESHY_MESHCORE_VERSION_PATCH 1

namespace meshy::meshcore {

// ---------------------------------------------------------------------------
// const_byte_span / byte_span
//
// Aggregate types: pointer + length, zero-initialised.  Provided so the
// codec core can pass byte ranges around without depending on C++20's
// std::span (we target C++17) or pulling in GSL.  No allocation, no hidden
// state, no exceptions.
// ---------------------------------------------------------------------------

struct const_byte_span {
    const std::uint8_t* data = nullptr;
    std::size_t        size = 0;

    constexpr const_byte_span() = default;
    constexpr const_byte_span(const std::uint8_t* p, std::size_t n) : data(p), size(n) {}

    constexpr bool empty() const noexcept { return size == 0; }
    constexpr const std::uint8_t& operator[](std::size_t i) const noexcept { return data[i]; }
    constexpr const std::uint8_t* begin() const noexcept { return data; }
    constexpr const std::uint8_t* end()   const noexcept { return data + size; }

    // Returns a view into [off, off+n).  Caller is responsible for staying
    // in bounds; we deliberately do not abort here so this stays constexpr.
    constexpr const_byte_span subspan(std::size_t off, std::size_t n) const noexcept {
        return const_byte_span{ data + off, n };
    }
};

struct byte_span {
    std::uint8_t* data = nullptr;
    std::size_t   size = 0;

    constexpr byte_span() = default;
    constexpr byte_span(std::uint8_t* p, std::size_t n) : data(p), size(n) {}

    constexpr bool empty() const noexcept { return size == 0; }
    constexpr std::uint8_t& operator[](std::size_t i) const noexcept { return data[i]; }
    constexpr std::uint8_t* begin() const noexcept { return data; }
    constexpr std::uint8_t* end()   const noexcept { return data + size; }
    constexpr byte_span subspan(std::size_t off, std::size_t n) const noexcept {
        return byte_span{ data + off, n };
    }

    // Implicit narrowing to const_byte_span lets writeable buffers be
    // passed wherever a read-only span is expected.
    constexpr operator const_byte_span() const noexcept {
        return const_byte_span{ data, size };
    }
};

// ---------------------------------------------------------------------------
// secure_zero
//
// Overwrite a buffer that held key material or decrypted plaintext so it
// does not linger on the stack after the function returns.  A plain
// memset on a buffer that is about to go out of scope is a dead store
// the optimiser is entitled to delete; writing through a volatile
// pointer is not.  The codec core cannot use OPENSSL_cleanse or
// mbedtls_platform_zeroize here because it must not depend on a
// particular crypto library.
// ---------------------------------------------------------------------------

inline void secure_zero(void* p, std::size_t n) noexcept {
    volatile std::uint8_t* v = static_cast<volatile std::uint8_t*>(p);
    while (n != 0) {
        *v = 0;
        ++v;
        --n;
    }
}

// ---------------------------------------------------------------------------
// Status
//
// Stable integer codes grouped by category.  Members are deliberately
// numbered so adding a new code in one bucket cannot perturb the value of
// any other code; that property keeps log lines and ABI surfaces stable.
// ---------------------------------------------------------------------------

enum class Status : int {
    Ok = 0,

    // Frame / wire-format errors (1..19) ------------------------------------
    BufferTooSmall      = 1,   // output buffer cannot fit the result
    MalformedFrame      = 2,   // frame structure invalid (truncation, etc.)
    UnsupportedVersion  = 3,   // payload_version != 0
    PathTooLong         = 4,   // path_field would exceed MAX_PATH (64) bytes
    PayloadTooLong      = 5,   // payload_field exceeds MAX_PACKET_PAYLOAD (184)
    ReservedSizeCode    = 6,   // reserved hash-size code 3 (path byte, PATH plaintext, or TRACE flags)
    HopCountOverflow    = 7,   // appending a hop would exceed the 6-bit field
    InvalidArgument     = 8,   // caller-supplied fields are out of range or
                               // disagree with each other; nothing was written

    // Crypto / authentication errors (20..39) -------------------------------
    MacMismatch         = 20,
    SignatureInvalid    = 21,
    KeyRejected         = 22,  // own pubkey[0] in {0x00, 0xFF} (regenerate the identity),
                               // or a peer public key with no usable ECDH image
    DecryptionFailed    = 23,

    // Capability / configuration errors (40..59) ----------------------------
    NoPrivateKey        = 40,  // attempted to sign or ECDH without private material
    BackendNotAvailable = 41,  // the crypto backend could not do it: the NULL backend,
                               // an algorithm the backend lacks, or a failure inside
                               // the crypto library.  Nothing was produced.
    RngExhausted        = 42,  // generate_identity ran out of retries (RNG broken)

    // Codec-utility errors (60..79) -----------------------------------------
    InvalidHex          = 60,  // non-hex character in a hex string
    OddLengthHex        = 61,
    InvalidBase64       = 62,  // non-base64 character or wrong padding

    // Protocol-internal status codes (80..) ---------------------------------
    DropAsDuplicate         = 80,
    DropAsForeignTransport  = 81,
    DropAsNotForMe          = 82,
};

// Human-readable label for log lines and assertion failures.  No allocation,
// returns a pointer to a static string; safe across translation units.
inline const char* to_string(Status s) noexcept {
    switch (s) {
        case Status::Ok:                     return "Ok";
        case Status::BufferTooSmall:         return "BufferTooSmall";
        case Status::MalformedFrame:         return "MalformedFrame";
        case Status::UnsupportedVersion:     return "UnsupportedVersion";
        case Status::PathTooLong:            return "PathTooLong";
        case Status::PayloadTooLong:         return "PayloadTooLong";
        case Status::ReservedSizeCode:       return "ReservedSizeCode";
        case Status::HopCountOverflow:       return "HopCountOverflow";
        case Status::InvalidArgument:        return "InvalidArgument";
        case Status::MacMismatch:            return "MacMismatch";
        case Status::SignatureInvalid:       return "SignatureInvalid";
        case Status::KeyRejected:            return "KeyRejected";
        case Status::DecryptionFailed:       return "DecryptionFailed";
        case Status::NoPrivateKey:           return "NoPrivateKey";
        case Status::BackendNotAvailable:    return "BackendNotAvailable";
        case Status::RngExhausted:           return "RngExhausted";
        case Status::InvalidHex:             return "InvalidHex";
        case Status::OddLengthHex:           return "OddLengthHex";
        case Status::InvalidBase64:          return "InvalidBase64";
        case Status::DropAsDuplicate:        return "DropAsDuplicate";
        case Status::DropAsForeignTransport: return "DropAsForeignTransport";
        case Status::DropAsNotForMe:         return "DropAsNotForMe";
    }
    return "UnknownStatus";
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_COMMON_H
