/*
 * Host unit tests for CCSDS 131.0-B §4 Dual-Basis Reed-Solomon RS(255,223) I=4
 * (ccsds_rs.h / ccsds_rs.c).
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ccsds_rs.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (cond) {                                                           \
            g_pass++;                                                         \
        } else {                                                              \
            g_fail++;                                                         \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        }                                                                     \
    } while (0)

/* Deterministic xorshift32 PRNG for reproducible tests. */
static uint32_t g_rng = 0xC0C5D501u;

static uint32_t rng_u32(void)
{
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static uint8_t rng_u8(void)
{
    return (uint8_t)(rng_u32() & 0xFFu);
}

static void fill_random(uint8_t *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        buf[i] = rng_u8();
    }
}

/* Pick k distinct indices in [0, bound). */
static void pick_distinct(unsigned *out, unsigned k, unsigned bound)
{
    unsigned count = 0;
    while (count < k) {
        unsigned idx = rng_u32() % bound;
        int dup = 0;
        for (unsigned i = 0; i < count; i++) {
            if (out[i] == idx) {
                dup = 1;
                break;
            }
        }
        if (!dup) {
            out[count++] = idx;
        }
    }
}

/* Independent bitwise GF(2^8) arithmetic mod 0x187 for non-circular proof. */
static uint8_t ref_gf_mul(uint8_t a, uint8_t b)
{
    uint8_t p = 0u;
    for (int i = 0; i < 8; i++) {
        if (b & 1u) p ^= a;
        uint8_t hi = a & 0x80u;
        a = (uint8_t)(a << 1);
        if (hi) a ^= 0x87u;
        b >>= 1;
    }
    return p;
}

static uint8_t ref_gf_pow(uint8_t a, unsigned e)
{
    uint8_t r = 1u;
    while (e > 0u) {
        if (e & 1u) r = ref_gf_mul(r, a);
        a = ref_gf_mul(a, a);
        e >>= 1;
    }
    return r;
}

static uint8_t ref_gf_trace(uint8_t x)
{
    uint8_t t = 0u;
    uint8_t cur = x;
    for (int i = 0; i < 8; i++) {
        t ^= cur;
        cur = ref_gf_mul(cur, cur);
    }
    return t;
}

static void test_dual_basis_tables(void)
{
    /* Non-circular proof of Taltab from CCSDS 131.0-B trace definition z_j = Tr(u * (alpha^117)^j). */
    uint8_t beta = ref_gf_pow(2u, 117u);
    int trace_ok = 1;
    for (unsigned u = 0; u < 256u; u++) {
        uint8_t z = 0u;
        for (unsigned j = 0; j < 8u; j++) {
            z = (uint8_t)((z << 1) | ref_gf_trace(ref_gf_mul((uint8_t)u, ref_gf_pow(beta, j))));
        }
        if (ccsds_rs_conv_to_dual((uint8_t)u) != z) {
            trace_ok = 0;
        }
    }
    CHECK(trace_ok, "Taltab matches independent CCSDS 131.0-B trace formula for all 256 symbols");

    /* Bijection check across all 256 symbols. */
    int roundtrip_ok = 1;
    for (unsigned u = 0; u < 256u; u++) {
        uint8_t d = ccsds_rs_conv_to_dual((uint8_t)u);
        uint8_t c = ccsds_rs_dual_to_conv(d);
        if (c != (uint8_t)u) {
            roundtrip_ok = 0;
        }
        if (ccsds_rs_conv_to_dual(ccsds_rs_dual_to_conv((uint8_t)u)) != (uint8_t)u) {
            roundtrip_ok = 0;
        }
    }
    CHECK(roundtrip_ok, "Taltab/Tal1tab exact bijection on 0..255");

    /* GF(2) linearity check across all 256x256 pairs. */
    int linear_ok = 1;
    for (unsigned a = 0; a < 256u && linear_ok; a++) {
        uint8_t da = ccsds_rs_conv_to_dual((uint8_t)a);
        for (unsigned b = 0; b < 256u; b++) {
            uint8_t db = ccsds_rs_conv_to_dual((uint8_t)b);
            if (ccsds_rs_conv_to_dual((uint8_t)(a ^ b)) != (uint8_t)(da ^ db)) {
                linear_ok = 0;
                break;
            }
        }
    }
    CHECK(linear_ok, "Taltab is GF(2)-linear across all 256x256 pairs");

    /* CCSDS 131.0-B Annex F basis anchors (powers of alpha: 0, 1, 2, ..., 128). */
    CHECK(ccsds_rs_conv_to_dual(0x00u) == 0x00u, "dual(0x00) == 0x00");
    CHECK(ccsds_rs_conv_to_dual(0x01u) == 0x7Bu, "dual(alpha^0) == 0x7B");
    CHECK(ccsds_rs_conv_to_dual(0x02u) == 0xAFu, "dual(alpha^1) == 0xAF");
    CHECK(ccsds_rs_conv_to_dual(0x04u) == 0x99u, "dual(alpha^2) == 0x99");
    CHECK(ccsds_rs_conv_to_dual(0x08u) == 0xFAu, "dual(alpha^3) == 0xFA");
    CHECK(ccsds_rs_conv_to_dual(0x10u) == 0x86u, "dual(alpha^4) == 0x86");
    CHECK(ccsds_rs_conv_to_dual(0x20u) == 0xECu, "dual(alpha^5) == 0xEC");
    CHECK(ccsds_rs_conv_to_dual(0x40u) == 0xEFu, "dual(alpha^6) == 0xEF");
    CHECK(ccsds_rs_conv_to_dual(0x80u) == 0x8Du, "dual(alpha^7) == 0x8D");
}

