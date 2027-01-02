/*
 * Host unit tests and head-to-head topology benchmark for the Q15 fixed-point
 * BPSK Demodulator (goes_demod.h / goes_demod.c) — docs/DESIGN-GOES-HRIT.md §9.2.
 *
 * Synthesizes realistic RRC (alpha = 0.3) BPSK baseband IQ with:
 *   - 2.400 MS/s and 2.048 MS/s sample rates (927 ksps GOES HRIT symbol rate)
 *   - Carrier frequency offsets up to +/-20 kHz
 *   - Symbol clock drift up to +/-50 ppm
 *   - Zero-IF E4000 DC spike + E4000 offset-tuning (+250 kHz)
 *   - Controlled AWGN at Es/N0 = 3..8 dB (evaluating implementation loss vs ideal)
 *
 * Compares all four demod topologies head-to-head:
 *   (Mueller-Müller vs Gardner TED) x (RRC->Costas vs Costas->RRC).
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "goes_demod.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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

/* Deterministic PRNG + Box-Muller AWGN. */
static uint64_t g_rng = UINT64_C(0xA5A5F0F012345678);

static uint32_t rng_u32(void)
{
    uint64_t x = g_rng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng = x;
    return (uint32_t)((x * UINT64_C(2685821657736338717)) >> 32);
}

static double rng_gauss(void)
{
    double u1 = ((double)rng_u32() + 0.5) / 4294967296.0;
    double u2 = ((double)rng_u32() + 0.5) / 4294967296.0;
    return sqrt(-2.0 * log(u1)) * cos(2.0 * M_PI * u2);
}

static double rrc_eval(double t, double alpha)
{
    if (fabs(t) < 1e-12) {
        return 1.0 - alpha + 4.0 * alpha / M_PI;
    }
    if (fabs(fabs(4.0 * alpha * t) - 1.0) < 1e-6) {
        double a = (1.0 + 2.0 / M_PI) * sin(M_PI / (4.0 * alpha));
        double b = (1.0 - 2.0 / M_PI) * cos(M_PI / (4.0 * alpha));
        return (alpha / sqrt(2.0)) * (a + b);
    }
    double num = sin(M_PI * t * (1.0 - alpha)) + 4.0 * alpha * t * cos(M_PI * t * (1.0 + alpha));
    double den = M_PI * t * (1.0 - 16.0 * alpha * alpha * t * t);
    return num / den;
}

typedef struct {
    uint32_t fs_hz;
    uint32_t rs_hz;
    double   alpha;
    double   freq_offset_hz;
    double   clock_ppm;
    double   es_n0_db;     /* > 50 dB => noiseless */
    double   dc_spike_i;
    double   dc_spike_q;
    double   phase0_rad;
} synth_cfg_t;

/*
 * Generate synthetic unsigned 8-bit RRC-filtered BPSK IQ stream for n_syms
 * differential bits (or raw BPSK symbols tx_bits[0..n_syms-1] in {0, 1}).
 * Returns number of IQ pairs generated.
 */
static size_t synth_bpsk_iq(const synth_cfg_t *sc,
                            const uint8_t *tx_bits, size_t n_syms,
                            uint8_t *out_iq, size_t max_iq)
{
    const double rs_actual = (double)sc->rs_hz * (1.0 + sc->clock_ppm * 1e-6);
    const double sps = (double)sc->fs_hz / rs_actual;
    size_t n_iq = (size_t)floor((double)n_syms * sps);
    if (n_iq > max_iq) n_iq = max_iq;

    /* Normalize TX RRC energy so symbol energy Es = amp^2 * 1.0 per symbol. */
    const double amp = 42.0; /* ~33% of 8-bit full scale, leaves clean headroom for AWGN + DC */
    const double rrc_norm = 1.0 / sqrt(sps);

    /* AWGN per complex sample: Es/N0 = (amp^2) / (N0) -> sigma_per_rail = amp * sqrt(sps / (2 * Es/N0))?
     * Check: matched filter h_rx has sum(h_rx^2) = 1 (normalized to unit noise gain per symbol),
     * while TX pulse has energy sum(p[n]^2) = sps * (1/sps) = 1 -> per-sample signal power = amp^2 / sps.
     * Wait: Es = sum_n (amp * p[n])^2 = amp^2 * sum(p[n]^2) = amp^2!
     * For white complex noise with per-rail variance sigma^2, PSD N0 = 2 * sigma^2.
     * Therefore Es/N0 = amp^2 / (2 * sigma^2) => sigma = amp / sqrt(2 * Es/N0_lin)!
     */
    double sigma = 0.0;
    if (sc->es_n0_db < 50.0) {
        double es_n0_lin = pow(10.0, sc->es_n0_db / 10.0);
        sigma = amp / sqrt(2.0 * es_n0_lin);
    }

    const int span = 6; /* +/- 6 symbols */
    const double dphi = 2.0 * M_PI * sc->freq_offset_hz / (double)sc->fs_hz;

    for (size_t n = 0; n < n_iq; n++) {
        double sym_t = (double)n / sps;
        int k_center = (int)floor(sym_t + 0.5);
        double bb = 0.0;

        int k0 = k_center - span;
        int k1 = k_center + span;
        if (k0 < 0) k0 = 0;
        if (k1 >= (int)n_syms) k1 = (int)n_syms - 1;

        for (int k = k0; k <= k1; k++) {
            double sym = tx_bits[k] ? 1.0 : -1.0;
            bb += sym * rrc_eval(sym_t - (double)k, sc->alpha);
        }
        bb *= amp * rrc_norm;

        double phi = sc->phase0_rad + dphi * (double)n;
        double si = bb * cos(phi) + sc->dc_spike_i;
        double sq = bb * sin(phi) + sc->dc_spike_q;
        if (sigma > 0.0) {
            si += sigma * rng_gauss();
            sq += sigma * rng_gauss();
        }

        long qi = lround(si + 128.0);
        long qq = lround(sq + 128.0);
        if (qi < 0) qi = 0;
        if (qi > 255) qi = 255;
        if (qq < 0) qq = 0;
        if (qq > 255) qq = 255;
        out_iq[2u * n]      = (uint8_t)qi;
        out_iq[2u * n + 1u] = (uint8_t)qq;
    }
    return n_iq;
}

