// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/beacon.h
//
// Self-certifying BEACON_IDENTITY (RFC-0003 §2.2), 1-hop authenticated
// LINK_CONTROL neighbor probes (RFC-0004 §2.3 #2), and fixed-size
// partitioned KeyStore (RFC-0003 §2.3).

#ifndef MESHY_KESTREL_DETAIL_BEACON_H
#define MESHY_KESTREL_DETAIL_BEACON_H

#include "meshy/kestrel/detail/cbor.h"
#include "meshy/kestrel/detail/common.h"
#include "meshy/kestrel/detail/crypto_backend.h"
#include "meshy/kestrel/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {

struct VerifiedBeacon {
    FrameHeader     header;
    std::uint8_t    ed_pub[32] = {};
    std::uint8_t    x_pub[32]  = {};
    const_byte_span meta_cbor;
};

struct PeerRecord {
    bool          used              = false;
    std::uint8_t  node_id[8]        = {};
    std::uint8_t  ed_pub[32]        = {};
    std::uint8_t  x_pub[32]         = {};
    bool          pinned            = false;
    std::uint16_t last_beacon_epoch = 0;
    std::uint32_t last_beacon_seq   = 0;
};

enum class KeyStoreStatus : int {
    Ok                 = 0,
    NodeIdMismatch     = 1,
    WeakX25519Key      = 2,
    DuplicatePublicKey = 3,
    KeyConflict        = 4,
    StaleBeacon        = 5,
    PinnedStoreFull    = 6,
};

template <std::size_t MaxPinned = 16, std::size_t MaxObserved = 32>
class KeyStore {
public:
    KeyStore() noexcept = default;

    const PeerRecord* get(const std::uint8_t node_id[8]) const noexcept {
        for (std::size_t i = 0; i < MaxPinned; ++i) {
            if (pinned_[i].used && ct_equal(pinned_[i].node_id, node_id, 8)) {
                return &pinned_[i];
            }
        }
        for (std::size_t i = 0; i < MaxObserved; ++i) {
            if (observed_[i].used && ct_equal(observed_[i].node_id, node_id, 8)) {
                return &observed_[i];
            }
        }
        return nullptr;
    }

    KeyStoreStatus pin_peer(const std::uint8_t node_id[8],
                            const std::uint8_t ed_pub[32],
                            const std::uint8_t x_pub[32]) noexcept {
        return restore_pinned(node_id, ed_pub, x_pub, 0u, 0u);
    }

    KeyStoreStatus restore_pinned(const std::uint8_t node_id[8],
                                  const std::uint8_t ed_pub[32],
                                  const std::uint8_t x_pub[32],
                                  std::uint16_t      last_beacon_epoch,
                                  std::uint32_t      last_beacon_seq) noexcept {
        std::uint8_t derived[8];
        if (derive_node_id(ed_pub, derived) != Status::Ok ||
            !ct_equal(derived, node_id, 8)) {
            return KeyStoreStatus::NodeIdMismatch;
        }
        if (is_low_order_x25519(x_pub)) {
            return KeyStoreStatus::WeakX25519Key;
        }
        if (has_duplicate_key(node_id, ed_pub, x_pub)) {
            return KeyStoreStatus::DuplicatePublicKey;
        }

        for (std::size_t i = 0; i < MaxPinned; ++i) {
            if (pinned_[i].used && ct_equal(pinned_[i].node_id, node_id, 8)) {
                if (!ct_equal(pinned_[i].ed_pub, ed_pub, 32) ||
                    !ct_equal(pinned_[i].x_pub, x_pub, 32)) {
                    return KeyStoreStatus::KeyConflict;
                }
                if (is_fresher(last_beacon_epoch, last_beacon_seq,
                               pinned_[i].last_beacon_epoch, pinned_[i].last_beacon_seq)) {
                    pinned_[i].last_beacon_epoch = last_beacon_epoch;
                    pinned_[i].last_beacon_seq   = last_beacon_seq;
                }
                return KeyStoreStatus::Ok;
            }
        }

        std::uint16_t ep  = last_beacon_epoch;
        std::uint32_t seq = last_beacon_seq;
        const PeerRecord* existing = get(node_id);
        if (existing != nullptr &&
            is_fresher(existing->last_beacon_epoch, existing->last_beacon_seq, ep, seq)) {
            ep  = existing->last_beacon_epoch;
            seq = existing->last_beacon_seq;
        }
        remove_observed(node_id);

        for (std::size_t i = 0; i < MaxPinned; ++i) {
            if (!pinned_[i].used) {
                pinned_[i].used = true;
                std::memcpy(pinned_[i].node_id, node_id, 8);
                std::memcpy(pinned_[i].ed_pub, ed_pub, 32);
                std::memcpy(pinned_[i].x_pub, x_pub, 32);
                pinned_[i].pinned            = true;
                pinned_[i].last_beacon_epoch = ep;
                pinned_[i].last_beacon_seq   = seq;
                return KeyStoreStatus::Ok;
            }
        }
        return KeyStoreStatus::PinnedStoreFull;
    }

