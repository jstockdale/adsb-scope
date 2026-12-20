/*
 * meshtastic_pkc - the encryption Meshtastic uses for direct messages.
 * See meshtastic_pkc.h for the format and the sources it was written from.
 * No Meshtastic source code is used here.
 */
#include "meshtastic_pkc.h"

#include <string.h>

/* Clears a buffer in a way the compiler may not drop. */
static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}

/* ======================================================================== */
/* X25519 (RFC 7748)                                                         */
/*                                                                           */
/* A field element is a number modulo 2^255 - 19, held as 16 limbs of 16     */
/* bits in 64-bit integers (the arrangement TweetNaCl, which is in the       */
/* public domain, made familiar): limbs may run over 16 bits between         */
/* operations and are brought back by fe_carry. Nothing below branches on,   */
/* or indexes by, secret data.                                               */
/* ======================================================================== */

typedef int64_t fe[16];

static void fe_copy(fe o, const fe a)
{
    for (int i = 0; i < 16; i++) o[i] = a[i];
}

/* Brings every limb back into 0..65535. What runs off the top limb is worth
 * 2^256 = 38 (mod 2^255 - 19) and is added back at the bottom. */
static void fe_carry(fe o)
{
    for (int i = 0; i < 16; i++) {
        o[i] += (int64_t)1 << 16;
        int64_t c = o[i] >> 16;                   /* limbs can be negative here: this relies on
                                                     >> of a negative number rounding down, as
                                                     gcc and clang do (checked by the self-test) */
        if (i < 15) o[i + 1] += c - 1;
        else        o[0]     += 38 * (c - 1);
        o[i] -= c * 65536;
    }
}

