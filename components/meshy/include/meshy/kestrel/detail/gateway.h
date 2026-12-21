// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/gateway.h
//
// Kestrel v1 RFC-0006 §4 multi-radio GatewayEnvelope (`app_port = 6`)
// Deterministic CBOR codec with Axiom G1 (non-downgrade trust tier) and
// Axiom G4 (bridge hop ceiling) enforcement. Header-only, zero heap.

#ifndef MESHY_KESTREL_DETAIL_GATEWAY_H
#define MESHY_KESTREL_DETAIL_GATEWAY_H

#include "meshy/kestrel/detail/blake2s.h"
#include "meshy/kestrel/detail/cbor.h"
#include "meshy/kestrel/detail/common.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {

inline constexpr std::size_t  kMaxNetTagLen         = 16u;
inline constexpr std::size_t  kMaxOriginAddrLen     = 32u;
inline constexpr std::size_t  kMaxOriginLabelLen    = 24u;
inline constexpr std::size_t  kMaxOriginMsgIdLen    = 16u;
inline constexpr std::size_t  kMinOriginMsgIdLen    = 4u;
inline constexpr std::size_t  kMaxGatewayPayloadLen = 256u;
inline constexpr std::uint8_t kMaxBridgeHops        = 2u;

namespace net_family {
inline constexpr std::uint8_t kKestrel          = 0u;
inline constexpr std::uint8_t kExtLoraPsk       = 1u;  // e.g. shared-PSK LoRa mesh
inline constexpr std::uint8_t kExtLoraRepeater  = 2u;  // e.g. path-routed LoRa repeater mesh
inline constexpr std::uint8_t kExtCryptoNet     = 3u;  // e.g. cryptographic internetwork
inline constexpr std::uint8_t kExtPacketRadio   = 4u;  // e.g. AX.25 / packet radio
}  // namespace net_family

enum class TrustTier : std::uint8_t {
    NativeKestrelVerified   = 0u,  // FORBIDDEN for external origins (Axiom G1)
    ExternalStrongSigned    = 1u,
    ExternalSharedSecret    = 2u,
    ExternalUnauthenticated = 3u,
};

enum class GatewayDir : std::uint8_t {
    InboundFromExternal = 0u,
    OutboundToExternal  = 1u,
    CrossNetworkBridge  = 2u,
};

enum class GatewayPayloadKind : std::uint8_t {
    Text        = 0u,
    Position    = 1u,
    Telemetry   = 2u,
    OpaqueBytes = 3u,
};

struct GatewayEnvelope {
    GatewayDir         dir              = GatewayDir::InboundFromExternal;
    std::uint8_t       src_net_family   = net_family::kExtLoraPsk;
    std::uint8_t       src_net_tag[kMaxNetTagLen] = {};
    std::uint8_t       src_net_tag_len  = 0u;
    std::uint8_t       dst_net_family   = net_family::kKestrel;
    std::uint8_t       dst_net_tag[kMaxNetTagLen] = {};
    std::uint8_t       dst_net_tag_len  = 0u;
    TrustTier          trust_tier       = TrustTier::ExternalSharedSecret;
    std::uint8_t       origin_addr[kMaxOriginAddrLen] = {};
    std::uint8_t       origin_addr_len  = 0u;
    std::uint8_t       origin_label[kMaxOriginLabelLen] = {};
    std::uint8_t       origin_label_len = 0u;
    std::uint8_t       origin_msg_id[kMaxOriginMsgIdLen] = {};
    std::uint8_t       origin_msg_id_len = 0u;
    std::uint8_t       bridge_hops      = 0u;
    std::uint32_t      transit_mask     = 0u;
    GatewayPayloadKind payload_kind     = GatewayPayloadKind::Text;
    std::uint8_t       payload[kMaxGatewayPayloadLen] = {};
    std::uint16_t      payload_len      = 0u;
    bool               has_ext_rssi     = false;
    std::int16_t       ext_rssi_dbm     = 0;
    bool               has_ext_snr      = false;
    std::int16_t       ext_snr_tenths   = 0;
};

inline Status validate_net_tag(const std::uint8_t* b, std::size_t n) noexcept {
    if (b == nullptr || n == 0u || n > kMaxNetTagLen) return Status::GatewayInvalidNetTag;
    for (std::size_t i = 0; i < n; ++i) {
        if (b[i] < 0x21u || b[i] > 0x7Eu) return Status::GatewayInvalidNetTag;
    }
    return Status::Ok;
}