    KeyStoreStatus observe_beacon(const VerifiedBeacon& beacon) noexcept {
        if (is_low_order_x25519(beacon.x_pub)) {
            return KeyStoreStatus::WeakX25519Key;
        }
        if (has_duplicate_key(beacon.header.src_id, beacon.ed_pub, beacon.x_pub)) {
            return KeyStoreStatus::DuplicatePublicKey;
        }

        for (std::size_t i = 0; i < MaxPinned; ++i) {
            if (pinned_[i].used && ct_equal(pinned_[i].node_id, beacon.header.src_id, 8)) {
                if (!ct_equal(pinned_[i].ed_pub, beacon.ed_pub, 32) ||
                    !ct_equal(pinned_[i].x_pub, beacon.x_pub, 32)) {
                    return KeyStoreStatus::KeyConflict;
                }
                if (!is_fresher(beacon.header.epoch, beacon.header.seq,
                                pinned_[i].last_beacon_epoch, pinned_[i].last_beacon_seq)) {
                    return KeyStoreStatus::StaleBeacon;
                }
                pinned_[i].last_beacon_epoch = beacon.header.epoch;
                pinned_[i].last_beacon_seq   = beacon.header.seq;
                return KeyStoreStatus::Ok;
            }
        }

        for (std::size_t i = 0; i < MaxObserved; ++i) {
            if (observed_[i].used && ct_equal(observed_[i].node_id, beacon.header.src_id, 8)) {
                if (!ct_equal(observed_[i].ed_pub, beacon.ed_pub, 32) ||
                    !ct_equal(observed_[i].x_pub, beacon.x_pub, 32)) {
                    return KeyStoreStatus::KeyConflict;
                }
                if (!is_fresher(beacon.header.epoch, beacon.header.seq,
                                observed_[i].last_beacon_epoch, observed_[i].last_beacon_seq)) {
                    return KeyStoreStatus::StaleBeacon;
                }
                observed_[i].last_beacon_epoch = beacon.header.epoch;
                observed_[i].last_beacon_seq   = beacon.header.seq;
                return KeyStoreStatus::Ok;
            }
        }

        if (MaxObserved == 0u) {
            return KeyStoreStatus::Ok;
        }
        std::size_t slot = 0;
        if (observed_len_ < MaxObserved) {
            for (std::size_t i = 0; i < MaxObserved; ++i) {
                if (!observed_[i].used) {
                    slot = i;
                    break;
                }
            }
            ++observed_len_;
        } else {
            // FIFO eviction of oldest observed slot (never touches pinned_).
            for (std::size_t i = 1; i < MaxObserved; ++i) {
                observed_[i - 1] = observed_[i];
            }
            slot = MaxObserved - 1u;
        }
        observed_[slot].used = true;
        std::memcpy(observed_[slot].node_id, beacon.header.src_id, 8);
        std::memcpy(observed_[slot].ed_pub, beacon.ed_pub, 32);
        std::memcpy(observed_[slot].x_pub, beacon.x_pub, 32);
        observed_[slot].pinned            = false;
        observed_[slot].last_beacon_epoch = beacon.header.epoch;
        observed_[slot].last_beacon_seq   = beacon.header.seq;
        return KeyStoreStatus::Ok;
    }

private:
    static constexpr bool is_fresher(std::uint16_t e1, std::uint32_t s1,
                                     std::uint16_t e0, std::uint32_t s0) noexcept {
        return (e1 > e0) || (e1 == e0 && s1 > s0);
    }

