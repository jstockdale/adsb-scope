// SPDX-License-Identifier: BSD-3-Clause
// MESHY-MIGRATE-IGNORE (names the Meshtastic-compatible side on purpose)
//
// meshy/protocols.h – everything, for a program that handles more than one
// mesh protocol.
//
//   <meshy/meshy.h>                    the Meshtastic-compatible side alone,
//                                      as it has always been
//   <meshy/meshtastic/meshtastic.h>    the same, with meshy::meshtastic names
//   <meshy/meshcore/meshcore.h>        the MeshCore side, meshy::meshcore
//   <meshy/identify.h>                 which protocol is this frame?
//   <meshy/protocols.h>                all of the above
//
// A program that receives on both kinds of network looks like this:
//
//   #include <meshy/protocols.h>
//
//   void onFrame(const uint8_t* raw, size_t len, uint8_t sync_word,
//                float rssi, float snr) {
//       meshy::dispatch(meshy::identify(raw, len, sync_word),
//           [&](meshy::MeshtasticBytes frame) {
//               MeshRxResult rx{};
//               if (session.processRx(frame, rssi, snr, &rx) && rx.decrypted) { ... }
//           },
//           [&](meshy::MeshCoreBytes frame) {
//               meshy::meshcore::Frame f;
//               if (meshy::meshcore::decode_frame(frame, f) == meshy::meshcore::Status::Ok) { ... }
//           },
//           [&](const meshy::Identified&) { /* neither network's frame */ });
//   }
//
// The two sides share no state and no types. What joins them is the tag on
// the bytes (meshy/protocol.h): each side's entry points accept frames
// tagged for it and refuse to compile for the other's.
//
// Linking: the Meshtastic-compatible side is header-only. The MeshCore side
// needs its implementation compiled once; link meshy::meshcore, or see
// <meshy/meshcore/meshcore.h>. Identifying frames needs neither: it uses
// only the two frame parsers, which are header-only.

#ifndef MESHY_PROTOCOLS_H
#define MESHY_PROTOCOLS_H

#include "protocol.h"
#include "meshtastic/meshtastic.h"
#include "meshcore/meshcore.h"
#include "kestrel/kestrel.h"
#include "identify.h"

#endif // MESHY_PROTOCOLS_H
