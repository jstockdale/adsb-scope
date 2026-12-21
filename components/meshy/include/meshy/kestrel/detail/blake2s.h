// SPDX-License-Identifier: BSD-3-Clause
//
// meshy/kestrel/detail/blake2s.h
//
// Self-contained RFC 7693 BLAKE2s-256, RFC 2104 HMAC-BLAKE2s, RFC 5869
// HKDF-BLAKE2s, and Noise Rev. 34 HKDF(2/3) primitives. Header-only, zero
// heap allocation, constant-time, no third-party dependencies.

#ifndef MESHY_KESTREL_DETAIL_BLAKE2S_H
#define MESHY_KESTREL_DETAIL_BLAKE2S_H

#include "meshy/kestrel/detail/common.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace meshy::kestrel {

class Blake2s256 {
public:
    static constexpr std::size_t kDigestLen = 32;
    static constexpr std::size_t kBlockLen  = 64;

    Blake2s256() noexcept { init(); }

    ~Blake2s256() noexcept {
        secure_zero(h_, sizeof h_);
        secure_zero(buf_, sizeof buf_);
        t_[0] = 0;
        t_[1] = 0;
        buf_len_ = 0;
    }

    void init() noexcept {
        static constexpr std::uint32_t kIv[8] = {
            0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
            0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u,
        };
        for (std::size_t i = 0; i < 8; ++i) {
            h_[i] = kIv[i];
        }
        // RFC 7693 §2.5 parameter block: fanout=1, depth=1, digest_len=32, key_len=0.
        h_[0] ^= 0x01010000u ^ static_cast<std::uint32_t>(kDigestLen);
        t_[0] = 0;
        t_[1] = 0;
        buf_len_ = 0;
    }

    void update(const std::uint8_t* data, std::size_t len) noexcept {
        if (data == nullptr || len == 0) return;
        std::size_t off = 0;
        while (off < len) {
            if (buf_len_ == kBlockLen) {
                increment_counter(kBlockLen);
                compress(false);
                buf_len_ = 0;
            }
            const std::size_t avail = kBlockLen - buf_len_;
            const std::size_t take  = (len - off < avail) ? (len - off) : avail;
            std::memcpy(buf_ + buf_len_, data + off, take);
            buf_len_ += take;
            off += take;
        }
    }

    void update(const_byte_span span) noexcept {
        update(span.data, span.size);
    }

    void finalize(std::uint8_t out[kDigestLen]) noexcept {
        increment_counter(static_cast<std::uint32_t>(buf_len_));
        if (buf_len_ < kBlockLen) {
            std::memset(buf_ + buf_len_, 0, kBlockLen - buf_len_);
        }
        compress(true);
        for (std::size_t i = 0; i < 8; ++i) {
            write_le32(out + i * 4, h_[i]);
        }
        secure_zero(buf_, sizeof buf_);
        buf_len_ = 0;
    }

private:
    static constexpr std::uint32_t rotr32(std::uint32_t x, unsigned n) noexcept {
        return (x >> n) | (x << (32u - n));
    }

    static constexpr void mix_g(std::uint32_t& a, std::uint32_t& b,
                                std::uint32_t& c, std::uint32_t& d,
                                std::uint32_t x, std::uint32_t y) noexcept {
        a = a + b + x;
        d = rotr32(d ^ a, 16u);
        c = c + d;
        b = rotr32(b ^ c, 12u);
        a = a + b + y;
        d = rotr32(d ^ a, 8u);
        c = c + d;
        b = rotr32(b ^ c, 7u);
    }

    void increment_counter(std::uint32_t inc) noexcept {
        t_[0] += inc;
        if (t_[0] < inc) {
            ++t_[1];
        }
    }

