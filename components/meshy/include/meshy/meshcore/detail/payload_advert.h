// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/meshcore/detail/payload_advert.h
//
// §11.7 ADVERT codec and §13 app-data TLV codec.  Allocation-free.
//
// On the wire (after the §6 envelope), an ADVERT payload is:
//
//     pubkey   (32)
//     timestamp(4 LE)
//     signature(64)
//     app_data (0..32 -- TLV; see §13)
//
// The signature is Ed25519 over `pubkey || timestamp_le || app_data`
// (i.e. the bytes that occupy offsets 0..32 and 100..end of the
// payload, but NOT the signature bytes themselves at offsets 36..100).
// Receivers verify the signature, then apply the §11.7 strict-per-
// pubkey monotonicity check on the timestamp.  verify_advert() refuses a
// small-order public key outright (see is_small_order_pubkey).
//
// A received advert must be re-emitted (forwarded, stored, re-verified)
// from its original `app_data` bytes, never from a decode-then-encode of
// AdvertAppData: the signature covers the raw bytes, and the struct does
// not round-trip every byte string (see encode_advert_app_data).

#ifndef MESHY_MESHCORE_DETAIL_PAYLOAD_ADVERT_H
#define MESHY_MESHCORE_DETAIL_PAYLOAD_ADVERT_H

#include "meshy/meshcore/detail/common.h"
#include "meshy/meshcore/detail/crypto_backend.h"
#include "meshy/meshcore/detail/endian.h"
#include "meshy/meshcore/detail/identity.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::meshcore {

inline constexpr std::size_t kAdvertPubkeySize    = 32;
inline constexpr std::size_t kAdvertTimestampSize = 4;
inline constexpr std::size_t kAdvertSignatureSize = 64;
inline constexpr std::size_t kAdvertHeaderSize    =
    kAdvertPubkeySize + kAdvertTimestampSize + kAdvertSignatureSize;  // 100
inline constexpr std::size_t kAdvertMaxAppData    = 32;

// ---------------------------------------------------------------------------
// §13 app-data TLV.
//
//   byte 0:    flags  (low 4 bits = type, then 4 single-bit flags)
//   if has_lat_lon:    4 B int32 LE latitude_e6 + 4 B int32 LE longitude_e6
//   if has_feature_1:  2 B uint16 LE
//   if has_feature_2:  2 B uint16 LE
//   if has_name:       remaining bytes -- UTF-8, NOT null-terminated
//
// flags bit layout:  type(4) | has_lat_lon(1) | has_feat_1(1) | has_feat_2(1) | has_name(1)
// ---------------------------------------------------------------------------

enum class AdvertType : std::uint8_t {
    None       = 0,
    Chat       = 1,
    Repeater   = 2,
    RoomServer = 3,
    Sensor     = 4,
    // 5..15 reserved
};

// Largest advert type the 4-bit field holds (§13: 0..4 defined, 5..15
// reserved).
inline constexpr std::uint8_t kAdvertTypeMax = 0x0Fu;

struct AdvertAppData {
    std::uint8_t   type            = 0;          // low 4 bits of flags
    bool           has_lat_lon     = false;
    bool           has_feature_1   = false;
    bool           has_feature_2   = false;
    bool           has_name        = false;

    std::int32_t   latitude_e6     = 0;
    std::int32_t   longitude_e6    = 0;
    std::uint16_t  feature_1       = 0;
    std::uint16_t  feature_2       = 0;

    // `name` points into the original payload buffer (or the encoder's
    // input).  May span up to whatever is left after the optional fixed
    // fields (capped overall by kAdvertMaxAppData on the wire).
    const_byte_span name;
};

// The flags byte for `ad`.  Masks `type` to 4 bits; encode_advert_app_data
// refuses a type above 15 rather than relying on this mask.
inline std::uint8_t pack_advert_app_data_flags(const AdvertAppData& ad) noexcept {
    std::uint8_t f = static_cast<std::uint8_t>(ad.type & 0x0Fu);
    if (ad.has_lat_lon)   f = static_cast<std::uint8_t>(f | 0x10u);
    if (ad.has_feature_1) f = static_cast<std::uint8_t>(f | 0x20u);
    if (ad.has_feature_2) f = static_cast<std::uint8_t>(f | 0x40u);
    if (ad.has_name)      f = static_cast<std::uint8_t>(f | 0x80u);
    return f;
}

