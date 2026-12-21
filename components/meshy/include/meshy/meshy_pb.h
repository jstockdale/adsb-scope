// SPDX-License-Identifier: BSD-3-Clause
//
// meshy_pb.h — protobuf wire format primitives + Meshtastic messages.
//
// The protobuf subset implemented here covers wire types 0 (varint), 1
// (64-bit), 2 (length-delimited), and 5 (32-bit). Wire types 3 and 4
// (deprecated groups) are not supported; skipField returns false on them.
//
// Encoders emit fields in field-number order. Decoders accept any order and
// skip unknown fields cleanly.

#ifndef MESHY_PB_H
#define MESHY_PB_H

#include "meshy_packet.h"
#include <cstdint>
#include <cstddef>
#include <cstring>

// ---------- Port number table (wire-fixed) -----------------------------------

enum MeshPortNum : uint16_t {
    PORT_UNKNOWN          = 0,
    PORT_TEXT_MESSAGE     = 1,
    PORT_POSITION         = 3,
    PORT_NODEINFO         = 4,
    PORT_ROUTING          = 5,
    PORT_ADMIN            = 6,
    PORT_WAYPOINT         = 8,
    PORT_TELEMETRY        = 67,
    PORT_TRACEROUTE       = 70,
    PORT_NEIGHBORINFO     = 71,
};

// ---------- Zigzag -----------------------------------------------------------

static inline uint32_t pbZigzagEncode32(int32_t n) {
    // Written without a right shift of a negative value, which C++17 leaves
    // to the implementation. [SEC-12]
    return ((uint32_t)n << 1) ^ (n < 0 ? 0xFFFFFFFFu : 0u);
}

static inline int32_t pbZigzagDecode32(uint32_t u) {
    // The right-hand mask is 0 when LSB=0 and 0xFFFFFFFF when LSB=1.
    return (int32_t)((u >> 1) ^ (uint32_t)(0u - (u & 1u)));
}

// ---------- Reader -----------------------------------------------------------

struct PbCursor {
    const uint8_t* buf;
    size_t pos;
    size_t len;

    bool exhausted() const { return pos >= len; }
    size_t remaining() const { return pos >= len ? 0 : (len - pos); }

    // Length checks in this struct compare the decoded length against
    // remaining() and never compute `pos + length`. A length varint can be
    // as large as 2^64 - 1, and adding that to pos wraps around: the sum
    // looks in-bounds, the cursor moves backwards, and a decode loop over
    // attacker-supplied bytes never terminates. [VAL-1]

    // Every read fails, without touching the cursor's buffer, when handed a
    // null output pointer. [SEC-13]

    bool readByte(uint8_t* out) {
        if (out == nullptr) return false;
        if (pos >= len) return false;
        *out = buf[pos++];
        return true;
    }

    // [SEC-12]: a varint is at most ten bytes, and the tenth can only carry
    // bit 63. Any other bit set there is a value wider than 64 bits; it used
    // to be accepted with the extra bits dropped.
    bool readVarint(uint64_t* out) {
        if (out == nullptr) return false;
        uint64_t result = 0;
        int shift = 0;
        while (pos < len) {
            uint8_t b = buf[pos++];
            if (shift == 63 && (b & 0xFE) != 0) return false;
            result |= (uint64_t)(b & 0x7F) << shift;
            if ((b & 0x80) == 0) {
                *out = result;
                return true;
            }
            shift += 7;
            if (shift > 63) return false;
        }
        return false;
    }

    bool readFixed32(uint32_t* out) {
        if (out == nullptr) return false;
        if (remaining() < 4) return false;
        *out = (uint32_t)buf[pos]
             | ((uint32_t)buf[pos + 1] <<  8)
             | ((uint32_t)buf[pos + 2] << 16)
             | ((uint32_t)buf[pos + 3] << 24);
        pos += 4;
        return true;
    }

