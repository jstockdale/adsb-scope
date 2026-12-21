// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/group.h
//
// RFC-0003 §5 authenticated group channels:
//   - Mode A: Ed25519-Signed Sender Keys (mitigates intra-group spoofing)
//   - Mode B: Per-sender HKDF symmetric group key (opt-in closed teams)
// Plus RFC-0003 §5.1 DM-only SenderKeyDist (app_port = 3) CBOR codec.

#ifndef MESHY_KESTREL_DETAIL_GROUP_H
#define MESHY_KESTREL_DETAIL_GROUP_H

#include "meshy/kestrel/detail/beacon.h"
#include "meshy/kestrel/detail/blake2s.h"
#include "meshy/kestrel/detail/cbor.h"
#include "meshy/kestrel/detail/common.h"
#include "meshy/kestrel/detail/crypto_backend.h"
#include "meshy/kestrel/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {

inline constexpr std::uint16_t kDomainGroupData   = 0x0002u;
inline constexpr std::uint16_t kDirGroupOrLink    = 0x0000u;
inline constexpr std::size_t   kMaxSenderSkip     = 32u;
inline constexpr std::size_t   kMaxSenderKeyDistCborLen = 96u;

enum class GroupMode : std::uint8_t {
    SignedSenderKeys = 0,
    SymmetricGroup   = 1,
};

struct SenderKeyDist {
    std::uint8_t  group_id[32]  = {};
    std::uint16_t sender_epoch  = 0;
    std::uint8_t  chain_key[32] = {};
    std::uint32_t chain_seq     = 0;

    ~SenderKeyDist() noexcept {
        secure_zero(chain_key, sizeof chain_key);
    }

    Status encode_cbor(byte_span out, std::size_t* out_len) const noexcept {
        if (out_len != nullptr) *out_len = 0;
        if (sender_epoch == 0u || ct_is_zero(chain_key, 32)) {
            return Status::InvalidArgument;
        }
        CborWriter w(out);
        Status st = w.write_map_header(5u);
        if (st != Status::Ok) return st;
        st = w.write_uint(0u); if (st != Status::Ok) return st;
        st = w.write_uint(kAppPortSenderKeyDist); if (st != Status::Ok) return st;
        st = w.write_uint(1u); if (st != Status::Ok) return st;
        st = w.write_bytes(const_byte_span{ group_id, 32 }); if (st != Status::Ok) return st;
        st = w.write_uint(2u); if (st != Status::Ok) return st;
        st = w.write_uint(sender_epoch); if (st != Status::Ok) return st;
        st = w.write_uint(3u); if (st != Status::Ok) return st;
        st = w.write_bytes(const_byte_span{ chain_key, 32 }); if (st != Status::Ok) return st;
        st = w.write_uint(4u); if (st != Status::Ok) return st;
        st = w.write_uint(chain_seq); if (st != Status::Ok) return st;
        if (out_len != nullptr) *out_len = w.len();
        return Status::Ok;
    }