    bool has_duplicate_key(const std::uint8_t node_id[8],
                           const std::uint8_t ed_pub[32],
                           const std::uint8_t x_pub[32]) const noexcept {
        for (std::size_t i = 0; i < MaxPinned; ++i) {
            if (pinned_[i].used && !ct_equal(pinned_[i].node_id, node_id, 8)) {
                if (ct_equal(pinned_[i].ed_pub, ed_pub, 32) ||
                    ct_equal(pinned_[i].x_pub, x_pub, 32)) {
                    return true;
                }
            }
        }
        for (std::size_t i = 0; i < MaxObserved; ++i) {
            if (observed_[i].used && !ct_equal(observed_[i].node_id, node_id, 8)) {
                if (ct_equal(observed_[i].ed_pub, ed_pub, 32) ||
                    ct_equal(observed_[i].x_pub, x_pub, 32)) {
                    return true;
                }
            }
        }
        return false;
    }

    void remove_observed(const std::uint8_t node_id[8]) noexcept {
        for (std::size_t i = 0; i < MaxObserved; ++i) {
            if (observed_[i].used && ct_equal(observed_[i].node_id, node_id, 8)) {
                observed_[i] = PeerRecord{};
                if (observed_len_ > 0u) --observed_len_;
                return;
            }
        }
    }

    PeerRecord  pinned_[MaxPinned]     = {};
    PeerRecord  observed_[MaxObserved] = {};
    std::size_t observed_len_          = 0;
};

// Build a self-certifying BEACON_IDENTITY frame (RFC-0003 §2.2).
inline Status build_beacon(const NodeIdentity& id,
                           std::uint16_t       epoch,
                           std::uint32_t       seq,
                           const_byte_span     meta_cbor,
                           std::uint8_t        hop_start,
                           bool                ok_to_bridge,
                           byte_span           out,
                           std::size_t*        out_len) noexcept {
    if (out_len != nullptr) *out_len = 0;
    if (!meta_cbor.empty()) {
        const Status st = validate_deterministic_cbor(meta_cbor);
        if (st != Status::Ok) return st;
    }
    const std::size_t total = kHeaderLen + 32u + 32u + meta_cbor.size + 64u;
    if (total > kMaxLoraFrameLen || out.data == nullptr || total > out.size) {
        return Status::FrameTooLarge;
    }
    FrameHeader hdr{};
    hdr.hop_limit     = hop_start;
    hdr.transit_flags = 0u;
    hdr.next_hop      = 0u;
    hdr.relay_id      = 0u;
    hdr.frame_type    = FrameType::BeaconIdentity;
    hdr.hop_start     = hop_start;
    hdr.want_ack      = false;
    hdr.ok_to_bridge  = ok_to_bridge;
    hdr.is_broadcast  = true;
    hdr.qos_class     = 0u;
    std::memcpy(hdr.src_id, id.node_id, 8);
    std::memset(hdr.dst_tag, 0xFF, 4);
    hdr.epoch         = epoch;
    hdr.seq           = seq;

    Status st = encode_header(hdr, out);
    if (st != Status::Ok) return st;

    static constexpr std::uint8_t kDomain[17] = {
        'k','e','s','t','r','e','l','-','v','1','-','b','e','a','c','o','n'
    };
    std::uint8_t sig_buf[17 + 20 + 32 + 32 + 101];
    const std::size_t sig_in_len = 17u + 20u + 32u + 32u + meta_cbor.size;
    if (sig_in_len > sizeof sig_buf) return Status::FrameTooLarge;

    std::memcpy(sig_buf + 0,  kDomain, 17);
    std::memcpy(sig_buf + 17, out.data + kMutablePrefixLen, kImmutableHeaderLen);
    std::memcpy(sig_buf + 37, id.ed_pub, 32);
    std::memcpy(sig_buf + 69, id.x_pub, 32);
    if (meta_cbor.size > 0u) {
        std::memcpy(sig_buf + 101, meta_cbor.data, meta_cbor.size);
    }

    std::uint8_t sig[64];
    st = id.sign(const_byte_span{ sig_buf, sig_in_len }, sig);
    if (st != Status::Ok) return st;

    std::memcpy(out.data + kHeaderLen,      id.ed_pub, 32);
    std::memcpy(out.data + kHeaderLen + 32, id.x_pub,  32);
    const std::size_t meta_end = kHeaderLen + 64u + meta_cbor.size;
    if (meta_cbor.size > 0u) {
        std::memcpy(out.data + kHeaderLen + 64, meta_cbor.data, meta_cbor.size);
    }
    std::memcpy(out.data + meta_end, sig, 64);

    if (out_len != nullptr) *out_len = total;
    return Status::Ok;
}

