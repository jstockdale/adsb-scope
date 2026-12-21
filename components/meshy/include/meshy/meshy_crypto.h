// SPDX-License-Identifier: BSD-3-Clause
//
// meshy_crypto.h — channel-PSK AES-CTR.
//
// Construction of the 16-byte counter block:
//   bytes [0..3]  = packet_id (LE u32)   [u64 LE write into [0..7] with high half == 0]
//   bytes [4..7]  = 0                    (overwritten by extra_nonce in PKI mode)
//   bytes [8..11] = from_node (LE u32)
//   bytes [12..15]= 0                    (counter, big-endian; starts at 0)
//
// CTR counter increment increments ONLY the last 4 bytes (big-endian), per
// [FIX-3]. The earlier mbedtls_aes_crypt_ctr-based path (which increments
// the full 16-byte block) happens to produce identical keystream for any
// payload that fits in <= 2^32 blocks — i.e. every Meshtastic packet ever —
// but the discipline matters for forward compatibility with larger
// payloads, and the spec locks the 4-byte form.

#ifndef MESHY_CRYPTO_H
#define MESHY_CRYPTO_H

#include "meshy_packet.h"   // for meshWriteU32LE
#include <cstdint>
#include <cstddef>
#include <cstring>

// Which crypto library this side uses. mbedtls is the default and the only
// choice on ESP-IDF. Define MESH_CRYPTO_USE_OPENSSL=1 (before the first
// include of meshy, or on the compiler command line) to use OpenSSL 3
// instead: the same bytes on the air, from a different library. Defining it
// turns the mbedtls path off; asking for both is an error.
#ifndef MESH_CRYPTO_USE_OPENSSL
#define MESH_CRYPTO_USE_OPENSSL 0
#endif

#ifndef MESH_CRYPTO_USE_MBEDTLS
  #if MESH_CRYPTO_USE_OPENSSL
    #define MESH_CRYPTO_USE_MBEDTLS 0
  #else
    #define MESH_CRYPTO_USE_MBEDTLS 1
  #endif
#endif

#if MESH_CRYPTO_USE_MBEDTLS && MESH_CRYPTO_USE_OPENSSL
#error "meshy: MESH_CRYPTO_USE_MBEDTLS and MESH_CRYPTO_USE_OPENSSL are both set. Choose one crypto library."
#endif

#if MESH_CRYPTO_USE_MBEDTLS
  #include <mbedtls/aes.h>
  #include <mbedtls/platform_util.h>   // mbedtls_platform_zeroize
#elif MESH_CRYPTO_USE_OPENSSL
  #include <openssl/crypto.h>          // OPENSSL_cleanse
  #include <openssl/evp.h>
#else
  // Software-fallback hook (declaration only). The user provides the
  // implementation; the library calls it once per 16-byte block.
  extern "C" void mesh_aes_block_encrypt(const uint8_t* key, int key_bits,
                                         const uint8_t in[16], uint8_t out[16]);
#endif

struct MeshCryptoKey {
    uint8_t bytes[32];
    int8_t  length;   // 0 = no encryption; 16 = AES-128; 32 = AES-256
};

// Build the 16-byte counter block (a.k.a. nonce). Counter bytes [12..15]
// are zeroed — the CTR loop owns those.
static inline void meshBuildNonce(uint8_t nonce[16],
                                  uint32_t fromNode, uint32_t packetId) {
    if (nonce == nullptr) return;
    std::memset(nonce, 0, 16);
    // packetId-as-u64 LE into [0..7]: bytes 0..3 hold packetId, 4..7 are 0.
    meshWriteU32LE(nonce + 0, packetId);
    meshWriteU32LE(nonce + 8, fromNode);
    // bytes [4..7] and [12..15] already zeroed by memset above.
}

namespace meshy_detail {

// Wipe key material from a buffer in a way the optimizer may not remove.
// Used on stack copies of shared secrets, derived keys, clamped scalars and
// keystream before they go out of scope. [AUD-11]
static inline void secureZero(void* p, size_t n) {
    if (p == nullptr || n == 0) return;
#if MESH_CRYPTO_USE_MBEDTLS
    mbedtls_platform_zeroize(p, n);
#elif MESH_CRYPTO_USE_OPENSSL
    OPENSSL_cleanse(p, n);
#else
    volatile unsigned char* v = static_cast<volatile unsigned char*>(p);
    while (n--) *v++ = 0;
#endif
}

// Wipes a buffer when it goes out of scope, whichever return path is taken.
// For stack buffers that hold plaintext or key material. [SEC-10]
struct WipeOnExit {
    void*  p;
    size_t n;
    WipeOnExit(void* ptr, size_t len) : p(ptr), n(len) {}
    ~WipeOnExit() { secureZero(p, n); }
    WipeOnExit(const WipeOnExit&) = delete;
    WipeOnExit& operator=(const WipeOnExit&) = delete;
};

// Increment the big-endian 32-bit counter at counter_block[12..15] by 1,
// leaving bytes [0..11] untouched. [FIX-3]
static inline void incrementCtr4(uint8_t counter_block[16]) {
    for (int i = 15; i >= 12; --i) {
        counter_block[i] = (uint8_t)(counter_block[i] + 1);
        if (counter_block[i] != 0) break;
    }
}

#if MESH_CRYPTO_USE_OPENSSL
// One AES key schedule, used a block at a time: ECB with no padding, which
// is what the CTR loop below and aesBlockEncrypt need. The context and the
// key schedule in it are freed, and wiped by OpenSSL, when this goes out of
// scope.
struct OsslAesEcb {
    EVP_CIPHER_CTX* ctx = nullptr;