    static Status decode_cbor(const_byte_span cbor, SenderKeyDist& out) noexcept {
        Status st = validate_deterministic_cbor(cbor);
        if (st != Status::Ok) return st;
        if (cbor.size < 1u || cbor.data[0] != 0xA5u) {
            return Status::CborUnsupportedType;
        }
        CborReader r(cbor.subspan(1u, cbor.size - 1u));
        std::uint64_t k = 0, v = 0;

        st = r.read_uint(k); if (st != Status::Ok || k != 0u) return Status::CborUnsupportedType;
        st = r.read_uint(v); if (st != Status::Ok || v != kAppPortSenderKeyDist) return Status::CborUnsupportedType;

        st = r.read_uint(k); if (st != Status::Ok || k != 1u) return Status::CborUnsupportedType;
        const_byte_span gid{};
        st = r.read_bytes(gid); if (st != Status::Ok || gid.size != 32u) return Status::CborUnsupportedType;

        st = r.read_uint(k); if (st != Status::Ok || k != 2u) return Status::CborUnsupportedType;
        st = r.read_uint(v); if (st != Status::Ok || v == 0u || v > 0xFFFFu) return Status::CborUnsupportedType;
        const std::uint16_t ep = static_cast<std::uint16_t>(v);

        st = r.read_uint(k); if (st != Status::Ok || k != 3u) return Status::CborUnsupportedType;
        const_byte_span ck{};
        st = r.read_bytes(ck);
        if (st != Status::Ok || ck.size != 32u || ct_is_zero(ck.data, 32)) {
            return Status::CborUnsupportedType;
        }

        st = r.read_uint(k); if (st != Status::Ok || k != 4u) return Status::CborUnsupportedType;
        st = r.read_uint(v); if (st != Status::Ok || v > 0xFFFFFFFFull) return Status::CborUnsupportedType;
        const std::uint32_t seq = static_cast<std::uint32_t>(v);

        st = r.finish();
        if (st != Status::Ok) return st;

        std::memcpy(out.group_id, gid.data, 32);
        out.sender_epoch = ep;
        std::memcpy(out.chain_key, ck.data, 32);
        out.chain_seq = seq;
        return Status::Ok;
    }
};

struct DecryptedGroupFrame {
    FrameHeader header;
    std::size_t plaintext_len       = 0;
    bool        individually_signed = false;
};

namespace detail {

inline void build_group_aad(const_byte_span    imm_hdr,
                            const std::uint8_t group_id[32],
                            std::uint8_t       out[66]) noexcept {
    static constexpr std::uint8_t kDomain[14] = {
        'k','e','s','t','r','e','l','-','v','1','-','g','r','p'
    };
    std::memcpy(out + 0,  kDomain, 14);
    std::memcpy(out + 14, imm_hdr.data, kImmutableHeaderLen);
    std::memcpy(out + 34, group_id, 32);
}

inline Status check_group_allowed_port(const_byte_span cbor_payload) noexcept {
    Status st = validate_deterministic_cbor(cbor_payload);
    if (st != Status::Ok) return st;
    if (cbor_payload.size == 0u) return Status::CborTruncated;
    const std::uint8_t head = cbor_payload.data[0];
    if (static_cast<std::uint8_t>(head >> 5) != 5u) {
        return Status::CborUnsupportedType;
    }
    const std::uint8_t ai = static_cast<std::uint8_t>(head & 0x1Fu);
    std::size_t map_hdr_len = 0;
    if (ai <= 23u)      map_hdr_len = 1u;
    else if (ai == 24u) map_hdr_len = 2u;
    else if (ai == 25u) map_hdr_len = 3u;
    else return Status::CborUnsupportedType;

    if (map_hdr_len > cbor_payload.size) return Status::CborTruncated;
    CborReader r(cbor_payload.subspan(map_hdr_len, cbor_payload.size - map_hdr_len));
    std::uint64_t k0 = 0;
    if (r.read_uint(k0) == Status::Ok && k0 == 0u) {
        std::uint64_t port = 0;
        if (r.read_uint(port) == Status::Ok) {
            if (port == kAppPortAdmin ||
                port == kAppPortSenderKeyDist ||
                port == kAppPortGatewayControl) {
                return Status::DmOnlyPortForbidden;
            }
        }
    }
    return Status::Ok;
}

}  // namespace detail

template <std::size_t MaxMembers = 16>
class GroupChannel {
public:
    GroupChannel() noexcept = default;
    ~GroupChannel() noexcept { clear(); }

    void clear() noexcept {
        secure_zero(group_secret_, sizeof group_secret_);
        has_group_secret_ = false;
        for (std::size_t i = 0; i < MaxMembers; ++i) {
            secure_zero(chains_[i].chain_key, sizeof chains_[i].chain_key);
            chains_[i].used = false;
            sym_replay_[i]  = SymReplaySlot{};
        }
        has_last_tx_     = false;
        last_tx_epoch_   = 0u;
        last_tx_seq_     = 0u;
        sym_replay_tick_ = 0u;
    }

