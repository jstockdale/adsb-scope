// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/transport_code.h
//
// §10 Transport-code derivation.  When `route_type` is one of the
// transport-scoped values (TRANSPORT_FLOOD = 0, TRANSPORT_DIRECT = 3),
// the frame carries 4 bytes of transport codes: a primary 2-byte
// little-endian uint16 derived from a per-scope key, followed by a
// reserved 2-byte field that's currently zero on send.
//
// §10.2 derivation:
//
//   code_full  =  HMAC-SHA-256(K_transport_16, payload_type_byte || payload_bytes)
//   code       =  first 2 bytes of code_full, interpreted as LE uint16
//   if code == 0x0000  -> replace with 0x0001
//   if code == 0xFFFF  -> replace with 0xFFFE
//   transport_code_1 = code
//   transport_code_2 = 0x0000
//
// §10.1 transport-key-from-name:
//
//   K_transport = first 16 bytes of SHA-256(scope_name_bytes)
//
// Receivers iterate over their configured transport keys, recompute
// the expected code, and accept the packet if any key produces a
// match.

#ifndef MESHY_MESHCORE_DETAIL_TRANSPORT_CODE_H
#define MESHY_MESHCORE_DETAIL_TRANSPORT_CODE_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/crypto_backend.h"
#include "meshy/meshcore/detail/endian.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

// Transport key length is fixed at 16 bytes (§10).
inline constexpr std::size_t kTransportKeySize = 16;

// Reserved values that the derivation MUST avoid by mapping them to
// nearby in-range values (§10.2).
inline constexpr std::uint16_t kTransportCodeReservedLow  = 0x0000u;
inline constexpr std::uint16_t kTransportCodeReservedHigh = 0xFFFFu;

// Derive the 16-byte transport key from a publicly-known scope name
// per §10.1.  The input is the bytes of the name itself: no separator,
// no length prefix, no NULL terminator.  Conventionally scope names
// begin with `#` (e.g. `#default`, `#tactical`).
//
// Returns Status::BackendNotAvailable, with `out_key` zeroed, if the
// crypto backend could not hash.  An all-zero key is not a key: do not
// use it.  (Up to 0.9.0 this function returned void.)
[[nodiscard]] inline Status transport_key_from_name(const_byte_span scope_name,
                                                    std::uint8_t out_key[kTransportKeySize]) noexcept {
    std::uint8_t digest[32];
    if (!detail::current_backend()->sha256(scope_name.data, scope_name.size, digest)) {
        std::memset(out_key, 0, kTransportKeySize);
        return Status::BackendNotAvailable;
    }
    std::memcpy(out_key, digest, kTransportKeySize);
    return Status::Ok;
}

// Compute transport_code_1 for a packet given the 16-byte transport
// key, the payload-type byte, and the payload bytes.  Implements §10.2,
// including the 0x0000 / 0xFFFF reserved-value substitutions, so a
// successful result is always in [0x0001, 0xFFFE].
//
// Returns 0x0000 -- a value the derivation never produces -- if
// `payload` is longer than the 184-byte payload field, or if the crypto
// backend could not compute the HMAC.  No frame that came through
// decode_frame can trigger the first; it guards the fixed-size stack
// buffer against a hand-built oversize payload.  Callers must treat
// 0x0000 as "no code": matches_any_transport_scope (pipeline.h) never
// matches it, and a sender must not put it in a frame.
inline std::uint16_t compute_transport_code(const std::uint8_t key[kTransportKeySize],
                                            std::uint8_t       payload_type,
                                            const_byte_span    payload) noexcept {
    // 184 == kMaxPacketPayload (wire.h); not included here to keep this
    // header free of the envelope codec.
    constexpr std::size_t kMaxPayload = 184;
    if (payload.size > kMaxPayload) return kTransportCodeReservedLow;

    std::uint8_t buf[1 + kMaxPayload];
    std::size_t  n = 0;
    buf[n++] = payload_type;
    if (payload.size > 0) {
        std::memcpy(buf + n, payload.data, payload.size);
        n += payload.size;
    }

    std::uint8_t mac[32];
    if (!detail::current_backend()->hmac_sha256(
            key, kTransportKeySize,
            buf, n,
            mac)) {
        return kTransportCodeReservedLow;
    }

    std::uint16_t code = load_le_u16(mac);
    if (code == kTransportCodeReservedLow)  code = 0x0001u;
    if (code == kTransportCodeReservedHigh) code = 0xFFFEu;
    return code;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_TRANSPORT_CODE_H