// Decode §13 app_data.  `out` is fully reinitialised on entry, so no
// field of a previously decoded advert survives into this one.
//
//   Status::PayloadTooLong  more than 32 bytes;
//   Status::MalformedFrame  a flagged fixed field (lat/lon, feature_1,
//                           feature_2) runs past the end.
//
// Empty app_data is legal and decodes to a default struct (type 0, no
// fields).  Note that a default struct re-encodes as ONE byte, 0x00, not
// as nothing.
//
// Deliberate leniency: when has_name is clear and bytes remain after the
// fixed fields, they are ignored, not rejected.  §13 gives no rule that
// rejects them, and rejecting would throw away the whole app_data of a
// validly signed advert.  This has been raised with the spec author.
inline Status decode_advert_app_data(const_byte_span ad_bytes,
                                     AdvertAppData&  out) noexcept {
    out = AdvertAppData{};
    if (ad_bytes.size > kAdvertMaxAppData) return Status::PayloadTooLong;
    if (ad_bytes.size == 0) return Status::Ok;   // flags byte 0 implied

    const std::uint8_t flags = ad_bytes.data[0];
    AdvertAppData ad;
    ad.type           = static_cast<std::uint8_t>(flags & 0x0Fu);
    ad.has_lat_lon    = (flags & 0x10u) != 0;
    ad.has_feature_1  = (flags & 0x20u) != 0;
    ad.has_feature_2  = (flags & 0x40u) != 0;
    ad.has_name       = (flags & 0x80u) != 0;

    std::size_t off = 1;
    if (ad.has_lat_lon) {
        if (ad_bytes.size - off < 8) return Status::MalformedFrame;
        ad.latitude_e6  = load_le_i32(ad_bytes.data + off);
        ad.longitude_e6 = load_le_i32(ad_bytes.data + off + 4);
        off += 8;
    }
    if (ad.has_feature_1) {
        if (ad_bytes.size - off < 2) return Status::MalformedFrame;
        ad.feature_1 = load_le_u16(ad_bytes.data + off);
        off += 2;
    }
    if (ad.has_feature_2) {
        if (ad_bytes.size - off < 2) return Status::MalformedFrame;
        ad.feature_2 = load_le_u16(ad_bytes.data + off);
        off += 2;
    }
    if (ad.has_name) {
        // Whatever's left.
        ad.name = const_byte_span{ ad_bytes.data + off, ad_bytes.size - off };
    }
    // !has_name: any bytes left are ignored (see the leniency note above).
    out = ad;
    return Status::Ok;
}

// Encode §13 app_data.  Writes the flags byte, then each flagged field in
// the fixed order, then the name.  An encoded app_data is never empty:
// even a default struct produces the single byte 0x00.
//
//   Status::InvalidArgument  type > 15 (the field is 4 bits), or a
//                            non-empty `name` with has_name clear (it
//                            would silently not be sent);
//   Status::PayloadTooLong   more than 32 bytes in total (§11.7, §13);
//   Status::BufferTooSmall   `out` cannot hold it.
inline Status encode_advert_app_data(const AdvertAppData& ad,
                                     byte_span            out,
                                     std::size_t*         out_len = nullptr) noexcept {
    if (ad.type > kAdvertTypeMax) return Status::InvalidArgument;
    if (!ad.has_name && ad.name.size != 0) return Status::InvalidArgument;
    // Bound the caller's length on its own before it enters the sum.
    if (ad.name.size > kAdvertMaxAppData) return Status::PayloadTooLong;
    if (ad.name.size > 0 && ad.name.data == nullptr) return Status::InvalidArgument;

    const std::size_t need = 1u
        + (ad.has_lat_lon   ? 8u : 0u)
        + (ad.has_feature_1 ? 2u : 0u)
        + (ad.has_feature_2 ? 2u : 0u)
        + ad.name.size;
    if (need > kAdvertMaxAppData) return Status::PayloadTooLong;
    if (need > out.size) return Status::BufferTooSmall;

    std::size_t off = 0;
    out.data[off++] = pack_advert_app_data_flags(ad);
    if (ad.has_lat_lon) {
        store_le_i32(out.data + off,     ad.latitude_e6);
        store_le_i32(out.data + off + 4, ad.longitude_e6);
        off += 8;
    }
    if (ad.has_feature_1) { store_le_u16(out.data + off, ad.feature_1); off += 2; }
    if (ad.has_feature_2) { store_le_u16(out.data + off, ad.feature_2); off += 2; }
    if (ad.name.size > 0) {
        std::memcpy(out.data + off, ad.name.data, ad.name.size);
        off += ad.name.size;
    }
    if (out_len) *out_len = off;
    return Status::Ok;
}

// ---------------------------------------------------------------------------
// ADVERT payload struct.
// ---------------------------------------------------------------------------

struct Advert {
    std::uint8_t    pubkey[32]    = {};
    std::uint32_t   timestamp     = 0;
    std::uint8_t    signature[64] = {};
    // Raw app_data bytes, used for signature input.  Up to 32 bytes.
    const_byte_span app_data;
};

// Decode an ADVERT payload.  `out` is fully reinitialised on entry.
//
//   Status::MalformedFrame  shorter than the 100-byte pubkey/timestamp/
//                           signature header;
//   Status::PayloadTooLong  more than 32 bytes of app_data (§11.7: such an
//                           advert cannot verify, "effectively the same
//                           as drop").
inline Status decode_advert(const_byte_span payload, Advert& out) noexcept {
    out = Advert{};
    if (payload.size < kAdvertHeaderSize) return Status::MalformedFrame;
    const std::size_t app_data_len = payload.size - kAdvertHeaderSize;
    if (app_data_len > kAdvertMaxAppData) return Status::PayloadTooLong;

    std::memcpy(out.pubkey, payload.data, 32);
    out.timestamp = load_le_u32(payload.data + 32);
    std::memcpy(out.signature, payload.data + 36, 64);
    out.app_data = const_byte_span{ payload.data + 100, app_data_len };
    return Status::Ok;
}