    Status init(const std::uint8_t  group_id[32],
                GroupMode           mode,
                const std::uint8_t* group_secret_32 = nullptr) noexcept {
        clear();
        if (mode == GroupMode::SymmetricGroup && group_secret_32 == nullptr) {
            return Status::InvalidArgument;
        }
        std::memcpy(group_id_, group_id, 32);
        derive_group_tag(group_id_, group_tag_);
        mode_ = mode;
        if (group_secret_32 != nullptr) {
            std::memcpy(group_secret_, group_secret_32, 32);
            has_group_secret_ = true;
        }
        return Status::Ok;
    }

    const std::uint8_t* group_id()  const noexcept { return group_id_; }
    const std::uint8_t* group_tag() const noexcept { return group_tag_; }
    GroupMode           mode()      const noexcept { return mode_; }

    Status set_sender_chain(const std::uint8_t sender_id[8],
                            const std::uint8_t chain_key[32]) noexcept {
        for (std::size_t i = 0; i < MaxMembers; ++i) {
            if (chains_[i].used && ct_equal(chains_[i].sender_id, sender_id, 8)) {
                std::memcpy(chains_[i].chain_key, chain_key, 32);
                return Status::Ok;
            }
        }
        for (std::size_t i = 0; i < MaxMembers; ++i) {
            if (!chains_[i].used) {
                chains_[i].used = true;
                std::memcpy(chains_[i].sender_id, sender_id, 8);
                std::memcpy(chains_[i].chain_key, chain_key, 32);
                return Status::Ok;
            }
        }
        return Status::MemberTableFull;
    }

    bool get_sender_chain(const std::uint8_t sender_id[8],
                          std::uint8_t       chain_key_out[32]) const noexcept {
        for (std::size_t i = 0; i < MaxMembers; ++i) {
            if (chains_[i].used && ct_equal(chains_[i].sender_id, sender_id, 8)) {
                std::memcpy(chain_key_out, chains_[i].chain_key, 32);
                return true;
            }
        }
        return false;
    }

