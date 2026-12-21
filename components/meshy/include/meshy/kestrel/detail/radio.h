// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/radio.h
//
// Kestrel v1 RFC-0002 §1 LoRa radio profile parameters and the tagged-frame
// decode_frame(meshy::KestrelBytes, Frame&) entry point.

#ifndef MESHY_KESTREL_DETAIL_RADIO_H
#define MESHY_KESTREL_DETAIL_RADIO_H

#include "meshy/kestrel/detail/common.h"
#include "meshy/kestrel/detail/wire.h"
#include "meshy/protocol.h"

#include <cstdint>

namespace meshy::kestrel {

// Private Kestrel v1 LoRa sync word (`0x5464` in SX126x 16-bit sync registers).
inline constexpr std::uint8_t  kLoRaSyncWord          = 0x56u;
inline constexpr std::uint16_t kLoRaSyncWordSx126x    = 0x5464u;
inline constexpr std::uint16_t kLoRaPreambleSymbols   = 8u;
inline constexpr bool          kLoRaCrcEnabled        = true;
inline constexpr bool          kLoRaExplicitHeader    = true;

static_assert(kLoRaSyncWord == ::meshy::kSyncWordKestrel,
              "meshy/protocol.h and Kestrel RFC-0002 disagree on the sync word");

// Default US915 Kestrel v1 bench RF profile (RFC-0002 §1).
inline constexpr std::uint32_t kDefaultFrequencyHz     = 906875000u;
inline constexpr std::uint32_t kDefaultBandwidthHz     = 250000u;
inline constexpr std::uint8_t  kDefaultSpreadingFactor = 9u;
inline constexpr std::uint8_t  kDefaultCodingRate      = 5u;   // 4/5
inline constexpr std::int8_t   kDefaultTxPowerDbm      = 22;

// Tagged entry point for frames identified by meshy::identify().
inline Status decode_frame(::meshy::KestrelBytes input, Frame& out,
                           std::size_t max_mtu = kMaxLoraFrameLen) noexcept {
    return decode_frame(const_byte_span{ input.data(), input.size() }, out, max_mtu);
}

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_RADIO_H
