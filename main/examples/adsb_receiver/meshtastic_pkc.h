/*
 * meshtastic_pkc - the encryption Meshtastic uses for direct messages
 * ("PKC", firmware 2.5 and later).
 *
 * Written from the description of the protocol and from the public
 * standards it is built on. There is no Meshtastic source code in here:
 *
 *   X25519        RFC 7748
 *   SHA-256       FIPS 180-4 (provided by the platform, see the port below)
 *   AES-256-CCM   RFC 3610 / NIST SP 800-38C, on an AES block function
 *                 provided by the platform
 *
 * What goes on the air for a direct message:
 *
 *   header (16 bytes, in the clear; the channel-hash byte is 0)
 *   ciphertext (as long as the plaintext, a Data protobuf)
 *   tag (8 bytes)
 *   extra nonce (4 bytes, random, chosen by the sender)
 *
 *   key   = SHA-256( X25519(my private key, the other node's public key) )
 *   nonce = packet id (4 bytes, little-endian) | extra nonce (4 bytes as
 *           sent) | sender's node number (4 bytes, little-endian) | 0x00
 *           - 13 bytes, so the CCM length field is 2 bytes
 *   no associated data
 *
 * Pure C, no allocation, no platform headers: the same file is built into
 * the firmware and into harness/meshy/test_pkc.
 */
#ifndef MESHTASTIC_PKC_H
#define MESHTASTIC_PKC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MPKC_TAG_LEN   8
#define MPKC_OVERHEAD  12   /* tag + extra nonce */
#define MPKC_NONCE_LEN 13

/* ---- provided by the platform ------------------------------------------
 * Firmware: meshtastic_pkc_port_mbedtls.c (hardware AES and SHA).
 * PC tests: harness/meshy/pkc_port_host.c. */

/* out = SHA-256(data). */
void mpkc_port_sha256(const uint8_t *data, size_t len, uint8_t out[32]);

/* out = AES-encrypt one 16-byte block. key_bits is 128 or 256 (direct
 * messages use 256; 128 is only there for the published CCM test cases).
 * Returns 0 on success. in and out may be the same buffer. */
int mpkc_port_aes_encrypt(const uint8_t *key, int key_bits,
                          const uint8_t in[16], uint8_t out[16]);

/* ---- X25519 -------------------------------------------------------------
 * out = X25519(scalar, point), RFC 7748 section 5. The scalar is clamped
 * here, the top bit of the point is ignored. Runs in constant time. */
void mpkc_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);

/* The public key that belongs to a private key. */
void mpkc_public_key(uint8_t pub[32], const uint8_t priv[32]);

/* ---- AES-CCM with a 13-byte nonce ----------------------------------------
 * tag_len is 4, 6, 8 ... 16; aad may be NULL with aad_len 0 (at most 65279
 * bytes otherwise); len is at most 65535. out receives len bytes and may be
 * the same buffer as in. Return 0 on success.
 * mpkc_ccm_open returns -1 and clears out when the tag does not match. */
int mpkc_ccm_seal(const uint8_t *key, int key_bits, const uint8_t nonce[MPKC_NONCE_LEN],
                  const uint8_t *aad, size_t aad_len,
                  const uint8_t *in, size_t len,
                  uint8_t *out, uint8_t *tag, size_t tag_len);
int mpkc_ccm_open(const uint8_t *key, int key_bits, const uint8_t nonce[MPKC_NONCE_LEN],
                  const uint8_t *aad, size_t aad_len,
                  const uint8_t *in, size_t len,
                  const uint8_t *tag, size_t tag_len, uint8_t *out);

/* ---- Meshtastic direct messages ------------------------------------------ */

/* key = SHA-256(X25519(my_private, their_public)). Returns 0, or -1 when
 * the shared secret is all zero (a public key that must not be used). */
int mpkc_derive_key(const uint8_t my_private[32], const uint8_t their_public[32],
                    uint8_t key[32]);

void mpkc_nonce(uint8_t nonce[MPKC_NONCE_LEN], uint32_t from_node, uint32_t packet_id,
                const uint8_t extra[4]);

/* plain (len bytes) -> out (len + MPKC_OVERHEAD bytes: ciphertext, tag,
 * extra nonce). extra must be 4 fresh random bytes for every packet.
 * Returns the number of bytes written, or 0 on error. out must not overlap
 * plain. */
size_t mpkc_seal(const uint8_t key[32], uint32_t from_node, uint32_t packet_id,
                 const uint8_t extra[4],
                 const uint8_t *plain, size_t len, uint8_t *out);

/* in (in_len bytes as received after the header) -> out (in_len -
 * MPKC_OVERHEAD bytes). Returns the plaintext length, or -1 when the packet
 * is too short or does not authenticate (wrong key, wrong sender, damaged).
 * out must not overlap in. */
int mpkc_open(const uint8_t key[32], uint32_t from_node, uint32_t packet_id,
              const uint8_t *in, size_t in_len, uint8_t *out);

/* Known-answer check of everything above, platform port included. Returns 0
 * when all is well, otherwise the number of the step that failed
 * (1 SHA-256, 2 AES, 3 X25519, 4 CCM, 5 direct-message format). */
int mpkc_selftest(void);

#ifdef __cplusplus
}
#endif
#endif