    // Encrypt (and in Mode A, Ed25519-sign) a GROUP_DATA frame into `out`.
    // Enforces strictly monotonic (epoch, seq) across sends so Mode B (and Mode A)
    // can never reuse a ChaCha20-Poly1305 (key, nonce) pair. Callers MUST persist
    // and increment `epoch` across reboots before resetting `seq` to 1.
    Status encrypt_group(const NodeIdentity& sender,
                         std::uint16_t       epoch,
                         std::uint32_t       seq,
                         const_byte_span     cbor_payload,
                         std::uint8_t        hop_start,
                         bool                ok_to_bridge,
                         byte_span           out,
                         std::size_t*        out_len) noexcept {
        if (out_len != nullptr) *out_len = 0;
        if (has_last_tx_) {
            const bool strictly_newer =
                (epoch > last_tx_epoch_) ||
                (epoch == last_tx_epoch_ && seq > last_tx_seq_);
            if (!strictly_newer) {
                return Status::ReplayOrMissingKey;
            }
        }
        Status st = detail::check_group_allowed_port(cbor_payload);
        if (st != Status::Ok) return st;

        const std::size_t sig_overhead = (mode_ == GroupMode::SignedSenderKeys) ? 64u : 0u;
        const std::size_t total = kHeaderLen + cbor_payload.size + kAeadTagLen + sig_overhead;
        if (total > kMaxLoraFrameLen || out.data == nullptr || total > out.size) {
            return Status::FrameTooLarge;
        }

        FrameHeader hdr{};
        hdr.hop_limit     = hop_start;
        hdr.transit_flags = 0u;
        hdr.next_hop      = 0u;
        hdr.relay_id      = 0u;
        hdr.frame_type    = FrameType::GroupData;
        hdr.hop_start     = hop_start;
        hdr.want_ack      = false;
        hdr.ok_to_bridge  = ok_to_bridge;
        hdr.is_broadcast  = true;
        hdr.qos_class     = 1u;
        std::memcpy(hdr.src_id,  sender.node_id, 8);
        std::memcpy(hdr.dst_tag, group_tag_,     4);
        hdr.epoch         = epoch;
        hdr.seq           = seq;

        st = encode_header(hdr, out);
        if (st != Status::Ok) return st;

        const const_byte_span imm_hdr{ out.data + kMutablePrefixLen, kImmutableHeaderLen };
        std::uint8_t aad[66];
        detail::build_group_aad(imm_hdr, group_id_, aad);

        std::uint8_t nonce[12];
        build_nonce(kDomainGroupData, kDirGroupOrLink, epoch, seq, nonce);

        std::uint8_t mk[32];
        SenderChain* mode_a_slot = nullptr;
        std::uint8_t next_ck[32] = {};
        if (mode_ == GroupMode::SignedSenderKeys) {
            mode_a_slot = find_chain_mut(sender.node_id);
            if (mode_a_slot == nullptr) return Status::MissingSenderChain;

            static constexpr std::uint8_t kMkLabel[17] = {
                'k','e','s','t','r','e','l','-','v','1','-','g','r','p','-','m','k'
            };
            static constexpr std::uint8_t kCkLabel[17] = {
                'k','e','s','t','r','e','l','-','v','1','-','g','r','p','-','c','k'
            };
            std::uint8_t ep_le[2];
            std::uint8_t sq_le[4];
            write_le16(ep_le, epoch);
            write_le32(sq_le, seq);
            const const_byte_span mk_parts[3] = {
                const_byte_span{ kMkLabel, sizeof kMkLabel },
                const_byte_span{ ep_le, 2 },
                const_byte_span{ sq_le, 4 },
            };
            hkdf_expand_32(mode_a_slot->chain_key, mk_parts, 3, mk);

            const const_byte_span ck_parts[1] = {
                const_byte_span{ kCkLabel, sizeof kCkLabel },
            };
            hkdf_expand_32(mode_a_slot->chain_key, ck_parts, 1, next_ck);
        } else {
            if (!has_group_secret_) return Status::InvalidArgument;
            static constexpr std::uint8_t kSymLabel[17] = {
                'k','e','s','t','r','e','l','-','v','1','-','s','y','m','g','r','p'
            };
            const const_byte_span sym_parts[3] = {
                const_byte_span{ kSymLabel, sizeof kSymLabel },
                const_byte_span{ group_id_, 32 },
                const_byte_span{ sender.node_id, 8 },
            };
            hkdf_expand_32(group_secret_, sym_parts, 3, mk);
        }

        std::size_t ct_len = 0;
        st = aead_encrypt_detached(
            mk, nonce,
            const_byte_span{ aad, sizeof aad },
            cbor_payload,
            byte_span{ out.data + kHeaderLen, out.size - kHeaderLen },
            &ct_len);
        secure_zero(mk, sizeof mk);
        if (st != Status::Ok) {
            secure_zero(next_ck, sizeof next_ck);
            return st;
        }

        if (mode_ == GroupMode::SignedSenderKeys) {
            static constexpr std::uint8_t kSigLabel[18] = {
                'k','e','s','t','r','e','l','-','v','1','-','g','r','p','-','s','i','g'
            };
            std::uint8_t sig_in[18 + 20 + 32 + 255];
            const std::size_t sig_in_len = 18u + 20u + 32u + ct_len;
            if (sig_in_len > sizeof sig_in) {
                secure_zero(next_ck, sizeof next_ck);
                return Status::FrameTooLarge;
            }
            std::memcpy(sig_in + 0,  kSigLabel, 18);
            std::memcpy(sig_in + 18, imm_hdr.data, kImmutableHeaderLen);
            std::memcpy(sig_in + 38, group_id_, 32);
            std::memcpy(sig_in + 70, out.data + kHeaderLen, ct_len);

            std::uint8_t sig[64];
            st = sender.sign(const_byte_span{ sig_in, sig_in_len }, sig);
            if (st != Status::Ok) {
                secure_zero(next_ck, sizeof next_ck);
                return st;
            }
            std::memcpy(out.data + kHeaderLen + ct_len, sig, 64);
            std::memcpy(mode_a_slot->chain_key, next_ck, 32);
            secure_zero(next_ck, sizeof next_ck);
            if (out_len != nullptr) *out_len = kHeaderLen + ct_len + 64u;
        } else {
            if (out_len != nullptr) *out_len = kHeaderLen + ct_len;
        }
        has_last_tx_   = true;
        last_tx_epoch_ = epoch;
        last_tx_seq_   = seq;
        return Status::Ok;
    }