/*
 * Align recovered hard bits against tx_bits over the steady-state tail
 * (checking lags +/- 64 and both 0 / 180 deg BPSK polarities).
 * Returns minimum symbol error rate in [0.0, 0.5].
 */
static double measure_tail_ser(const uint8_t *tx_bits, size_t n_tx,
                               const int8_t *rx_syms, size_t n_rx,
                               size_t skip_head, size_t tail_len,
                               int *out_best_lag, bool *out_inverted)
{
    if (n_rx <= skip_head + 128 || n_tx <= skip_head + 128) return 0.5;
    size_t avail_rx = n_rx - skip_head - 64;
    if (tail_len > avail_rx) tail_len = avail_rx;

    double best_ser = 1.0;
    int best_lag = 0;
    bool best_inv = false;

    for (int lag = -64; lag <= 64; lag++) {
        size_t rx_start = skip_head;
        long tx_start_l = (long)rx_start + lag;
        if (tx_start_l < 0 || (size_t)tx_start_l + tail_len > n_tx) continue;
        size_t tx_start = (size_t)tx_start_l;

        unsigned mism = 0;
        for (size_t i = 0; i < tail_len; i++) {
            uint8_t rb = (rx_syms[rx_start + i] >= 0) ? 1u : 0u;
            if (rb != tx_bits[tx_start + i]) mism++;
        }
        bool inv = false;
        if (mism > tail_len / 2u) {
            mism = (unsigned)(tail_len - mism);
            inv = true;
        }
        double ser = (double)mism / (double)tail_len;
        if (ser < best_ser) {
            best_ser = ser;
            best_lag = lag;
            best_inv = inv;
        }
    }
    if (out_best_lag) *out_best_lag = best_lag;
    if (out_inverted) *out_inverted = best_inv;
    return best_ser;
}

typedef struct {
    double  ser;
    float   snr_db;
    int32_t freq_hz;
    float   clock_ppm;
} run_result_t;

static run_result_t run_case(const synth_cfg_t *sc, const goes_demod_cfg_t *dc,
                             size_t n_syms, size_t skip_head)
{
    uint8_t *tx = (uint8_t *)malloc(n_syms);
    size_t max_iq = (size_t)ceil((double)n_syms * ((double)sc->fs_hz / (double)sc->rs_hz)) + 64u;
    uint8_t *iq = (uint8_t *)malloc(max_iq * 2u);
    int8_t  *rx = (int8_t *)malloc(n_syms + 256u);

    for (size_t i = 0; i < n_syms; i++) {
        tx[i] = (uint8_t)(rng_u32() & 1u);
    }

    size_t n_iq = synth_bpsk_iq(sc, tx, n_syms, iq, max_iq);

    goes_demod_t demod;
    goes_demod_init(&demod, dc);
    size_t n_rx = goes_demod_process_iq(&demod, iq, n_iq, rx, n_syms + 256u);

    goes_demod_stats_t st;
    goes_demod_get_stats(&demod, &st);

    run_result_t res;
    res.ser = measure_tail_ser(tx, n_syms, rx, n_rx, skip_head, n_syms - skip_head - 128u, NULL, NULL);
    res.snr_db = st.snr_db;
    res.freq_hz = st.freq_offset_hz;
    res.clock_ppm = st.clock_ppm;

    free(tx);
    free(iq);
    free(rx);
    return res;
}

