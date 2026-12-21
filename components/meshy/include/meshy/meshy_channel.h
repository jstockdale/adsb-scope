// SPDX-License-Identifier: BSD-3-Clause
//
// meshy_channel.h — channel table, PSK expansion, channel hash.
//
// A "channel" is a (name, key) pair plus configuration. The on-wire
// `channel` byte is a one-byte hash of the effective name XOR'd with the
// key bytes (when present). Multiple channels can collide on the same hash
// byte; receivers disambiguate by attempting decryption + protobuf-validity
// against each match in turn (tryDecrypt below).
//
// [FIX-4]: when the channel has no key (length 0), the hash is the XOR of
// the name bytes alone — key bytes do not contribute.

#ifndef MESHY_CHANNEL_H
#define MESHY_CHANNEL_H

#include "meshy_config.h"
#include "meshy_crypto.h"
#include "meshy_pb.h"        // for meshValidateData (default validate_fn user)
#include <cstdint>
#include <cstddef>
#include <cstring>

#define MESH_MAX_CHANNELS 8

// Wire-locked default PSK: AES-128 key for the well-known LongFast channel
// every node ships with. Public by design — no confidentiality on this
// channel is intended.
inline constexpr uint8_t MESH_DEFAULT_PSK[16] = {
    0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59,
    0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01,
};

// ---------- XOR primitive + channel hash -------------------------------------

static inline uint8_t meshXorHash(const uint8_t* p, size_t len) {
    uint8_t h = 0;
    if (p == nullptr) return 0;
    for (size_t i = 0; i < len; ++i) h ^= p[i];
    return h;
}

static inline uint8_t meshComputeChannelHash(const char* effective_name,
                                             const MeshCryptoKey* key) {
    size_t name_len = (effective_name == nullptr) ? 0 : std::strlen(effective_name);
    uint8_t h = meshXorHash(reinterpret_cast<const uint8_t*>(effective_name), name_len);
    // [FIX-4]: skip the key contribution when the channel has no key.
    if (key != nullptr && key->length > 0) {
        // [AUD-10]: never read past the 32-byte key buffer, whatever a
        // hand-built MeshCryptoKey claims its length is.
        size_t n = static_cast<size_t>(key->length);
        if (n > sizeof(key->bytes)) n = sizeof(key->bytes);
        h ^= meshXorHash(key->bytes, n);
    }
    return h;
}

// ---------- PSK expansion ----------------------------------------------------
//
// raw_len semantics (table from spec §04):
//   0       : key.length = 0 (plaintext channel)
//   1       : "short PSK index"
//             - idx == 0: key.length = 0 (encryption explicitly disabled)
//             - idx >= 1: MESH_DEFAULT_PSK with last byte += (idx - 1)
//   2..16   : copy verbatim, zero-pad through index 15, key.length = 16
//   17..31  : copy verbatim, zero-pad through index 31, key.length = 32
//   32      : copy verbatim, key.length = 32
//   33+     : truncate to first 32 bytes, key.length = 32 (defensive)

static inline MeshCryptoKey meshExpandPsk(const uint8_t* raw, uint8_t raw_len) {
    MeshCryptoKey key{};   // zeroed
    key.length = 0;

    if (raw == nullptr || raw_len == 0) {
        return key;
    }

    if (raw_len == 1) {
        uint8_t idx = raw[0];
        if (idx == 0) {
            return key;   // explicit "no encryption"
        }
        std::memcpy(key.bytes, MESH_DEFAULT_PSK, 16);
        key.bytes[15] = static_cast<uint8_t>(MESH_DEFAULT_PSK[15] + (idx - 1));
        key.length = 16;
        return key;
    }

    if (raw_len <= 16) {
        std::memcpy(key.bytes, raw, raw_len);
        // bytes [raw_len..15] are zero from value-init
        key.length = 16;
        return key;
    }

    if (raw_len <= 31) {
        std::memcpy(key.bytes, raw, raw_len);
        // bytes [raw_len..31] are zero from value-init
        key.length = 32;
        return key;
    }

    // raw_len >= 32: take exactly 32.
    std::memcpy(key.bytes, raw, 32);
    key.length = 32;
    return key;
}

// ---------- Channel record ---------------------------------------------------