    OsslAesEcb() = default;
    ~OsslAesEcb() { EVP_CIPHER_CTX_free(ctx); }     // accepts null
    OsslAesEcb(const OsslAesEcb&) = delete;
    OsslAesEcb& operator=(const OsslAesEcb&) = delete;

    bool setKey(const uint8_t* key, int key_bits) {
        const EVP_CIPHER* cipher = (key_bits == 256) ? EVP_aes_256_ecb()
                                 : (key_bits == 128) ? EVP_aes_128_ecb()
                                 :                     nullptr;
        if (cipher == nullptr || key == nullptr || ctx != nullptr) return false;
        ctx = EVP_CIPHER_CTX_new();
        return ctx != nullptr
            && EVP_EncryptInit_ex(ctx, cipher, nullptr, key, nullptr) == 1
            && EVP_CIPHER_CTX_set_padding(ctx, 0) == 1;
    }

    // `in` and `out` may be the same buffer. On failure `out` is untouched.
    bool encryptBlock(const uint8_t in[16], uint8_t out[16]) {
        if (ctx == nullptr) return false;
        uint8_t block[32];      // a block of slack for the EVP interface
        int n = 0;
        bool ok = EVP_EncryptUpdate(ctx, block, &n, in, 16) == 1 && n == 16;
        if (ok) std::memcpy(out, block, 16);
        OPENSSL_cleanse(block, sizeof(block));
        return ok;
    }
};
#endif

// Run AES-ECB on a single 16-byte block with the given key.
static inline bool aesBlockEncrypt(const uint8_t* key, int key_bits,
                                   const uint8_t in[16], uint8_t out[16]) {
#if MESH_CRYPTO_USE_OPENSSL
    OsslAesEcb aes;
    return aes.setKey(key, key_bits) && aes.encryptBlock(in, out);
#elif MESH_CRYPTO_USE_MBEDTLS
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    int rc = mbedtls_aes_setkey_enc(&ctx, key, (unsigned int)key_bits);
    if (rc != 0) {
        mbedtls_aes_free(&ctx);
        return false;
    }
    rc = mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, in, out);
    mbedtls_aes_free(&ctx);
    return rc == 0;
#else
    mesh_aes_block_encrypt(key, key_bits, in, out);
    return true;
#endif
}

} // namespace meshy_detail

// True for the three key lengths the wire format defines: 0 (no encryption),
// 16 (AES-128) and 32 (AES-256).
static inline bool meshKeyLengthValid(int8_t length) {
    return length == 0 || length == 16 || length == 32;
}

// In-place AES-CTR with a caller-supplied counter block. The counter block
// is mutated by the function (after the call its low 4 bytes reflect the
// next-to-be-encrypted block index). key->length 0 is a no-op returning
// true. len == 0 is a no-op returning true.
//
// [AUD-10]: key->length must be 0, 16 or 32. Any other value returns false
// and leaves `data` untouched. Earlier releases ran AES-128 over whatever
// sat in key->bytes[0..15] for a bad positive length, and treated a
// negative length as "no encryption".
static inline bool meshCryptCtr(const MeshCryptoKey* key, uint8_t nonce[16],
                                uint8_t* data, size_t len) {
    if (key == nullptr || nonce == nullptr) return false;
    if (!meshKeyLengthValid(key->length)) return false;
    if (key->length == 0) return true;
    if (len == 0) return true;
    if (data == nullptr) return false;

    int key_bits = (key->length == 32) ? 256 : 128;

    // Set up an mbedtls AES context once for the whole loop — significantly
    // faster than re-keying per block.
#if MESH_CRYPTO_USE_MBEDTLS
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    if (mbedtls_aes_setkey_enc(&ctx, key->bytes, (unsigned int)key_bits) != 0) {
        mbedtls_aes_free(&ctx);
        return false;
    }
#elif MESH_CRYPTO_USE_OPENSSL
    meshy_detail::OsslAesEcb aes;
    if (!aes.setKey(key->bytes, key_bits)) return false;
#endif

    uint8_t keystream[16];
    size_t pos = 0;
    bool ok = true;
    while (pos < len) {
#if MESH_CRYPTO_USE_MBEDTLS
        if (mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, nonce, keystream) != 0) {
            ok = false;
            break;
        }
#elif MESH_CRYPTO_USE_OPENSSL
        if (!aes.encryptBlock(nonce, keystream)) {
            ok = false;
            break;
        }
#else
        mesh_aes_block_encrypt(key->bytes, key_bits, nonce, keystream);
#endif
        size_t chunk = (len - pos < 16) ? (len - pos) : 16;
        for (size_t i = 0; i < chunk; ++i) {
            data[pos + i] ^= keystream[i];
        }
        pos += chunk;
        meshy_detail::incrementCtr4(nonce);
    }

    // Keystream is as sensitive as the plaintext it covers. [AUD-11]
    meshy_detail::secureZero(keystream, sizeof(keystream));
#if MESH_CRYPTO_USE_MBEDTLS
    mbedtls_aes_free(&ctx);
#endif
    return ok;
}

// Convenience: build the nonce and encrypt/decrypt in one call.
// Encrypt and decrypt are the same operation for CTR.
static inline bool meshDecrypt(const MeshCryptoKey* key,
                               uint32_t fromNode, uint32_t packetId,
                               uint8_t* data, size_t len) {
    uint8_t nonce[16];
    meshBuildNonce(nonce, fromNode, packetId);
    return meshCryptCtr(key, nonce, data, len);
}

static inline bool meshEncrypt(const MeshCryptoKey* key,
                               uint32_t fromNode, uint32_t packetId,
                               uint8_t* data, size_t len) {
    return meshDecrypt(key, fromNode, packetId, data, len);
}

#endif // MESHY_CRYPTO_H
