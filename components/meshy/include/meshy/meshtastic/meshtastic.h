// SPDX-License-Identifier: BSD-3-Clause
// MESHY-MIGRATE-IGNORE (names the Meshtastic-compatible side on purpose)
//
// meshy/meshtastic/meshtastic.h – the Meshtastic-compatible side of meshy,
// by name.
//
// meshy started as a Meshtastic-compatible library, and that side's API
// lives in the global namespace: MeshSession, meshParsePacket,
// MESH_SYNC_WORD. It still does, and <meshy/meshy.h> still includes all of
// it; nothing a program written against it uses has moved or been renamed.
//
// Now that meshy speaks a second protocol, this header gives the same API a
// second spelling under meshy::meshtastic, for code that handles both and
// wants each call to say which protocol it is for:
//
//   #include <meshy/meshtastic/meshtastic.h>
//
//   meshy::meshtastic::Session session;                 // ::MeshSession
//   meshy::meshtastic::RxResult rx{};                   // ::MeshRxResult
//   session.init(REGION_US, MODEM_LONG_FAST, ROLE_CLIENT, node);
//
// The types are aliases, not copies: meshy::meshtastic::Session and
// MeshSession are one type, and code using either spelling links with code
// using the other. Enumerators (REGION_US, PORT_TEXT_MESSAGE, ...) and
// macros (MESH_ADDR_BROADCAST, ...) keep their global names; they can also
// be written through the alias, as meshy::meshtastic::Region::REGION_US.
//
// "Meshtastic" names the protocol this side is wire-compatible with. meshy
// is not affiliated with the Meshtastic project; see the README.

#ifndef MESHY_MESHTASTIC_MESHTASTIC_H
#define MESHY_MESHTASTIC_MESHTASTIC_H

#include "../meshy.h"
#include "../protocol.h"

namespace meshy {
namespace meshtastic {

// The protocol this namespace implements, and the sync word its networks use.
inline constexpr ::meshy::Protocol kProtocol     = ::meshy::Protocol::Meshtastic;
inline constexpr std::uint8_t      kLoRaSyncWord = MESH_SYNC_WORD;

// ---- Session and receive result (meshy_radio.h) -----------------------------
using Session         = ::MeshSession;
using RxResult        = ::MeshRxResult;
using RadioConfig     = ::MeshRadioConfig;
using FreqConfig      = ::MeshFreqConfig;
using DelayWindow     = ::MeshDelayWindow;
using PacketIdGen     = ::MeshPacketIdGen;
using PacketHistory   = ::MeshPacketHistory;
using OutboundHistory = ::MeshOutboundHistory;

// ---- Frame (meshy_packet.h) -------------------------------------------------
using RxPacket     = ::MeshRxPacket;
using PacketHeader = ::MeshPacketHeader;

// ---- Messages (meshy_pb.h) --------------------------------------------------
using Data          = ::MeshData;
using User          = ::MeshUser;
using Position      = ::MeshPosition;
using Telemetry     = ::MeshTelemetry;
using DeviceMetrics = ::MeshDeviceMetrics;
using Routing       = ::MeshRouting;
using RoutingError  = ::MeshRoutingError;
using PortNum       = ::MeshPortNum;

// ---- Channels and keys (meshy_channel.h, meshy_crypto.h, meshy_pki.h) ------
using Channel      = ::MeshChannel;
using ChannelTable = ::MeshChannelTable;
using CryptoKey    = ::MeshCryptoKey;
using PkiIdentity  = ::MeshPkiIdentity;
using NodeKey      = ::MeshNodeKey;
using NodeKeyStore = ::MeshNodeKeyStore;
using KeyPinResult = ::MeshKeyPinResult;

// ---- Radio settings (meshy_config.h) ----------------------------------------
using Region      = ::MeshRegion;
using ModemPreset = ::MeshModemPreset;
using Role        = ::MeshRole;

// ---- Functions, under the names they already have ---------------------------
using ::meshParsePacket;
using ::meshBuildPacket;
using ::meshBuildRelay;
using ::meshAckHopBudget;
using ::shouldRebroadcast;

using ::meshDecodeData;
using ::meshEncodeData;
using ::meshDecodeUser;
using ::meshEncodeUser;
using ::meshDecodePosition;
using ::meshDecodeTelemetry;
using ::meshDecodeDeviceMetrics;
using ::meshDecodeRouting;
using ::meshEncodeRouting;

using ::meshExpandPsk;
using ::meshComputeChannelHash;
using ::meshEncrypt;
using ::meshDecrypt;
using ::meshGenerateKeyPair;
using ::meshPkiEncrypt;
using ::meshPkiDecrypt;

using ::meshBuildRadioConfig;
using ::meshCalcFrequency;
using ::meshPacketAirtimeMs;
using ::meshSlotTimeMs;
using ::meshTxDelayMs;
using ::meshRebroadcastDelayMs;
using ::meshRebroadcastWindowMs;
using ::meshGetRegion;
using ::meshPresetName;
using ::meshPresetParams;

// ---- Entry points for a frame identified as Meshtastic ----------------------
//
// meshy::identify() (meshy/identify.h) hands back the frame tagged with its
// protocol. These take that tag and nothing else, so a MeshCore frame
// cannot reach them. They are the same calls as meshParsePacket and
// MeshSession::processRx, which accept the tag directly as well.

inline bool parse(::meshy::MeshtasticBytes frame, RxPacket* out) {
    return ::meshParsePacket(frame, out);
}

inline bool process_rx(Session& session, ::meshy::MeshtasticBytes frame,
                       float rssi, float snr, RxResult* result) {
    return session.processRx(frame, rssi, snr, result);
}

} // namespace meshtastic
} // namespace meshy

#endif // MESHY_MESHTASTIC_MESHTASTIC_H