struct MeshChannel {
    char          name[32];
    uint8_t       psk_raw[34];
    uint8_t       psk_raw_len;
    bool          enabled;
    bool          is_primary;
    MeshCryptoKey key;
    uint8_t       hash;
    // True for a secondary channel registered with an empty PSK: its key is
    // a copy of the first primary's key, kept current by
    // MeshChannelTable::resolveInheritedKeys(). [AUD-09]
    bool          inherits_primary;
    // True while an inheriting channel has no primary to take its key from.
    // Such a channel has no key yet, which is not the same as being
    // unencrypted: it neither transmits nor matches received frames until a
    // primary is registered. [SEC-06]
    bool          key_pending;
};

// ---------- Channel table ----------------------------------------------------

struct MeshChannelTable {
    MeshChannel     channels[MESH_MAX_CHANNELS];
    uint8_t         count;
    MeshModemPreset preset;

    void init(MeshModemPreset p) {
        wipe();
        preset = p;
    }

    // Erase every channel, keys included, in a way the compiler may not
    // drop. Call it before discarding a table that held keys. [SEC-10]
    void wipe() {
        meshy_detail::secureZero(channels, sizeof(channels));
        count = 0;
    }

    // True if channel `idx` exists and can be used: it is enabled and is not
    // an inheriting channel still waiting for a primary. [SEC-06]
    bool usable(uint8_t idx) const {
        return idx < count && channels[idx].enabled && !channels[idx].key_pending;
    }

    // Returns the channel's user-set name if non-empty, else the modem
    // preset's canonical name. The returned pointer remains valid for the
    // lifetime of the table.
    const char* effectiveName(uint8_t idx) const {
        if (idx >= count) return "";
        return effectiveNameOf(channels[idx]);
    }

    // Same rule for a channel record that may not be in the table yet.
    const char* effectiveNameOf(const MeshChannel& ch) const {
        return (ch.name[0] == '\0') ? meshPresetName(preset) : ch.name;
    }

    // Add a new channel. Returns the index (0..count-1) or -1 on overflow.
    //
    // Inheritance: a secondary channel with an empty PSK (psk_len == 0)
    // takes the first primary's key automatically — matches upstream's
    // "secondary channels share the primary key unless they specify their
    // own."
    //
    // [AUD-09]: only an empty PSK inherits. A one-byte PSK of 0x00 is an
    // explicit request for no encryption and stays unencrypted. Registration
    // order does not matter: a secondary added before the primary picks up
    // the key when the primary arrives.
    //
    // [VAL-6]: a PSK that cannot be stored is refused with -1: one longer
    // than the 34-byte raw buffer, or a null pointer with a non-zero length.
    // Both used to be treated as "no PSK", which registered the channel
    // unencrypted (or, for a secondary, on the primary's key) without a word.
    int addChannel(const char* name, const uint8_t* psk, uint8_t psk_len, bool primary) {
        if (count >= MESH_MAX_CHANNELS) return -1;
        if (psk_len > sizeof(channels[0].psk_raw)) return -1;
        if (psk == nullptr && psk_len > 0) return -1;
        MeshChannel& ch = channels[count];
        std::memset(&ch, 0, sizeof(ch));

        if (name != nullptr) {
            // Truncate to 31 chars + NUL.
            size_t copy = std::strlen(name);
            if (copy > sizeof(ch.name) - 1) copy = sizeof(ch.name) - 1;
            std::memcpy(ch.name, name, copy);
            ch.name[copy] = '\0';
        }

        if (psk_len > 0) {
            std::memcpy(ch.psk_raw, psk, psk_len);
            ch.psk_raw_len = psk_len;
        } else {
            ch.psk_raw_len = 0;
        }

        ch.enabled    = true;
        ch.is_primary = primary;
        ch.key        = meshExpandPsk(ch.psk_raw, ch.psk_raw_len);

        // The raw PSK decides inheritance, not the expanded key: an empty
        // PSK and the explicit {0x00} both expand to length 0, and only the
        // first one means "use the primary's key".
        ch.inherits_primary = (!primary && ch.psk_raw_len == 0);

        // Effective name: user-set name if present, else preset canonical.
        ch.hash = meshComputeChannelHash(effectiveNameOf(ch), &ch.key);

        int idx = static_cast<int>(count++);
        // Covers both orders: this channel inheriting from a primary that is
        // already present, and earlier secondaries waiting on this primary.
        resolveInheritedKeys();
        return idx;
    }

