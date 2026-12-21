// SPDX-License-Identifier: BSD-3-Clause
// MESHY-MIGRATE-IGNORE (names the Meshtastic-compatible side on purpose)
//
// meshy/identify.h – work out which protocol a received frame belongs to.
//
//   meshy::Identified f = meshy::identify(raw, len, radio_sync_word);
//
//   if (const meshy::MeshtasticBytes* m = f.meshtastic()) {
//       session.processRx(*m, rssi, snr, &rx);
//   } else if (const meshy::MeshCoreBytes* c = f.meshcore()) {
//       meshy::meshcore::Frame frame;
//       meshy::meshcore::decode_frame(*c, frame);
//   } else if (const meshy::KestrelBytes* k = f.kestrel()) {
//       meshy::kestrel::Frame frame;
//       meshy::kestrel::decode_frame(*k, frame);
//   }
//
// or, with one handler per outcome (three-handler legacy overload also exists):
//
//   meshy::dispatch(f,
//       [&](meshy::MeshtasticBytes m) { session.processRx(m, rssi, snr, &rx); },
//       [&](meshy::MeshCoreBytes c)   { meshy::meshcore::decode_frame(c, frame); },
//       [&](meshy::KestrelBytes k)    { meshy::kestrel::decode_frame(k, frame); },
//       [&](const meshy::Identified&) { /* none of the three, or ambiguous */ });
//
// How sure the answer is
// ----------------------
// None of the three protocols puts its name in a frame. What separates them
// on the air is the LoRa sync word (meshy/protocol.h): a radio delivers only
// frames sent with the sync word it is set to. So:
//
//   identify(raw, len, sync_word)   the answer is the sync word's, and is
//                                   as reliable as the caller's knowledge
//                                   of how the radio was set. Use this one
//                                   whenever the bytes came off a radio.
//
//   identify(raw, len)              for bytes that arrive with no such
//                                   context (a log file, a capture). It
//                                   reports which protocols' framing the
//                                   bytes satisfy, and names a protocol
//                                   only when exactly one does.
//
// The second form often cannot tell, and says so. A Meshtastic-compatible
// frame is a 16-byte header and a payload with no fixed values, so any 16
// to 255 bytes satisfy it, including every MeshCore and Kestrel frame that
// long. It is decisive when only one parser accepts the bytes (for example,
// a frame under 16 bytes can only be MeshCore; a 16..25-byte frame whose
// top two header bits are non-zero can only be Meshtastic). When two or
// more parsers accept the bytes, protocol() is Unknown and ambiguous() is
// true: ask the radio, or try each protocol's decoder and see which one's
// authentication succeeds.
//
// "Fits" is not "valid". fits_meshtastic(), fits_meshcore(), and
// fits_kestrel() say that the protocol's frame parser accepts the bytes.
// Whether the payload decrypts and authenticates is for that protocol's
// receive path to say.

#ifndef MESHY_IDENTIFY_H
#define MESHY_IDENTIFY_H

#include "protocol.h"
#include "meshy_packet.h"               // meshParsePacket
#include "meshcore/detail/radio.h"      // meshy::meshcore::decode_frame, plain and tagged
#include "kestrel/detail/radio.h"       // meshy::kestrel::decode_frame, plain and tagged

#include <cstddef>
#include <cstdint>

namespace meshy {

// What identify() based its answer on.
enum class Basis : std::uint8_t {
    None      = 0,   // no answer: nothing fits, or more than one protocol does
    Structure = 1,   // exactly one protocol's framing accepts the bytes
    SyncWord  = 2,   // the caller said which network the radio was set to
};

constexpr const char* to_string(Basis b) noexcept {
    switch (b) {
        case Basis::None:      return "None";
        case Basis::Structure: return "Structure";
        case Basis::SyncWord:  return "SyncWord";
    }
    return "None";
}

// The result of identify(): the frame's bytes, the protocol they were
// identified as, and what that rests on. Holds a view of the bytes, not a
// copy; the buffer must outlive it.
class Identified {
public:
    constexpr Identified() noexcept = default;