    template <std::size_t MaxPinned, std::size_t MaxObserved>
    Status decrypt_group(const_byte_span                        frame,
                         const KeyStore<MaxPinned, MaxObserved>& ks,
                         byte_span                              pt_out,
                         DecryptedGroupFrame&                   res_out) noexcept {
        Frame parsed{};
        Status st = decode_frame(frame, parsed, kMaxLoraFrameLen);
        if (st != Status::Ok) return st;
        if (parsed.header.frame_type != FrameType::GroupData ||
            !ct_equal(parsed.header.dst_tag, group_tag_, 4)) {
            return Status::GroupMismatch;
        }

        std::uint8_t aad[66];
        detail::build_group_aad(parsed.immutable_header, group_id_, aad);
        std::uint8_t nonce[12];
        build_nonce(kDomainGroupData, kDirGroupOrLink,
                    parsed.header.epoch, parsed.header.seq, nonce);

        std::size_t pt_len = 0;
        bool signed_flag = false;

        if (mode_ == GroupMode::SignedSenderKeys) {
            if (parsed.body.size < kAeadTagLen + 64u + 1u) {
                return Status::TruncatedFrame;
            }
            const std::size_t ct_len = parsed.body.size - 64u;
            const const_byte_span ct = parsed.body.subspan(0u, ct_len);
            std::uint8_t sig[64];
            std::memcpy(sig, parsed.body.data + ct_len, 64);

            const PeerRecord* peer = ks.get(parsed.header.src_id);
            if (peer == nullptr) return Status::NodeIdMismatch;

            // 1. Verify Ed25519 signature BEFORE any chain ratchet lookahead!
            static constexpr std::uint8_t kSigLabel[18] = {
                'k','e','s','t','r','e','l','-','v','1','-','g','r','p','-','s','i','g'
            };
            std::uint8_t sig_in[18 + 20 + 32 + 255];
            const std::size_t sig_in_len = 18u + 20u + 32u + ct_len;
            if (sig_in_len > sizeof sig_in) return Status::FrameTooLarge;
            std::memcpy(sig_in + 0,  kSigLabel, 18);
            std::memcpy(sig_in + 18, parsed.immutable_header.data, kImmutableHeaderLen);
            std::memcpy(sig_in + 38, group_id_, 32);
            std::memcpy(sig_in + 70, ct.data, ct_len);

            st = ed25519_verify_checked(peer->ed_pub, sig,
                                        const_byte_span{ sig_in, sig_in_len });
            if (st != Status::Ok) return st;

            // 2. Bounded forward ratchet lookahead (0..=32) for lost LoRa packets
            SenderChain* slot = find_chain_mut(parsed.header.src_id);
            if (slot == nullptr) return Status::MissingSenderChain;

            static constexpr std::uint8_t kMkLabel[17] = {
                'k','e','s','t','r','e','l','-','v','1','-','g','r','p','-','m','k'
            };
            static constexpr std::uint8_t kCkLabel[17] = {
                'k','e','s','t','r','e','l','-','v','1','-','g','r','p','-','c','k'
            };
            std::uint8_t ep_le[2];
            std::uint8_t sq_le[4];
            write_le16(ep_le, parsed.header.epoch);
            write_le32(sq_le, parsed.header.seq);
            const const_byte_span mk_parts[3] = {
                const_byte_span{ kMkLabel, sizeof kMkLabel },
                const_byte_span{ ep_le, 2 },
                const_byte_span{ sq_le, 4 },
            };
            const const_byte_span ck_parts[1] = {
                const_byte_span{ kCkLabel, sizeof kCkLabel },
            };

            std::uint8_t cand_ck[32];
            std::memcpy(cand_ck, slot->chain_key, 32);
            bool found = false;
            for (std::size_t step = 0; step <= kMaxSenderSkip; ++step) {
                std::uint8_t mk[32];
                hkdf_expand_32(cand_ck, mk_parts, 3, mk);
                const Status dec = aead_decrypt_detached(
                    mk, nonce, const_byte_span{ aad, sizeof aad }, ct, pt_out, &pt_len);
                secure_zero(mk, sizeof mk);
                if (dec == Status::Ok) {
                    std::uint8_t next_ck[32];
                    hkdf_expand_32(cand_ck, ck_parts, 1, next_ck);
                    std::memcpy(slot->chain_key, next_ck, 32);
                    secure_zero(next_ck, sizeof next_ck);
                    found = true;
                    break;
                }
                if (step < kMaxSenderSkip) {
                    std::uint8_t next_ck[32];
                    hkdf_expand_32(cand_ck, ck_parts, 1, next_ck);
                    std::memcpy(cand_ck, next_ck, 32);
                    secure_zero(next_ck, sizeof next_ck);
                }
            }
            secure_zero(cand_ck, sizeof cand_ck);
            if (!found) return Status::AuthFailed;
            signed_flag = true;
        } else {
            if (!has_group_secret_) return Status::InvalidArgument;
            if (is_sym_replay(parsed.header.src_id, parsed.header.epoch, parsed.header.seq)) {
                return Status::ReplayOrMissingKey;
            }
            static constexpr std::uint8_t kSymLabel[17] = {
                'k','e','s','t','r','e','l','-','v','1','-','s','y','m','g','r','p'
            };
            const const_byte_span sym_parts[3] = {
                const_byte_span{ kSymLabel, sizeof kSymLabel },
                const_byte_span{ group_id_, 32 },
                const_byte_span{ parsed.header.src_id, 8 },
            };
            std::uint8_t k_sender[32];
            hkdf_expand_32(group_secret_, sym_parts, 3, k_sender);
            st = aead_decrypt_detached(
                k_sender, nonce, const_byte_span{ aad, sizeof aad },
                parsed.body, pt_out, &pt_len);
            secure_zero(k_sender, sizeof k_sender);
            if (st != Status::Ok) return st;
            signed_flag = false;
        }

        st = detail::check_group_allowed_port(const_byte_span{ pt_out.data, pt_len });
        if (st != Status::Ok) {
            if (pt_out.data != nullptr && pt_len > 0u) {
                secure_zero(pt_out.data, pt_len);
            }
            return st;
        }

        if (mode_ == GroupMode::SymmetricGroup) {
            record_sym_seen(parsed.header.src_id, parsed.header.epoch, parsed.header.seq);
        }

        res_out.header              = parsed.header;
        res_out.plaintext_len       = pt_len;
        res_out.individually_signed = signed_flag;
        return Status::Ok;
    }

private:
    struct SenderChain {
        bool         used         = false;
        std::uint8_t sender_id[8] = {};
        std::uint8_t chain_key[32] = {};
    };