    void compress(bool is_last) noexcept {
        static constexpr std::uint32_t kIv[8] = {
            0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
            0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u,
        };
        static constexpr std::uint8_t kSigma[10][16] = {
            { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
            { 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 },
            { 11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4 },
            { 7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8 },
            { 9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13 },
            { 2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9 },
            { 12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11 },
            { 13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10 },
            { 6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5 },
            { 10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0 },
        };

        std::uint32_t m[16];
        for (std::size_t i = 0; i < 16; ++i) {
            m[i] = read_le32(buf_ + i * 4);
        }

        std::uint32_t v[16];
        for (std::size_t i = 0; i < 8; ++i) {
            v[i]     = h_[i];
            v[i + 8] = kIv[i];
        }
        v[12] ^= t_[0];
        v[13] ^= t_[1];
        if (is_last) {
            v[14] = ~v[14];
        }

        for (std::size_t r = 0; r < 10; ++r) {
            const std::uint8_t* s = kSigma[r];
            mix_g(v[0], v[4], v[8],  v[12], m[s[0]],  m[s[1]]);
            mix_g(v[1], v[5], v[9],  v[13], m[s[2]],  m[s[3]]);
            mix_g(v[2], v[6], v[10], v[14], m[s[4]],  m[s[5]]);
            mix_g(v[3], v[7], v[11], v[15], m[s[6]],  m[s[7]]);
            mix_g(v[0], v[5], v[10], v[15], m[s[8]],  m[s[9]]);
            mix_g(v[1], v[6], v[11], v[12], m[s[10]], m[s[11]]);
            mix_g(v[2], v[7], v[8],  v[13], m[s[12]], m[s[13]]);
            mix_g(v[3], v[4], v[9],  v[14], m[s[14]], m[s[15]]);
        }

        for (std::size_t i = 0; i < 8; ++i) {
            h_[i] ^= v[i] ^ v[i + 8];
        }
        secure_zero(m, sizeof m);
        secure_zero(v, sizeof v);
    }

    std::uint32_t h_[8] = {};
    std::uint32_t t_[2] = {};
    std::uint8_t  buf_[kBlockLen] = {};
    std::size_t   buf_len_ = 0;
};

inline void blake2s_256(const std::uint8_t* data, std::size_t len,
                        std::uint8_t out[32]) noexcept {
    Blake2s256 h;
    h.update(data, len);
    h.finalize(out);
}

inline void blake2s_256_parts(const const_byte_span* parts, std::size_t count,
                              std::uint8_t out[32]) noexcept {
    Blake2s256 h;
    for (std::size_t i = 0; i < count; ++i) {
        h.update(parts[i]);
    }
    h.finalize(out);
}

inline void hmac_blake2s_parts(const std::uint8_t* key, std::size_t key_len,
                               const const_byte_span* parts, std::size_t count,
                               std::uint8_t out[32]) noexcept {
    std::uint8_t key_block[Blake2s256::kBlockLen] = {};
    if (key != nullptr && key_len > 0) {
        if (key_len > Blake2s256::kBlockLen) {
            blake2s_256(key, key_len, key_block);
        } else {
            std::memcpy(key_block, key, key_len);
        }
    }

    std::uint8_t ipad[Blake2s256::kBlockLen];
    std::uint8_t opad[Blake2s256::kBlockLen];
    for (std::size_t i = 0; i < Blake2s256::kBlockLen; ++i) {
        ipad[i] = static_cast<std::uint8_t>(key_block[i] ^ 0x36u);
        opad[i] = static_cast<std::uint8_t>(key_block[i] ^ 0x5Cu);
    }

    std::uint8_t inner[32];
    {
        Blake2s256 hi;
        hi.update(ipad, sizeof ipad);
        for (std::size_t i = 0; i < count; ++i) {
            hi.update(parts[i]);
        }
        hi.finalize(inner);
    }
    {
        Blake2s256 ho;
        ho.update(opad, sizeof opad);
        ho.update(inner, sizeof inner);
        ho.finalize(out);
    }

    secure_zero(key_block, sizeof key_block);
    secure_zero(ipad, sizeof ipad);
    secure_zero(opad, sizeof opad);
    secure_zero(inner, sizeof inner);
}

inline void hkdf_extract(const std::uint8_t* salt, std::size_t salt_len,
                         const std::uint8_t* ikm, std::size_t ikm_len,
                         std::uint8_t prk[32]) noexcept {
    const const_byte_span parts[1] = { const_byte_span{ ikm, ikm_len } };
    hmac_blake2s_parts(salt, salt_len, parts, 1, prk);
}

inline void hkdf_expand_32(const std::uint8_t prk[32],
                           const const_byte_span* info_parts, std::size_t count,
                           std::uint8_t out[32]) noexcept {
    const std::uint8_t one = 0x01u;
    const_byte_span all[8];
    const std::size_t clamped = (count < 7) ? count : 7;
    for (std::size_t i = 0; i < clamped; ++i) {
        all[i] = info_parts[i];
    }
    all[clamped] = const_byte_span{ &one, 1 };
    hmac_blake2s_parts(prk, 32, all, clamped + 1, out);
}

inline void hkdf_expand_4(const std::uint8_t prk[32],
                          const const_byte_span* info_parts, std::size_t count,
                          std::uint8_t out[4]) noexcept {
    std::uint8_t full[32];
    hkdf_expand_32(prk, info_parts, count, full);
    std::memcpy(out, full, 4);
    secure_zero(full, sizeof full);
}

inline void noise_hkdf_2(const std::uint8_t ck[32],
                         const std::uint8_t* ikm, std::size_t ikm_len,
                         std::uint8_t o1[32], std::uint8_t o2[32]) noexcept {
    std::uint8_t temp_key[32];
    hkdf_extract(ck, 32, ikm, ikm_len, temp_key);

    const std::uint8_t c1 = 0x01u;
    const const_byte_span p1[1] = { const_byte_span{ &c1, 1 } };
    hmac_blake2s_parts(temp_key, 32, p1, 1, o1);

    const std::uint8_t c2 = 0x02u;
    const const_byte_span p2[2] = { const_byte_span{ o1, 32 }, const_byte_span{ &c2, 1 } };
    hmac_blake2s_parts(temp_key, 32, p2, 2, o2);

    secure_zero(temp_key, sizeof temp_key);
}

inline void noise_hkdf_3(const std::uint8_t ck[32],
                         const std::uint8_t* ikm, std::size_t ikm_len,
                         std::uint8_t o1[32], std::uint8_t o2[32], std::uint8_t o3[32]) noexcept {
    std::uint8_t temp_key[32];
    hkdf_extract(ck, 32, ikm, ikm_len, temp_key);

    const std::uint8_t c1 = 0x01u;
    const const_byte_span p1[1] = { const_byte_span{ &c1, 1 } };
    hmac_blake2s_parts(temp_key, 32, p1, 1, o1);

    const std::uint8_t c2 = 0x02u;
    const const_byte_span p2[2] = { const_byte_span{ o1, 32 }, const_byte_span{ &c2, 1 } };
    hmac_blake2s_parts(temp_key, 32, p2, 2, o2);

    const std::uint8_t c3 = 0x03u;
    const const_byte_span p3[2] = { const_byte_span{ o2, 32 }, const_byte_span{ &c3, 1 } };
    hmac_blake2s_parts(temp_key, 32, p3, 2, o3);

    secure_zero(temp_key, sizeof temp_key);
}

}  // namespace meshy::kestrel

#endif  // MESHY_KESTREL_DETAIL_BLAKE2S_H
