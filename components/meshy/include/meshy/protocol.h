// SPDX-License-Identifier: BSD-3-Clause
// MESHY-MIGRATE-IGNORE (names the Meshtastic-compatible side on purpose)
//
// meshy/protocol.h – which mesh protocol a frame belongs to, and a way to
// keep that answer attached to the bytes.
//
// meshy speaks two LoRa mesh protocols, and their frames are not
// interchangeable: a MeshCore frame handed to the Meshtastic-compatible
// parser parses (any 16 bytes are a header to it) and then means nothing.
// The types here exist so that mistake is caught by the compiler.
//
//   meshy::Protocol          the tag: Meshtastic, MeshCore or Unknown
//   meshy::MeshtasticBytes   a frame's bytes, tagged as Meshtastic
//   meshy::MeshCoreBytes     a frame's bytes, tagged as MeshCore
//
// A tagged frame does not convert to a raw pointer, to the other tag, or
// from one. Each protocol's entry points take their own tag and nothing
// else compiles:
//
//   session.processRx(meshtastic_bytes, rssi, snr, &rx);       // ok
//   meshy::meshcore::decode_frame(meshcore_bytes, frame);      // ok
//   session.processRx(meshcore_bytes, rssi, snr, &rx);         // error
//   meshy::meshcore::decode_frame(meshtastic_bytes, frame);    // error
//
// Tagged frames come from meshy::identify() (identify.h), which works the
// tag out, or from assume(), which is you saying so by name.
//
// This header depends on nothing else in meshy.

#ifndef MESHY_PROTOCOL_H
#define MESHY_PROTOCOL_H

#include <cstddef>
#include <cstdint>

namespace meshy {

enum class Protocol : std::uint8_t {
    Unknown    = 0,
    Meshtastic = 1,
    MeshCore   = 2,
    Kestrel    = 3,
};

constexpr const char* to_string(Protocol p) noexcept {
    switch (p) {
        case Protocol::Unknown:    return "Unknown";
        case Protocol::Meshtastic: return "Meshtastic";
        case Protocol::MeshCore:   return "MeshCore";
        case Protocol::Kestrel:    return "Kestrel";
    }
    return "Unknown";
}

// ---------- LoRa sync word ----------------------------------------------------
//
// The sync word is the one thing on the air that tells the two networks
// apart. A LoRa radio delivers only frames sent with the sync word it is
// set to, so whatever a radio hands you belongs to the network it was
// tuned for. That makes the sync word the reliable way to identify a
// frame, and the only one that needs no keys.
//
//   0x2B   Meshtastic-compatible networks (MESH_SYNC_WORD in meshy_config.h)
//   0x12   MeshCore networks (MeshCore specification, section 5; this is
//          LoRa's "private network" sync word, so other systems use it too)

inline constexpr std::uint8_t kSyncWordMeshtastic = 0x2B;
inline constexpr std::uint8_t kSyncWordMeshCore   = 0x12;
inline constexpr std::uint8_t kSyncWordKestrel    = 0x56;

// The protocol whose networks use `sync_word`, or Protocol::Unknown.
constexpr Protocol protocol_for_sync_word(std::uint8_t sync_word) noexcept {
    return sync_word == kSyncWordMeshtastic ? Protocol::Meshtastic
         : sync_word == kSyncWordMeshCore   ? Protocol::MeshCore
         : sync_word == kSyncWordKestrel    ? Protocol::Kestrel
         :                                    Protocol::Unknown;
}

// The sync word to set a radio to for `protocol`. Returns false, leaving
// *out alone, for Protocol::Unknown or a null pointer.
constexpr bool sync_word_for(Protocol protocol, std::uint8_t* out) noexcept {
    if (out == nullptr) return false;
    switch (protocol) {
        case Protocol::Meshtastic: *out = kSyncWordMeshtastic; return true;
        case Protocol::MeshCore:   *out = kSyncWordMeshCore;   return true;
        case Protocol::Kestrel:    *out = kSyncWordKestrel;    return true;
        case Protocol::Unknown:    break;
    }
    return false;
}

// ---------- Tagged frames ----------------------------------------------------

// A frame's bytes and the protocol they belong to. A view: it does not own
// or copy the bytes, so the buffer must outlive it.
//
// There is no public constructor from a pointer and no conversion to or
// from anything. The ways to get one are meshy::identify() and assume().
template <Protocol P>
class TaggedBytes {
public:
    static constexpr Protocol protocol = P;

    // An empty frame.
    constexpr TaggedBytes() noexcept = default;

    // "These bytes are a frame of this protocol, and I know that from
    // somewhere other than the bytes": which radio they came off, which
    // queue they were stored in. Nothing is checked here; the protocol's
    // decoder checks the frame when it is handed one.
    static constexpr TaggedBytes assume(const std::uint8_t* data, std::size_t size) noexcept {
        return TaggedBytes(FromAssume{}, data, size);
    }

    constexpr const std::uint8_t* data()  const noexcept { return data_; }
    constexpr std::size_t         size()  const noexcept { return size_; }
    constexpr bool                empty() const noexcept { return size_ == 0; }

private:
    // The only constructor that takes bytes, and only assume() can call it.
    //
    // Its first parameter is what keeps a braced `{pointer, length}` from
    // ever being read as a tagged frame. Access is checked after an overload
    // has been chosen, so a private (pointer, length) constructor would still
    // take part in choosing, and a call such as
    //     meshy::meshcore::decode_frame({buf, len}, frame)
    // would be ambiguous between this type and an untagged span instead of
    // meaning the span, as it always has.
    struct FromAssume {};

    // A null pointer carries no bytes, whatever length came with it.
    constexpr TaggedBytes(FromAssume, const std::uint8_t* data, std::size_t size) noexcept
        : data_(data), size_(data == nullptr ? 0 : size) {}

    const std::uint8_t* data_ = nullptr;
    std::size_t         size_ = 0;
};

using MeshtasticBytes = TaggedBytes<Protocol::Meshtastic>;
using MeshCoreBytes   = TaggedBytes<Protocol::MeshCore>;
using KestrelBytes    = TaggedBytes<Protocol::Kestrel>;

} // namespace meshy

#endif // MESHY_PROTOCOL_H