    struct SymReplaySlot {
        bool          used         = false;
        std::uint8_t  sender_id[8] = {};
        std::uint16_t last_epoch   = 0u;
        std::uint32_t max_seq      = 0u;
        std::uint64_t bitmap       = 0u;
        std::uint64_t lru_tick     = 0u;
    };

    bool is_sym_replay(const std::uint8_t sender_id[8],
                       std::uint16_t      epoch,
                       std::uint32_t      seq) const noexcept {
        for (std::size_t i = 0; i < MaxMembers; ++i) {
            const SymReplaySlot& s = sym_replay_[i];
            if (!s.used || !ct_equal(s.sender_id, sender_id, 8)) continue;
            if (epoch < s.last_epoch) return true;
            if (epoch > s.last_epoch) return false;
            if (seq > s.max_seq) return false;
            const std::uint32_t diff = s.max_seq - seq;
            if (diff >= 64u) return true;
            return ((s.bitmap >> diff) & 1u) != 0u;
        }
        return false;
    }

    void record_sym_seen(const std::uint8_t sender_id[8],
                         std::uint16_t      epoch,
                         std::uint32_t      seq) noexcept {
        ++sym_replay_tick_;
        std::size_t free_idx = MaxMembers;
        std::size_t lru_idx  = 0u;
        for (std::size_t i = 0; i < MaxMembers; ++i) {
            SymReplaySlot& s = sym_replay_[i];
            if (s.used && ct_equal(s.sender_id, sender_id, 8)) {
                if (epoch > s.last_epoch) {
                    s.last_epoch = epoch;
                    s.max_seq    = seq;
                    s.bitmap     = 1u;
                } else if (epoch == s.last_epoch) {
                    if (seq > s.max_seq) {
                        const std::uint32_t shift = seq - s.max_seq;
                        s.bitmap  = (shift >= 64u) ? 1u : ((s.bitmap << shift) | 1u);
                        s.max_seq = seq;
                    } else {
                        const std::uint32_t diff = s.max_seq - seq;
                        if (diff < 64u) {
                            s.bitmap |= (std::uint64_t{1} << diff);
                        }
                    }
                }
                s.lru_tick = sym_replay_tick_;
                return;
            }
            if (!s.used && free_idx == MaxMembers) free_idx = i;
            if (s.used && sym_replay_[lru_idx].used && s.lru_tick < sym_replay_[lru_idx].lru_tick) {
                lru_idx = i;
            }
        }
        const std::size_t target = (free_idx < MaxMembers) ? free_idx : lru_idx;
        SymReplaySlot& dst = sym_replay_[target];
        dst.used       = true;
        std::memcpy(dst.sender_id, sender_id, 8);
        dst.last_epoch = epoch;
        dst.max_seq    = seq;
        dst.bitmap     = 1u;
        dst.lru_tick   = sym_replay_tick_;
    }

    SenderChain* find_chain_mut(const std::uint8_t sender_id[8]) noexcept {
        for (std::size_t i = 0; i < MaxMembers; ++i) {
            if (chains_[i].used && ct_equal(chains_[i].sender_id, sender_id, 8)) {
                return &chains_[i];
            }
        }
        return nullptr;
    }

    std::uint8_t  group_id_[32]            = {};
    std::uint8_t  group_tag_[4]            = {};
    GroupMode     mode_                    = GroupMode::SignedSenderKeys;
    bool          has_group_secret_        = false;
    std::uint8_t  group_secret_[32]        = {};
    SenderChain   chains_[MaxMembers]      = {};
    bool          has_last_tx_             = false;
    std::uint16_t last_tx_epoch_           = 0u;
    std::uint32_t last_tx_seq_             = 0u;
    SymReplaySlot sym_replay_[MaxMembers]  = {};
    std::uint64_t sym_replay_tick_         = 0u;
};

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_GROUP_H
