#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * CCSDS 131.0-B §3 / NOAA GOES HRIT Soft-Decision Viterbi Decoder
 * (K = 7, r = 1/2, G1 = 171_8, G2 = 133_8, 64 states, traceback L = 64).
 *
 * Shared pure-C11 DSP building block for GOES-18/19 HRIT, METEOR-M LRPT,
 * Inmarsat STD-C, and LMS6-403 radiosondes (docs/DESIGN-GOES-HRIT.md §§2.2-2.3).
 *
 * Soft-symbol convention:
 *   int8_t s in [-127, +127], where s > 0 favors bit '1' and s < 0 favors bit '0'
 *   (-128 is clamped to -127 internally so negation never overflows int8_t).
 *
 * Path-metric layout:
 *   64 x int16_t aligned to 16 bytes (8 x 128-bit lanes), matching the
 *   ESP32-P4 v1.0 PIE int16_t SIMD butterfly layout (DESIGN-GOES-HRIT.md §2.3).
 *   Zero dynamic allocation, zero mutable global state.
 */

#define CCSDS_VIT_K            7u
#define CCSDS_VIT_STATES       64u
#define CCSDS_VIT_TB_DEPTH     64u
#define CCSDS_VIT_LATENCY      (CCSDS_VIT_TB_DEPTH - 1u) /* 63 bits */
#define CCSDS_VIT_G1_OCT       0171u                     /* 0x79: 1+x+x^2+x^3+x^6 */
#define CCSDS_VIT_G2_OCT       0133u                     /* 0x5B: 1+x^2+x^3+x^5+x^6 */
#define CCSDS_VIT_FRAME_BITS   8192u                     /* 1 CADU = 8192 decoded bits */
#define CCSDS_VIT_FRAME_SYMS   (CCSDS_VIT_FRAME_BITS * 2u) /* 16384 channel symbols */

/* ---- Convolutional encoder (for testing and telemetry re-encoding) ---- */

typedef struct {
    uint8_t state;      /* 6-bit shift register: bit 5 = newest past bit u[k-1] */
    bool    invert_g2;  /* false = GOES HRIT default; true = CCSDS 131.0-B ~G2 */
} ccsds_conv_enc_t;

void ccsds_conv_enc_init(ccsds_conv_enc_t *enc, bool invert_g2);

/* Encode 1 input bit -> 2 output bits (c1, c2 in {0, 1}). */
void ccsds_conv_enc_bit(ccsds_conv_enc_t *enc, uint8_t in_bit,
                        uint8_t *out_c1, uint8_t *out_c2);

/*
 * Encode nbytes (MSB-first) -> 2 * 8 * nbytes soft symbols (+/- amp).
 * out_syms must hold at least nbytes * 16 bytes.
 */
void ccsds_conv_enc_bytes_soft(ccsds_conv_enc_t *enc, const uint8_t *in_bytes,
                               size_t nbytes, int8_t amp, int8_t *out_syms);

/* ---- Soft-decision Viterbi decoder ---- */

#if defined(__cplusplus)
#define CCSDS_VIT_ALIGN16 alignas(16)
#else
#define CCSDS_VIT_ALIGN16 _Alignas(16)
#endif

typedef struct {
    /* 16-byte aligned for future ESP32-P4 v1.0 PIE int16_t SIMD ACS fast path. */
    CCSDS_VIT_ALIGN16 int16_t metrics_a[CCSDS_VIT_STATES];
    CCSDS_VIT_ALIGN16 int16_t metrics_b[CCSDS_VIT_STATES];
    int16_t *cur_metrics;
    int16_t *next_metrics;

    /* 64-step traceback decision history: 64 states x 64 bits = 512 bytes. */
    uint64_t decisions[CCSDS_VIT_TB_DEPTH];

    /* Delayed channel hard-sign history for exact re-encode vit_avg/BER. */
    uint8_t  sign_hist[CCSDS_VIT_TB_DEPTH];

    uint32_t step;              /* total symbol pairs processed since reset */
    bool     invert_g2;         /* false = GOES HRIT default; true = CCSDS ~G2 */

    /* Re-encoder state & per-CADU-frame BER / vit_avg telemetry. */
    uint8_t  reenc_state;
    uint8_t  reenc_warmup;      /* waits 6 decoded bits to fill shift register */
    uint32_t win_bits;          /* decoded bits counted in current 8192-bit window */
    uint32_t win_sym_errors;    /* channel sign disagreements in current window */
    uint32_t last_vit_avg;      /* completed 8192-bit window errors (goestools scale) */
    uint64_t total_bits;        /* lifetime decoded bits (post-warmup) */
    uint64_t total_sym_errors;  /* lifetime channel sign disagreements */
} ccsds_vit_t;

/*
 * Initialize for continuous stream decoding (equal initial metrics across all
 * 64 states — handles arbitrary mid-stream acquisition).
 */
void ccsds_vit_init(ccsds_vit_t *v, bool invert_g2);

/*
 * Initialize with known starting state 0 (for zero-started / flushed blocks).
 */
void ccsds_vit_init_zero_state(ccsds_vit_t *v, bool invert_g2);

/* Reset decoder state (e.g. on upstream sample_ring gap or 1-symbol phase slip). */
void ccsds_vit_reset(ccsds_vit_t *v);

/*
 * Feed one soft channel symbol pair (s0, s1).
 * Returns 1 and writes *out_bit in {0, 1} once pipeline latency (63 bits) has
 * filled; returns 0 during the initial 63-pair fill.
 */
int ccsds_vit_decode_pair(ccsds_vit_t *v, int8_t s0, int8_t s1, uint8_t *out_bit);

/*
 * Feed npairs soft symbol pairs (2 * npairs int8_t samples) and write each
 * emitted bit (0 or 1) to out_bits[]. Returns number of bits emitted.
 */
size_t ccsds_vit_decode_pairs(ccsds_vit_t *v, const int8_t *syms, size_t npairs,
                              uint8_t *out_bits);

/*
 * Telemetry accessors:
 *   - vit_avg: channel symbol errors per 8192-bit CADU frame (16384 symbols),
 *     matching goestools aiming bands (<=100 green, <=400 yellow, <=1000 orange).
 *     If a full 8192-bit window has not completed yet, scales the current partial
 *     window proportionally (0 if no bits decoded yet).
 *   - ber: estimated pre-Viterbi channel symbol error rate (0.0 .. 0.5).
 */
uint32_t ccsds_vit_get_vit_avg(const ccsds_vit_t *v);
float    ccsds_vit_get_ber(const ccsds_vit_t *v);

/*
 * Exposed scalar ACS butterfly step (used internally and available as the
 * bit-exact reference when verifying ESP32-P4 v1.0 PIE int16_t SIMD in M5).
 */
uint64_t ccsds_vit_acs_scalar(const int16_t old_m[CCSDS_VIT_STATES],
                              int16_t new_m[CCSDS_VIT_STATES],
                              int16_t s0, int16_t s1);

#ifdef __cplusplus
}
#endif