    // The protocol the frame was identified as. Unknown when nothing fits,
    // when both protocols fit and no sync word was given, or when the sync
    // word given belongs to neither.
    constexpr Protocol protocol() const noexcept { return protocol_; }
    constexpr Basis    basis()    const noexcept { return basis_; }

    // Whether each protocol's frame parser accepts these bytes. Reported
    // whatever protocol() says.
    constexpr bool fits_meshtastic() const noexcept { return fits_meshtastic_; }
    constexpr bool fits_meshcore()   const noexcept { return fits_meshcore_; }
    constexpr bool fits_kestrel()    const noexcept { return fits_kestrel_; }

    // True when the bytes satisfy more than one protocol and nothing else
    // decided between them.
    constexpr bool ambiguous() const noexcept {
        const int count = (fits_meshtastic_ ? 1 : 0) +
                          (fits_meshcore_   ? 1 : 0) +
                          (fits_kestrel_    ? 1 : 0);
        return basis_ == Basis::None && count > 1;
    }

    // True when the frame parser of protocol() accepts the bytes. With a
    // sync word this can be false: the radio says MeshCore and the bytes
    // are not a MeshCore frame, which is a damaged frame or another system
    // using the same sync word.
    constexpr bool well_formed() const noexcept {
        return protocol_ == Protocol::Meshtastic ? fits_meshtastic_
             : protocol_ == Protocol::MeshCore   ? fits_meshcore_
             : protocol_ == Protocol::Kestrel    ? fits_kestrel_
             :                                     false;
    }

    // The frame, tagged, for the protocol it was identified as; null for
    // any other. The tag follows protocol(), not well_formed(): a frame the
    // radio says is MeshCore goes to the MeshCore decoder, which is the one
    // to reject it if it is malformed.
    constexpr const MeshtasticBytes* meshtastic() const noexcept {
        return protocol_ == Protocol::Meshtastic ? &meshtastic_ : nullptr;
    }
    constexpr const MeshCoreBytes* meshcore() const noexcept {
        return protocol_ == Protocol::MeshCore ? &meshcore_ : nullptr;
    }
    constexpr const KestrelBytes* kestrel() const noexcept {
        return protocol_ == Protocol::Kestrel ? &kestrel_ : nullptr;
    }

    // The bytes that were looked at.
    constexpr const std::uint8_t* data() const noexcept { return data_; }
    constexpr std::size_t         size() const noexcept { return size_; }

private:
    friend Identified identify(const std::uint8_t* raw, std::size_t len) noexcept;
    friend Identified identify(const std::uint8_t* raw, std::size_t len, std::uint8_t sync_word) noexcept;

