// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/noise_ik.h
//
// RFC-0003 §3-§4: Noise_IK_25519_ChaChaPoly_BLAKE2s (+ IKpsk2),
// directional symmetric + DH ratcheting (DmSession), 6-digit SAS derivation,
// and domain-separated authenticated ACK_RECEIPT.

#ifndef MESHY_KESTREL_DETAIL_NOISE_IK_H
#define MESHY_KESTREL_DETAIL_NOISE_IK_H

#include "meshy/kestrel/detail/blake2s.h"
#include "meshy/kestrel/detail/common.h"
#include "meshy/kestrel/detail/crypto_backend.h"
#include "meshy/kestrel/detail/wire.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {

inline constexpr std::size_t   kMaxSkippedKeys   = 16u;
inline constexpr std::uint16_t kMaxSkipAdvance   = 32u;
inline constexpr std::uint16_t kDomainDmData     = 0x0001u;
inline constexpr std::uint16_t kDomainAckReceipt = 0x0003u;
inline constexpr std::uint16_t kDirInitToResp    = 0x0001u;
inline constexpr std::uint16_t kDirRespToInit    = 0x0002u;

struct VerifiedAck {
    FrameHeader   header;
    std::uint16_t acked_epoch   = 0;
    std::uint32_t acked_seq     = 0;
    std::uint8_t  status_code   = 0;
    std::uint8_t  hops_observed = 0;
};

namespace detail {

inline Status build_unicast_aad(const_byte_span    imm_hdr,
                                const std::uint8_t full_dst_id[8],
                                const_byte_span    ratchet_hdr,
                                std::uint8_t       out[14 + 20 + 8 + 36],
                                std::size_t*       out_len) noexcept {
    const std::size_t total = 14u + 20u + 8u + ratchet_hdr.size;
    if (total > 14u + 20u + 8u + 36u) return Status::FrameTooLarge;
    static constexpr std::uint8_t kDomain[14] = {
        'k','e','s','t','r','e','l','-','v','1','-','u','n','i'
    };
    std::memcpy(out + 0,  kDomain, 14);
    std::memcpy(out + 14, imm_hdr.data, kImmutableHeaderLen);
    std::memcpy(out + 34, full_dst_id, 8);
    if (ratchet_hdr.size > 0u) {
        std::memcpy(out + 42, ratchet_hdr.data, ratchet_hdr.size);
    }
    if (out_len != nullptr) *out_len = total;
    return Status::Ok;
}

class NoiseCipherState {
public:
    NoiseCipherState() noexcept = default;
    ~NoiseCipherState() noexcept { clear(); }

    void clear() noexcept {
        secure_zero(k_, sizeof k_);
        has_key_ = false;
        n_       = 0;
    }

    void initialize_key(const std::uint8_t key[32]) noexcept {
        std::memcpy(k_, key, 32);
        has_key_ = true;
        n_       = 0;
    }

    Status encrypt_with_ad(const_byte_span ad, const_byte_span pt,
                           byte_span out, std::size_t* written) noexcept {
        if (written != nullptr) *written = 0;
        if (!has_key_) {
            if (out.size < pt.size) return Status::FrameTooLarge;
            if (pt.size > 0u) std::memcpy(out.data, pt.data, pt.size);
            if (written != nullptr) *written = pt.size;
            return Status::Ok;
        }
        std::uint8_t nonce[12] = {};
        write_le64(nonce + 4, n_);
        const Status st = aead_encrypt_detached(k_, nonce, ad, pt, out, written);
        if (st == Status::Ok && n_ != 0xFFFFFFFFFFFFFFFFull) {
            ++n_;
        }
        return st;
    }

    Status decrypt_with_ad(const_byte_span ad, const_byte_span ct,
                           byte_span out, std::size_t* written) noexcept {
        if (written != nullptr) *written = 0;
        if (!has_key_) {
            if (out.size < ct.size) return Status::FrameTooLarge;
            if (ct.size > 0u) std::memcpy(out.data, ct.data, ct.size);
            if (written != nullptr) *written = ct.size;
            return Status::Ok;
        }
        std::uint8_t nonce[12] = {};
        write_le64(nonce + 4, n_);
        const Status st = aead_decrypt_detached(k_, nonce, ad, ct, out, written);
        if (st == Status::Ok && n_ != 0xFFFFFFFFFFFFFFFFull) {
            ++n_;
        }
        return st;
    }

private:
    bool          has_key_ = false;
    std::uint8_t  k_[32]   = {};
    std::uint64_t n_       = 0;
};

class SymmetricState {
public:
    SymmetricState() noexcept = default;
    ~SymmetricState() noexcept { clear(); }

    void clear() noexcept {
        cs_.clear();
        secure_zero(ck_, sizeof ck_);
        std::memset(h_, 0, sizeof h_);
    }

    void init(const std::uint8_t* proto_name, std::size_t proto_len) noexcept {
        cs_.clear();
        std::memset(h_, 0, sizeof h_);
        if (proto_len <= 32u) {
            std::memcpy(h_, proto_name, proto_len);
        } else {
            blake2s_256(proto_name, proto_len, h_);
        }
        std::memcpy(ck_, h_, 32);
    }

    void mix_key(const_byte_span ikm) noexcept {
        std::uint8_t ck_next[32];
        std::uint8_t temp_k[32];
        noise_hkdf_2(ck_, ikm.data, ikm.size, ck_next, temp_k);
        std::memcpy(ck_, ck_next, 32);
        cs_.initialize_key(temp_k);
        secure_zero(ck_next, sizeof ck_next);
        secure_zero(temp_k, sizeof temp_k);
    }

    void mix_hash(const_byte_span data) noexcept {
        const const_byte_span parts[2] = {
            const_byte_span{ h_, 32 },
            data,
        };
        std::uint8_t next_h[32];
        blake2s_256_parts(parts, 2, next_h);
        std::memcpy(h_, next_h, 32);
    }

    void mix_key_and_hash(const_byte_span ikm) noexcept {
        std::uint8_t ck_next[32];
        std::uint8_t temp_h[32];
        std::uint8_t temp_k[32];
        noise_hkdf_3(ck_, ikm.data, ikm.size, ck_next, temp_h, temp_k);
        std::memcpy(ck_, ck_next, 32);
        mix_hash(const_byte_span{ temp_h, 32 });
        cs_.initialize_key(temp_k);
        secure_zero(ck_next, sizeof ck_next);
        secure_zero(temp_h, sizeof temp_h);
        secure_zero(temp_k, sizeof temp_k);
    }