    // Re-derive the key and hash of every channel that inherits the
    // primary's key. addChannel calls this; call it yourself after editing
    // a primary channel's key in place. With no primary registered an
    // inheriting channel has no key (length 0) until one is added, and is
    // marked key_pending.
    //
    // [SEC-06]: a pending channel used to be treated as unencrypted. A
    // message built for it went out in plaintext, and a plaintext frame
    // carrying its hash was accepted as arriving on it. Neither is what
    // "use the primary's key" asks for.
    void resolveInheritedKeys() {
        const MeshChannel* prim = nullptr;
        for (uint8_t i = 0; i < count; ++i) {
            if (channels[i].enabled && channels[i].is_primary) {
                prim = &channels[i];
                break;
            }
        }
        for (uint8_t i = 0; i < count; ++i) {
            MeshChannel& ch = channels[i];
            if (!ch.inherits_primary) continue;
            if (prim != nullptr) {
                ch.key = prim->key;
                ch.key_pending = false;
            } else {
                ch.key = MeshCryptoKey{};
                ch.key_pending = true;
            }
            ch.hash = meshComputeChannelHash(effectiveNameOf(ch), &ch.key);
        }
    }

    // Convenience: add the well-known default channel — empty name (effective
    // name is the preset canonical, e.g. "LongFast"), short-PSK index 1
    // (which expands to MESH_DEFAULT_PSK exactly), primary=true.
    int addDefaultChannel() {
        const uint8_t one = 0x01;
        return addChannel("", &one, 1, true);
    }

    // First-match channel lookup by wire hash byte. On hit, fills out_key
    // (if non-null) with the channel's key and returns the index. On miss,
    // returns -1. Note: a hash collision can mean "first match" is not the
    // right channel; tryDecrypt is the proper RX path.
    int findByHash(uint8_t wire_hash, MeshCryptoKey* out_key) const {
        for (uint8_t i = 0; i < count; ++i) {
            if (!channels[i].enabled) continue;
            if (channels[i].key_pending) continue;      // [SEC-06]
            if (channels[i].hash != wire_hash) continue;
            if (out_key) *out_key = channels[i].key;
            return static_cast<int>(i);
        }
        return -1;
    }

    // Multi-channel decryption probe. Tries each enabled channel whose hash
    // matches the wire byte, decrypting a fresh copy of the payload into
    // out_plaintext for each attempt. The fresh copy is required because
    // AES-CTR is symmetric — a failed decrypt with channel A would leave
    // the buffer XORed with A's keystream, breaking subsequent attempts.
    //
    // validate_fn (optional): returns true iff the candidate plaintext is a
    // valid Data protobuf with non-zero portnum. The session passes
    // meshValidateData as a defense against false-positive decrypts of
    // garbage ciphertext.
    //
    // On a miss, out_plaintext[0..payload_len) is zeroed: what a failed
    // attempt leaves there is the payload under the wrong keystream, or a
    // right decrypt that did not validate, and neither should be read.
    // [SEC-10]
    int tryDecrypt(const uint8_t* payload, size_t payload_len,
                   uint8_t wire_hash,
                   uint32_t from_node, uint32_t packet_id,
                   uint8_t* out_plaintext,
                   MeshCryptoKey* out_key,
                   bool (*validate_fn)(const uint8_t*, size_t) = nullptr) const {
        if (out_plaintext == nullptr) return -1;
        if (payload == nullptr && payload_len > 0) return -1;   // [SEC-13]
        for (uint8_t i = 0; i < count; ++i) {
            if (!channels[i].enabled) continue;
            if (channels[i].key_pending) continue;              // [SEC-06]
            if (channels[i].hash != wire_hash) continue;

            if (payload_len > 0) {
                std::memcpy(out_plaintext, payload, payload_len);
            }
            if (!meshDecrypt(&channels[i].key, from_node, packet_id,
                             out_plaintext, payload_len)) {
                continue;
            }
            if (validate_fn != nullptr && !validate_fn(out_plaintext, payload_len)) {
                continue;
            }
            if (out_key) *out_key = channels[i].key;
            return static_cast<int>(i);
        }
        meshy_detail::secureZero(out_plaintext, payload_len);
        return -1;
    }
};

#endif // MESHY_CHANNEL_H