// Strictly verify a self-certifying BEACON_IDENTITY frame (RFC-0003 §2.2).
inline Status verify_beacon(const_byte_span frame, VerifiedBeacon& out) noexcept {
    Frame parsed{};
    Status st = decode_frame(frame, parsed, kMaxLoraFrameLen);
    if (st != Status::Ok) return st;
    if (parsed.header.frame_type != FrameType::BeaconIdentity) {
        return Status::WrongFrameType;
    }
    if (parsed.body.size < 32u + 32u + 64u) {
        return Status::TruncatedFrame;
    }

    std::uint8_t ed_pub[32];
    std::uint8_t x_pub[32];
    std::uint8_t sig[64];
    std::memcpy(ed_pub, parsed.body.data, 32);
    std::memcpy(x_pub,  parsed.body.data + 32, 32);
    const std::size_t sig_start = parsed.body.size - 64u;
    const const_byte_span meta_cbor = parsed.body.subspan(64u, sig_start - 64u);
    std::memcpy(sig, parsed.body.data + sig_start, 64);

    // 1. Self-certifying NodeId derivation check
    std::uint8_t derived[8];
    st = derive_node_id(ed_pub, derived);
    if (st != Status::Ok) return st;
    if (!ct_equal(derived, parsed.header.src_id, 8)) {
        return Status::NodeIdMismatch;
    }

    // 2. RFC 7748 low-order X25519 rejection
    if (is_low_order_x25519(x_pub)) {
        return Status::WeakX25519Key;
    }

    // 3. Ed25519 signature verification over domain || imm_hdr || ed_pub || x_pub || meta_cbor
    static constexpr std::uint8_t kDomain[17] = {
        'k','e','s','t','r','e','l','-','v','1','-','b','e','a','c','o','n'
    };
    std::uint8_t sig_buf[17 + 20 + 32 + 32 + 101];
    const std::size_t sig_in_len = 17u + 20u + 32u + 32u + meta_cbor.size;
    if (sig_in_len > sizeof sig_buf) return Status::FrameTooLarge;

    std::memcpy(sig_buf + 0,  kDomain, 17);
    std::memcpy(sig_buf + 17, parsed.immutable_header.data, kImmutableHeaderLen);
    std::memcpy(sig_buf + 37, ed_pub, 32);
    std::memcpy(sig_buf + 69, x_pub, 32);
    if (meta_cbor.size > 0u) {
        std::memcpy(sig_buf + 101, meta_cbor.data, meta_cbor.size);
    }

    st = ed25519_verify_checked(ed_pub, sig, const_byte_span{ sig_buf, sig_in_len });
    if (st != Status::Ok) return st;

    // 4. Deterministic CBOR metadata validation
    if (!meta_cbor.empty()) {
        st = validate_deterministic_cbor(meta_cbor);
        if (st != Status::Ok) return st;
    }

    out.header = parsed.header;
    std::memcpy(out.ed_pub, ed_pub, 32);
    std::memcpy(out.x_pub,  x_pub,  32);
    out.meta_cbor = meta_cbor;
    return Status::Ok;
}