    Status encrypt_and_hash(const_byte_span pt, byte_span out, std::size_t* written) noexcept {
        std::size_t n = 0;
        const Status st = cs_.encrypt_with_ad(const_byte_span{ h_, 32 }, pt, out, &n);
        if (st != Status::Ok) return st;
        mix_hash(const_byte_span{ out.data, n });
        if (written != nullptr) *written = n;
        return Status::Ok;
    }

    Status decrypt_and_hash(const_byte_span ct, byte_span out, std::size_t* written) noexcept {
        std::size_t n = 0;
        const Status st = cs_.decrypt_with_ad(const_byte_span{ h_, 32 }, ct, out, &n);
        if (st != Status::Ok) return st;
        mix_hash(ct);
        if (written != nullptr) *written = n;
        return Status::Ok;
    }

    const std::uint8_t* ck() const noexcept { return ck_; }
    const std::uint8_t* h()  const noexcept { return h_;  }

private:
    NoiseCipherState cs_;
    std::uint8_t     ck_[32] = {};
    std::uint8_t     h_[32]  = {};
};

}  // namespace detail

class DmSession {
public:
    DmSession() noexcept = default;
    ~DmSession() noexcept { clear(); }

    void clear() noexcept {
        secure_zero(root_key_,      sizeof root_key_);
        secure_zero(ck_send_,       sizeof ck_send_);
        secure_zero(ck_recv_,       sizeof ck_recv_);
        secure_zero(ack_key_send_,  sizeof ack_key_send_);
        secure_zero(ack_key_recv_,  sizeof ack_key_recv_);
        secure_zero(dh_priv_,       sizeof dh_priv_);
        secure_zero(prev_dh_priv_,  sizeof prev_dh_priv_);
        secure_zero(prev_root_key_, sizeof prev_root_key_);
        for (std::size_t i = 0; i < kMaxSkippedKeys; ++i) {
            secure_zero(skipped_[i].mk, sizeof skipped_[i].mk);
            skipped_[i].used = false;
        }
        skipped_len_     = 0;
        has_prev_dh_     = false;
        dh_send_acked_   = true;
        dh_step_epoch_   = 0u;
        dh_step_seq_     = 0u;
        has_last_ack_tx_ = false;
        last_ack_epoch_  = 0u;
        last_ack_seq_    = 0u;
        initialized_     = false;
    }

    bool                initialized()    const noexcept { return initialized_; }
    std::uint32_t       sas_code()       const noexcept { return sas_code_; }
    const std::uint8_t* handshake_hash() const noexcept { return handshake_hash_; }

