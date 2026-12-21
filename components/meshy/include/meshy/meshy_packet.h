// SPDX-License-Identifier: BSD-3-Clause
//
// meshy_packet.h — on-wire LoRa frame header (16 bytes), parse + build.
//
// Frame layout (little-endian for u32 fields):
//   [ to (4) | from (4) | id (4) | flags (1) | channel (1) | next_hop (1) | relay_node (1) | payload... ]
//
// flags byte:
//   bits 0..2  hop_limit     (0..7)
//   bit 3      want_ack
//   bit 4      via_mqtt
//   bits 5..7  hop_start     (0..7)
//
// The header struct's memory layout is wire-normative: the packed attribute
// is required, and sizeof() == 16 is asserted at compile time.

#ifndef MESHY_PACKET_H
#define MESHY_PACKET_H

#include "meshy_config.h"
#include "protocol.h"       // meshy::MeshtasticBytes
#include <cstdint>
#include <cstddef>
#include <cstring>

static_assert(meshy::kSyncWordMeshtastic == MESH_SYNC_WORD,
              "meshy/protocol.h and meshy_config.h disagree on the sync word");

#define MESH_FLAGS_HOP_LIMIT_MASK   0x07
#define MESH_FLAGS_WANT_ACK_MASK    0x08
#define MESH_FLAGS_VIA_MQTT_MASK    0x10
#define MESH_FLAGS_HOP_START_MASK   0xE0
#define MESH_FLAGS_HOP_START_SHIFT  5

#define MESH_ADDR_BROADCAST  0xFFFFFFFFu

typedef struct __attribute__((packed)) {
    uint32_t to;
    uint32_t from;
    uint32_t id;
    uint8_t  flags;
    uint8_t  channel;
    uint8_t  next_hop;
    uint8_t  relay_node;
} MeshPacketHeader;

static_assert(sizeof(MeshPacketHeader) == 16,
              "MeshPacketHeader must be exactly 16 bytes wide");

// Capacity for the per-frame payload buffer kept inline in MeshRxPacket.
// The full LoRa frame is bounded by MESH_MAX_PAYLOAD; subtracting the
// header gives the maximum encrypted-payload size that can ride inside.
constexpr size_t MESH_RX_PAYLOAD_CAPACITY = MESH_MAX_PAYLOAD - MESH_HEADER_LEN;
static_assert(MESH_RX_PAYLOAD_CAPACITY == 239, "expected 239-byte rx payload window");

// The same bound seen from the TX side: the most payload bytes that fit
// behind the header in one frame. meshBuildPacket refuses anything larger.
// [AUD-07]
constexpr size_t MESH_MAX_FRAME_PAYLOAD = MESH_RX_PAYLOAD_CAPACITY;

struct MeshRxPacket {
    uint32_t to;
    uint32_t from;
    uint32_t id;

    uint8_t  hop_limit;
    uint8_t  hop_start;
    bool     want_ack;
    bool     via_mqtt;
    uint8_t  channel_hash;
    uint8_t  next_hop;
    uint8_t  relay_node;

    uint8_t  payload[MESH_RX_PAYLOAD_CAPACITY];
    size_t   payload_len;

    float    rssi;
    float    snr;

    int8_t   channel_index;   // -1 until set by tryDecrypt; index of matching channel
};

// ---------- LE u32 helpers ---------------------------------------------------