static void test_zero_and_all_positions(void)
{
    uint8_t cw[CCSDS_RS_N];
    memset(cw, 0, sizeof(cw));
    ccsds_rs_encode_block(cw, &cw[CCSDS_RS_K]);

    int all_zero = 1;
    for (unsigned i = 0; i < CCSDS_RS_N; i++) {
        if (cw[i] != 0u) all_zero = 0;
    }
    CHECK(all_zero, "all-zeros message encodes to all-zeros parity");
    CHECK(ccsds_rs_decode_block(cw) == 0, "all-zeros block decodes with 0 errors");

    /* Single-symbol error at EVERY position 0..254 on a non-zero block. */
    uint8_t orig[CCSDS_RS_N];
    fill_random(orig, CCSDS_RS_K);
    ccsds_rs_encode_block(orig, &orig[CCSDS_RS_K]);

    int parity_nonzero = 0;
    for (unsigned i = CCSDS_RS_K; i < CCSDS_RS_N; i++) {
        if (orig[i] != 0u) parity_nonzero = 1;
    }
    CHECK(parity_nonzero, "random message produces non-zero parity");

    /* Non-circular root verification: C(alpha^(11*(112+j))) == 0 for all j = 0..31. */
    uint8_t gamma = ref_gf_pow(2u, 11u);
    int all_roots_zero = 1;
    for (unsigned j = 0; j < CCSDS_RS_PARITY; j++) {
        uint8_t root = ref_gf_pow(gamma, 112u + j);
        uint8_t eval = 0u;
        for (unsigned i = 0; i < CCSDS_RS_N; i++) {
            eval = (uint8_t)(ref_gf_mul(eval, root) ^ ccsds_rs_dual_to_conv(orig[i]));
        }
        if (eval != 0u) all_roots_zero = 0;
    }
    CHECK(all_roots_zero, "encoded dual-basis codeword vanishes at all 32 CCSDS roots (independent GF(256))");

    int every_pos_ok = 1;
    for (unsigned pos = 0; pos < CCSDS_RS_N; pos++) {
        memcpy(cw, orig, sizeof(cw));
        uint8_t delta = (uint8_t)((pos % 255u) + 1u);
        cw[pos] ^= delta;
        int rc = ccsds_rs_decode_block(cw);
        if (rc != 1 || memcmp(cw, orig, sizeof(cw)) != 0) {
            every_pos_ok = 0;
            fprintf(stderr, "  single error failed at pos=%u (rc=%d)\n", pos, rc);
            break;
        }
    }
    CHECK(every_pos_ok, "1-byte error recovered bit-exact at every position 0..254");
}