    Protocol            protocol_ = Protocol::Unknown;
    Basis               basis_    = Basis::None;
    bool                fits_meshtastic_ = false;
    bool                fits_meshcore_   = false;
    bool                fits_kestrel_    = false;
    const std::uint8_t* data_ = nullptr;
    std::size_t         size_ = 0;
    MeshtasticBytes     meshtastic_;
    MeshCoreBytes       meshcore_;
    KestrelBytes        kestrel_;
};

namespace detail {

// Whether each protocol's own frame parser accepts the bytes. Asking the
// parsers, instead of restating their rules here, keeps this in step with
// them.
inline bool fitsMeshtastic(const std::uint8_t* raw, std::size_t len) noexcept {
    MeshRxPacket scratch;
    return meshParsePacket(raw, len, &scratch);
}

inline bool fitsMeshCore(const std::uint8_t* raw, std::size_t len) noexcept {
    if (raw == nullptr) return false;
    meshcore::Frame scratch;
    return meshcore::decode_frame(meshcore::const_byte_span{ raw, len }, scratch) == meshcore::Status::Ok;
}

inline bool fitsKestrel(const std::uint8_t* raw, std::size_t len) noexcept {
    if (raw == nullptr) return false;
    kestrel::Frame scratch;
    return kestrel::decode_frame(kestrel::const_byte_span{ raw, len }, scratch) == kestrel::Status::Ok;
}

} // namespace detail

// Identify a frame from its bytes alone. See "How sure the answer is" at
// the top of this file: this names a protocol only when exactly one fits.
inline Identified identify(const std::uint8_t* raw, std::size_t len) noexcept {
    Identified out;
    if (raw == nullptr) len = 0;
    out.data_ = raw;
    out.size_ = len;
    out.meshtastic_ = MeshtasticBytes::assume(raw, len);
    out.meshcore_   = MeshCoreBytes::assume(raw, len);
    out.kestrel_    = KestrelBytes::assume(raw, len);
    out.fits_meshtastic_ = detail::fitsMeshtastic(raw, len);
    out.fits_meshcore_   = detail::fitsMeshCore(raw, len);
    out.fits_kestrel_    = detail::fitsKestrel(raw, len);
    const int count = (out.fits_meshtastic_ ? 1 : 0) +
                      (out.fits_meshcore_   ? 1 : 0) +
                      (out.fits_kestrel_    ? 1 : 0);
    if (count == 1) {
        out.protocol_ = out.fits_meshtastic_ ? Protocol::Meshtastic
                      : out.fits_meshcore_   ? Protocol::MeshCore
                      :                        Protocol::Kestrel;
        out.basis_    = Basis::Structure;
    }
    return out;
}

// Identify a frame that came off a radio set to `sync_word`. The answer is
// the sync word's (meshy/protocol.h). The bytes are still checked against
// all three framings, so well_formed() can say whether they are a frame of
// that protocol at all.
//
// A sync word that belongs to none of the three protocols gives
// Protocol::Unknown: the radio was not listening to a known network, and
// the bytes are not looked to for a second opinion.
inline Identified identify(const std::uint8_t* raw, std::size_t len, std::uint8_t sync_word) noexcept {
    Identified out = identify(raw, len);
    out.protocol_ = protocol_for_sync_word(sync_word);
    out.basis_    = (out.protocol_ == Protocol::Unknown) ? Basis::None : Basis::SyncWord;
    return out;
}

// Call the handler for the protocol the frame was identified as, with the
// frame tagged for it, or `on_unknown` with the Identified itself when it
// was not identified. Exactly one handler runs.
template <class OnMeshtastic, class OnMeshCore, class OnUnknown>
inline void dispatch(const Identified& frame,
                     OnMeshtastic&& on_meshtastic,
                     OnMeshCore&&   on_meshcore,
                     OnUnknown&&    on_unknown) {
    if (const MeshtasticBytes* m = frame.meshtastic()) {
        on_meshtastic(*m);
    } else if (const MeshCoreBytes* c = frame.meshcore()) {
        on_meshcore(*c);
    } else {
        on_unknown(frame);
    }
}

// Four-handler overload that also dispatches Kestrel v1 frames.
template <class OnMeshtastic, class OnMeshCore, class OnKestrel, class OnUnknown>
inline void dispatch(const Identified& frame,
                     OnMeshtastic&& on_meshtastic,
                     OnMeshCore&&   on_meshcore,
                     OnKestrel&&    on_kestrel,
                     OnUnknown&&    on_unknown) {
    if (const MeshtasticBytes* m = frame.meshtastic()) {
        on_meshtastic(*m);
    } else if (const MeshCoreBytes* c = frame.meshcore()) {
        on_meshcore(*c);
    } else if (const KestrelBytes* k = frame.kestrel()) {
        on_kestrel(*k);
    } else {
        on_unknown(frame);
    }
}

} // namespace meshy

#endif // MESHY_IDENTIFY_H
