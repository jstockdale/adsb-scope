/*
 * Host unit tests for CCSDS 131.0-B CADU frame synchronizer, pseudo-derandomizer,
 * and NRZ-M differential codec (ccsds_cadu.h / ccsds_cadu.c), plus end-to-end
 * integration with RS(255,223) I=4 (ccsds_rs.h / ccsds_rs.c).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ccsds_cadu.h"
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

/* Capture ring for CADU callback verification. */
#define MAX_CAPTURED 16

typedef struct {
    int     count;
    uint8_t payloads[MAX_CAPTURED][CCSDS_CADU_PAYLOAD_BYTES];
    uint8_t asm_err[MAX_CAPTURED];
    bool    inverted[MAX_CAPTURED];
} capture_t;

static void on_cadu(const uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES],
                    uint8_t asm_err, bool inverted, void *ctx)
{
    capture_t *cap = (capture_t *)ctx;
    if (cap->count < MAX_CAPTURED) {
        memcpy(cap->payloads[cap->count], payload, CCSDS_CADU_PAYLOAD_BYTES);
        cap->asm_err[cap->count] = asm_err;
        cap->inverted[cap->count] = inverted;
    }
    cap->count++;
}

static void make_pattern_payload(uint8_t out[CCSDS_CADU_PAYLOAD_BYTES], uint8_t seed)
{
    for (unsigned i = 0; i < CCSDS_CADU_PAYLOAD_BYTES; i++) {
        out[i] = (uint8_t)((seed * 53u + i * 17u + (i >> 3)) & 0xFFu);
    }
}

static void flip_bits_in_asm(uint8_t cadu[CCSDS_CADU_BYTES], unsigned nbits)
{
    for (unsigned i = 0; i < nbits; i++) {
        unsigned byte_idx = (i * 7u) % 4u;
        unsigned bit_idx  = (i * 3u) % 8u;
        cadu[byte_idx] ^= (uint8_t)(1u << bit_idx);
    }
}

static void test_pn_derandomizer(void)
{
    /* CCSDS 131.0-B §10 published leading octets. */
    static const uint8_t expected_head[16] = {
        0xFF, 0x48, 0x0E, 0xC0, 0x9A, 0x0D, 0x70, 0xBC,
        0x8E, 0x2C, 0x93, 0xAD, 0xA7, 0xB7, 0x46, 0xCE,
    };
    const uint8_t *pn = ccsds_pn_table_255();
    CHECK(memcmp(pn, expected_head, sizeof(expected_head)) == 0,
          "PN table matches CCSDS 131.0-B §10 leading 16 bytes");

    /* Recompute LFSR h(x) = x^8 + x^7 + x^5 + x^3 + 1 from scratch and compare all 255 bytes. */
    uint8_t reg = 0xFFu;
    int lfsr_ok = 1;
    for (unsigned i = 0; i < CCSDS_PN_PERIOD; i++) {
        uint8_t byte = 0u;
        for (int b = 0; b < 8; b++) {
            uint8_t out = reg & 1u;
            byte = (uint8_t)((byte << 1) | out);
            uint8_t fb = (uint8_t)(((reg >> 0) ^ (reg >> 3) ^ (reg >> 5) ^ (reg >> 7)) & 1u);
            reg = (uint8_t)((reg >> 1) | (fb << 7));
        }
        if (byte != pn[i]) {
            lfsr_ok = 0;
        }
    }
    CHECK(lfsr_ok && reg == 0xFFu, "255-byte PN table matches LFSR and wraps cleanly to 0xFF");

    /* Involution and exact 4x period across 1020 bytes. */
    uint8_t buf[CCSDS_CADU_PAYLOAD_BYTES];
    uint8_t orig[CCSDS_CADU_PAYLOAD_BYTES];
    memset(buf, 0, sizeof(buf));
    ccsds_pn_xor(buf);
    int period_ok = 1;
    for (unsigned i = 0; i < CCSDS_PN_PERIOD; i++) {
        if (buf[i] != pn[i] || buf[i + 255u] != pn[i] ||
            buf[i + 510u] != pn[i] || buf[i + 765u] != pn[i]) {
            period_ok = 0;
        }
    }
    CHECK(period_ok, "ccsds_pn_xor tiles 255-byte sequence 4x across 1020 bytes");

    make_pattern_payload(orig, 7u);
    memcpy(buf, orig, sizeof(buf));
    ccsds_pn_xor(buf);
    CHECK(memcmp(buf, orig, sizeof(buf)) != 0, "PN XOR modifies payload");
    ccsds_pn_xor(buf);
    CHECK(memcmp(buf, orig, sizeof(buf)) == 0, "PN XOR is its own inverse");
}