    Status encrypt_dm(std::uint16_t       epoch,
                      std::uint32_t       seq,
                      const_byte_span     payload_cbor,
                      std::uint8_t        hop_start,
                      bool                want_ack,
                      bool                ok_to_bridge,
                      const std::uint8_t* new_dh_priv_32,
                      byte_span           out,
                      std::size_t*        out_len) noexcept {
        if (out_len != nullptr) *out_len = 0;
        if (!initialized_) return Status::InvalidHandshakeState;

        // Compute ALL ratchet and chain updates into candidates first so any error
        // (FrameTooLarge, WeakX25519Key, InvalidHeader, AEAD failure) leaves the
        // session state untouched.
        std::uint8_t  cand_root[32];
        std::uint8_t  cand_ck_send[32];
        std::uint8_t  cand_dh_priv[32];
        std::uint8_t  cand_dh_pub[32];
        std::memcpy(cand_root,    root_key_, 32);
        std::memcpy(cand_ck_send, ck_send_,  32);
        std::memcpy(cand_dh_priv, dh_priv_,  32);
        std::memcpy(cand_dh_pub,  dh_pub_,   32);
        std::uint8_t  cand_dh_gen_send = dh_gen_send_;
        std::uint16_t cand_send_step   = send_step_;
        bool          stepping_dh      = false;

        std::uint8_t r_hdr[36] = {};
        std::size_t  r_len     = 0;

        auto zero_cands = [&]() noexcept {
            secure_zero(cand_root,    sizeof cand_root);
            secure_zero(cand_ck_send, sizeof cand_ck_send);
            secure_zero(cand_dh_priv, sizeof cand_dh_priv);
        };

        if (new_dh_priv_32 != nullptr) {
            // Do not stack a second unacknowledged local DH step on top of an
            // in-flight local step; wait until the peer acknowledges or crosses.
            if (has_prev_dh_) {
                zero_cands();
                return Status::InvalidHandshakeState;
            }
            std::uint8_t new_pub[32];
            Status st = x25519_public_checked(new_dh_priv_32, new_pub);
            if (st != Status::Ok) {
                zero_cands();
                return st;
            }

            std::uint8_t dh_out[32];
            st = x25519_dh_checked(new_dh_priv_32, peer_dh_pub_, dh_out);
            if (st != Status::Ok) {
                zero_cands();
                return st;
            }

            std::uint8_t prk[32];
            hkdf_extract(cand_root, 32, dh_out, 32, prk);
            static constexpr std::uint8_t kRkLabel[15] = {
                'k','e','s','t','r','e','l','-','v','1','-','d','h','r','k'
            };
            static constexpr std::uint8_t kCkLabel[15] = {
                'k','e','s','t','r','e','l','-','v','1','-','d','h','c','k'
            };
            const const_byte_span rk_parts[1] = { const_byte_span{ kRkLabel, sizeof kRkLabel } };
            const const_byte_span ck_parts[1] = { const_byte_span{ kCkLabel, sizeof kCkLabel } };
            hkdf_expand_32(prk, rk_parts, 1, cand_root);
            hkdf_expand_32(prk, ck_parts, 1, cand_ck_send);
            secure_zero(dh_out, sizeof dh_out);
            secure_zero(prk, sizeof prk);

            std::memcpy(cand_dh_priv, new_dh_priv_32, 32);
            std::memcpy(cand_dh_pub,  new_pub,        32);
            cand_dh_gen_send = static_cast<std::uint8_t>(dh_gen_send_ + 1u);
            cand_send_step   = 0u;
            stepping_dh      = true;

            r_hdr[0] = 0x01u;
            r_hdr[1] = cand_dh_gen_send;
            write_le16(r_hdr + 2, cand_send_step);
            std::memcpy(r_hdr + 4, new_pub, 32);
            r_len = 36u;
        } else {
            // Re-attach the active DH public key on every outbound frame of a
            // stepped generation until the peer confirms receipt (via ACK or
            // non-crossing peer DH step), so losing the first DH-carrying frame
            // over LoRa does not kill the receive direction.
            const bool repeat_dh =
                (!dh_send_acked_ && dh_gen_send_ != 0u) &&
                (kHeaderLen + 36u + payload_cbor.size + kAeadTagLen <= kMaxLoraFrameLen) &&
                (out.data != nullptr &&
                 kHeaderLen + 36u + payload_cbor.size + kAeadTagLen <= out.size);
            if (repeat_dh) {
                r_hdr[0] = 0x01u;
                r_hdr[1] = cand_dh_gen_send;
                write_le16(r_hdr + 2, cand_send_step);
                std::memcpy(r_hdr + 4, cand_dh_pub, 32);
                r_len = 36u;
            } else {
                r_hdr[0] = 0x00u;
                r_hdr[1] = cand_dh_gen_send;
                write_le16(r_hdr + 2, cand_send_step);
                r_len = 4u;
            }
        }

        const std::size_t total = kHeaderLen + r_len + payload_cbor.size + kAeadTagLen;
        if (total > kMaxLoraFrameLen || out.data == nullptr || total > out.size) {
            zero_cands();
            return Status::FrameTooLarge;
        }

        FrameHeader hdr{};
        hdr.hop_limit     = hop_start;
        hdr.transit_flags = 0u;
        hdr.next_hop      = 0u;
        hdr.relay_id      = 0u;
        hdr.frame_type    = FrameType::DmData;
        hdr.hop_start     = hop_start;
        hdr.want_ack      = want_ack;
        hdr.ok_to_bridge  = ok_to_bridge;
        hdr.is_broadcast  = false;
        hdr.qos_class     = 2u;
        std::memcpy(hdr.src_id,  local_node_id_,  8);
        std::memcpy(hdr.dst_tag, remote_node_id_, 4);
        hdr.epoch         = epoch;
        hdr.seq           = seq;

        Status st = encode_header(hdr, out);
        if (st != Status::Ok) {
            zero_cands();
            return st;
        }
        std::memcpy(out.data + kHeaderLen, r_hdr, r_len);

        const const_byte_span imm_hdr{ out.data + kMutablePrefixLen, kImmutableHeaderLen };
        std::uint8_t aad[14 + 20 + 8 + 36];
        std::size_t  aad_len = 0;
        st = detail::build_unicast_aad(imm_hdr, remote_node_id_,
                                       const_byte_span{ r_hdr, r_len }, aad, &aad_len);
        if (st != Status::Ok) {
            zero_cands();
            return st;
        }

        std::uint8_t mk[32];
        std::uint8_t next_ck[32];
        step_chain(cand_ck_send, next_ck, mk);

        std::uint8_t nonce[12];
        build_nonce(kDomainDmData, send_dir(), epoch, seq, nonce);

        const std::size_t body_start = kHeaderLen + r_len;
        std::size_t ct_len = 0;
        st = aead_encrypt_detached(
            mk, nonce,
            const_byte_span{ aad, aad_len },
            payload_cbor,
            byte_span{ out.data + body_start, out.size - body_start },
            &ct_len);
        secure_zero(mk, sizeof mk);
        if (st != Status::Ok) {
            secure_zero(next_ck, sizeof next_ck);
            zero_cands();
            return st;
        }

        // Commit all state atomically ONLY after header + AEAD succeed.
        if (stepping_dh) {
            std::memcpy(prev_dh_priv_,  dh_priv_,  32);
            std::memcpy(prev_root_key_, root_key_, 32);
            has_prev_dh_   = true;
            dh_send_acked_ = false;
            dh_step_epoch_ = epoch;
            dh_step_seq_   = seq;
            std::memcpy(root_key_, cand_root,    32);
            std::memcpy(dh_priv_,  cand_dh_priv, 32);
            std::memcpy(dh_pub_,   cand_dh_pub,  32);
            dh_gen_send_ = cand_dh_gen_send;
        }
        std::memcpy(ck_send_, next_ck, 32);
        send_step_ = static_cast<std::uint16_t>(cand_send_step + 1u);
        secure_zero(next_ck, sizeof next_ck);
        zero_cands();
        if (out_len != nullptr) *out_len = body_start + ct_len;
        return Status::Ok;
    }

