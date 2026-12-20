/**
 * meshtastic_dm.h - a Meshtastic direct message as a whole frame: the
 * 16-byte header, and a Data protobuf encrypted for one node
 * (meshtastic_pkc.h).
 *
 * Kept apart from the radio task so that harness/meshy/test_dm.cpp can run
 * the very same code on a PC against frames made by another implementation.
 */
#pragma once

#include "meshtastic_config.h"
#include "meshtastic_packet.h"
#include "meshtastic_pb.h"
#include "meshtastic_pkc.h"

/// Longest Data protobuf that fits one frame as a direct message.
#define MESH_DM_MAX_DATA (MESH_MAX_PAYLOAD - sizeof(MeshPacketHeader) - MPKC_OVERHEAD)

/**
 * True when a received packet has the shape of a direct message for
 * `our_node`: addressed to that node alone, channel-hash byte 0, and long
 * enough to hold the tag and the extra nonce.
 */
static inline bool meshIsDmFor(const MeshRxPacket *pkt, uint32_t our_node) {
    return pkt->to == our_node && pkt->to != MESH_ADDR_BROADCAST &&
           pkt->channel_hash == 0 && pkt->payload_len > MPKC_OVERHEAD;
}

/**
 * Decrypt and decode a direct message. `key` is
 * mpkc_derive_key(our private key, the sender's public key).
 * Returns false when it does not authenticate or is not a Data protobuf.
 */
static inline bool meshOpenDm(const MeshRxPacket *pkt, const uint8_t key[32], MeshData *out) {
    uint8_t plain[sizeof(pkt->payload)];
    if (pkt->payload_len > sizeof(pkt->payload)) return false;
    int n = mpkc_open(key, pkt->from, pkt->id, pkt->payload, pkt->payload_len, plain);
    if (n < 0) return false;
    return meshDecodeData(plain, (size_t)n, out);
}

/**
 * Build the frame of a direct message. `extra` is 4 fresh random bytes.
 * want_ack is always set: the addressee answers with a Routing packet.
 * `frame` must hold MESH_MAX_PAYLOAD bytes. Returns the frame length, or 0
 * when the payload does not fit.
 */
static inline size_t meshBuildDmFrame(uint8_t *frame,
                                      uint32_t to, uint32_t from, uint32_t packet_id,
                                      uint8_t hop_limit,
                                      const uint8_t key[32], const uint8_t extra[4],
                                      MeshPortNum portnum,
                                      const uint8_t *payload, size_t payload_len,
                                      bool ok_to_mqtt)
{
    uint8_t data[MESH_MAX_PAYLOAD], sealed[MESH_MAX_PAYLOAD];
    if (payload_len > MESH_DM_MAX_DATA) return 0;
    size_t data_len = meshEncodeData(data, MESH_DM_MAX_DATA, portnum, payload, payload_len,
                                     false, ok_to_mqtt);
    if (data_len == 0) return 0;                  // did not fit
    size_t sealed_len = mpkc_seal(key, from, packet_id, extra, data, data_len, sealed);
    if (sealed_len == 0) return 0;
    uint8_t hop = hop_limit & 0x07;
    return meshBuildPacket(frame, to, from, packet_id,
                           hop, hop,              // hop_start = hop_limit when originating
                           true, false,           // want_ack, not via MQTT
                           0,                     // channel hash 0 marks a direct message
                           0, 0, sealed, sealed_len);
}

/**
 * The error_reason of a Routing payload (meshtastic.Routing, field 3);
 * 0 = none, which is what an acknowledgement carries.
 */
static inline uint32_t meshRoutingError(const uint8_t *payload, size_t len) {
    uint32_t reason = 0;
    PbCursor c = pbCursor(payload, len);
    while (!c.exhausted()) {
        uint32_t field; uint8_t wtype;
        if (!c.readTag(&field, &wtype)) break;
        if (field == 3 && wtype == 0) {
            uint64_t v;
            if (!c.readVarint(&v)) break;
            reason = (uint32_t)v;
        } else if (!c.skipField(wtype)) {
            break;
        }
    }
    return reason;
}