inline Status validate_origin_label(const std::uint8_t* b, std::size_t n) noexcept {
    if (n > kMaxOriginLabelLen) return Status::GatewayInvalidLabel;
    if (n > 0u && b == nullptr) return Status::GatewayInvalidLabel;
    if (!is_valid_utf8(b, n)) return Status::GatewayInvalidLabel;
    for (std::size_t i = 0; i < n; ++i) {
        if (b[i] < 0x20u || b[i] == 0x7Fu) return Status::GatewayInvalidLabel;
    }
    return Status::Ok;
}

inline Status validate_gateway_envelope(const GatewayEnvelope& env) noexcept {
    // Axiom G1: External and cross-network envelopes can never claim NativeKestrelVerified,
    // and InboundFromExternal envelopes must originate from an external network family (1..=255).
    if ((env.src_net_family != net_family::kKestrel ||
         env.dir == GatewayDir::InboundFromExternal ||
         env.dir == GatewayDir::CrossNetworkBridge) &&
        env.trust_tier == TrustTier::NativeKestrelVerified) {
        return Status::GatewayInvalidTrustTier;
    }
    if (env.dir == GatewayDir::InboundFromExternal &&
        env.src_net_family == net_family::kKestrel) {
        return Status::GatewayInvalidField;
    }
    if (env.bridge_hops > kMaxBridgeHops) return Status::GatewayHopLimitExceeded;
    Status st = validate_net_tag(env.src_net_tag, env.src_net_tag_len);
    if (st != Status::Ok) return st;
    st = validate_net_tag(env.dst_net_tag, env.dst_net_tag_len);
    if (st != Status::Ok) return st;
    st = validate_origin_label(env.origin_label, env.origin_label_len);
    if (st != Status::Ok) return st;
    if (env.origin_addr_len == 0u || env.origin_addr_len > kMaxOriginAddrLen) {
        return Status::GatewayInvalidField;
    }
    if (env.origin_msg_id_len < kMinOriginMsgIdLen || env.origin_msg_id_len > kMaxOriginMsgIdLen) {
        return Status::GatewayInvalidField;
    }
    if (env.payload_len > kMaxGatewayPayloadLen) return Status::GatewayInvalidField;
    if (env.payload_kind == GatewayPayloadKind::Text &&
        !is_valid_utf8(env.payload, env.payload_len)) {
        return Status::CborInvalidUtf8;
    }
    return Status::Ok;
}

inline Status encode_gateway_envelope_cbor(const GatewayEnvelope& env,
                                           byte_span out, std::size_t* out_len) noexcept {
    if (out_len != nullptr) *out_len = 0;
    Status st = validate_gateway_envelope(env);
    if (st != Status::Ok) return st;

    std::size_t pairs = 13u;
    if (env.has_ext_rssi) ++pairs;
    if (env.has_ext_snr)  ++pairs;

    CborWriter w(out);
    if ((st = w.write_map_header(2u)) != Status::Ok) return st;
    if ((st = w.write_uint(0u)) != Status::Ok) return st;
    if ((st = w.write_uint(kAppPortGatewayEnvelope)) != Status::Ok) return st;
    if ((st = w.write_uint(1u)) != Status::Ok) return st;
    if ((st = w.write_map_header(pairs)) != Status::Ok) return st;

    if ((st = w.write_uint(0u)) != Status::Ok ||
        (st = w.write_uint(static_cast<std::uint8_t>(env.dir))) != Status::Ok) return st;
    if ((st = w.write_uint(1u)) != Status::Ok ||
        (st = w.write_uint(env.src_net_family)) != Status::Ok) return st;
    if ((st = w.write_uint(2u)) != Status::Ok ||
        (st = w.write_text(reinterpret_cast<const char*>(env.src_net_tag), env.src_net_tag_len)) != Status::Ok) return st;
    if ((st = w.write_uint(3u)) != Status::Ok ||
        (st = w.write_uint(env.dst_net_family)) != Status::Ok) return st;
    if ((st = w.write_uint(4u)) != Status::Ok ||
        (st = w.write_text(reinterpret_cast<const char*>(env.dst_net_tag), env.dst_net_tag_len)) != Status::Ok) return st;
    if ((st = w.write_uint(5u)) != Status::Ok ||
        (st = w.write_uint(static_cast<std::uint8_t>(env.trust_tier))) != Status::Ok) return st;
    if ((st = w.write_uint(6u)) != Status::Ok ||
        (st = w.write_bytes(const_byte_span{ env.origin_addr, env.origin_addr_len })) != Status::Ok) return st;
    if ((st = w.write_uint(7u)) != Status::Ok ||
        (st = w.write_text(reinterpret_cast<const char*>(env.origin_label), env.origin_label_len)) != Status::Ok) return st;
    if ((st = w.write_uint(8u)) != Status::Ok ||
        (st = w.write_bytes(const_byte_span{ env.origin_msg_id, env.origin_msg_id_len })) != Status::Ok) return st;
    if ((st = w.write_uint(9u)) != Status::Ok ||
        (st = w.write_uint(env.bridge_hops)) != Status::Ok) return st;
    if ((st = w.write_uint(10u)) != Status::Ok ||
        (st = w.write_uint(env.transit_mask)) != Status::Ok) return st;
    if ((st = w.write_uint(11u)) != Status::Ok ||
        (st = w.write_uint(static_cast<std::uint8_t>(env.payload_kind))) != Status::Ok) return st;
    if ((st = w.write_uint(12u)) != Status::Ok) return st;
    if (env.payload_kind == GatewayPayloadKind::Text) {
        if ((st = w.write_text(reinterpret_cast<const char*>(env.payload), env.payload_len)) != Status::Ok) return st;
    } else {
        if ((st = w.write_bytes(const_byte_span{ env.payload, env.payload_len })) != Status::Ok) return st;
    }
    if (env.has_ext_rssi) {
        if ((st = w.write_uint(13u)) != Status::Ok || (st = w.write_int(env.ext_rssi_dbm)) != Status::Ok) return st;
    }
    if (env.has_ext_snr) {
        if ((st = w.write_uint(14u)) != Status::Ok || (st = w.write_int(env.ext_snr_tenths)) != Status::Ok) return st;
    }

    if (out_len != nullptr) *out_len = w.len();
    return Status::Ok;
}