    Status decrypt_dm(const_byte_span frame,
                      byte_span       pt_out,
                      FrameHeader&    hdr_out,
                      std::size_t*    pt_len_out) noexcept {
        if (pt_len_out != nullptr) *pt_len_out = 0;
        if (!initialized_) return Status::InvalidHandshakeState;

        Frame parsed{};
        Status st = decode_frame(frame, parsed, kMaxLoraFrameLen);
        if (st != Status::Ok) return st;
        if (parsed.header.frame_type != FrameType::DmData) {
            return Status::WrongFrameType;
        }
        if (!ct_equal(parsed.header.src_id, remote_node_id_, 8) ||
            !ct_equal(parsed.header.dst_tag, local_node_id_, 4)) {
            return Status::AddressMismatch;
        }
        if (parsed.body.size < 4u + kAeadTagLen + 1u) {
            return Status::TruncatedFrame;
        }

        const std::uint8_t  r_flags  = parsed.body.data[0];
        const std::uint8_t  dh_gen   = parsed.body.data[1];
        const std::uint16_t msg_step = read_le16(parsed.body.data + 2);
        if ((r_flags & static_cast<std::uint8_t>(~0x01u)) != 0u) {
            return Status::InvalidRatchetHeader;
        }
        const bool has_dh = (r_flags & 0x01u) != 0u;
        const std::size_t r_len = has_dh ? 36u : 4u;
        if (parsed.body.size < r_len + kAeadTagLen + 1u) {
            return Status::TruncatedFrame;
        }
        const const_byte_span r_hdr = parsed.body.subspan(0u, r_len);
        const const_byte_span ct    = parsed.body.subspan(r_len, parsed.body.size - r_len);

        std::uint8_t aad[14 + 20 + 8 + 36];
        std::size_t  aad_len = 0;
        st = detail::build_unicast_aad(parsed.immutable_header, local_node_id_, r_hdr, aad, &aad_len);
        if (st != Status::Ok) return st;

        std::uint8_t nonce[12];
        build_nonce(kDomainDmData, recv_dir(), parsed.header.epoch, parsed.header.seq, nonce);

        // 1. Check skipped-key cache without mutating until Poly1305 succeeds
        for (std::size_t i = 0; i < skipped_len_; ++i) {
            if (skipped_[i].used && skipped_[i].dh_gen == dh_gen && skipped_[i].step == msg_step) {
                std::size_t n = 0;
                st = aead_decrypt_detached(skipped_[i].mk, nonce,
                                           const_byte_span{ aad, aad_len }, ct, pt_out, &n);
                if (st != Status::Ok) return st;
                remove_skipped_at(i);
                hdr_out = parsed.header;
                if (pt_len_out != nullptr) *pt_len_out = n;
                return Status::Ok;
            }
        }

        // 2. Candidate ratchet advance (committed ONLY on Poly1305 success).
        //    Handles three cases cleanly:
        //    (a) Same generation (`dh_gen == dh_gen_recv_`), with optional repeated
        //        `dh_pub` (must match `peer_dh_pub_` in constant time).
        //    (b) Non-crossing peer DH step (`has_dh && dh_gen != dh_gen_recv_`):
        //        derived against current `(root_key_, dh_priv_)`.
        //    (c) Crossing peer DH step (both peers stepped concurrently before
        //        hearing each other): if (b) fails AEAD and `has_prev_dh_` is set,
        //        retry against `(prev_root_key_, prev_dh_priv_)` and reconcile
        //        `root_key_` in canonical initiator-first order (`kestrel-v1-dhcross`).
        if (has_dh && dh_gen == dh_gen_recv_) {
            if (!ct_equal(parsed.body.data + 4, peer_dh_pub_, 32u)) {
                return Status::InvalidRatchetHeader;
            }
        }
        if (!has_dh && dh_gen != dh_gen_recv_) {
            return Status::UnknownDhGeneration;
        }

        const bool peer_stepping = has_dh && (dh_gen != dh_gen_recv_);
        const int  max_attempts  = (peer_stepping && has_prev_dh_) ? 2 : 1;

        Status last_err = Status::AuthFailed;
        for (int attempt = 0; attempt < max_attempts; ++attempt) {
            const bool crossing = (attempt == 1);
            std::uint8_t  cand_root[32];
            std::uint8_t  cand_ck[32];
            std::uint8_t  cand_peer_pub[32];
            std::memcpy(cand_root,     crossing ? prev_root_key_ : root_key_, 32);
            std::memcpy(cand_ck,       ck_recv_,     32);
            std::memcpy(cand_peer_pub, peer_dh_pub_, 32);
            std::uint8_t  cand_dh_gen    = dh_gen_recv_;
            std::uint16_t cand_recv_step = recv_step_;

            if (peer_stepping) {
                const std::uint8_t* local_priv = crossing ? prev_dh_priv_ : dh_priv_;
                std::uint8_t dh_out[32];
                st = x25519_dh_checked(local_priv, parsed.body.data + 4, dh_out);
                if (st != Status::Ok) {
                    secure_zero(cand_root, sizeof cand_root);
                    secure_zero(cand_ck, sizeof cand_ck);
                    return st;
                }
                std::uint8_t prk[32];
                hkdf_extract(cand_root, 32, dh_out, 32, prk);
                static constexpr std::uint8_t kRkLabel[15] = {
                    'k','e','s','t','r','e','l','-','v','1','-','d','h','r','k'
                };
                static constexpr std::uint8_t kCkLabel[15] = {
                    'k','e','s','t','r','e','l','-','v','1','-','d','h','c','k'
                };
                const const_byte_span rk_parts[1] = { const_byte_span{ kRkLabel, sizeof kRkLabel } };
                const const_byte_span ck_parts[1] = { const_byte_span{ kCkLabel, sizeof kCkLabel } };
                hkdf_expand_32(prk, rk_parts, 1, cand_root);
                hkdf_expand_32(prk, ck_parts, 1, cand_ck);
                secure_zero(dh_out, sizeof dh_out);
                secure_zero(prk, sizeof prk);
                std::memcpy(cand_peer_pub, parsed.body.data + 4, 32);
                cand_dh_gen    = dh_gen;
                cand_recv_step = 0u;
            }

            if (msg_step < cand_recv_step) {
                secure_zero(cand_root, sizeof cand_root);
                secure_zero(cand_ck, sizeof cand_ck);
                return Status::ReplayOrMissingKey;
            }
            const std::uint16_t skip = static_cast<std::uint16_t>(msg_step - cand_recv_step);
            if (skip > kMaxSkipAdvance) {
                secure_zero(cand_root, sizeof cand_root);
                secure_zero(cand_ck, sizeof cand_ck);
                return Status::SkipLimitExceeded;
            }

            SkippedKey staged[kMaxSkipAdvance] = {};
            std::size_t staged_len = 0;
            for (std::uint16_t s = cand_recv_step; s < msg_step; ++s) {
                std::uint8_t next_ck[32];
                std::uint8_t skipped_mk[32];
                step_chain(cand_ck, next_ck, skipped_mk);
                std::memcpy(cand_ck, next_ck, 32);
                secure_zero(next_ck, sizeof next_ck);
                staged[staged_len].used   = true;
                staged[staged_len].dh_gen = cand_dh_gen;
                staged[staged_len].step   = s;
                std::memcpy(staged[staged_len].mk, skipped_mk, 32);
                secure_zero(skipped_mk, sizeof skipped_mk);
                ++staged_len;
            }

            std::uint8_t next_ck[32];
            std::uint8_t mk[32];
            step_chain(cand_ck, next_ck, mk);
            std::memcpy(cand_ck, next_ck, 32);
            secure_zero(next_ck, sizeof next_ck);

            std::size_t pt_len = 0;
            st = aead_decrypt_detached(mk, nonce, const_byte_span{ aad, aad_len }, ct, pt_out, &pt_len);
            secure_zero(mk, sizeof mk);
            if (st != Status::Ok) {
                secure_zero(cand_root, sizeof cand_root);
                secure_zero(cand_ck, sizeof cand_ck);
                for (std::size_t i = 0; i < staged_len; ++i) {
                    secure_zero(staged[i].mk, sizeof staged[i].mk);
                }
                last_err = st;
                continue;
            }

            // Commit authenticated state
            if (crossing) {
                // Canonical initiator-first root reconciliation so both peers
                // converge to the exact same root key after a crossing DH step.
                std::uint8_t ikm[64];
                if (is_initiator_) {
                    std::memcpy(ikm + 0,  root_key_, 32);
                    std::memcpy(ikm + 32, cand_root, 32);
                } else {
                    std::memcpy(ikm + 0,  cand_root, 32);
                    std::memcpy(ikm + 32, root_key_, 32);
                }
                std::uint8_t prk_cross[32];
                hkdf_extract(prev_root_key_, 32, ikm, 64, prk_cross);
                static constexpr std::uint8_t kCrossLabel[18] = {
                    'k','e','s','t','r','e','l','-','v','1','-','d','h','c','r','o','s','s'
                };
                const const_byte_span cross_parts[1] = {
                    const_byte_span{ kCrossLabel, sizeof kCrossLabel }
                };
                hkdf_expand_32(prk_cross, cross_parts, 1, root_key_);
                secure_zero(ikm, sizeof ikm);
                secure_zero(prk_cross, sizeof prk_cross);
                secure_zero(prev_dh_priv_,  sizeof prev_dh_priv_);
                secure_zero(prev_root_key_, sizeof prev_root_key_);
                has_prev_dh_ = false;
            } else {
                std::memcpy(root_key_, cand_root, 32);
                if (peer_stepping) {
                    // Peer used our current dh_pub_ to derive this step!
                    dh_send_acked_ = true;
                    if (has_prev_dh_) {
                        secure_zero(prev_dh_priv_,  sizeof prev_dh_priv_);
                        secure_zero(prev_root_key_, sizeof prev_root_key_);
                        has_prev_dh_ = false;
                    }
                }
            }
            std::memcpy(ck_recv_,     cand_ck,       32);
            std::memcpy(peer_dh_pub_, cand_peer_pub, 32);
            dh_gen_recv_ = cand_dh_gen;
            recv_step_   = static_cast<std::uint16_t>(msg_step + 1u);
            secure_zero(cand_root, sizeof cand_root);
            secure_zero(cand_ck, sizeof cand_ck);

            for (std::size_t i = 0; i < staged_len; ++i) {
                push_skipped(staged[i].dh_gen, staged[i].step, staged[i].mk);
                secure_zero(staged[i].mk, sizeof staged[i].mk);
            }

            hdr_out = parsed.header;
            if (pt_len_out != nullptr) *pt_len_out = pt_len;
            return Status::Ok;
        }
        return last_err;
    }