static inline uint32_t meshReadU32LE(const uint8_t* p) {
    return  (uint32_t)p[0]
         | ((uint32_t)p[1] <<  8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static inline void meshWriteU32LE(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v       & 0xFF);
    p[1] = (uint8_t)((v >>  8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

// ---------- Parse / build ----------------------------------------------------

// Parses a raw frame. Returns false if it is shorter than a header or longer
// than MESH_MAX_PAYLOAD (255) bytes.
//
// [VAL-7]: a longer buffer is refused, not truncated. A LoRa radio cannot
// deliver more than 255 bytes, so anything longer is a caller error, and a
// truncated frame would only be handed on to fail decryption or, worse,
// decode as something it is not.
static inline bool meshParsePacket(const uint8_t* raw, size_t len, MeshRxPacket* pkt) {
    if (raw == nullptr || pkt == nullptr) return false;
    if (len < MESH_HEADER_LEN) return false;
    if (len > MESH_MAX_PAYLOAD) return false;

    // Start from a clean struct, so one that is reused does not keep the
    // tail of a longer payload it held before. [SEC-16]
    std::memset(pkt, 0, sizeof(*pkt));

    pkt->to   = meshReadU32LE(raw + 0);
    pkt->from = meshReadU32LE(raw + 4);
    pkt->id   = meshReadU32LE(raw + 8);

    uint8_t flags    = raw[12];
    pkt->hop_limit   = (uint8_t)( flags & MESH_FLAGS_HOP_LIMIT_MASK);
    pkt->want_ack    = (flags & MESH_FLAGS_WANT_ACK_MASK)  != 0;
    pkt->via_mqtt    = (flags & MESH_FLAGS_VIA_MQTT_MASK)  != 0;
    pkt->hop_start   = (uint8_t)((flags & MESH_FLAGS_HOP_START_MASK) >> MESH_FLAGS_HOP_START_SHIFT);
    pkt->channel_hash = raw[13];
    pkt->next_hop    = raw[14];
    pkt->relay_node  = raw[15];

    size_t payload_len = len - MESH_HEADER_LEN;   // at most MESH_RX_PAYLOAD_CAPACITY, by the check above
    if (payload_len > 0) {
        std::memcpy(pkt->payload, raw + MESH_HEADER_LEN, payload_len);
    }
    pkt->payload_len   = payload_len;

    pkt->rssi          = 0.0f;
    pkt->snr           = 0.0f;
    pkt->channel_index = -1;
    return true;
}

// The same parser for a frame that has been identified as Meshtastic
// (meshy/identify.h). A frame tagged as another protocol does not convert,
// so handing this a MeshCore frame is a compile error instead of 16 bytes
// read as a header that was never one.
static inline bool meshParsePacket(meshy::MeshtasticBytes frame, MeshRxPacket* pkt) {
    return meshParsePacket(frame.data(), frame.size(), pkt);
}

// Builds a frame into `out` and returns its length, or 0 on error. `out` must
// have room for MESH_HEADER_LEN + payload_len bytes; MESH_MAX_PAYLOAD (255)
// always suffices.
//
// [AUD-07]: a payload longer than MESH_MAX_FRAME_PAYLOAD (239) cannot go on
// the air in one frame, so it is refused and nothing is written. A null
// payload with a non-zero length is refused for the same reason: the
// returned length would cover bytes that were never written.
static inline size_t meshBuildPacket(uint8_t* out,
                                     uint32_t to, uint32_t from, uint32_t id,
                                     uint8_t hop_limit, uint8_t hop_start,
                                     bool want_ack, bool via_mqtt,
                                     uint8_t channel_hash,
                                     uint8_t next_hop, uint8_t relay_node,
                                     const uint8_t* payload, size_t payload_len) {
    if (out == nullptr) return 0;
    if (payload_len > MESH_MAX_FRAME_PAYLOAD) return 0;
    if (payload_len > 0 && payload == nullptr) return 0;

    meshWriteU32LE(out + 0, to);
    meshWriteU32LE(out + 4, from);
    meshWriteU32LE(out + 8, id);

    // Truncate hop fields to 3 bits per the wire format. Caller is expected
    // to clamp before calling, but masking here is cheap and avoids stray
    // high bits leaking into other flag bits.
    uint8_t flags = (uint8_t)(hop_limit & MESH_FLAGS_HOP_LIMIT_MASK);
    if (want_ack) flags |= MESH_FLAGS_WANT_ACK_MASK;
    if (via_mqtt) flags |= MESH_FLAGS_VIA_MQTT_MASK;
    flags |= (uint8_t)((hop_start << MESH_FLAGS_HOP_START_SHIFT) & MESH_FLAGS_HOP_START_MASK);
    out[12] = flags;
    out[13] = channel_hash;
    out[14] = next_hop;
    out[15] = relay_node;

    if (payload_len > 0) {
        std::memcpy(out + MESH_HEADER_LEN, payload, payload_len);
    }
    return MESH_HEADER_LEN + payload_len;
}

#endif // MESHY_PACKET_H
