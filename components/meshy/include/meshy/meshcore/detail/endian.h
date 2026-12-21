// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/endian.h
//
// Explicit byte-by-byte little-endian load / store helpers for the wire
// format.  Spec §2: "All multi-byte integer fields are little-endian
// unless explicitly stated otherwise."
//
// All loads and stores walk individual bytes through bit-shifts and
// masks; no memcpy from the wire buffer, no unaligned-access reliance,
// no platform-byte-order assumptions.  This matters on ESP32-P4 (RISC-V)
// and on any big-endian platform.

#ifndef MESHY_MESHCORE_DETAIL_ENDIAN_H
#define MESHY_MESHCORE_DETAIL_ENDIAN_H

#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

// ---- Loads ----------------------------------------------------------------

inline std::uint16_t load_le_u16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(
          (static_cast<std::uint16_t>(p[0])     )
        | (static_cast<std::uint16_t>(p[1]) << 8));
}

inline std::uint32_t load_le_u32(const std::uint8_t* p) noexcept {
    return  (static_cast<std::uint32_t>(p[0])      )
          | (static_cast<std::uint32_t>(p[1]) <<  8)
          | (static_cast<std::uint32_t>(p[2]) << 16)
          | (static_cast<std::uint32_t>(p[3]) << 24);
}

// Signed load: read the unsigned value, then bit-reinterpret via memcpy.
// memcpy between two same-size integer locals is the standard well-defined
// C++17 idiom for bit-reinterpretation; it does not introduce any wire
// alignment dependency, which is what the codec's "no memcpy of multi-byte
// ints" rule actually forbids.
inline std::int32_t load_le_i32(const std::uint8_t* p) noexcept {
    const std::uint32_t u = load_le_u32(p);
    std::int32_t s;
    std::memcpy(&s, &u, sizeof(s));
    return s;
}

// ---- Stores ---------------------------------------------------------------

inline void store_le_u16(std::uint8_t* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::uint8_t>( v        & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >>  8) & 0xFFu);
}

inline void store_le_u32(std::uint8_t* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::uint8_t>( v        & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >>  8) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

inline void store_le_i32(std::uint8_t* p, std::int32_t v) noexcept {
    std::uint32_t u;
    std::memcpy(&u, &v, sizeof(u));
    store_le_u32(p, u);
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_ENDIAN_H