    bool readFixed64(uint64_t* out) {
        if (out == nullptr) return false;
        if (remaining() < 8) return false;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= (uint64_t)buf[pos + i] << (8 * i);
        }
        pos += 8;
        *out = v;
        return true;
    }

    bool readFloat(float* out) {
        if (out == nullptr) return false;
        uint32_t u;
        if (!readFixed32(&u)) return false;
        // IEEE 754 little-endian on the wire — copy the bit pattern into
        // a float without invoking strict-aliasing UB.
        std::memcpy(out, &u, 4);
        return true;
    }

    // [SEC-12]: a tag is a 32-bit value and field numbers start at 1. A
    // wider tag used to be cut down to 32 bits, which made field 2^32 + 1
    // read as field 1; field 0 was skipped as if it were an unknown field.
    // Both now fail the decode.
    bool readTag(uint32_t* field, uint8_t* wire_type) {
        if (field == nullptr || wire_type == nullptr) return false;
        uint64_t tag;
        if (!readVarint(&tag)) return false;
        if (tag > 0xFFFFFFFFull) return false;
        if ((tag >> 3) == 0) return false;
        *field     = (uint32_t)(tag >> 3);
        *wire_type = (uint8_t)(tag & 0x07);
        return true;
    }

    // Reads the length-prefix and creates a sub-cursor over the inner bytes.
    // Advances *this* past the inner region.
    bool readLengthDelimited(PbCursor* sub) {
        if (sub == nullptr) return false;
        uint64_t l;
        if (!readVarint(&l)) return false;
        if (l > remaining()) return false;
        sub->buf = buf + pos;
        sub->pos = 0;
        sub->len = (size_t)l;
        pos += (size_t)l;
        return true;
    }

    // Lenient read: a field longer than max_len is truncated to max_len and
    // the cursor still advances past the whole field. Use this only where a
    // shortened value is harmless. Fields whose length is part of their
    // meaning (keys, payloads) go through readBytesStrict.
    bool readBytes(uint8_t* out, size_t max_len, size_t* out_len) {
        uint64_t l;
        if (!readVarint(&l)) return false;
        if (l > remaining()) return false;
        size_t copy = (l <= max_len) ? (size_t)l : max_len;
        if (copy > 0 && out != nullptr) {
            std::memcpy(out, buf + pos, copy);
        }
        pos += (size_t)l;
        if (out_len) *out_len = copy;
        return true;
    }

    // Strict read: a field longer than max_len is an error, not a value to
    // be shortened. Nothing is copied and the decode fails. [AUD-08]
    bool readBytesStrict(uint8_t* out, size_t max_len, size_t* out_len) {
        uint64_t l;
        if (!readVarint(&l)) return false;
        if (l > remaining()) return false;
        if (l > max_len) return false;
        if (l > 0 && out != nullptr) {
            std::memcpy(out, buf + pos, (size_t)l);
        }
        pos += (size_t)l;
        if (out_len) *out_len = (size_t)l;
        return true;
    }

    bool readString(char* out, size_t max_len, size_t* out_len) {
        if (out == nullptr || max_len == 0) return false;
        uint64_t l;
        if (!readVarint(&l)) return false;
        if (l > remaining()) return false;
        // Reserve one byte for the NUL terminator.
        size_t copy = (l < (max_len - 1)) ? (size_t)l : (max_len - 1);
        if (copy > 0) {
            std::memcpy(out, buf + pos, copy);
        }
        out[copy] = '\0';
        pos += (size_t)l;
        if (out_len) *out_len = copy;
        return true;
    }

    bool skipField(uint8_t wire_type) {
        switch (wire_type) {
            case 0: {  // varint
                uint64_t tmp;
                return readVarint(&tmp);
            }
            case 1: {  // 64-bit
                if (remaining() < 8) return false;
                pos += 8;
                return true;
            }
            case 2: {  // length-delimited
                uint64_t l;
                if (!readVarint(&l)) return false;
                if (l > remaining()) return false;
                pos += (size_t)l;
                return true;
            }
            case 5: {  // 32-bit
                if (remaining() < 4) return false;
                pos += 4;
                return true;
            }
            default:
                return false;  // wire types 3, 4 (deprecated groups) unsupported
        }
    }
};

// A null buffer gives an empty cursor, whatever length is claimed. [SEC-13]
static inline PbCursor pbCursor(const uint8_t* buf, size_t len) {
    return PbCursor{ buf, 0, (buf == nullptr) ? 0 : len };
}

// ---------- Writer -----------------------------------------------------------

struct PbWriter {
    uint8_t* buf;
    size_t pos;
    size_t capacity;

    bool full() const { return pos >= capacity; }
    size_t written() const { return pos; }

    bool writeByte(uint8_t b) {
        if (pos >= capacity) return false;
        buf[pos++] = b;
        return true;
    }

    bool writeVarint(uint64_t v) {
        do {
            uint8_t b = (uint8_t)(v & 0x7F);
            v >>= 7;
            if (v != 0) b |= 0x80;
            if (!writeByte(b)) return false;
        } while (v != 0);
        return true;
    }