static void test_error_sweep_0_to_16(void)
{
    uint8_t orig[CCSDS_RS_N];
    uint8_t cw[CCSDS_RS_N];
    unsigned pos[CCSDS_RS_T];

    for (unsigned nerr = 0; nerr <= CCSDS_RS_T; nerr++) {
        int trials_ok = 1;
        for (int trial = 0; trial < 12; trial++) {
            fill_random(orig, CCSDS_RS_K);
            ccsds_rs_encode_block(orig, &orig[CCSDS_RS_K]);
            memcpy(cw, orig, sizeof(cw));

            pick_distinct(pos, nerr, CCSDS_RS_N);
            for (unsigned i = 0; i < nerr; i++) {
                uint8_t delta = (uint8_t)((rng_u32() % 255u) + 1u);
                cw[pos[i]] ^= delta;
            }

            int rc = ccsds_rs_decode_block(cw);
            if (rc != (int)nerr || memcmp(cw, orig, sizeof(cw)) != 0) {
                trials_ok = 0;
                fprintf(stderr, "  sweep nerr=%u trial=%d failed (rc=%d)\n", nerr, trial, rc);
                break;
            }
        }
        char label[64];
        snprintf(label, sizeof(label), "RS(255,223) recovers exactly %u random symbol errors", nerr);
        CHECK(trials_ok, label);
    }

    /* Boundary 16-byte bursts: start, end (parity), and data/parity seam. */
    const unsigned burst_starts[3] = { 0u, CCSDS_RS_N - CCSDS_RS_T, CCSDS_RS_K - 8u };
    for (int b = 0; b < 3; b++) {
        fill_random(orig, CCSDS_RS_K);
        ccsds_rs_encode_block(orig, &orig[CCSDS_RS_K]);
        memcpy(cw, orig, sizeof(cw));
        for (unsigned i = 0; i < CCSDS_RS_T; i++) {
            cw[burst_starts[b] + i] ^= (uint8_t)(0x5Au ^ (i + 1u));
        }
        int rc = ccsds_rs_decode_block(cw);
        CHECK(rc == (int)CCSDS_RS_T && memcmp(cw, orig, sizeof(cw)) == 0,
              "16-byte contiguous burst recovered at boundary offset");
    }
}

static void test_uncorrectable_rejection(void)
{
    uint8_t orig[CCSDS_RS_N];
    uint8_t cw[CCSDS_RS_N];
    uint8_t snap[CCSDS_RS_N];
    unsigned pos[24];

    /* 17-byte contiguous bursts + 17-byte and 24-byte random scatters. */
    int all_rejected = 1;
    int all_untouched = 1;
    for (int trial = 0; trial < 48; trial++) {
        fill_random(orig, CCSDS_RS_K);
        ccsds_rs_encode_block(orig, &orig[CCSDS_RS_K]);
        memcpy(cw, orig, sizeof(cw));

        unsigned nerr = (trial < 24) ? 17u : ((trial < 36) ? 18u : 24u);
        if (trial < 12) {
            unsigned start = (unsigned)(trial * 19) % (CCSDS_RS_N - 17u);
            for (unsigned i = 0; i < 17u; i++) {
                cw[start + i] ^= (uint8_t)((rng_u32() % 255u) + 1u);
            }
        } else {
            pick_distinct(pos, nerr, CCSDS_RS_N);
            for (unsigned i = 0; i < nerr; i++) {
                cw[pos[i]] ^= (uint8_t)((rng_u32() % 255u) + 1u);
            }
        }

        memcpy(snap, cw, sizeof(snap));
        int rc = ccsds_rs_decode_block(cw);
        if (rc != -1) {
            all_rejected = 0;
            fprintf(stderr, "  uncorrectable trial=%d nerr=%u unexpectedly returned %d\n",
                    trial, nerr, rc);
        }
        if (memcmp(cw, snap, sizeof(cw)) != 0) {
            all_untouched = 0;
        }
    }
    CHECK(all_rejected, ">=17 symbol errors cleanly return -1");
    CHECK(all_untouched, "uncorrectable decode leaves block buffer unmodified");
}