// Encode an ADVERT payload.  Status::PayloadTooLong for more than 32
// bytes of app_data, Status::BufferTooSmall if `out` cannot hold it.
inline Status encode_advert(const Advert& adv,
                            byte_span     out,
                            std::size_t*  out_len = nullptr) noexcept {
    if (adv.app_data.size > kAdvertMaxAppData) return Status::PayloadTooLong;
    if (adv.app_data.size > 0 && adv.app_data.data == nullptr) return Status::InvalidArgument;
    const std::size_t need = kAdvertHeaderSize + adv.app_data.size;
    if (out.size < need) return Status::BufferTooSmall;

    std::memcpy(out.data,        adv.pubkey,    32);
    store_le_u32(out.data + 32,  adv.timestamp);
    std::memcpy(out.data + 36,   adv.signature, 64);
    if (adv.app_data.size > 0) {
        std::memcpy(out.data + 100, adv.app_data.data, adv.app_data.size);
    }
    if (out_len) *out_len = need;
    return Status::Ok;
}

// ---------------------------------------------------------------------------
// Signed-message construction & sign / verify.
//
// signed_message = pubkey(32) || timestamp_le(4) || app_data(0..32)
//
// Helper writes the canonical bytes into `out` and returns their
// length, or 0 if app_data is longer than 32 bytes (no valid advert has
// that) or `out` is too small.  Capacity needed: 36 + adv.app_data.size,
// at most 36 + kAdvertMaxAppData = 68.
// ---------------------------------------------------------------------------

inline std::size_t advert_signed_bytes(const Advert& adv,
                                       byte_span     out) noexcept {
    // Bound the caller's length on its own before it enters the sum.
    if (adv.app_data.size > kAdvertMaxAppData) return 0;
    if (adv.app_data.size > 0 && adv.app_data.data == nullptr) return 0;
    const std::size_t need = 32u + 4u + adv.app_data.size;
    if (out.size < need) return 0;
    std::memcpy(out.data,      adv.pubkey, 32);
    store_le_u32(out.data + 32, adv.timestamp);
    if (adv.app_data.size > 0) {
        std::memcpy(out.data + 36, adv.app_data.data, adv.app_data.size);
    }
    return need;
}

// True iff `adv.signature` is a valid Ed25519 signature by `adv.pubkey`
// over the signed message.
//
// A small-order public key is refused before the backend is called
// (is_small_order_pubkey, identity.h).  Security fix: OpenSSL's Ed25519
// verify does not reject such keys; under pubkey 01 00..00 the
// "signature" R = 01 00..00, S = 0 verifies for every message, so anyone
// could forge adverts for a key that also has no usable ECDH image.
//
// Also false when app_data is over 32 bytes, and on a backend without
// Ed25519 (see ed25519_available in identity.h).
inline bool verify_advert(const Advert& adv) noexcept {
    if (is_small_order_pubkey(adv.pubkey)) return false;

    std::uint8_t sm[32 + 4 + kAdvertMaxAppData];
    const std::size_t sm_len = advert_signed_bytes(adv, byte_span{ sm, sizeof sm });
    if (sm_len == 0) return false;

    return detail::current_backend()->ed25519_verify(
        adv.pubkey, adv.signature, sm, sm_len);
}

// Sign `adv` in place with `seed`: fills adv.signature over adv.pubkey,
// adv.timestamp and adv.app_data.  The caller sets adv.pubkey to the
// seed's public key; this function does not derive or check it.
//
//   Status::PayloadTooLong       app_data over 32 bytes;
//   Status::BackendNotAvailable  the backend has no Ed25519 (see
//                                ed25519_available in identity.h);
//                                adv.signature is zeroed.
inline Status sign_advert(const std::uint8_t seed[32], Advert& adv) noexcept {
    if (adv.app_data.size > kAdvertMaxAppData) return Status::PayloadTooLong;
    std::uint8_t sm[32 + 4 + kAdvertMaxAppData];
    const std::size_t sm_len = advert_signed_bytes(adv, byte_span{ sm, sizeof sm });
    if (sm_len == 0) return Status::InvalidArgument;   // non-empty app_data, null pointer

    if (!detail::current_backend()->ed25519_sign(seed, sm, sm_len, adv.signature)) {
        // The backend has no Ed25519 (see ed25519_available in identity.h).
        std::memset(adv.signature, 0, sizeof adv.signature);
        return Status::BackendNotAvailable;
    }
    return Status::Ok;
}

}  // namespace meshy::meshcore

#endif  // MESHY_MESHCORE_DETAIL_PAYLOAD_ADVERT_H