    bool writeTag(uint32_t field, uint8_t wire_type) {
        return writeVarint(((uint64_t)field << 3) | (uint64_t)(wire_type & 0x07));
    }

    bool writeFixed32(uint32_t v) {
        if (pos > capacity || capacity - pos < 4) return false;
        buf[pos + 0] = (uint8_t)( v        & 0xFF);
        buf[pos + 1] = (uint8_t)((v >>  8) & 0xFF);
        buf[pos + 2] = (uint8_t)((v >> 16) & 0xFF);
        buf[pos + 3] = (uint8_t)((v >> 24) & 0xFF);
        pos += 4;
        return true;
    }

    bool writeBytes(uint32_t field, const uint8_t* data, size_t n) {
        if (n > 0 && data == nullptr) return false;
        if (!writeTag(field, 2)) return false;
        if (!writeVarint((uint64_t)n)) return false;
        if (n > 0) {
            if (n > capacity - pos) return false;   // pos <= capacity always holds
            std::memcpy(buf + pos, data, n);
            pos += n;
        }
        return true;
    }

    bool writeString(uint32_t field, const char* s) {
        size_t n = (s == nullptr) ? 0 : std::strlen(s);
        return writeBytes(field, (const uint8_t*)s, n);
    }

    bool writeVarintField(uint32_t field, uint64_t v) {
        if (!writeTag(field, 0)) return false;
        return writeVarint(v);
    }

    bool writeFixed32Field(uint32_t field, uint32_t v) {
        if (!writeTag(field, 5)) return false;
        return writeFixed32(v);
    }
};

// A null buffer gives a writer with no room, so every write fails. [SEC-13]
static inline PbWriter pbWriter(uint8_t* buf, size_t capacity) {
    return PbWriter{ buf, 0, (buf == nullptr) ? 0 : capacity };
}

// ============================================================================
// Meshtastic message structs and encoders/decoders are added in subsequent
// implementation passes. This first scaffold delivers only the wire-level
// primitives so the protobuf_primitives test vector can be exercised.
// ============================================================================

// ---------- MeshData ---------------------------------------------------------

struct MeshData {
    MeshPortNum portnum;
    uint8_t     payload[240];
    size_t      payload_len;
    bool        want_response;
    uint32_t    dest;
    uint32_t    source;
    uint32_t    request_id;
    uint32_t    bitfield;       // bit 0 = ok_to_mqtt
};

static inline bool meshDecodeData(const uint8_t* buf, size_t len, MeshData* out) {
    if (out == nullptr) return false;
    std::memset(out, 0, sizeof(*out));
    if (buf == nullptr && len > 0) return false;   // [SEC-13]

    PbCursor c = pbCursor(buf, len);
    while (!c.exhausted()) {
        uint32_t field; uint8_t wt;
        if (!c.readTag(&field, &wt)) return false;
        switch (field) {
            case 1: {  // portnum (varint enum)
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                // [SEC-12]: a port number that does not fit is not a port.
                // Masking it used to turn 0x10001 into PORT_TEXT_MESSAGE.
                if (v > 0xFFFFu) return false;
                out->portnum = (MeshPortNum)v;
                break;
            }
            case 2: {  // payload (bytes)
                if (wt != 2) return false;
                // [AUD-08]: a payload that does not fit is rejected, not
                // truncated. A shortened payload is a different message.
                if (!c.readBytesStrict(out->payload, sizeof(out->payload), &out->payload_len)) return false;
                break;
            }
            case 3: {  // want_response (varint bool)
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->want_response = (v != 0);
                break;
            }
            case 4: {  // dest (fixed32)
                if (wt != 5) return false;
                if (!c.readFixed32(&out->dest)) return false;
                break;
            }
            case 5: {  // source (fixed32)
                if (wt != 5) return false;
                if (!c.readFixed32(&out->source)) return false;
                break;
            }
            case 6: {  // request_id (fixed32)
                if (wt != 5) return false;
                if (!c.readFixed32(&out->request_id)) return false;
                break;
            }
            case 9: {  // bitfield (varint)
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->bitfield = (uint32_t)v;
                break;
            }
            default:
                if (!c.skipField(wt)) return false;
                break;
        }
    }
    return out->portnum != PORT_UNKNOWN;
}

static inline bool meshValidateData(const uint8_t* buf, size_t len) {
    MeshData tmp;
    return meshDecodeData(buf, len, &tmp);
}