inline Status decode_gateway_envelope_cbor(const_byte_span buf, GatewayEnvelope& out) noexcept {
    Status st = validate_deterministic_cbor(buf);
    if (st != Status::Ok) return st;

    CborReader r(buf);
    std::size_t outer_pairs = 0;
    if ((st = r.read_map_len(outer_pairs)) != Status::Ok) return st;
    if (outer_pairs < 2u) return Status::GatewayInvalidField;
    std::uint64_t k0 = 0, port = 0, k1 = 0;
    if ((st = r.read_uint(k0)) != Status::Ok || k0 != 0u) return Status::GatewayInvalidField;
    if ((st = r.read_uint(port)) != Status::Ok || port != kAppPortGatewayEnvelope) return Status::GatewayWrongPort;
    if ((st = r.read_uint(k1)) != Status::Ok || k1 != 1u) return Status::GatewayInvalidField;

    std::size_t inner_pairs = 0;
    if ((st = r.read_map_len(inner_pairs)) != Status::Ok) return st;

    GatewayEnvelope parsed{};
    std::uint32_t seen_mask = 0u;
    for (std::size_t i = 0; i < inner_pairs; ++i) {
        std::uint64_t key = 0;
        if ((st = r.read_uint(key)) != Status::Ok) return st;
        if (key <= 14u) seen_mask |= (1u << key);
        switch (key) {
            case 0u: {
                std::uint64_t v = 0;
                if ((st = r.read_uint(v)) != Status::Ok || v > 2u) return Status::GatewayInvalidField;
                parsed.dir = static_cast<GatewayDir>(v);
                break;
            }
            case 1u: {
                std::uint64_t v = 0;
                if ((st = r.read_uint(v)) != Status::Ok || v > 255u) return Status::GatewayInvalidField;
                parsed.src_net_family = static_cast<std::uint8_t>(v);
                break;
            }
            case 2u: {
                const_byte_span s{};
                if ((st = r.read_text(s)) != Status::Ok) return st;
                if (s.size > kMaxNetTagLen) return Status::GatewayInvalidNetTag;
                if (s.size > 0u) std::memcpy(parsed.src_net_tag, s.data, s.size);
                parsed.src_net_tag_len = static_cast<std::uint8_t>(s.size);
                break;
            }
            case 3u: {
                std::uint64_t v = 0;
                if ((st = r.read_uint(v)) != Status::Ok || v > 255u) return Status::GatewayInvalidField;
                parsed.dst_net_family = static_cast<std::uint8_t>(v);
                break;
            }
            case 4u: {
                const_byte_span s{};
                if ((st = r.read_text(s)) != Status::Ok) return st;
                if (s.size > kMaxNetTagLen) return Status::GatewayInvalidNetTag;
                if (s.size > 0u) std::memcpy(parsed.dst_net_tag, s.data, s.size);
                parsed.dst_net_tag_len = static_cast<std::uint8_t>(s.size);
                break;
            }
            case 5u: {
                std::uint64_t v = 0;
                if ((st = r.read_uint(v)) != Status::Ok || v > 3u) return Status::GatewayInvalidTrustTier;
                parsed.trust_tier = static_cast<TrustTier>(v);
                break;
            }
            case 6u: {
                const_byte_span s{};
                if ((st = r.read_bytes(s)) != Status::Ok) return st;
                if (s.size > kMaxOriginAddrLen) return Status::GatewayInvalidField;
                if (s.size > 0u) std::memcpy(parsed.origin_addr, s.data, s.size);
                parsed.origin_addr_len = static_cast<std::uint8_t>(s.size);
                break;
            }
            case 7u: {
                const_byte_span s{};
                if ((st = r.read_text(s)) != Status::Ok) return st;
                if (s.size > kMaxOriginLabelLen) return Status::GatewayInvalidLabel;
                if (s.size > 0u) std::memcpy(parsed.origin_label, s.data, s.size);
                parsed.origin_label_len = static_cast<std::uint8_t>(s.size);
                break;
            }
            case 8u: {
                const_byte_span s{};
                if ((st = r.read_bytes(s)) != Status::Ok) return st;
                if (s.size > kMaxOriginMsgIdLen) return Status::GatewayInvalidField;
                if (s.size > 0u) std::memcpy(parsed.origin_msg_id, s.data, s.size);
                parsed.origin_msg_id_len = static_cast<std::uint8_t>(s.size);
                break;
            }
            case 9u: {
                std::uint64_t v = 0;
                if ((st = r.read_uint(v)) != Status::Ok || v > 255u) return Status::GatewayHopLimitExceeded;
                parsed.bridge_hops = static_cast<std::uint8_t>(v);
                break;
            }
            case 10u: {
                std::uint64_t v = 0;
                if ((st = r.read_uint(v)) != Status::Ok || v > 0xFFFFFFFFull) return Status::GatewayInvalidField;
                parsed.transit_mask = static_cast<std::uint32_t>(v);
                break;
            }
            case 11u: {
                std::uint64_t v = 0;
                if ((st = r.read_uint(v)) != Status::Ok || v > 3u) return Status::GatewayInvalidField;
                parsed.payload_kind = static_cast<GatewayPayloadKind>(v);
                break;
            }
            case 12u: {
                const_byte_span s{};
                if (parsed.payload_kind == GatewayPayloadKind::Text) {
                    if ((st = r.read_text(s)) != Status::Ok) return st;
                } else {
                    if ((st = r.read_bytes(s)) != Status::Ok) return st;
                }
                if (s.size > kMaxGatewayPayloadLen) return Status::GatewayInvalidField;
                if (s.size > 0u) std::memcpy(parsed.payload, s.data, s.size);
                parsed.payload_len = static_cast<std::uint16_t>(s.size);
                break;
            }
            case 13u: {
                std::int64_t v = 0;
                if ((st = r.read_int(v)) != Status::Ok || v < -32768 || v > 32767) return Status::GatewayInvalidField;
                parsed.has_ext_rssi = true;
                parsed.ext_rssi_dbm = static_cast<std::int16_t>(v);
                break;
            }
            case 14u: {
                std::int64_t v = 0;
                if ((st = r.read_int(v)) != Status::Ok || v < -32768 || v > 32767) return Status::GatewayInvalidField;
                parsed.has_ext_snr = true;
                parsed.ext_snr_tenths = static_cast<std::int16_t>(v);
                break;
            }
            default:
                if ((st = r.validate_item(1u)) != Status::Ok) return st;
                break;
        }
    }
    if ((seen_mask & 0x1FFFu) != 0x1FFFu) return Status::GatewayInvalidField;
    if ((st = validate_gateway_envelope(parsed)) != Status::Ok) return st;
    out = parsed;
    return Status::Ok;
}

// Compute the 16-byte RFC-0006 §4.3 gateway deduplication key:
// BLAKE2s-256("kestrel-v1-gw-dedup" || src_net_family || origin_msg_id || BLAKE2s-256(payload))[0..16].
inline void gateway_dedup_key(const GatewayEnvelope& env, std::uint8_t out[16]) noexcept {
    std::uint8_t payload_hash[32];
    blake2s_256(env.payload, env.payload_len, payload_hash);

    static constexpr std::uint8_t kDomain[19] = {
        'k','e','s','t','r','e','l','-','v','1','-','g','w','-','d','e','d','u','p'
    };
    const const_byte_span parts[4] = {
        const_byte_span{ kDomain, sizeof kDomain },
        const_byte_span{ &env.src_net_family, 1u },
        const_byte_span{ env.origin_msg_id, env.origin_msg_id_len },
        const_byte_span{ payload_hash, 32u },
    };
    std::uint8_t digest[32];
    blake2s_256_parts(parts, 4u, digest);
    std::memcpy(out, digest, 16u);
}

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_GATEWAY_H
