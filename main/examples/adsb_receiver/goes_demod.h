#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Fixed-point Q15 BPSK Demodulator for GOES-18/19 HRIT (and shared CCSDS BPSK
 * modes such as Inmarsat STD-C) — docs/DESIGN-GOES-HRIT.md §§2.1, 9.2.
 *
 * Hot-loop contract:
 *   - ZERO floating-point operations in goes_demod_process_iq().
 *   - ZERO dynamic memory allocation; caller owns goes_demod_t (~1.4 kB).
 *   - Supports both 2.400 MS/s (default, 2.589 sps) and 2.048 MS/s (2.209 sps),
 *     or any sample_rate_hz >= 2 * symbol_rate_hz.
 *   - Supports both Mueller-Müller (default) and Gardner TEDs, plus both
 *     RRC->Costas (SatDump/xritdemod) and Costas->RRC (goestools) orderings
 *     for head-to-head benchmarking in harness/goes/test_demod_bpsk.
 *   - Soft-symbol output s in [-127, +127] (s > 0 => bit 1), directly compatible
 *     with ccsds_viterbi.h.
 */

#define GOES_DEMOD_RRC_TAPS          31u
#define GOES_DEMOD_CONSTELLATION_N   64u
#define GOES_HRIT_SYMBOL_RATE_HZ     927000u
#define GOES_HRIT_DEFAULT_FS_HZ      2400000u

typedef enum {
    GOES_TED_MM      = 0,  /* Mueller-Müller (1 sym/step, lowest CPU) */
    GOES_TED_GARDNER = 1,  /* Gardner (midpoint-based, carrier-phase independent) */
} goes_ted_mode_t;

typedef enum {
    GOES_ORDER_RRC_COSTAS = 0, /* RRC matched filter -> Costas derotation (SatDump) */
    GOES_ORDER_COSTAS_RRC = 1, /* Costas NCO before RRC, symbol-rate PED (goestools) */
} goes_loop_order_t;

typedef struct {
    uint32_t          sample_rate_hz;  /* e.g. 2400000 or 2048000 */
    uint32_t          symbol_rate_hz;  /* e.g. 927000 */
    float             rrc_alpha;       /* roll-off, default 0.3f (NOAA Table 4.1) */
    int32_t           offset_tune_hz;  /* optional E4000 offset-tune NCO mix (0 = center) */
    int32_t           max_freq_hz;     /* Costas AFC clamp (default 30000 Hz) */
    float             costas_bw_acq;   /* acquisition loop Bn*Ts (default 0.025f) */
    float             costas_bw_trk;   /* locked tracking loop Bn*Ts (default 0.006f) */
    float             ted_bw;          /* clock recovery loop Bn*Ts (default 0.010f) */
    goes_ted_mode_t   ted_mode;        /* GOES_TED_MM or GOES_TED_GARDNER */
    goes_loop_order_t loop_order;      /* GOES_ORDER_RRC_COSTAS or GOES_ORDER_COSTAS_RRC */
    bool              dc_block;        /* 1-pole IIR DC spike blocker (default true) */
} goes_demod_cfg_t;

typedef struct {
    int8_t i;
    int8_t q;
} goes_iq8_t;

typedef struct {
    float    snr_db;           /* estimated Es/N0 in dB from E[|I|]^2 / (2*E[Q^2]) */
    int32_t  freq_offset_hz;   /* Costas tracked carrier offset in Hz */
    float    clock_ppm;        /* symbol clock offset in ppm relative to nominal */
    uint32_t agc_gain_q8;      /* current AGC gain in Q8.8 (256 = 1.0x) */
    uint64_t symbols_out;      /* total soft symbols emitted */
} goes_demod_stats_t;

typedef struct {
    goes_demod_cfg_t cfg;

    /* Precomputed Q15 symmetric RRC matched-filter taps (31 taps). */
    int16_t  rrc_taps[GOES_DEMOD_RRC_TAPS];
    int16_t  fir_i[GOES_DEMOD_RRC_TAPS];
    int16_t  fir_q[GOES_DEMOD_RRC_TAPS];
    uint8_t  fir_pos;

    /* 1-pole DC blocker accumulators (Q15.10). */
    int32_t  dc_i;
    int32_t  dc_q;

    /* Optional fixed offset-tune NCO (Q32 phase). */
    uint32_t off_phase;
    int32_t  off_step;

    /* AGC state (Q8.8 gain, running envelope). */
    uint32_t agc_gain_q8;
    uint32_t agc_env_q8;

    /* 4-sample history after RRC for Farrow cubic interpolation. */
    int16_t  interp_i[4];
    int16_t  interp_q[4];

    /* Timing recovery state (Q8.24 samples per symbol / phase mu: ~0.02 ppm/LSB). */
    int32_t  omega_nom_q24;
    int32_t  omega_q24;
    int32_t  omega_min_q24;
    int32_t  omega_max_q24;
    int32_t  mu_q24;
    int32_t  ted_alpha_q24;
    int32_t  ted_beta_q24;

    /* TED history (previous symbol + Gardner midpoint). */
    int16_t  prev_i;
    int16_t  prev_q;
    int16_t  mid_i;
    int16_t  mid_q;
    bool     gardner_is_mid;

    /* Costas carrier recovery (Q32 phase & frequency per symbol/sample). */
    uint32_t costas_phase;
    int32_t  costas_freq;
    int32_t  costas_freq_max;
    int32_t  costas_alpha_acq;
    int32_t  costas_beta_acq;
    int32_t  costas_alpha_trk;
    int32_t  costas_beta_trk;
    bool     locked;

    /* Running SNR & constellation snapshot telemetry (integer accumulators). */
    uint32_t mean_abs_i_q8;
    uint32_t var_q_q8;
    uint64_t symbols_out;
    uint16_t const_decim;
    uint8_t  const_wr;
    goes_iq8_t constellation[GOES_DEMOD_CONSTELLATION_N];
} goes_demod_t;

goes_demod_cfg_t goes_demod_default_cfg(void);

/* Initialize demodulator and compute Q15 RRC taps & fixed-point loop gains. */
void goes_demod_init(goes_demod_t *d, const goes_demod_cfg_t *cfg);

/* Reset dynamic state (call on upstream sample_ring gap). */
void goes_demod_reset(goes_demod_t *d);

/* Switch Costas loop between wider acquisition bandwidth and narrow tracking. */
void goes_demod_set_locked(goes_demod_t *d, bool locked);

/*
 * Process n_iq unsigned 8-bit I/Q sample pairs (2 * n_iq bytes) and write
 * emitted BPSK soft symbols (int8_t in [-127, +127]) to out_syms (capacity
 * max_out). Returns number of symbols written.
 *
 * Pure integer/Q15 hot loop — zero floating-point operations.
 */
size_t goes_demod_process_iq(goes_demod_t *d,
                             const uint8_t *iq_u8, size_t n_iq,
                             int8_t *out_syms, size_t max_out);

/* Query telemetry snapshot (SNR dB, tracked carrier offset Hz, clock ppm). */
void goes_demod_get_stats(const goes_demod_t *d, goes_demod_stats_t *out);

/* Copy up to GOES_DEMOD_CONSTELLATION_N recent decimated (I, Q) points. */
size_t goes_demod_copy_constellation(const goes_demod_t *d,
                                     goes_iq8_t *out, size_t max_pts);

#ifdef __cplusplus
}
#endif