    // Build an authenticated ACK_RECEIPT frame. Enforces strictly monotonic
    // (epoch, seq) across calls so the session-long ack_key_send_ can never
    // reuse a ChaCha20-Poly1305 (key, nonce) pair.
    Status build_ack_receipt(std::uint16_t epoch,
                             std::uint32_t seq,
                             std::uint16_t acked_epoch,
                             std::uint32_t acked_seq,
                             std::uint8_t  status_code,
                             std::uint8_t  hops_observed,
                             std::uint8_t  ack_hop_budget,
                             byte_span     out,
                             std::size_t*  out_len) noexcept {
        if (out_len != nullptr) *out_len = 0;
        if (!initialized_) return Status::InvalidHandshakeState;
        if (has_last_ack_tx_) {
            const bool strictly_newer =
                (epoch > last_ack_epoch_) ||
                (epoch == last_ack_epoch_ && seq > last_ack_seq_);
            if (!strictly_newer) {
                return Status::ReplayOrMissingKey;
            }
        }
        const std::size_t total = kHeaderLen + 10u + kAeadTagLen;
        if (total > kMaxLoraFrameLen || out.data == nullptr || total > out.size) {
            return Status::FrameTooLarge;
        }
        FrameHeader hdr{};
        hdr.hop_limit     = ack_hop_budget;
        hdr.transit_flags = 0u;
        hdr.next_hop      = 0u;
        hdr.relay_id      = 0u;
        hdr.frame_type    = FrameType::AckReceipt;
        hdr.hop_start     = ack_hop_budget;
        hdr.want_ack      = false;
        hdr.ok_to_bridge  = false;
        hdr.is_broadcast  = false;
        hdr.qos_class     = 3u;
        std::memcpy(hdr.src_id,  local_node_id_,  8);
        std::memcpy(hdr.dst_tag, remote_node_id_, 4);
        hdr.epoch         = epoch;
        hdr.seq           = seq;

        Status st = encode_header(hdr, out);
        if (st != Status::Ok) return st;

        std::uint8_t pt[10] = {};
        write_le16(pt + 0, acked_epoch);
        write_le32(pt + 2, acked_seq);
        pt[6] = status_code;
        pt[7] = hops_observed;
        pt[8] = 0u;
        pt[9] = 0u;

        const const_byte_span imm_hdr{ out.data + kMutablePrefixLen, kImmutableHeaderLen };
        std::uint8_t aad[14 + 20 + 8 + 36];
        std::size_t  aad_len = 0;
        st = detail::build_unicast_aad(imm_hdr, remote_node_id_, const_byte_span{}, aad, &aad_len);
        if (st != Status::Ok) return st;

        std::uint8_t nonce[12];
        build_nonce(kDomainAckReceipt, send_dir(), epoch, seq, nonce);

        std::size_t ct_len = 0;
        st = aead_encrypt_detached(
            ack_key_send_, nonce,
            const_byte_span{ aad, aad_len },
            const_byte_span{ pt, sizeof pt },
            byte_span{ out.data + kHeaderLen, out.size - kHeaderLen },
            &ct_len);
        if (st != Status::Ok) return st;
        has_last_ack_tx_ = true;
        last_ack_epoch_  = epoch;
        last_ack_seq_    = seq;
        if (out_len != nullptr) *out_len = kHeaderLen + ct_len;
        return Status::Ok;
    }

    Status verify_ack_receipt(const_byte_span frame, VerifiedAck& out) noexcept {
        if (!initialized_) return Status::InvalidHandshakeState;
        Frame parsed{};
        Status st = decode_frame(frame, parsed, kMaxLoraFrameLen);
        if (st != Status::Ok) return st;
        if (parsed.header.frame_type != FrameType::AckReceipt) {
            return Status::WrongFrameType;
        }
        if (!ct_equal(parsed.header.src_id, remote_node_id_, 8) ||
            !ct_equal(parsed.header.dst_tag, local_node_id_, 4)) {
            return Status::AddressMismatch;
        }

        std::uint8_t aad[14 + 20 + 8 + 36];
        std::size_t  aad_len = 0;
        st = detail::build_unicast_aad(parsed.immutable_header, local_node_id_,
                                       const_byte_span{}, aad, &aad_len);
        if (st != Status::Ok) return st;

        std::uint8_t nonce[12];
        build_nonce(kDomainAckReceipt, recv_dir(),
                    parsed.header.epoch, parsed.header.seq, nonce);

        std::uint8_t pt[16] = {};
        std::size_t  pt_len = 0;
        st = aead_decrypt_detached(
            ack_key_recv_, nonce,
            const_byte_span{ aad, aad_len },
            parsed.body,
            byte_span{ pt, sizeof pt },
            &pt_len);
        if (st != Status::Ok) return st;
        if (pt_len != 10u || pt[8] != 0u || pt[9] != 0u) {
            return Status::InvalidAckPayload;
        }

        out.header        = parsed.header;
        out.acked_epoch   = read_le16(pt + 0);
        out.acked_seq     = read_le32(pt + 2);
        out.status_code   = pt[6];
        out.hops_observed = pt[7];
        // If peer ACKed a frame sent in our current stepped DH generation, we
        // no longer need to repeat dh_pub_ on subsequent frames of this gen.
        if (!dh_send_acked_) {
            const bool acked_current_gen =
                (out.acked_epoch > dh_step_epoch_) ||
                (out.acked_epoch == dh_step_epoch_ && out.acked_seq >= dh_step_seq_);
            if (acked_current_gen) {
                dh_send_acked_ = true;
            }
        }
        return Status::Ok;
    }

private:
    friend class NoiseHandshake;

