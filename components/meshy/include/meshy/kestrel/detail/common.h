// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/common.h
//
// Foundational POD types, little-endian helpers, constant-time primitives,
// and stable Status codes for the meshy::kestrel protocol implementation
// (Kestrel v1, RFC-0001..RFC-0006).

#ifndef MESHY_KESTREL_DETAIL_COMMON_H
#define MESHY_KESTREL_DETAIL_COMMON_H

#include <cstddef>
#include <cstdint>

#define MESHY_KESTREL_VERSION_MAJOR 0
#define MESHY_KESTREL_VERSION_MINOR 1
#define MESHY_KESTREL_VERSION_PATCH 0

namespace meshy::kestrel {

struct const_byte_span {
    const std::uint8_t* data = nullptr;
    std::size_t         size = 0;

    constexpr const_byte_span() = default;
    constexpr const_byte_span(const std::uint8_t* p, std::size_t n) : data(p), size(n) {}

    constexpr bool empty() const noexcept { return size == 0; }
    constexpr const std::uint8_t& operator[](std::size_t i) const noexcept { return data[i]; }
    constexpr const std::uint8_t* begin() const noexcept { return data; }
    constexpr const std::uint8_t* end()   const noexcept { return data + size; }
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
    constexpr operator const_byte_span() const noexcept {
        return const_byte_span{ data, size };
    }
};

inline void secure_zero(void* p, std::size_t n) noexcept {
    volatile std::uint8_t* v = static_cast<volatile std::uint8_t*>(p);
    while (n != 0) {
        *v = 0;
        ++v;
        --n;
    }
}

inline bool ct_equal(const std::uint8_t* a, const std::uint8_t* b, std::size_t n) noexcept {
    if (n == 0) return true;
    if (a == nullptr || b == nullptr) return false;
    std::uint8_t diff = 0;
    for (std::size_t i = 0; i < n; ++i) {
        diff = static_cast<std::uint8_t>(diff | static_cast<std::uint8_t>(a[i] ^ b[i]));
    }
    return diff == 0;
}

inline bool ct_is_zero(const std::uint8_t* a, std::size_t n) noexcept {
    if (n == 0) return true;
    if (a == nullptr) return false;
    std::uint8_t acc = 0;
    for (std::size_t i = 0; i < n; ++i) {
        acc = static_cast<std::uint8_t>(acc | a[i]);
    }
    return acc == 0;
}

inline std::uint16_t read_le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(p[0]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8));
}