static void test_nrzm_and_polarity_invariance(void)
{
    uint8_t plain[64];
    uint8_t enc[64];
    uint8_t inv[64];
    uint8_t dec_norm[64];
    uint8_t dec_inv[64];
    uint8_t dec_bit[64];

    for (unsigned i = 0; i < sizeof(plain); i++) {
        plain[i] = (uint8_t)(i * 29u + 0xA5u);
    }

    ccsds_nrzm_t e, d1, d2, d3;
    ccsds_nrzm_init(&e);
    ccsds_nrzm_encode_bytes(&e, plain, enc, sizeof(plain));

    ccsds_nrzm_init(&d1);
    ccsds_nrzm_decode_bytes(&d1, enc, dec_norm, sizeof(plain));
    CHECK(memcmp(dec_norm, plain, sizeof(plain)) == 0, "NRZ-M encode/decode round-trip exact");

    /* Verify byte decoder matches bit-by-bit decoder. */
    ccsds_nrzm_init(&d2);
    for (unsigned i = 0; i < sizeof(plain); i++) {
        uint8_t y = 0u;
        for (int b = 7; b >= 0; b--) {
            y = (uint8_t)((y << 1) | ccsds_nrzm_decode_bit(&d2, (uint8_t)((enc[i] >> b) & 1u)));
        }
        dec_bit[i] = y;
    }
    CHECK(memcmp(dec_bit, dec_norm, sizeof(plain)) == 0, "NRZ-M byte and bit decoders identical");

    /* 180-degree BPSK polarity flip: invert every encoded bit.
     * Only the very first decoded bit (MSB of byte 0) can differ due to initial prev_bit=0;
     * every subsequent bit is strictly invariant! */
    for (unsigned i = 0; i < sizeof(enc); i++) {
        inv[i] = (uint8_t)(~enc[i]);
    }
    ccsds_nrzm_init(&d3);
    ccsds_nrzm_decode_bytes(&d3, inv, dec_inv, sizeof(inv));
    CHECK((dec_inv[0] & 0x7Fu) == (plain[0] & 0x7Fu),
          "NRZ-M polarity flip preserves bits 6..0 of byte 0");
    CHECK(memcmp(&dec_inv[1], &plain[1], sizeof(plain) - 1u) == 0,
          "NRZ-M polarity flip is bit-exact for all bytes after bit 0");
}

static void test_sync_alignment_and_lifecycle(void)
{
    uint8_t payloads[6][CCSDS_CADU_PAYLOAD_BYTES];
    uint8_t frames[6][CCSDS_CADU_BYTES];
    for (int f = 0; f < 6; f++) {
        make_pattern_payload(payloads[f], (uint8_t)(f + 1));
        ccsds_cadu_build_frame(payloads[f], true, frames[f]);
    }

    /* Test every non-byte-aligned bit offset 0..7 with a 137-bit prefix. */
    int all_offsets_ok = 1;
    for (int offset = 0; offset < 8; offset++) {
        ccsds_cadu_sync_t sync;
        capture_t cap;
        memset(&cap, 0, sizeof(cap));
        ccsds_cadu_init(&sync, NULL, on_cadu, &cap);

        /* Feed (136 + offset) garbage bits (no accidental ASM). */
        for (int i = 0; i < 136 + offset; i++) {
            ccsds_cadu_feed_bit(&sync, (uint8_t)((i * 3) & 1));
        }
        CHECK(sync.state == CCSDS_SYNC_SEARCH, "starts in SEARCH through garbage prefix");

        /* Frame 0: ASM triggers SEARCH -> VERIFY. */
        ccsds_cadu_feed_bytes(&sync, frames[0], CCSDS_CADU_BYTES);
        if (sync.state != CCSDS_SYNC_VERIFY || cap.count != 0) all_offsets_ok = 0;

        /* Frame 1: first VERIFY ASM passes (verify_ok=1), still VERIFY. */
        ccsds_cadu_feed_bytes(&sync, frames[1], CCSDS_CADU_BYTES);
        if (sync.state != CCSDS_SYNC_VERIFY || sync.verify_ok != 1u || cap.count != 0) {
            all_offsets_ok = 0;
        }

        /* Frame 2: leading ASM completes 2nd VERIFY -> LOCKED & emits frame 1;
         * then frame 2's payload finishes -> emits frame 2! */
        ccsds_cadu_feed_bytes(&sync, frames[2], CCSDS_CADU_BYTES);
        if (sync.state != CCSDS_SYNC_LOCKED || sync.lock_acquisitions != 1u || cap.count != 2) {
            all_offsets_ok = 0;
        }

        /* Frames 3..5: emitted in LOCKED. */
        for (int f = 3; f < 6; f++) {
            ccsds_cadu_feed_bytes(&sync, frames[f], CCSDS_CADU_BYTES);
        }
        if (cap.count != 5) all_offsets_ok = 0;

        /* Emitted frames must match payloads[1..5] bit-exact. */
        for (int k = 0; k < 5 && k < cap.count; k++) {
            if (memcmp(cap.payloads[k], payloads[k + 1], CCSDS_CADU_PAYLOAD_BYTES) != 0 ||
                cap.asm_err[k] != 0u || cap.inverted[k]) {
                all_offsets_ok = 0;
            }
        }
    }
    CHECK(all_offsets_ok, "bit-aligned lock, verify=2, and derandomized payloads across all 8 bit offsets");
}