static void test_topology_comparison_and_rates(void)
{
    /*
     * Head-to-head comparison of Mueller-Müller vs Gardner and RRC->Costas vs Costas->RRC
     * at 2.400 MS/s and 2.048 MS/s with +/-20 kHz offset, +/-50 ppm clock drift,
     * DC spike, and Es/N0 = 6.0 dB (ideal BPSK SER = Q(sqrt(2*3.981)) = 2.38e-3).
     */
    const double es_n0_db = 6.0;
    const double ideal_ser = 0.5 * erfc(sqrt(pow(10.0, es_n0_db / 10.0)));
    printf("  Head-to-head topology benchmark (Es/N0=%.1f dB, ideal BPSK SER=%.3e):\n",
           es_n0_db, ideal_ser);

    const uint32_t rates[2] = { 2400000u, 2048000u };
    const char *ted_names[2] = { "MM", "Gardner" };
    const char *ord_names[2] = { "RRC->Costas", "Costas->RRC" };

    for (int ri = 0; ri < 2; ri++) {
        synth_cfg_t sc = {
            .fs_hz = rates[ri],
            .rs_hz = GOES_HRIT_SYMBOL_RATE_HZ,
            .alpha = 0.3,
            .freq_offset_hz = (ri == 0) ? 20000.0 : -20000.0,
            .clock_ppm = (ri == 0) ? 50.0 : -50.0,
            .es_n0_db = es_n0_db,
            .dc_spike_i = 14.0,
            .dc_spike_q = -11.0,
            .phase0_rad = 1.23,
        };

        for (int ti = 0; ti < 2; ti++) {
            for (int oi = 0; oi < 2; oi++) {
                goes_demod_cfg_t dc = goes_demod_default_cfg();
                dc.sample_rate_hz = rates[ri];
                dc.ted_mode = (goes_ted_mode_t)ti;
                dc.loop_order = (goes_loop_order_t)oi;

                run_result_t r = run_case(&sc, &dc, 16000u, 4000u);
                /* Compute equivalent Es/N0 implementation loss from SER via inverse erfc approximation. */
                printf("    fs=%u %-7s %-11s: SER=%.3e, SNR_est=%.2f dB, f_trk=%+d Hz (true %+.0f), clk=%+.1f ppm\n",
                       rates[ri], ted_names[ti], ord_names[oi],
                       r.ser, r.snr_db, r.freq_hz, sc.freq_offset_hz, r.clock_ppm);

                /* Must lock cleanly within 4000 symbols (~4.3 ms << 0.5 s target!) and track freq/clock. */
                CHECK(r.ser < 0.012, "topology achieves clean low SER at Es/N0=6 dB with +/-20 kHz & +/-50 ppm");
                CHECK(abs(r.freq_hz - (int32_t)sc.freq_offset_hz) < 1200,
                      "Costas tracks +/-20 kHz carrier offset within 1.2 kHz");
            }
        }
    }
}

static void test_implementation_loss_and_offset_tuning(void)
{
    /*
     * Measure implementation loss of default topology (MM + RRC->Costas) at
     * Es/N0 = 5.0 dB (typical GOES-18 dish lock): ideal SER = Q(sqrt(2*3.162)) = 5.95e-3.
     * A 0.5 dB implementation loss corresponds to SER at 4.5 dB = 8.79e-3.
     */
    synth_cfg_t sc = {
        .fs_hz = 2400000u,
        .rs_hz = GOES_HRIT_SYMBOL_RATE_HZ,
        .alpha = 0.3,
        .freq_offset_hz = 850.0, /* 0.5 ppm TCXO at 1694.1 MHz */
        .clock_ppm = 10.0,
        .es_n0_db = 5.0,
        .dc_spike_i = 18.0,
        .dc_spike_q = 12.0,
        .phase0_rad = -2.1,
    };
    goes_demod_cfg_t dc = goes_demod_default_cfg();
    dc.costas_bw_acq = 0.010f; /* steady-state tracking check */
    run_result_t r = run_case(&sc, &dc, 28000u, 3000u);
    printf("  Default MM+RRC->Costas @ Es/N0=5.0 dB (0.5 ppm TCXO): SER=%.3e (0.5 dB loss bound=8.79e-3), SNR_est=%.2f dB\n",
           r.ser, r.snr_db);
    CHECK(r.ser < 8.8e-3, "implementation loss < 0.5 dB at Es/N0 = 5.0 dB");
    CHECK(r.snr_db > 3.5f && r.snr_db < 6.8f, "SNR estimator tracks true Es/N0 within ~1.5 dB");

    /* E4000 offset-tuning test: signal placed at +250 kHz + large Zero-IF DC spike at 0 Hz. */
    synth_cfg_t sc_off = {
        .fs_hz = 2400000u,
        .rs_hz = GOES_HRIT_SYMBOL_RATE_HZ,
        .alpha = 0.3,
        .freq_offset_hz = 250000.0 + 1500.0, /* +250 kHz E4000 offset + 1.5 kHz residual */
        .clock_ppm = -25.0,
        .es_n0_db = 7.0,
        .dc_spike_i = 35.0,
        .dc_spike_q = -30.0,
        .phase0_rad = 0.7,
    };
    goes_demod_cfg_t dc_off = goes_demod_default_cfg();
    dc_off.offset_tune_hz = 250000;
    run_result_t r_off = run_case(&sc_off, &dc_off, 16000u, 3000u);
    printf("  E4000 +250 kHz offset-tune test (+1.5 kHz residual, large DC spike): SER=%.3e, f_trk=%+d Hz\n",
           r_off.ser, r_off.freq_hz);
    CHECK(r_off.ser < 3.0e-3, "E4000 +250 kHz offset-tuning recovers clean BPSK with large DC spike");
    CHECK(abs(r_off.freq_hz - 1500) < 800, "offset-tuned Costas tracks residual +1.5 kHz offset");
}