// Encoder emits fields in numerical order: 1 (portnum), 2 (payload),
// 3 (want_response), 6 (request_id), 9 (bitfield/ok_to_mqtt).
//
// `request_id` was added in the routing-ack pass (see spec §09 ACTION
// REQUIRED). A request_id of 0 means "field absent."
static inline size_t meshEncodeData(uint8_t* buf, size_t cap,
                                    MeshPortNum portnum,
                                    const uint8_t* payload, size_t payload_len,
                                    bool want_response = false,
                                    bool ok_to_mqtt    = false,
                                    uint32_t request_id = 0) {
    PbWriter w = pbWriter(buf, cap);
    if (!w.writeVarintField(1, (uint64_t)portnum)) return 0;
    if (payload_len > 0) {
        if (!w.writeBytes(2, payload, payload_len)) return 0;
    }
    if (want_response) {
        if (!w.writeVarintField(3, 1)) return 0;
    }
    if (request_id != 0) {
        if (!w.writeFixed32Field(6, request_id)) return 0;
    }
    if (ok_to_mqtt) {
        if (!w.writeVarintField(9, 1)) return 0;
    }
    return w.written();
}

// ---------- MeshPosition -----------------------------------------------------

struct MeshPosition {
    int32_t  latitude_i;       // sfixed32, deg * 1e7
    int32_t  longitude_i;      // sfixed32, deg * 1e7
    int32_t  altitude;         // int32 plain varint, meters  [FIX-1]
    uint32_t time;             // fixed32, Unix epoch seconds
    int32_t  altitude_hae;     // sint32 zigzag (HAE meters)  [FIX-2]
    uint32_t precision_bits;   // varint, field 23  [VAL-2]

    double latitude()  const { return latitude_i  / 1e7; }
    double longitude() const { return longitude_i / 1e7; }
};

static inline bool meshDecodePosition(const uint8_t* buf, size_t len, MeshPosition* out) {
    if (out == nullptr) return false;
    std::memset(out, 0, sizeof(*out));
    if (buf == nullptr && len > 0) return false;   // [SEC-13]
    PbCursor c = pbCursor(buf, len);
    while (!c.exhausted()) {
        uint32_t field; uint8_t wt;
        if (!c.readTag(&field, &wt)) return false;
        switch (field) {
            case 1: {  // latitude_i (sfixed32 = wire type 5, raw 32-bit signed)
                if (wt != 5) return false;
                uint32_t u;
                if (!c.readFixed32(&u)) return false;
                out->latitude_i = (int32_t)u;
                break;
            }
            case 2: {  // longitude_i (sfixed32)
                if (wt != 5) return false;
                uint32_t u;
                if (!c.readFixed32(&u)) return false;
                out->longitude_i = (int32_t)u;
                break;
            }
            case 3: {  // altitude (int32 = plain varint)  [FIX-1]
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->altitude = (int32_t)(uint32_t)v;
                break;
            }
            case 4: {  // time (fixed32)
                if (wt != 5) return false;
                if (!c.readFixed32(&out->time)) return false;
                break;
            }
            case 9: {  // altitude_hae (sint32 zigzag)  [FIX-2]
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->altitude_hae = pbZigzagDecode32((uint32_t)v);
                break;
            }
            case 23: {  // precision_bits (uint32 varint)  [VAL-2]
                // Field 23, not 12. Every position packet seen on a live
                // mesh carries its precision here and none uses field 12
                // (docs/VALIDATION.md); reading 12 reported 0 for all of
                // them. Field 12 is not read: it falls through to the
                // unknown-field skip below.
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->precision_bits = (uint32_t)v;
                break;
            }
            default:
                if (!c.skipField(wt)) return false;
                break;
        }
    }
    return true;
}

// ---------- MeshUser ---------------------------------------------------------

struct MeshUser {
    char     id[16];
    char     long_name[40];
    char     short_name[5];
    uint8_t  macaddr[6];
    uint8_t  has_macaddr;
    uint16_t hw_model;
    bool     is_licensed;
    uint8_t  role;
    uint8_t  public_key[32];
    uint8_t  public_key_len;
    bool     is_unmessagable;
};