inline std::uint32_t read_le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void write_le16(std::uint8_t* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

inline void write_le32(std::uint8_t* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

inline void write_le64(std::uint8_t* p, std::uint64_t v) noexcept {
    for (std::size_t i = 0; i < 8; ++i) {
        p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu);
    }
}

enum class Status : int {
    Ok = 0,

    // Wire & framing errors (1..19)
    BufferTooSmall          = 1,
    InvalidLength           = 2,
    UnsupportedVersion      = 3,
    UnknownFrameType        = 4,
    ReservedBitsSet         = 5,
    InvalidHopCounts        = 6,
    InvalidSourceId         = 7,
    ZeroReplayCounter       = 8,
    InvalidFieldCombination = 9,
    InvalidArgument         = 10,

    // CBOR & application payload errors (20..39)
    CborTruncated           = 20,
    CborNonMinimalInteger   = 21,
    CborIndefiniteForbidden = 22,
    CborInvalidAddInfo      = 23,
    CborNonUintMapKey       = 24,
    CborDuplicateMapKey     = 25,
    CborUnsortedMapKeys     = 26,
    CborInvalidUtf8         = 27,
    CborDepthExceeded       = 28,
    CborUnsupportedType     = 29,
    CborTrailingBytes       = 30,

    // Cryptographic & protocol errors (40..69)
    KeyReuseForbidden       = 40,
    WeakX25519Key           = 41,
    AllZeroSharedSecret     = 42,
    DegenerateNodeId        = 43,
    AuthFailed              = 44,
    InvalidSignature        = 45,
    NodeIdMismatch          = 46,
    WrongFrameType          = 47,
    AddressMismatch         = 48,
    TruncatedFrame          = 49,
    FrameTooLarge           = 50,
    InvalidHandshakeState   = 51,
    StaticKeyMismatch       = 52,
    InvalidRatchetHeader    = 53,
    UnknownDhGeneration     = 54,
    ReplayOrMissingKey      = 55,
    SkipLimitExceeded       = 56,
    InvalidAckPayload       = 57,
    GroupMismatch           = 58,
    MissingSenderChain      = 59,
    DmOnlyPortForbidden     = 60,
    MemberTableFull         = 61,

    // Piconet & gateway errors (70..89)
    BleInvalidFlags         = 70,
    BleUnexpectedChunk      = 71,
    BleMtuTooSmall          = 72,
    BleReassemblyTimeout    = 73,
    GatewayWrongPort        = 74,
    GatewayInvalidTrustTier = 75,
    GatewayHopLimitExceeded = 76,
    GatewayInvalidNetTag    = 77,
    GatewayInvalidLabel     = 78,
    GatewayInvalidField     = 79,

    // Backend errors (90..99)
    BackendNotAvailable     = 90,
};

constexpr const char* status_to_string(Status s) noexcept {
    switch (s) {
        case Status::Ok:                      return "Ok";
        case Status::BufferTooSmall:          return "BufferTooSmall";
        case Status::InvalidLength:           return "InvalidLength";
        case Status::UnsupportedVersion:      return "UnsupportedVersion";
        case Status::UnknownFrameType:        return "UnknownFrameType";
        case Status::ReservedBitsSet:         return "ReservedBitsSet";
        case Status::InvalidHopCounts:        return "InvalidHopCounts";
        case Status::InvalidSourceId:         return "InvalidSourceId";
        case Status::ZeroReplayCounter:       return "ZeroReplayCounter";
        case Status::InvalidFieldCombination: return "InvalidFieldCombination";
        case Status::InvalidArgument:         return "InvalidArgument";
        case Status::CborTruncated:           return "CborTruncated";
        case Status::CborNonMinimalInteger:   return "CborNonMinimalInteger";
        case Status::CborIndefiniteForbidden: return "CborIndefiniteForbidden";
        case Status::CborInvalidAddInfo:      return "CborInvalidAddInfo";
        case Status::CborNonUintMapKey:       return "CborNonUintMapKey";
        case Status::CborDuplicateMapKey:     return "CborDuplicateMapKey";
        case Status::CborUnsortedMapKeys:     return "CborUnsortedMapKeys";
        case Status::CborInvalidUtf8:         return "CborInvalidUtf8";
        case Status::CborDepthExceeded:       return "CborDepthExceeded";
        case Status::CborUnsupportedType:     return "CborUnsupportedType";
        case Status::CborTrailingBytes:       return "CborTrailingBytes";
        case Status::KeyReuseForbidden:       return "KeyReuseForbidden";
        case Status::WeakX25519Key:           return "WeakX25519Key";
        case Status::AllZeroSharedSecret:     return "AllZeroSharedSecret";
        case Status::DegenerateNodeId:        return "DegenerateNodeId";
        case Status::AuthFailed:              return "AuthFailed";
        case Status::InvalidSignature:        return "InvalidSignature";
        case Status::NodeIdMismatch:          return "NodeIdMismatch";
        case Status::WrongFrameType:          return "WrongFrameType";
        case Status::AddressMismatch:         return "AddressMismatch";
        case Status::TruncatedFrame:          return "TruncatedFrame";
        case Status::FrameTooLarge:           return "FrameTooLarge";
        case Status::InvalidHandshakeState:   return "InvalidHandshakeState";
        case Status::StaticKeyMismatch:       return "StaticKeyMismatch";
        case Status::InvalidRatchetHeader:    return "InvalidRatchetHeader";
        case Status::UnknownDhGeneration:     return "UnknownDhGeneration";
        case Status::ReplayOrMissingKey:      return "ReplayOrMissingKey";
        case Status::SkipLimitExceeded:       return "SkipLimitExceeded";
        case Status::InvalidAckPayload:       return "InvalidAckPayload";
        case Status::GroupMismatch:           return "GroupMismatch";
        case Status::MissingSenderChain:      return "MissingSenderChain";
        case Status::DmOnlyPortForbidden:     return "DmOnlyPortForbidden";
        case Status::MemberTableFull:         return "MemberTableFull";
        case Status::BleInvalidFlags:         return "BleInvalidFlags";
        case Status::BleUnexpectedChunk:      return "BleUnexpectedChunk";
        case Status::BleMtuTooSmall:          return "BleMtuTooSmall";
        case Status::BleReassemblyTimeout:    return "BleReassemblyTimeout";
        case Status::GatewayWrongPort:        return "GatewayWrongPort";
        case Status::GatewayInvalidTrustTier: return "GatewayInvalidTrustTier";
        case Status::GatewayHopLimitExceeded: return "GatewayHopLimitExceeded";
        case Status::GatewayInvalidNetTag:    return "GatewayInvalidNetTag";
        case Status::GatewayInvalidLabel:     return "GatewayInvalidLabel";
        case Status::GatewayInvalidField:     return "GatewayInvalidField";
        case Status::BackendNotAvailable:     return "BackendNotAvailable";
    }
    return "Unknown";
}

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_COMMON_H
