// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/radio.h
//
// Spec §5: the LoRa parameters every MeshCore node must share, and the
// tagged-frame entry point of the frame decoder.
//
// §5 fixes four things: the sync word, the preamble length, the LoRa CRC
// and the header mode. Two nodes that differ in any of them do not hear
// each other. Frequency, bandwidth, spreading factor, coding rate and
// transmit power are set per network; the values below for those are the
// specification's defaults, not something a deployment can be assumed to
// use.
//
// This module owns no radio. These are the numbers to hand to one.

#ifndef MESHY_MESHCORE_DETAIL_RADIO_H
#define MESHY_MESHCORE_DETAIL_RADIO_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/wire.h"
#include "meshy/protocol.h"

#include <cstdint>

namespace meshy::meshcore {

// ---------------------------------------------------------------------------
// Fixed by §5.
// ---------------------------------------------------------------------------

// LoRa sync word, the "private network" value.  On an SX126x this is
// written to the two sync-word registers as 0x14 0x24; on an SX127x it is
// the register value itself.
inline constexpr std::uint8_t  kLoRaSyncWord         = 0x12;
inline constexpr std::uint16_t kLoRaPreambleSymbols  = 16;
inline constexpr bool          kLoRaCrcEnabled       = true;
inline constexpr bool          kLoRaExplicitHeader   = true;

static_assert(kLoRaSyncWord == ::meshy::kSyncWordMeshCore,
              "meshy/protocol.h and the MeshCore specification disagree on the sync word");

// ---------------------------------------------------------------------------
// §5 defaults.  Per network; confirm what the network in range uses.
// ---------------------------------------------------------------------------

inline constexpr std::uint32_t kDefaultFrequencyHz    = 915000000u;
inline constexpr std::uint32_t kDefaultBandwidthHz    = 250000u;
inline constexpr std::uint8_t  kDefaultSpreadingFactor = 10;
inline constexpr std::uint8_t  kDefaultCodingRate      = 5;      // 4/5; §5 encodes 4/N as N
inline constexpr std::int8_t   kDefaultTxPowerDbm      = 20;

// ---------------------------------------------------------------------------
// decode_frame for a frame that has been identified as MeshCore.
//
// The same decoder as decode_frame(const_byte_span, Frame&), reached
// through the tag (meshy/protocol.h).  A frame tagged as another protocol
// does not convert, so handing this one a Meshtastic frame is a compile
// error rather than a frame that happens to parse.
// ---------------------------------------------------------------------------

inline Status decode_frame(::meshy::MeshCoreBytes input, Frame& out) noexcept {
    return decode_frame(const_byte_span{ input.data(), input.size() }, out);
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_RADIO_H