static inline bool meshDecodeUser(const uint8_t* buf, size_t len, MeshUser* out) {
    if (out == nullptr) return false;
    std::memset(out, 0, sizeof(*out));
    if (buf == nullptr && len > 0) return false;   // [SEC-13]
    PbCursor c = pbCursor(buf, len);
    while (!c.exhausted()) {
        uint32_t field; uint8_t wt;
        if (!c.readTag(&field, &wt)) return false;
        switch (field) {
            case 1: {
                if (wt != 2) return false;
                size_t n;
                if (!c.readString(out->id, sizeof(out->id), &n)) return false;
                break;
            }
            case 2: {
                if (wt != 2) return false;
                size_t n;
                if (!c.readString(out->long_name, sizeof(out->long_name), &n)) return false;
                break;
            }
            case 3: {
                if (wt != 2) return false;
                size_t n;
                if (!c.readString(out->short_name, sizeof(out->short_name), &n)) return false;
                break;
            }
            case 4: {  // macaddr (6 fixed bytes)  [FIX-5]
                if (wt != 2) return false;
                size_t n = 0;
                if (!c.readBytes(out->macaddr, sizeof(out->macaddr), &n)) return false;
                out->has_macaddr = (n > 0) ? 1 : 0;
                break;
            }
            case 5: {  // hw_model (varint enum)
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                // [SEC-12]: informational, so a value too large for the
                // field saturates instead of wrapping onto another model.
                out->hw_model = (v > 0xFFFFu) ? (uint16_t)0xFFFFu : (uint16_t)v;
                break;
            }
            case 6: {  // is_licensed (bool)  [FIX-5]
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->is_licensed = (v != 0);
                break;
            }
            case 7: {  // role (varint enum)  [FIX-5]
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->role = (v > 0xFFu) ? (uint8_t)0xFFu : (uint8_t)v;   // saturates, as hw_model does
                break;
            }
            case 8: {  // public_key (bytes, up to 32)
                if (wt != 2) return false;
                // [AUD-08]: a key longer than 32 bytes is rejected. Truncating
                // it would hand the caller 32 bytes that look like a valid
                // x25519 key and are not the one that was sent.
                size_t n = 0;
                if (!c.readBytesStrict(out->public_key, sizeof(out->public_key), &n)) return false;
                out->public_key_len = (uint8_t)n;
                break;
            }
            case 9: {  // is_unmessagable (bool)  [FIX-5]
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->is_unmessagable = (v != 0);
                break;
            }
            default:
                if (!c.skipField(wt)) return false;
                break;
        }
    }
    return true;
}

// Encoder for the legacy User-encode signature (no macaddr / role / etc.).
static inline size_t meshEncodeUser(uint8_t* buf, size_t cap,
                                    const char* id, const char* long_name,
                                    const char* short_name, uint16_t hw_model,
                                    const uint8_t* public_key = nullptr,
                                    uint8_t public_key_len = 0) {
    PbWriter w = pbWriter(buf, cap);
    if (id        && id[0]        && !w.writeString(1, id))         return 0;
    if (long_name && long_name[0] && !w.writeString(2, long_name))  return 0;
    if (short_name && short_name[0] && !w.writeString(3, short_name)) return 0;
    if (hw_model != 0) {
        if (!w.writeVarintField(5, hw_model)) return 0;
    }
    if (public_key != nullptr && public_key_len > 0) {
        if (!w.writeBytes(8, public_key, public_key_len)) return 0;
    }
    return w.written();
}

// ---------- MeshDeviceMetrics / MeshTelemetry --------------------------------

struct MeshDeviceMetrics {
    uint32_t battery_level;
    float    voltage;
    float    channel_utilization;
    float    air_util_tx;
    uint32_t uptime_seconds;
};

struct MeshTelemetry {
    uint32_t          time;
    bool              has_device_metrics;
    MeshDeviceMetrics device_metrics;
};

static inline bool meshDecodeDeviceMetrics(const uint8_t* buf, size_t len, MeshDeviceMetrics* out) {
    if (out == nullptr) return false;
    std::memset(out, 0, sizeof(*out));
    if (buf == nullptr && len > 0) return false;   // [SEC-13]
    PbCursor c = pbCursor(buf, len);
    while (!c.exhausted()) {
        uint32_t field; uint8_t wt;
        if (!c.readTag(&field, &wt)) return false;
        switch (field) {
            case 1: {  // battery_level (uint32 varint)
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->battery_level = (uint32_t)v;
                break;
            }
            case 2: {  // voltage (float)
                if (wt != 5) return false;
                if (!c.readFloat(&out->voltage)) return false;
                break;
            }
            case 3: {  // channel_utilization (float)
                if (wt != 5) return false;
                if (!c.readFloat(&out->channel_utilization)) return false;
                break;
            }
            case 4: {  // air_util_tx (float)
                if (wt != 5) return false;
                if (!c.readFloat(&out->air_util_tx)) return false;
                break;
            }
            case 5: {  // uptime_seconds (uint32 varint)
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                out->uptime_seconds = (uint32_t)v;
                break;
            }
            default:
                if (!c.skipField(wt)) return false;
                break;
        }
    }
    return true;
}

