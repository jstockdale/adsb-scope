/*
 * test_pkc - meshtastic_pkc.c (the direct-message encryption) on a PC.
 *
 *   ./test_pkc                 all checks; exit 0 when none failed
 *   ./test_pkc open <my private key> <their public key> <packet>
 *                              (hex) decrypt one packet as received off the
 *                              air, 16-byte header included - for checking
 *                              against packets published elsewhere
 *
 * The expected answers in pkc_vectors.h come from another implementation
 * (gen_pkc_vectors.py).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "meshtastic_pkc.h"
#include "pkc_vectors.h"

static int checks, failed;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failed++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static size_t unhex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = 0;
    while (s[0] && s[1]) {
        unsigned v;
        if (n >= cap || sscanf(s, "%2x", &v) != 1) { fprintf(stderr, "bad hex\n"); exit(2); }
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int cmd_open(char **a)
{
    uint8_t priv[32], pub[32], pkt[512], key[32], plain[512];
    if (unhex(a[0], priv, 32) != 32 || unhex(a[1], pub, 32) != 32) { fprintf(stderr, "keys are 32 bytes\n"); return 2; }
    size_t n = unhex(a[2], pkt, sizeof pkt);
    if (n <= 16 + MPKC_OVERHEAD) { fprintf(stderr, "packet too short\n"); return 2; }
    uint32_t to = le32(pkt), from = le32(pkt + 4), id = le32(pkt + 8);
    printf("to !%08x  from !%08x  id %08x  flags %02x  channel hash %02x\n", to, from, id, pkt[12], pkt[13]);
    if (mpkc_derive_key(priv, pub, key)) { printf("unusable public key\n"); return 1; }
    int len = mpkc_open(key, from, id, pkt + 16, n - 16, plain);
    if (len < 0) { printf("does not decrypt (wrong keys, or damaged)\n"); return 1; }
    printf("plaintext (%d bytes): ", len);
    for (int i = 0; i < len; i++) printf("%02x", plain[i]);
    printf("\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 5 && !strcmp(argv[1], "open")) return cmd_open(argv + 2);
    if (argc != 1) { fprintf(stderr, "usage: test_pkc | test_pkc open <private hex> <public hex> <packet hex>\n"); return 2; }

    uint8_t a[600], b[600], c[600], d[600], out[600], out2[600];

    /* 1. the self-test the firmware runs at start */
    int st = mpkc_selftest();
    CHECK(st == 0, "mpkc_selftest() = %d", st);

    /* 2. X25519: RFC 7748 5.2 and random cases */
    for (size_t i = 0; i < sizeof X_CASES / sizeof X_CASES[0]; i++) {
        unhex(X_CASES[i].scalar, a, 32); unhex(X_CASES[i].point, b, 32); unhex(X_CASES[i].out, c, 32);
        mpkc_x25519(out, a, b);
        CHECK(!memcmp(out, c, 32), "x25519 case %zu", i);
    }
    for (size_t i = 0; i < sizeof PUB_CASES / sizeof PUB_CASES[0]; i++) {
        unhex(PUB_CASES[i].priv, a, 32); unhex(PUB_CASES[i].pub, c, 32);
        mpkc_public_key(out, a);
        CHECK(!memcmp(out, c, 32), "public key case %zu", i);
    }
    {   /* RFC 7748 5.2, the iterated test, 1000 rounds */
        uint8_t k[32] = { 9 }, u[32] = { 9 }, r[32];
        for (int i = 0; i < 1000; i++) { mpkc_x25519(r, k, u); memcpy(u, k, 32); memcpy(k, r, 32); }
        unhex(X_ITER_1000, c, 32);
        CHECK(!memcmp(k, c, 32), "x25519 after 1000 rounds");
    }
    {   /* a point of small order gives an all-zero secret: must be refused */
        uint8_t zero[32] = { 0 }, one[32] = { 1 }, priv[32], key[32];
        for (int i = 0; i < 32; i++) priv[i] = (uint8_t)(i + 1);
        CHECK(mpkc_derive_key(priv, zero, key) == -1, "all-zero public key accepted");
        CHECK(mpkc_derive_key(priv, one, key) == -1, "public key 1 accepted");
    }

    /* 3. AES-CCM: RFC 3610 vectors 1-3 and random cases, both directions */
    for (size_t i = 0; i < sizeof CCM_CASES / sizeof CCM_CASES[0]; i++) {
        size_t kl = unhex(CCM_CASES[i].key, a, 32);
        unhex(CCM_CASES[i].nonce, b, 13);
        size_t al = unhex(CCM_CASES[i].aad, c, sizeof c);
        size_t ml = unhex(CCM_CASES[i].msg, d, sizeof d);
        size_t tl = (size_t)CCM_CASES[i].tag_len;
        uint8_t want[600];
        size_t wl = unhex(CCM_CASES[i].out, want, sizeof want);
        int r = mpkc_ccm_seal(a, (int)kl * 8, b, al ? c : NULL, al, d, ml, out, out + ml, tl);
        CHECK(r == 0 && wl == ml + tl && !memcmp(out, want, wl), "ccm seal case %zu", i);
        r = mpkc_ccm_open(a, (int)kl * 8, b, al ? c : NULL, al, want, ml, want + ml, tl, out2);
        CHECK(r == 0 && !memcmp(out2, d, ml), "ccm open case %zu", i);
        want[ml + tl - 1] ^= 0x80;              /* damaged tag */
        r = mpkc_ccm_open(a, (int)kl * 8, b, al ? c : NULL, al, want, ml, want + ml, tl, out2);
        CHECK(r == -1, "ccm case %zu: damaged tag accepted", i);
        if (al) {                                /* damaged associated data */
            want[ml + tl - 1] ^= 0x80; c[0] ^= 1;
            r = mpkc_ccm_open(a, (int)kl * 8, b, c, al, want, ml, want + ml, tl, out2);
            CHECK(r == -1, "ccm case %zu: damaged associated data accepted", i);
        }
    }
    CHECK(mpkc_ccm_seal(a, 192, b, NULL, 0, d, 4, out, out + 4, 8) == -1, "192-bit key accepted");
    CHECK(mpkc_ccm_seal(a, 256, b, NULL, 0, d, 4, out, out + 4, 7) == -1, "odd tag length accepted");
    CHECK(mpkc_ccm_seal(a, 256, b, NULL, 0, d, 4, out, out + 4, 2) == -1, "2-byte tag accepted");

    /* 4. direct messages: both ends derive the same key, sealing gives the
     *    very bytes the other implementation produced, opening gives the text */
    for (size_t i = 0; i < sizeof DM_CASES / sizeof DM_CASES[0]; i++) {
        uint8_t pa[32], qa[32], pb[32], qb[32], ka[32], kb[32], extra[4], plain[300], wire[320];
        unhex(DM_CASES[i].priv_a, pa, 32); unhex(DM_CASES[i].pub_a, qa, 32);
        unhex(DM_CASES[i].priv_b, pb, 32); unhex(DM_CASES[i].pub_b, qb, 32);
        unhex(DM_CASES[i].extra, extra, 4);
        size_t pl = unhex(DM_CASES[i].plain, plain, sizeof plain);
        size_t wl = unhex(DM_CASES[i].wire, wire, sizeof wire);
        uint32_t from = DM_CASES[i].from, id = DM_CASES[i].id;

        CHECK(mpkc_derive_key(pa, qb, ka) == 0 && mpkc_derive_key(pb, qa, kb) == 0 && !memcmp(ka, kb, 32),
              "dm case %zu: the two ends disagree on the key", i);
        size_t n = mpkc_seal(ka, from, id, extra, plain, pl, out);
        CHECK(n == wl && n == pl + MPKC_OVERHEAD && !memcmp(out, wire, wl), "dm case %zu: seal", i);
        int m = mpkc_open(kb, from, id, wire, wl, out2);
        CHECK(m == (int)pl && !memcmp(out2, plain, pl), "dm case %zu: open", i);

        CHECK(mpkc_open(kb, from ^ 1, id, wire, wl, out2) == -1, "dm case %zu: wrong sender accepted", i);
        CHECK(mpkc_open(kb, from, id + 1, wire, wl, out2) == -1, "dm case %zu: wrong packet id accepted", i);
        kb[5] ^= 0x10;
        CHECK(mpkc_open(kb, from, id, wire, wl, out2) == -1, "dm case %zu: wrong key accepted", i);
        kb[5] ^= 0x10;
        int bad = 0;                             /* every single-bit-damaged byte must be refused */
        for (size_t j = 0; j < wl; j++) {
            wire[j] ^= (uint8_t)(1u << (j & 7));
            if (mpkc_open(kb, from, id, wire, wl, out2) != -1) bad++;
            wire[j] ^= (uint8_t)(1u << (j & 7));
        }
        CHECK(bad == 0, "dm case %zu: %d damaged packets accepted", i, bad);
        CHECK(mpkc_open(kb, from, id, wire, wl - 1, out2) == -1, "dm case %zu: truncated packet accepted", i);
    }
    CHECK(mpkc_open(a, 1, 1, b, MPKC_OVERHEAD, out) == -1, "packet with no text accepted");
    CHECK(mpkc_seal(a, 1, 1, b, d, 0, out) == 0, "empty text sealed");

    printf("test_pkc: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