    struct SkippedKey {
        bool          used   = false;
        std::uint8_t  dh_gen = 0;
        std::uint16_t step   = 0;
        std::uint8_t  mk[32] = {};
    };

    constexpr std::uint16_t send_dir() const noexcept {
        return is_initiator_ ? kDirInitToResp : kDirRespToInit;
    }
    constexpr std::uint16_t recv_dir() const noexcept {
        return is_initiator_ ? kDirRespToInit : kDirInitToResp;
    }

    static void step_chain(const std::uint8_t ck[32],
                           std::uint8_t       ck_next[32],
                           std::uint8_t       mk[32]) noexcept {
        static constexpr std::uint8_t kMkLabel[13] = {
            'k','e','s','t','r','e','l','-','v','1','-','m','k'
        };
        static constexpr std::uint8_t kCkLabel[13] = {
            'k','e','s','t','r','e','l','-','v','1','-','c','k'
        };
        const const_byte_span mk_parts[1] = { const_byte_span{ kMkLabel, sizeof kMkLabel } };
        const const_byte_span ck_parts[1] = { const_byte_span{ kCkLabel, sizeof kCkLabel } };
        hkdf_expand_32(ck, mk_parts, 1, mk);
        hkdf_expand_32(ck, ck_parts, 1, ck_next);
    }

    void push_skipped(std::uint8_t dh_gen, std::uint16_t step, const std::uint8_t mk[32]) noexcept {
        if (skipped_len_ >= kMaxSkippedKeys) {
            secure_zero(skipped_[0].mk, sizeof skipped_[0].mk);
            for (std::size_t i = 1; i < kMaxSkippedKeys; ++i) {
                skipped_[i - 1] = skipped_[i];
            }
            skipped_len_ = kMaxSkippedKeys - 1u;
        }
        skipped_[skipped_len_].used   = true;
        skipped_[skipped_len_].dh_gen = dh_gen;
        skipped_[skipped_len_].step   = step;
        std::memcpy(skipped_[skipped_len_].mk, mk, 32);
        ++skipped_len_;
    }

    void remove_skipped_at(std::size_t idx) noexcept {
        if (idx >= skipped_len_) return;
        for (std::size_t i = idx + 1u; i < skipped_len_; ++i) {
            skipped_[i - 1u] = skipped_[i];
        }
        --skipped_len_;
        secure_zero(skipped_[skipped_len_].mk, sizeof skipped_[skipped_len_].mk);
        skipped_[skipped_len_].used = false;
    }

    bool          initialized_        = false;
    std::uint8_t  local_node_id_[8]   = {};
    std::uint8_t  remote_node_id_[8]  = {};
    bool          is_initiator_       = false;
    std::uint8_t  root_key_[32]       = {};
    std::uint8_t  ck_send_[32]        = {};
    std::uint8_t  ck_recv_[32]        = {};
    std::uint8_t  ack_key_send_[32]   = {};
    std::uint8_t  ack_key_recv_[32]   = {};
    std::uint32_t sas_code_           = 0;
    std::uint8_t  handshake_hash_[32] = {};
    std::uint8_t  dh_priv_[32]        = {};
    std::uint8_t  dh_pub_[32]         = {};
    std::uint8_t  peer_dh_pub_[32]    = {};
    bool          has_prev_dh_        = false;
    std::uint8_t  prev_dh_priv_[32]   = {};
    std::uint8_t  prev_root_key_[32]  = {};
    bool          dh_send_acked_      = true;
    std::uint16_t dh_step_epoch_      = 0u;
    std::uint32_t dh_step_seq_        = 0u;
    bool          has_last_ack_tx_    = false;
    std::uint16_t last_ack_epoch_     = 0u;
    std::uint32_t last_ack_seq_       = 0u;
    std::uint8_t  dh_gen_send_        = 0;
    std::uint8_t  dh_gen_recv_        = 0;
    std::uint16_t send_step_          = 0;
    std::uint16_t recv_step_          = 0;
    SkippedKey    skipped_[kMaxSkippedKeys] = {};
    std::size_t   skipped_len_        = 0;
};

class NoiseHandshake {
public:
    NoiseHandshake() noexcept = default;
    ~NoiseHandshake() noexcept { clear(); }

    void clear() noexcept {
        secure_zero(local_x_priv_, sizeof local_x_priv_);
        secure_zero(e_priv_,       sizeof e_priv_);
        secure_zero(psk_,          sizeof psk_);
        ss_.clear();
        has_psk_     = false;
        has_re_pub_  = false;
        initialized_ = false;
    }