static void test_false_asm_and_thresholds(void)
{
    uint8_t p[CCSDS_CADU_PAYLOAD_BYTES];
    uint8_t frame[CCSDS_CADU_BYTES];
    uint8_t garbage[CCSDS_CADU_BYTES];
    make_pattern_payload(p, 42u);
    memset(garbage, 0xAA, sizeof(garbage));

    /* 1. Single false ASM followed by garbage must drop back to SEARCH with 0 frames emitted. */
    ccsds_cadu_sync_t sync;
    capture_t cap;
    memset(&cap, 0, sizeof(cap));
    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    ccsds_cadu_build_frame(p, true, frame);
    ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    CHECK(sync.state == CCSDS_SYNC_VERIFY, "single ASM enters VERIFY");
    ccsds_cadu_feed_bytes(&sync, garbage, CCSDS_CADU_BYTES);
    CHECK(sync.state == CCSDS_SYNC_SEARCH && cap.count == 0,
          "false ASM fails VERIFY and drops to SEARCH without emitting");

    /* 2. SEARCH threshold: 2-bit ASM error rejected, 1-bit ASM error accepted. */
    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    ccsds_cadu_build_frame(p, true, frame);
    flip_bits_in_asm(frame, 2u);
    ccsds_cadu_feed_bytes(&sync, frame, CCSDS_ASM_BYTES);
    CHECK(sync.state == CCSDS_SYNC_SEARCH, "SEARCH rejects ASM with 2 bit errors");

    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    ccsds_cadu_build_frame(p, true, frame);
    flip_bits_in_asm(frame, 1u);
    ccsds_cadu_feed_bytes(&sync, frame, CCSDS_ASM_BYTES);
    CHECK(sync.state == CCSDS_SYNC_VERIFY, "SEARCH accepts ASM with 1 bit error");

    /* 3. VERIFY threshold: 2-bit error passes; 3-bit error drops back to SEARCH. */
    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    ccsds_cadu_build_frame(p, true, frame);
    ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES); /* triggers VERIFY */
    flip_bits_in_asm(frame, 2u);
    ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES); /* 2-bit err passes verify 1 */
    CHECK(sync.state == CCSDS_SYNC_VERIFY && sync.verify_ok == 1u,
          "VERIFY accepts ASM with 2 bit errors");
    ccsds_cadu_build_frame(p, true, frame);
    flip_bits_in_asm(frame, 3u);
    ccsds_cadu_feed_bytes(&sync, frame, CCSDS_ASM_BYTES);  /* 3-bit err fails verify 2 */
    CHECK(sync.state == CCSDS_SYNC_SEARCH, "VERIFY rejects ASM with 3 bit errors");

    /* 4. LOCKED threshold (<=4 accepted, >=5 misses, 4 consecutive misses drop to SEARCH). */
    memset(&cap, 0, sizeof(cap));
    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    ccsds_cadu_build_frame(p, true, frame);
    for (int i = 0; i < 3; i++) {
        ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    }
    CHECK(sync.state == CCSDS_SYNC_LOCKED, "locked after 3 clean frames");

    /* Feed a frame with 4-bit ASM error -> stays LOCKED, misses == 0. */
    ccsds_cadu_build_frame(p, true, frame);
    flip_bits_in_asm(frame, 4u);
    ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    CHECK(sync.state == CCSDS_SYNC_LOCKED && sync.misses == 0u,
          "LOCKED accepts ASM with 4 bit errors");

    /* Feed 3 consecutive frames with 5-bit ASM errors -> flywheels in LOCKED! */
    int before_fw = cap.count;
    for (int m = 1; m <= 3; m++) {
        ccsds_cadu_build_frame(p, true, frame);
        flip_bits_in_asm(frame, 5u);
        ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
        CHECK(sync.state == CCSDS_SYNC_LOCKED && sync.misses == (uint8_t)m,
              "LOCKED flywheels on 5-bit ASM miss (<4 misses)");
    }
    CHECK(cap.count == before_fw + 3, "flywheeled frames are still emitted");

    /* 4th consecutive miss drops to SEARCH. */
    ccsds_cadu_build_frame(p, true, frame);
    flip_bits_in_asm(frame, 5u);
    ccsds_cadu_feed_bytes(&sync, frame, CCSDS_ASM_BYTES);
    CHECK(sync.state == CCSDS_SYNC_SEARCH && sync.lock_losses == 1u,
          "4th consecutive missed ASM drops LOCKED -> SEARCH");
}