static void test_interleaved_cadu(void)
{
    uint8_t vcdu[CCSDS_VCDU_BYTES];
    uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES];
    uint8_t rx_payload[CCSDS_CADU_PAYLOAD_BYTES];
    uint8_t decoded[CCSDS_VCDU_BYTES];
    int cw_err[CCSDS_RS_INTERLEAVE];

    fill_random(vcdu, sizeof(vcdu));
    ccsds_rs_encode_cadu(vcdu, payload);

    /* Clean decode. */
    memset(decoded, 0xAA, sizeof(decoded));
    int rc = ccsds_rs_decode_cadu(payload, decoded, cw_err);
    CHECK(rc == 0, "clean interleaved I=4 CADU decodes with 0 errors");
    CHECK(cw_err[0] == 0 && cw_err[1] == 0 && cw_err[2] == 0 && cw_err[3] == 0,
          "all 4 interleaved codewords report 0 errors");
    CHECK(memcmp(decoded, vcdu, sizeof(vcdu)) == 0, "clean interleaved VCDU matches bit-exact");

    /* 64-byte contiguous burst across all 4 interleaved codewords (16 errors each). */
    const unsigned offsets[3] = { 0u, 333u, CCSDS_CADU_PAYLOAD_BYTES - 64u };
    for (int k = 0; k < 3; k++) {
        memcpy(rx_payload, payload, sizeof(rx_payload));
        for (unsigned i = 0; i < 64u; i++) {
            rx_payload[offsets[k] + i] ^= (uint8_t)((i * 37u) % 255u + 1u);
        }
        memset(decoded, 0, sizeof(decoded));
        rc = ccsds_rs_decode_cadu(rx_payload, decoded, cw_err);
        CHECK(rc == 64, "64-byte contiguous burst corrects 64 total bytes");
        CHECK(cw_err[0] == 16 && cw_err[1] == 16 && cw_err[2] == 16 && cw_err[3] == 16,
              "64-byte contiguous burst splits as 16 errors per codeword");
        CHECK(memcmp(decoded, vcdu, sizeof(vcdu)) == 0,
              "64-byte contiguous burst recovers 892-byte VCDU bit-exact");
    }

    /* 65-byte contiguous burst starting at offset 4: codeword 0 gets 17 errors -> fail. */
    memcpy(rx_payload, payload, sizeof(rx_payload));
    for (unsigned i = 0; i < 65u; i++) {
        rx_payload[4u + i] ^= (uint8_t)((i * 13u) % 255u + 1u);
    }
    memset(decoded, 0x55, sizeof(decoded));
    rc = ccsds_rs_decode_cadu(rx_payload, decoded, cw_err);
    CHECK(rc == -1, "65-byte contiguous burst rejected as uncorrectable");
    CHECK(cw_err[0] == -1 && cw_err[1] == 16 && cw_err[2] == 16 && cw_err[3] == 16,
          "65-byte burst reports exact failing codeword (cw0=-1, cw1..3=16)");
    int out_untouched = 1;
    for (unsigned i = 0; i < CCSDS_VCDU_BYTES; i++) {
        if (decoded[i] != 0x55u) out_untouched = 0;
    }
    CHECK(out_untouched, "failed CADU RS decode does not overwrite vcdu_out");
}

int main(void)
{
    test_dual_basis_tables();
    test_zero_and_all_positions();
    test_error_sweep_0_to_16();
    test_uncorrectable_rejection();
    test_interleaved_cadu();

    printf("test_rs_ccsds: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