/* Swaps p and q when b is 1, leaves them when b is 0, without a branch. */
static void fe_cswap(fe p, fe q, int b)
{
    int64_t mask = -(int64_t)b;
    for (int i = 0; i < 16; i++) {
        int64_t t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void fe_frombytes(fe o, const uint8_t n[32])
{
    for (int i = 0; i < 16; i++) o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;                              /* RFC 7748: the top bit is ignored */
}

/* The one canonical value below 2^255 - 19, as 32 little-endian bytes. */
static void fe_tobytes(uint8_t o[32], const fe n)
{
    fe t, m;
    fe_copy(t, n);
    fe_carry(t);
    fe_carry(t);
    fe_carry(t);
    for (int pass = 0; pass < 2; pass++) {
        /* m = t - (2^255 - 19); keep it when that did not go negative */
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int negative = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        fe_cswap(t, m, 1 - negative);
    }
    for (int i = 0; i < 16; i++) {
        o[2 * i]     = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void fe_add(fe o, const fe a, const fe b)
{
    for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void fe_sub(fe o, const fe a, const fe b)
{
    for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static void fe_mul(fe o, const fe a, const fe b)
{
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];   /* 2^256 = 38 */
    for (int i = 0; i < 16; i++) o[i] = t[i];
    fe_carry(o);
    fe_carry(o);
}

/* o = 1/a = a^(p-2), p - 2 = 2^255 - 21: all ones except bits 2 and 4. */
static void fe_invert(fe o, const fe a)
{
    fe c;
    fe_copy(c, a);
    for (int bit = 253; bit >= 0; bit--) {
        fe_mul(c, c, c);
        if (bit != 2 && bit != 4) fe_mul(c, c, a);
    }
    fe_copy(o, c);
}

void mpkc_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
{
    static const fe a24 = { 0xdb41, 1 };          /* 121665 */
    uint8_t k[32];
    fe x1, x2, z2, x3, z3, e, f;

    memcpy(k, scalar, 32);
    k[0]  &= 248;                                 /* clamp, RFC 7748 section 5 */
    k[31] &= 127;
    k[31] |= 64;

    fe_frombytes(x1, point);
    for (int i = 0; i < 16; i++) { x2[i] = 0; z2[i] = 0; z3[i] = 0; x3[i] = x1[i]; }
    x2[0] = 1;
    z3[0] = 1;

    /* Montgomery ladder: (x2:z2) and (x3:z3) are two multiples of the point
     * that always differ by the point itself. */
    for (int bit = 254; bit >= 0; bit--) {
        int b = (k[bit >> 3] >> (bit & 7)) & 1;
        fe_cswap(x2, x3, b);
        fe_cswap(z2, z3, b);
        fe_add(e, x2, z2);        /* A            */
        fe_sub(x2, x2, z2);       /* B            */
        fe_add(z2, x3, z3);       /* C            */
        fe_sub(x3, x3, z3);       /* D            */
        fe_mul(z3, e, e);         /* AA           */
        fe_mul(f, x2, x2);        /* BB           */
        fe_mul(x2, z2, x2);       /* CB           */
        fe_mul(z2, x3, e);        /* DA           */
        fe_add(e, x2, z2);        /* DA + CB      */
        fe_sub(x2, x2, z2);       /* CB - DA      */
        fe_mul(x3, x2, x2);       /* (DA - CB)^2  */
        fe_sub(z2, z3, f);        /* E = AA - BB  */
        fe_mul(x2, z2, a24);      /* a24 * E      */
        fe_add(x2, x2, z3);       /* AA + a24 * E */
        fe_mul(z2, z2, x2);       /* z2 = E * (AA + a24 * E) */
        fe_mul(x2, z3, f);        /* x2 = AA * BB */
        fe_mul(z3, x3, x1);       /* z3 = x1 * (DA - CB)^2   */
        fe_mul(x3, e, e);         /* x3 = (DA + CB)^2        */
        fe_cswap(x2, x3, b);
        fe_cswap(z2, z3, b);
    }

    fe_invert(z2, z2);
    fe_mul(x2, x2, z2);
    fe_tobytes(out, x2);

    wipe(k, sizeof k);
    wipe(x2, sizeof x2); wipe(z2, sizeof z2); wipe(x3, sizeof x3); wipe(z3, sizeof z3);
    wipe(e, sizeof e);   wipe(f, sizeof f);
}

void mpkc_public_key(uint8_t pub[32], const uint8_t priv[32])
{
    uint8_t base[32] = { 9 };
    mpkc_x25519(pub, priv, base);
}

/* ======================================================================== */
/* AES-CCM (RFC 3610) with a 13-byte nonce, so a 2-byte length field         */
/* ======================================================================== */

#define CCM_L 2

static void xor_block(uint8_t *d, const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n; i++) d[i] ^= s[i];
}

/* The CBC-MAC over B0, the associated data and the message (RFC 3610 2.2). */
static int ccm_mac(const uint8_t *key, int key_bits, const uint8_t *nonce,
                   const uint8_t *aad, size_t aad_len,
                   const uint8_t *msg, size_t len, size_t tag_len, uint8_t x[16])
{
    x[0] = (uint8_t)((aad_len ? 0x40 : 0) | (((tag_len - 2) / 2) << 3) | (CCM_L - 1));
    memcpy(x + 1, nonce, MPKC_NONCE_LEN);
    x[14] = (uint8_t)(len >> 8);
    x[15] = (uint8_t)len;
    if (mpkc_port_aes_encrypt(key, key_bits, x, x)) return -1;

    if (aad_len) {
        /* two length bytes, then the data, then zeros up to a block */
        uint8_t first[2] = { (uint8_t)(aad_len >> 8), (uint8_t)aad_len };
        size_t fill = 2;
        xor_block(x, first, 2);
        for (size_t i = 0; i < aad_len; i++) {
            x[fill++] ^= aad[i];
            if (fill == 16) {
                if (mpkc_port_aes_encrypt(key, key_bits, x, x)) return -1;
                fill = 0;
            }
        }
        if (fill && mpkc_port_aes_encrypt(key, key_bits, x, x)) return -1;
    }

    while (len) {
        size_t n = len < 16 ? len : 16;
        xor_block(x, msg, n);
        if (mpkc_port_aes_encrypt(key, key_bits, x, x)) return -1;
        msg += n;
        len -= n;
    }
    return 0;
}

/* Key stream block i (RFC 3610 2.3): block 0 covers the tag, 1.. the message. */
static int ccm_stream(const uint8_t *key, int key_bits, const uint8_t *nonce,
                      unsigned counter, uint8_t s[16])
{
    s[0] = CCM_L - 1;
    memcpy(s + 1, nonce, MPKC_NONCE_LEN);
    s[14] = (uint8_t)(counter >> 8);
    s[15] = (uint8_t)counter;
    return mpkc_port_aes_encrypt(key, key_bits, s, s);
}

static int ccm_crypt(const uint8_t *key, int key_bits, const uint8_t *nonce,
                     const uint8_t *in, size_t len, uint8_t *out)
{
    uint8_t s[16];
    unsigned counter = 1;
    while (len) {
        size_t n = len < 16 ? len : 16;
        if (ccm_stream(key, key_bits, nonce, counter++, s)) return -1;
        for (size_t i = 0; i < n; i++) out[i] = in[i] ^ s[i];
        in += n;
        out += n;
        len -= n;
    }
    wipe(s, sizeof s);
    return 0;
}

static int ccm_args_ok(int key_bits, size_t aad_len, size_t len, size_t tag_len)
{
    if (key_bits != 128 && key_bits != 256) return 0;
    if (tag_len < 4 || tag_len > 16 || (tag_len & 1)) return 0;
    if (len > 0xffff) return 0;
    if (aad_len >= 0xff00) return 0;              /* longer needs another length form */
    return 1;
}

int mpkc_ccm_seal(const uint8_t *key, int key_bits, const uint8_t nonce[MPKC_NONCE_LEN],
                  const uint8_t *aad, size_t aad_len,
                  const uint8_t *in, size_t len,
                  uint8_t *out, uint8_t *tag, size_t tag_len)
{
    uint8_t mac[16], s0[16];
    if (!ccm_args_ok(key_bits, aad_len, len, tag_len)) return -1;
    if (ccm_mac(key, key_bits, nonce, aad, aad_len, in, len, tag_len, mac)) return -1;
    if (ccm_stream(key, key_bits, nonce, 0, s0)) return -1;
    if (ccm_crypt(key, key_bits, nonce, in, len, out)) return -1;
    for (size_t i = 0; i < tag_len; i++) tag[i] = mac[i] ^ s0[i];
    wipe(mac, sizeof mac);
    wipe(s0, sizeof s0);
    return 0;
}

int mpkc_ccm_open(const uint8_t *key, int key_bits, const uint8_t nonce[MPKC_NONCE_LEN],
                  const uint8_t *aad, size_t aad_len,
                  const uint8_t *in, size_t len,
                  const uint8_t *tag, size_t tag_len, uint8_t *out)
{
    uint8_t mac[16], s0[16];
    uint8_t diff = 0;
    if (!ccm_args_ok(key_bits, aad_len, len, tag_len)) return -1;
    if (ccm_crypt(key, key_bits, nonce, in, len, out)) return -1;
    if (ccm_mac(key, key_bits, nonce, aad, aad_len, out, len, tag_len, mac) ||
        ccm_stream(key, key_bits, nonce, 0, s0)) {
        wipe(out, len);
        return -1;
    }
    for (size_t i = 0; i < tag_len; i++) diff |= (uint8_t)(tag[i] ^ mac[i] ^ s0[i]);
    wipe(mac, sizeof mac);
    wipe(s0, sizeof s0);
    if (diff) {
        wipe(out, len);                            /* never hand out unauthenticated text */
        return -1;
    }
    return 0;
}

/* ======================================================================== */
/* Meshtastic direct messages                                                */
/* ======================================================================== */

int mpkc_derive_key(const uint8_t my_private[32], const uint8_t their_public[32],
                    uint8_t key[32])
{
    uint8_t shared[32];
    uint8_t any = 0;
    mpkc_x25519(shared, my_private, their_public);
    for (int i = 0; i < 32; i++) any |= shared[i];
    if (!any) {
        memset(key, 0, 32);
        return -1;
    }
    mpkc_port_sha256(shared, 32, key);
    wipe(shared, sizeof shared);
    return 0;
}

void mpkc_nonce(uint8_t nonce[MPKC_NONCE_LEN], uint32_t from_node, uint32_t packet_id,
                const uint8_t extra[4])
{
    nonce[0] = (uint8_t)packet_id;
    nonce[1] = (uint8_t)(packet_id >> 8);
    nonce[2] = (uint8_t)(packet_id >> 16);
    nonce[3] = (uint8_t)(packet_id >> 24);
    memcpy(nonce + 4, extra, 4);
    nonce[8]  = (uint8_t)from_node;
    nonce[9]  = (uint8_t)(from_node >> 8);
    nonce[10] = (uint8_t)(from_node >> 16);
    nonce[11] = (uint8_t)(from_node >> 24);
    nonce[12] = 0;
}

size_t mpkc_seal(const uint8_t key[32], uint32_t from_node, uint32_t packet_id,
                 const uint8_t extra[4],
                 const uint8_t *plain, size_t len, uint8_t *out)
{
    uint8_t nonce[MPKC_NONCE_LEN];
    if (len == 0 || len > 0xffff) return 0;
    mpkc_nonce(nonce, from_node, packet_id, extra);
    if (mpkc_ccm_seal(key, 256, nonce, NULL, 0, plain, len, out, out + len, MPKC_TAG_LEN))
        return 0;
    memcpy(out + len + MPKC_TAG_LEN, extra, 4);
    return len + MPKC_OVERHEAD;
}

int mpkc_open(const uint8_t key[32], uint32_t from_node, uint32_t packet_id,
              const uint8_t *in, size_t in_len, uint8_t *out)
{
    uint8_t nonce[MPKC_NONCE_LEN];
    if (in_len <= MPKC_OVERHEAD || in_len > 0xffff) return -1;
    size_t len = in_len - MPKC_OVERHEAD;
    mpkc_nonce(nonce, from_node, packet_id, in + len + MPKC_TAG_LEN);
    if (mpkc_ccm_open(key, 256, nonce, NULL, 0, in, len, in + len, MPKC_TAG_LEN, out))
        return -1;
    return (int)len;
}

/* ======================================================================== */
/* Self-test: published answers, and one direct message made with another   */
/* implementation (harness/meshy/gen_pkc_vectors.py).                        */
/* ======================================================================== */

int mpkc_selftest(void)
{
    /* FIPS 180-4, "abc" */
    static const uint8_t sha_abc[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad };
    /* FIPS 197 appendix C.3 and C.1: key 00 01 02 ..., block 00 11 22 ... ff */
    static const uint8_t aes256_out[16] = {
        0x8e,0xa2,0xb7,0xca,0x51,0x67,0x45,0xbf,0xea,0xfc,0x49,0x90,0x4b,0x49,0x60,0x89 };
    static const uint8_t aes128_out[16] = {
        0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a };
    /* RFC 7748 section 6.1 */
    static const uint8_t a_priv[32] = {
        0x77,0x07,0x6d,0x0a,0x73,0x18,0xa5,0x7d,0x3c,0x16,0xc1,0x72,0x51,0xb2,0x66,0x45,
        0xdf,0x4c,0x2f,0x87,0xeb,0xc0,0x99,0x2a,0xb1,0x77,0xfb,0xa5,0x1d,0xb9,0x2c,0x2a };
    static const uint8_t a_pub[32] = {
        0x85,0x20,0xf0,0x09,0x89,0x30,0xa7,0x54,0x74,0x8b,0x7d,0xdc,0xb4,0x3e,0xf7,0x5a,
        0x0d,0xbf,0x3a,0x0d,0x26,0x38,0x1a,0xf4,0xeb,0xa4,0xa9,0x8e,0xaa,0x9b,0x4e,0x6a };
    static const uint8_t b_pub[32] = {
        0xde,0x9e,0xdb,0x7d,0x7b,0x7d,0xc1,0xb4,0xd3,0x5b,0x61,0xc2,0xec,0xe4,0x35,0x37,
        0x3f,0x83,0x43,0xc8,0x5b,0x78,0x67,0x4d,0xad,0xfc,0x7e,0x14,0x6f,0x88,0x2b,0x4f };
    static const uint8_t ab_shared[32] = {
        0x4a,0x5d,0x9d,0x5b,0xa4,0xce,0x2d,0xe1,0x72,0x8e,0x3b,0xf4,0x80,0x35,0x0f,0x25,
        0xe0,0x7e,0x21,0xc9,0x47,0xd1,0x9e,0x33,0x76,0xf0,0x9b,0x3c,0x1e,0x16,0x17,0x42 };
    /* RFC 3610 packet vector 1: key c0..cf, 8 bytes in the clear, 23 encrypted */
    static const uint8_t ccm_nonce[13] = {
        0x00,0x00,0x00,0x03,0x02,0x01,0x00,0xa0,0xa1,0xa2,0xa3,0xa4,0xa5 };
    static const uint8_t ccm_out[31] = {
        0x58,0x8c,0x97,0x9a,0x61,0xc6,0x63,0xd2,0xf0,0x66,0xd0,0xc2,0xc0,0xf9,0x89,0x80,
        0x6d,0x5f,0x6b,0x61,0xda,0xc3,0x84,0x17,0xe8,0xd1,0x2c,0xfd,0xf9,0x26,0xe0 };
    /* A direct message: the 6.1 keys, from node 0x0a11ce01, packet 0x12345678,
     * extra nonce de c0 ad 0b, Data { portnum 1, payload "hello" } */
    static const uint8_t dm_plain[9] = { 0x08,0x01,0x12,0x05,'h','e','l','l','o' };
    static const uint8_t dm_extra[4] = { 0xde,0xc0,0xad,0x0b };
    static const uint8_t dm_wire[21] = {
        0x0f,0x13,0x82,0xe1,0x6a,0x08,0x47,0x60,0x7c,0x6f,0xec,0x8b,0x11,0x00,0x69,0x84,
        0x7b,0xde,0xc0,0xad,0x0b };

    uint8_t buf[64], key[32], in[32];

    mpkc_port_sha256((const uint8_t *)"abc", 3, buf);
    if (memcmp(buf, sha_abc, 32)) return 1;

    for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
    for (int i = 0; i < 16; i++) in[i] = (uint8_t)(i * 0x11);
    if (mpkc_port_aes_encrypt(key, 256, in, buf) || memcmp(buf, aes256_out, 16)) return 2;
    if (mpkc_port_aes_encrypt(key, 128, in, buf) || memcmp(buf, aes128_out, 16)) return 2;

    mpkc_public_key(buf, a_priv);
    if (memcmp(buf, a_pub, 32)) return 3;
    mpkc_x25519(buf, a_priv, b_pub);
    if (memcmp(buf, ab_shared, 32)) return 3;

    for (int i = 0; i < 16; i++) key[i] = (uint8_t)(0xc0 + i);
    for (int i = 0; i < 31; i++) in[i] = (uint8_t)i;
    if (mpkc_ccm_seal(key, 128, ccm_nonce, in, 8, in + 8, 23, buf, buf + 23, 8) ||
        memcmp(buf, ccm_out, 31)) return 4;
    if (mpkc_ccm_open(key, 128, ccm_nonce, in, 8, ccm_out, 23, ccm_out + 23, 8, buf) ||
        memcmp(buf, in + 8, 23)) return 4;

    if (mpkc_derive_key(a_priv, b_pub, key)) return 5;
    if (mpkc_seal(key, 0x0a11ce01u, 0x12345678u, dm_extra, dm_plain, sizeof dm_plain, buf)
            != sizeof dm_wire || memcmp(buf, dm_wire, sizeof dm_wire)) return 5;
    if (mpkc_open(key, 0x0a11ce01u, 0x12345678u, dm_wire, sizeof dm_wire, buf)
            != (int)sizeof dm_plain || memcmp(buf, dm_plain, sizeof dm_plain)) return 5;
    memcpy(in, dm_wire, sizeof dm_wire);
    in[3] ^= 1;                                    /* a damaged packet must be refused */
    if (mpkc_open(key, 0x0a11ce01u, 0x12345678u, in, sizeof dm_wire, buf) != -1) return 5;

    wipe(key, sizeof key);
    return 0;
}