static void test_bit_slip_and_gap_reset(void)
{
    uint8_t p[CCSDS_CADU_PAYLOAD_BYTES];
    uint8_t frame[CCSDS_CADU_BYTES];
    ccsds_cadu_sync_t sync;
    capture_t cap;

    /* Bit slip recovery: lock, insert 1 stray bit, feed 8 clean frames -> drops and re-locks. */
    memset(&cap, 0, sizeof(cap));
    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    make_pattern_payload(p, 99u);
    ccsds_cadu_build_frame(p, true, frame);
    for (int i = 0; i < 3; i++) {
        ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    }
    CHECK(sync.state == CCSDS_SYNC_LOCKED, "locked before bit slip");

    ccsds_cadu_feed_bit(&sync, 1u); /* 1-bit slip! */
    for (int i = 0; i < 9; i++) {
        ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    }
    CHECK(sync.lock_losses >= 1u && sync.lock_acquisitions >= 2u &&
          sync.state == CCSDS_SYNC_LOCKED,
          "1-bit slip drops lock and automatically re-acquires on shifted cadence");
    CHECK(memcmp(cap.payloads[cap.count - 1], p, sizeof(p)) == 0,
          "re-acquired frames after bit slip match payload bit-exact");

    /* Upstream sample_ring gap reset mid-frame. */
    memset(&cap, 0, sizeof(cap));
    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    for (int i = 0; i < 3; i++) {
        ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    }
    int count_before_gap = cap.count;
    ccsds_cadu_feed_bytes(&sync, frame, 500u); /* partial frame */
    ccsds_cadu_reset_gap(&sync);
    CHECK(sync.state == CCSDS_SYNC_SEARCH && sync.gap_resets == 1u && sync.lock_losses == 1u,
          "gap reset immediately drops to SEARCH and increments counters");
    CHECK(cap.count == count_before_gap, "partial frame discarded on gap reset");

    for (int i = 0; i < 3; i++) {
        ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    }
    CHECK(sync.state == CCSDS_SYNC_LOCKED && cap.count == count_before_gap + 2,
          "re-locks cleanly after gap reset");
}

static void test_inverted_asm_diagnostic_and_fallback(void)
{
    uint8_t p[CCSDS_CADU_PAYLOAD_BYTES];
    uint8_t frame[CCSDS_CADU_BYTES];
    make_pattern_payload(p, 11u);
    ccsds_cadu_build_frame(p, true, frame);
    for (unsigned i = 0; i < CCSDS_CADU_BYTES; i++) {
        frame[i] = (uint8_t)(~frame[i]);
    }

    /* Default config (allow_inverted = false): counts inv_asm_hits, does NOT lock. */
    ccsds_cadu_sync_t sync;
    capture_t cap;
    memset(&cap, 0, sizeof(cap));
    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    for (int i = 0; i < 4; i++) {
        ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    }
    CHECK(sync.state == CCSDS_SYNC_SEARCH && cap.count == 0 && sync.inv_asm_hits == 4u,
          "default config counts inverted ASMs diagnostically without locking");

    /* Fallback config (allow_inverted = true): locks inverted and delivers bit-exact payload. */
    ccsds_cadu_cfg_t cfg = ccsds_cadu_default_cfg();
    cfg.allow_inverted = true;
    memset(&cap, 0, sizeof(cap));
    ccsds_cadu_init(&sync, &cfg, on_cadu, &cap);
    for (int i = 0; i < 4; i++) {
        ccsds_cadu_feed_bytes(&sync, frame, CCSDS_CADU_BYTES);
    }
    CHECK(sync.state == CCSDS_SYNC_LOCKED && sync.inverted && cap.count == 3,
          "allow_inverted=true locks on inverted ASM stream");
    CHECK(cap.inverted[0] && memcmp(cap.payloads[0], p, sizeof(p)) == 0,
          "inverted stream payload un-inverted and derandomized bit-exact");
}