// Build a 1-hop Ed25519-authenticated LINK_CONTROL probe (RFC-0004 §2.3 #2, 91 bytes).
inline Status build_link_probe(const NodeIdentity& id,
                               std::uint16_t       epoch,
                               std::uint32_t       seq,
                               std::uint8_t        role_byte,
                               byte_span           out,
                               std::size_t*        out_len) noexcept {
    if (out_len != nullptr) *out_len = 0;
    const std::size_t total = kHeaderLen + 1u + 64u;
    if (total > kMaxLoraFrameLen || out.data == nullptr || total > out.size) {
        return Status::FrameTooLarge;
    }
    FrameHeader hdr{};
    hdr.hop_limit     = 0u;
    hdr.transit_flags = 0u;
    hdr.next_hop      = 0u;
    hdr.relay_id      = 0u;
    hdr.frame_type    = FrameType::LinkControl;
    hdr.hop_start     = 0u;
    hdr.want_ack      = false;
    hdr.ok_to_bridge  = false;
    hdr.is_broadcast  = true;
    hdr.qos_class     = 0u;
    std::memcpy(hdr.src_id, id.node_id, 8);
    std::memset(hdr.dst_tag, 0xFF, 4);
    hdr.epoch         = epoch;
    hdr.seq           = seq;

    Status st = encode_header(hdr, out);
    if (st != Status::Ok) return st;

    static constexpr std::uint8_t kDomain[15] = {
        'k','e','s','t','r','e','l','-','v','1','-','l','i','n','k'
    };
    std::uint8_t sig_buf[15 + 20 + 1];
    std::memcpy(sig_buf + 0,  kDomain, 15);
    std::memcpy(sig_buf + 15, out.data + kMutablePrefixLen, kImmutableHeaderLen);
    sig_buf[35] = role_byte;

    std::uint8_t sig[64];
    st = id.sign(const_byte_span{ sig_buf, sizeof sig_buf }, sig);
    if (st != Status::Ok) return st;

    out.data[kHeaderLen] = role_byte;
    std::memcpy(out.data + kHeaderLen + 1u, sig, 64);
    if (out_len != nullptr) *out_len = total;
    return Status::Ok;
}

template <std::size_t MaxPinned, std::size_t MaxObserved>
inline Status verify_link_probe(const_byte_span                        frame,
                                const KeyStore<MaxPinned, MaxObserved>& ks,
                                FrameHeader&                           hdr_out,
                                std::uint8_t&                          role_out) noexcept {
    Frame parsed{};
    Status st = decode_frame(frame, parsed, kMaxLoraFrameLen);
    if (st != Status::Ok) return st;
    if (parsed.header.frame_type != FrameType::LinkControl ||
        parsed.header.hop_start != 0u || parsed.header.hop_limit != 0u) {
        return Status::WrongFrameType;
    }
    if (parsed.body.size != 65u) {
        return Status::TruncatedFrame;
    }
    const PeerRecord* peer = ks.get(parsed.header.src_id);
    if (peer == nullptr) {
        return Status::NodeIdMismatch;
    }
    const std::uint8_t role_byte = parsed.body.data[0];
    std::uint8_t sig[64];
    std::memcpy(sig, parsed.body.data + 1u, 64);

    static constexpr std::uint8_t kDomain[15] = {
        'k','e','s','t','r','e','l','-','v','1','-','l','i','n','k'
    };
    std::uint8_t sig_buf[15 + 20 + 1];
    std::memcpy(sig_buf + 0,  kDomain, 15);
    std::memcpy(sig_buf + 15, parsed.immutable_header.data, kImmutableHeaderLen);
    sig_buf[35] = role_byte;

    st = ed25519_verify_checked(peer->ed_pub, sig, const_byte_span{ sig_buf, sizeof sig_buf });
    if (st != Status::Ok) return st;
    hdr_out  = parsed.header;
    role_out = role_byte;
    return Status::Ok;
}

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_BEACON_H