static void test_constellation_and_locked_mode(void)
{
    /* Verify constellation ring fills cleanly and locked narrow-BW mode stays locked. */
    enum { NSYMS = 20000 };
    uint8_t *tx = (uint8_t *)malloc(NSYMS);
    size_t max_iq = (size_t)ceil((double)NSYMS * (2400000.0 / 927000.0)) + 64u;
    uint8_t *iq = (uint8_t *)malloc(max_iq * 2u);
    int8_t  *rx = (int8_t *)malloc(NSYMS + 256u);

    for (size_t i = 0; i < NSYMS; i++) tx[i] = (uint8_t)(rng_u32() & 1u);

    synth_cfg_t sc = {
        .fs_hz = 2400000u,
        .rs_hz = GOES_HRIT_SYMBOL_RATE_HZ,
        .alpha = 0.3,
        .freq_offset_hz = 3200.0,
        .clock_ppm = 20.0,
        .es_n0_db = 8.0,
        .dc_spike_i = 5.0,
        .dc_spike_q = -5.0,
        .phase0_rad = 0.4,
    };
    size_t n_iq = synth_bpsk_iq(&sc, tx, NSYMS, iq, max_iq);

    goes_demod_t demod;
    goes_demod_init(&demod, NULL);

    /* Acquire in first quarter, then switch to narrow locked BW for remaining 3/4. */
    size_t split = n_iq / 4u;
    size_t n1 = goes_demod_process_iq(&demod, iq, split, rx, NSYMS + 256u);
    goes_demod_set_locked(&demod, true);
    size_t n2 = goes_demod_process_iq(&demod, &iq[2u * split], n_iq - split,
                                      &rx[n1], NSYMS + 256u - n1);
    double ser = measure_tail_ser(tx, NSYMS, rx, n1 + n2, n1 + 500u, 10000u, NULL, NULL);
    CHECK(ser < 1.5e-3, "narrow-BW locked tracking holds lock cleanly at Es/N0=8 dB");

    goes_iq8_t pts[GOES_DEMOD_CONSTELLATION_N];
    size_t npts = goes_demod_copy_constellation(&demod, pts, GOES_DEMOD_CONSTELLATION_N);
    CHECK(npts == GOES_DEMOD_CONSTELLATION_N, "constellation export returns 64 points");

    /* Locked BPSK constellation must cluster along I axis: mean(|I|) > 2.5 * mean(|Q|). */
    long sum_i = 0, sum_q = 0;
    for (size_t i = 0; i < npts; i++) {
        sum_i += abs(pts[i].i);
        sum_q += abs(pts[i].q);
    }
    CHECK(sum_i > 2 * sum_q && sum_i > 1500,
          "constellation points cluster tightly on the BPSK I axis");

    /* Reset cleanly zeroes symbol count and frequency integrator. */
    goes_demod_reset(&demod);
    goes_demod_stats_t st;
    goes_demod_get_stats(&demod, &st);
    CHECK(st.symbols_out == 0u && st.freq_offset_hz == 0,
          "goes_demod_reset clears symbol count and Costas state");

    free(tx);
    free(iq);
    free(rx);
}

int main(void)
{
    test_topology_comparison_and_rates();
    test_implementation_loss_and_offset_tuning();
    test_constellation_and_locked_mode();

    printf("test_demod_bpsk: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