static void test_end_to_end_cadu_plus_rs(void)
{
    /*
     * Full CCSDS 131.0-B channel chain:
     *   VCDU(892) -> RS(255,223) I=4 -> PN -> ASM -> NRZ-M ->
     *   180 deg BPSK inversion + 40-byte channel burst ->
     *   NRZ-M decode -> CADU sync -> PN -> RS decode -> VCDU(892) bit-exact!
     */
    uint8_t vcdu[4][CCSDS_VCDU_BYTES];
    uint8_t wire[4 * CCSDS_CADU_BYTES];
    uint8_t nrzm_tx[4 * CCSDS_CADU_BYTES];
    uint8_t nrzm_rx[4 * CCSDS_CADU_BYTES];

    for (int f = 0; f < 4; f++) {
        for (unsigned i = 0; i < CCSDS_VCDU_BYTES; i++) {
            vcdu[f][i] = (uint8_t)((f * 73u + i * 19u + 5u) & 0xFFu);
        }
        uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES];
        ccsds_rs_encode_cadu(vcdu[f], payload);
        ccsds_cadu_build_frame(payload, true, &wire[f * CCSDS_CADU_BYTES]);
    }

    ccsds_nrzm_t enc, dec;
    ccsds_nrzm_init(&enc);
    ccsds_nrzm_encode_bytes(&enc, wire, nrzm_tx, sizeof(wire));

    /* Simulate 180 deg BPSK phase inversion across the entire stream. */
    for (size_t i = 0; i < sizeof(nrzm_tx); i++) {
        nrzm_tx[i] = (uint8_t)(~nrzm_tx[i]);
    }

    /* Inject a 40-byte burst inside frame 3's payload (post-NRZ-M smears by 1 bit -> <=41 bytes -> <=11 errors/cw!). */
    size_t burst_off = 3u * CCSDS_CADU_BYTES + 200u;
    for (size_t i = 0; i < 40u; i++) {
        nrzm_tx[burst_off + i] ^= 0xFFu;
    }

    /* Decode NRZ-M and feed CADU synchronizer. */
    ccsds_nrzm_init(&dec);
    ccsds_nrzm_decode_bytes(&dec, nrzm_tx, nrzm_rx, sizeof(nrzm_tx));

    ccsds_cadu_sync_t sync;
    capture_t cap;
    memset(&cap, 0, sizeof(cap));
    ccsds_cadu_init(&sync, NULL, on_cadu, &cap);
    ccsds_cadu_feed_bytes(&sync, nrzm_rx, sizeof(nrzm_rx));

    CHECK(sync.state == CCSDS_SYNC_LOCKED && cap.count == 3,
          "E2E NRZ-M inverted stream locks and delivers frames 1..3");

    /* RS-decode frames 1..3 (frame 3 has the 40-byte burst). */
    for (int k = 0; k < 3; k++) {
        uint8_t out_vcdu[CCSDS_VCDU_BYTES];
        int cw_err[CCSDS_RS_INTERLEAVE];
        int rc = ccsds_rs_decode_cadu(cap.payloads[k], out_vcdu, cw_err);
        if (k < 2) {
            CHECK(rc == 0 && memcmp(out_vcdu, vcdu[k + 1], CCSDS_VCDU_BYTES) == 0,
                  "E2E clean frame RS-decodes bit-exact");
        } else {
            CHECK(rc > 0 && rc <= 44 && memcmp(out_vcdu, vcdu[3], CCSDS_VCDU_BYTES) == 0,
                  "E2E frame 3 recovers 40-byte burst through NRZ-M + PN + RS(255,223) I=4");
        }
    }
}

int main(void)
{
    test_pn_derandomizer();
    test_nrzm_and_polarity_invariance();
    test_sync_alignment_and_lifecycle();
    test_false_asm_and_thresholds();
    test_bit_slip_and_gap_reset();
    test_inverted_asm_diagnostic_and_fallback();
    test_end_to_end_cadu_plus_rs();

    printf("test_cadu_sync: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