    Status init(const NodeIdentity& local,
                const std::uint8_t  remote_node_id[8],
                const std::uint8_t  remote_ed_pub[32],
                const std::uint8_t  remote_x_pub[32],
                bool                initiator,
                const std::uint8_t  ephemeral_priv[32],
                const std::uint8_t* psk_32 = nullptr) noexcept {
        clear();
        if (is_low_order_x25519(remote_x_pub)) {
            return Status::WeakX25519Key;
        }
        std::uint8_t e_pub[32];
        const Status st = x25519_public_checked(ephemeral_priv, e_pub);
        if (st != Status::Ok) return st;

        if (psk_32 != nullptr) {
            static constexpr std::uint8_t kProtoPsk[37] = {
                'N','o','i','s','e','_','I','K','p','s','k','2','_','2','5','5','1','9','_',
                'C','h','a','C','h','a','P','o','l','y','_','B','L','A','K','E','2','s'
            };
            ss_.init(kProtoPsk, sizeof kProtoPsk);
            std::memcpy(psk_, psk_32, 32);
            has_psk_ = true;
        } else {
            static constexpr std::uint8_t kProtoIk[33] = {
                'N','o','i','s','e','_','I','K','_','2','5','5','1','9','_',
                'C','h','a','C','h','a','P','o','l','y','_','B','L','A','K','E','2','s'
            };
            ss_.init(kProtoIk, sizeof kProtoIk);
            has_psk_ = false;
        }

        static constexpr std::uint8_t kProloguePrefix[16] = {
            'k','e','s','t','r','e','l','-','v','1','-','d','m','-','h','s'
        };
        std::uint8_t prologue[16 + 8 + 8 + 32 + 32];
        std::memcpy(prologue + 0, kProloguePrefix, 16);
        if (initiator) {
            std::memcpy(prologue + 16, local.node_id,  8);
            std::memcpy(prologue + 24, remote_node_id, 8);
            std::memcpy(prologue + 32, local.ed_pub,   32);
            std::memcpy(prologue + 64, remote_ed_pub,  32);
            ss_.mix_hash(const_byte_span{ prologue, sizeof prologue });
            ss_.mix_hash(const_byte_span{ remote_x_pub, 32 });
        } else {
            std::memcpy(prologue + 16, remote_node_id, 8);
            std::memcpy(prologue + 24, local.node_id,  8);
            std::memcpy(prologue + 32, remote_ed_pub,  32);
            std::memcpy(prologue + 64, local.ed_pub,   32);
            ss_.mix_hash(const_byte_span{ prologue, sizeof prologue });
            ss_.mix_hash(const_byte_span{ local.x_pub, 32 });
        }

        std::memcpy(local_node_id_,  local.node_id,  8);
        std::memcpy(remote_node_id_, remote_node_id, 8);
        std::memcpy(local_x_priv_,   local.x_priv,   32);
        std::memcpy(local_x_pub_,    local.x_pub,    32);
        std::memcpy(remote_x_pub_,   remote_x_pub,   32);
        std::memcpy(e_priv_,         ephemeral_priv, 32);
        std::memcpy(e_pub_,          e_pub,          32);
        initiator_   = initiator;
        has_re_pub_  = false;
        initialized_ = true;
        return Status::Ok;
    }

    Status write_msg1(const_byte_span payload, byte_span out, std::size_t* out_len) noexcept {
        if (out_len != nullptr) *out_len = 0;
        if (!initialized_ || !initiator_) return Status::InvalidHandshakeState;
        if (out.data == nullptr || out.size < 32u + 48u + payload.size + 16u) {
            return Status::FrameTooLarge;
        }

        std::memcpy(out.data, e_pub_, 32);
        ss_.mix_hash(const_byte_span{ e_pub_, 32 });
        if (has_psk_) {
            ss_.mix_key(const_byte_span{ e_pub_, 32 });
        }
        std::uint8_t es[32];
        Status st = x25519_dh_checked(e_priv_, remote_x_pub_, es);
        if (st != Status::Ok) return st;
        ss_.mix_key(const_byte_span{ es, 32 });
        secure_zero(es, sizeof es);

        std::size_t s_len = 0;
        st = ss_.encrypt_and_hash(const_byte_span{ local_x_pub_, 32 },
                                  byte_span{ out.data + 32, out.size - 32 }, &s_len);
        if (st != Status::Ok) return st;

        std::uint8_t ss_dh[32];
        st = x25519_dh_checked(local_x_priv_, remote_x_pub_, ss_dh);
        if (st != Status::Ok) return st;
        ss_.mix_key(const_byte_span{ ss_dh, 32 });
        secure_zero(ss_dh, sizeof ss_dh);

        std::size_t p_len = 0;
        st = ss_.encrypt_and_hash(payload,
                                  byte_span{ out.data + 32 + s_len, out.size - 32 - s_len },
                                  &p_len);
        if (st != Status::Ok) return st;
        if (out_len != nullptr) *out_len = 32u + s_len + p_len;
        return Status::Ok;
    }

    Status read_msg1(const_byte_span msg, byte_span payload_out, std::size_t* out_len) noexcept {
        if (out_len != nullptr) *out_len = 0;
        if (!initialized_ || initiator_ || msg.data == nullptr || msg.size < 32u + 48u + 16u) {
            return Status::InvalidHandshakeState;
        }
        std::uint8_t re[32];
        std::memcpy(re, msg.data, 32);
        if (is_low_order_x25519(re)) return Status::WeakX25519Key;

        std::memcpy(re_pub_, re, 32);
        has_re_pub_ = true;
        ss_.mix_hash(const_byte_span{ re, 32 });
        if (has_psk_) {
            ss_.mix_key(const_byte_span{ re, 32 });
        }

        std::uint8_t es[32];
        Status st = x25519_dh_checked(local_x_priv_, re, es);
        if (st != Status::Ok) return st;
        ss_.mix_key(const_byte_span{ es, 32 });
        secure_zero(es, sizeof es);

        std::uint8_t rs_dec[32];
        std::size_t  n_rs = 0;
        st = ss_.decrypt_and_hash(msg.subspan(32u, 48u), byte_span{ rs_dec, 32 }, &n_rs);
        if (st != Status::Ok) return st;
        if (n_rs != 32u || !ct_equal(rs_dec, remote_x_pub_, 32)) {
            return Status::StaticKeyMismatch;
        }

        std::uint8_t ss_dh[32];
        st = x25519_dh_checked(local_x_priv_, rs_dec, ss_dh);
        if (st != Status::Ok) return st;
        ss_.mix_key(const_byte_span{ ss_dh, 32 });
        secure_zero(ss_dh, sizeof ss_dh);

        return ss_.decrypt_and_hash(msg.subspan(80u, msg.size - 80u), payload_out, out_len);
    }

    Status write_msg2(const_byte_span payload, byte_span out,
                      std::size_t* out_len, DmSession& session_out) noexcept {
        if (out_len != nullptr) *out_len = 0;
        if (!initialized_ || initiator_ || !has_re_pub_) {
            return Status::InvalidHandshakeState;
        }
        if (out.data == nullptr || out.size < 32u + payload.size + 16u) {
            return Status::FrameTooLarge;
        }

        std::memcpy(out.data, e_pub_, 32);
        ss_.mix_hash(const_byte_span{ e_pub_, 32 });
        if (has_psk_) {
            ss_.mix_key(const_byte_span{ e_pub_, 32 });
        }

        std::uint8_t ee[32];
        Status st = x25519_dh_checked(e_priv_, re_pub_, ee);
        if (st != Status::Ok) return st;
        ss_.mix_key(const_byte_span{ ee, 32 });
        secure_zero(ee, sizeof ee);

        std::uint8_t se[32];
        st = x25519_dh_checked(e_priv_, remote_x_pub_, se);
        if (st != Status::Ok) return st;
        ss_.mix_key(const_byte_span{ se, 32 });
        secure_zero(se, sizeof se);

        if (has_psk_) {
            ss_.mix_key_and_hash(const_byte_span{ psk_, 32 });
        }

        std::size_t p_len = 0;
        st = ss_.encrypt_and_hash(payload, byte_span{ out.data + 32, out.size - 32 }, &p_len);
        if (st != Status::Ok) return st;

        split_into(session_out);
        clear();
        if (out_len != nullptr) *out_len = 32u + p_len;
        return Status::Ok;
    }

