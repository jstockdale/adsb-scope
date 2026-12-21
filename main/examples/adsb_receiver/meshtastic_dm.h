/**
 * meshtastic_dm.h - a Meshtastic direct message as a whole frame, built
 * from meshy's primitives (X25519 + SHA-256 + AES-256-CCM, meshy_pki.h).
 *
 * Receiving needs nothing from here: MeshSession::processRx tries PKI first
 * for a frame addressed to this node with channel hash 0. Sending is built
 * here rather than with MeshSession::buildDmTx because that one always
 * clears the Data protobuf's ok_to_mqtt bit, and this application lets the
 * user choose it ("meshy mqtt on|off"), for direct messages as for the rest.
 *
 * Kept apart from the radio task so that harness/meshy/test_meshy.cpp runs
 * the very same code on a PC against frames made by another implementation.
 * Up to coh8 this file and meshtastic_pkc.c held an implementation of the
 * encryption of their own.
 */
#pragma once

#include <meshy/meshy.h>

/// Longest Data protobuf that fits one frame as a direct message.
#define MESH_DM_MAX_DATA MESH_PKI_MAX_PLAINTEXT

/**
 * Build the frame of a direct message from `from` to `to`, encrypted with
 * our private key and the addressee's public key. `extra_nonce` is the 4
 * random bytes the protocol puts at the end of the frame (it must not repeat
 * for one sender, packet id and addressee: draw it from a real RNG).
 * want_ack is always set: the addressee answers with a Routing packet.
 * `frame` must hold MESH_MAX_PAYLOAD bytes. Returns the frame length, or 0
 * when the payload does not fit or a key cannot be used.
 */
size_t meshBuildDmFrame(uint8_t *frame,
                        uint32_t to, uint32_t from, uint32_t packet_id,
                        uint8_t hop_limit,
                        const uint8_t our_priv[32], const uint8_t their_pub[32],
                        uint32_t extra_nonce,
                        MeshPortNum portnum,
                        const uint8_t *payload, size_t payload_len,
                        bool ok_to_mqtt);

#ifdef MESHTASTIC_DM_IMPLEMENTATION
// meshPkiEncrypt takes the extra nonce only through a callback. One frame is
// built at a time (the radio's TX task; a test), so a file-scope value read
// by the callback is enough.
static uint32_t s_dm_extra_nonce;
static uint32_t dm_extra_nonce(void) { return s_dm_extra_nonce; }

size_t meshBuildDmFrame(uint8_t *frame,
                        uint32_t to, uint32_t from, uint32_t packet_id,
                        uint8_t hop_limit,
                        const uint8_t our_priv[32], const uint8_t their_pub[32],
                        uint32_t extra_nonce,
                        MeshPortNum portnum,
                        const uint8_t *payload, size_t payload_len,
                        bool ok_to_mqtt)
{
    if (!frame || !our_priv || !their_pub || payload_len > MESH_DM_MAX_DATA) return 0;
    uint8_t data[MESH_DM_MAX_DATA], sealed[MESH_MAX_FRAME_PAYLOAD];
    size_t data_len = meshEncodeData(data, sizeof data, portnum, payload, payload_len,
                                     false, ok_to_mqtt);
    size_t sealed_len = 0;
    if (data_len != 0) {
        s_dm_extra_nonce = extra_nonce;
        sealed_len = meshPkiEncrypt(our_priv, their_pub, from, packet_id,
                                    data, data_len, sealed, dm_extra_nonce);
    }
    memset(data, 0, sizeof data);
    if (sealed_len == 0) return 0;
    uint8_t hop = hop_limit > 7 ? 7 : hop_limit;
    return meshBuildPacket(frame, to, from, packet_id,
                           hop, hop,              // hop_start = hop_limit when originating
                           true, false,           // want_ack, not via MQTT
                           0,                     // channel hash 0 marks a direct message
                           0, 0, sealed, sealed_len);
}
#endif