static inline bool meshDecodeTelemetry(const uint8_t* buf, size_t len, MeshTelemetry* out) {
    if (out == nullptr) return false;
    std::memset(out, 0, sizeof(*out));
    if (buf == nullptr && len > 0) return false;   // [SEC-13]
    PbCursor c = pbCursor(buf, len);
    while (!c.exhausted()) {
        uint32_t field; uint8_t wt;
        if (!c.readTag(&field, &wt)) return false;
        switch (field) {
            case 1: {  // time (fixed32)
                if (wt != 5) return false;
                if (!c.readFixed32(&out->time)) return false;
                break;
            }
            case 2: {  // device_metrics (embedded message)
                if (wt != 2) return false;
                PbCursor sub;
                if (!c.readLengthDelimited(&sub)) return false;
                if (!meshDecodeDeviceMetrics(sub.buf, sub.len, &out->device_metrics)) return false;
                out->has_device_metrics = true;
                break;
            }
            // Fields 3..9 are other oneof variants we don't expose; skip.
            default:
                if (!c.skipField(wt)) return false;
                break;
        }
    }
    return true;
}

// ---------- MeshRouting (Routing portnum) ------------------------------------
//
// Routing is a oneof over field 1 (route_request, RouteDiscovery) | field 2
// (route_reply, RouteDiscovery) | field 3 (error_reason, enum). The minimum
// viable subset for this pass decodes/encodes only field 3; fields 1 and 2
// are skipped on RX, and not produced on TX.

enum MeshRoutingError : uint8_t {
    MESH_ROUTING_NONE                  = 0,
    MESH_ROUTING_NO_ROUTE              = 1,
    MESH_ROUTING_GOT_NAK               = 2,
    MESH_ROUTING_TIMEOUT               = 3,
    MESH_ROUTING_NO_INTERFACE          = 4,
    MESH_ROUTING_MAX_RETRANSMIT        = 5,
    MESH_ROUTING_NO_CHANNEL            = 6,
    MESH_ROUTING_TOO_LARGE             = 7,
    MESH_ROUTING_NO_RESPONSE           = 8,
    MESH_ROUTING_DUTY_CYCLE_LIMIT      = 9,
    MESH_ROUTING_BAD_REQUEST           = 32,
    MESH_ROUTING_NOT_AUTHORIZED        = 33,
    MESH_ROUTING_PKI_FAILED            = 34,
    MESH_ROUTING_PKI_UNKNOWN_PUBKEY    = 35,
    MESH_ROUTING_RATE_LIMIT_EXCEEDED   = 38,
};

struct MeshRouting {
    bool             has_error;
    MeshRoutingError error;
};

static inline bool meshDecodeRouting(const uint8_t* buf, size_t len, MeshRouting* out) {
    if (out == nullptr) return false;
    out->has_error = false;
    out->error     = MESH_ROUTING_NONE;
    if (buf == nullptr && len > 0) return false;   // [SEC-13]
    PbCursor c = pbCursor(buf, len);
    while (!c.exhausted()) {
        uint32_t field; uint8_t wt;
        if (!c.readTag(&field, &wt)) return false;
        switch (field) {
            case 1:  // route_request — skip (RouteDiscovery decode deferred)
            case 2:  // route_reply   — skip
                if (!c.skipField(wt)) return false;
                break;
            case 3: {  // error_reason (varint enum)
                if (wt != 0) return false;
                uint64_t v;
                if (!c.readVarint(&v)) return false;
                // [SEC-12]: an error code that does not fit is not a code.
                // Cutting it to 8 bits used to turn 256 into
                // MESH_ROUTING_NONE, which is what an ACK carries.
                if (v > 0xFFu) return false;
                out->error     = (MeshRoutingError)(uint8_t)v;
                out->has_error = true;
                break;
            }
            default:
                if (!c.skipField(wt)) return false;
                break;
        }
    }
    return true;
}

static inline size_t meshEncodeRouting(uint8_t* buf, size_t cap, const MeshRouting* r) {
    PbWriter w = pbWriter(buf, cap);
    if (r != nullptr && r->has_error) {
        if (!w.writeVarintField(3, (uint64_t)r->error)) return 0;
    }
    return w.written();
}

#endif // MESHY_PB_H