    Status read_msg2(const_byte_span msg, byte_span payload_out,
                     std::size_t* out_len, DmSession& session_out) noexcept {
        if (out_len != nullptr) *out_len = 0;
        if (!initialized_ || !initiator_ || msg.data == nullptr || msg.size < 32u + 16u) {
            return Status::InvalidHandshakeState;
        }

        std::uint8_t re[32];
        std::memcpy(re, msg.data, 32);
        if (is_low_order_x25519(re)) return Status::WeakX25519Key;
        std::memcpy(re_pub_, re, 32);
        has_re_pub_ = true;

        ss_.mix_hash(const_byte_span{ re, 32 });
        if (has_psk_) {
            ss_.mix_key(const_byte_span{ re, 32 });
        }

        std::uint8_t ee[32];
        Status st = x25519_dh_checked(e_priv_, re, ee);
        if (st != Status::Ok) return st;
        ss_.mix_key(const_byte_span{ ee, 32 });
        secure_zero(ee, sizeof ee);

        std::uint8_t se[32];
        st = x25519_dh_checked(local_x_priv_, re, se);
        if (st != Status::Ok) return st;
        ss_.mix_key(const_byte_span{ se, 32 });
        secure_zero(se, sizeof se);

        if (has_psk_) {
            ss_.mix_key_and_hash(const_byte_span{ psk_, 32 });
        }

        st = ss_.decrypt_and_hash(msg.subspan(32u, msg.size - 32u), payload_out, out_len);
        if (st != Status::Ok) return st;

        split_into(session_out);
        clear();
        return Status::Ok;
    }

private:
    void split_into(DmSession& s) const noexcept {
        s.clear();
        const std::uint8_t* ck_hs = ss_.ck();
        const std::uint8_t* h     = ss_.h();

        static constexpr std::uint8_t kRk[13]     = { 'k','e','s','t','r','e','l','-','v','1','-','r','k' };
        static constexpr std::uint8_t kI2r[14]    = { 'k','e','s','t','r','e','l','-','v','1','-','i','2','r' };
        static constexpr std::uint8_t kR2i[14]    = { 'k','e','s','t','r','e','l','-','v','1','-','r','2','i' };
        static constexpr std::uint8_t kAckI2r[18] = { 'k','e','s','t','r','e','l','-','v','1','-','a','c','k','-','i','2','r' };
        static constexpr std::uint8_t kAckR2i[18] = { 'k','e','s','t','r','e','l','-','v','1','-','a','c','k','-','r','2','i' };
        static constexpr std::uint8_t kSas[14]    = { 'k','e','s','t','r','e','l','-','v','1','-','s','a','s' };

        auto expand_with_h = [&](const std::uint8_t* lbl, std::size_t lbl_len, std::uint8_t out[32]) {
            const const_byte_span parts[2] = {
                const_byte_span{ lbl, lbl_len },
                const_byte_span{ h, 32 },
            };
            hkdf_expand_32(ck_hs, parts, 2, out);
        };

        std::uint8_t ck_i2r[32], ck_r2i[32], ack_i2r[32], ack_r2i[32], sas_full[32];
        expand_with_h(kRk,     sizeof kRk,     s.root_key_);
        expand_with_h(kI2r,    sizeof kI2r,    ck_i2r);
        expand_with_h(kR2i,    sizeof kR2i,    ck_r2i);
        expand_with_h(kAckI2r, sizeof kAckI2r, ack_i2r);
        expand_with_h(kAckR2i, sizeof kAckR2i, ack_r2i);
        expand_with_h(kSas,    sizeof kSas,    sas_full);

        std::memcpy(s.local_node_id_,  local_node_id_,  8);
        std::memcpy(s.remote_node_id_, remote_node_id_, 8);
        s.is_initiator_ = initiator_;
        std::memcpy(s.ck_send_,      initiator_ ? ck_i2r  : ck_r2i,  32);
        std::memcpy(s.ck_recv_,      initiator_ ? ck_r2i  : ck_i2r,  32);
        std::memcpy(s.ack_key_send_, initiator_ ? ack_i2r : ack_r2i, 32);
        std::memcpy(s.ack_key_recv_, initiator_ ? ack_r2i : ack_i2r, 32);
        s.sas_code_ = read_le32(sas_full) % 1000000u;
        std::memcpy(s.handshake_hash_, h, 32);
        std::memcpy(s.dh_priv_,        e_priv_, 32);
        std::memcpy(s.dh_pub_,         e_pub_,  32);
        std::memcpy(s.peer_dh_pub_,    has_re_pub_ ? re_pub_ : remote_x_pub_, 32);
        s.dh_gen_send_ = 0u;
        s.dh_gen_recv_ = 0u;
        s.send_step_   = 0u;
        s.recv_step_   = 0u;
        s.skipped_len_ = 0u;
        s.initialized_ = true;

        secure_zero(ck_i2r,   sizeof ck_i2r);
        secure_zero(ck_r2i,   sizeof ck_r2i);
        secure_zero(ack_i2r,  sizeof ack_i2r);
        secure_zero(ack_r2i,  sizeof ack_r2i);
        secure_zero(sas_full, sizeof sas_full);
    }

    bool                   initialized_       = false;
    std::uint8_t           local_node_id_[8]  = {};
    std::uint8_t           remote_node_id_[8] = {};
    std::uint8_t           local_x_priv_[32]  = {};
    std::uint8_t           local_x_pub_[32]   = {};
    std::uint8_t           remote_x_pub_[32]  = {};
    bool                   initiator_         = false;
    std::uint8_t           e_priv_[32]        = {};
    std::uint8_t           e_pub_[32]         = {};
    bool                   has_re_pub_        = false;
    std::uint8_t           re_pub_[32]        = {};
    bool                   has_psk_           = false;
    std::uint8_t           psk_[32]           = {};
    detail::SymmetricState ss_;
};

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_NOISE_IK_H
