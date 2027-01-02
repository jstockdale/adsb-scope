#include "goes_demod.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/*
 * 256-entry Q15 sine table over [0, 2*pi): k_sin256[k] = round(32767 * sin(2*pi*k/256)).
 * Paired with 4-bit linear interpolation in sincos_q15() for <-70 dB SFDR in 512 B flash.
 */
static const int16_t k_sin256[256] = {
         0,    804,   1608,   2410,   3212,   4011,   4808,   5602,
      6393,   7179,   7962,   8739,   9512,  10278,  11039,  11793,
     12539,  13279,  14010,  14732,  15446,  16151,  16846,  17530,
     18204,  18868,  19519,  20159,  20787,  21403,  22005,  22594,
     23170,  23731,  24279,  24811,  25329,  25832,  26319,  26790,
     27245,  27683,  28105,  28510,  28898,  29268,  29621,  29956,
     30273,  30571,  30852,  31113,  31356,  31580,  31785,  31971,
     32137,  32285,  32412,  32521,  32609,  32678,  32728,  32757,
     32767,  32757,  32728,  32678,  32609,  32521,  32412,  32285,
     32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,
     30273,  29956,  29621,  29268,  28898,  28510,  28105,  27683,
     27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,
     23170,  22594,  22005,  21403,  20787,  20159,  19519,  18868,
     18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
     12539,  11793,  11039,  10278,   9512,   8739,   7962,   7179,
      6393,   5602,   4808,   4011,   3212,   2410,   1608,    804,
         0,   -804,  -1608,  -2410,  -3212,  -4011,  -4808,  -5602,
     -6393,  -7179,  -7962,  -8739,  -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530,
    -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790,
    -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971,
    -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285,
    -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683,
    -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868,
    -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278,  -9512,  -8739,  -7962,  -7179,
     -6393,  -5602,  -4808,  -4011,  -3212,  -2410,  -1608,   -804,
};

static inline int16_t sat16(int32_t x)
{
    if (x > 32767) return 32767;
    if (x < -32767) return -32767;
    return (int16_t)x;
}

static inline int8_t sat8_sym(int32_t x)
{
    if (x > 127) return 127;
    if (x < -127) return -127;
    return (int8_t)x;
}

static inline void sincos_q15(uint32_t phase, int16_t *out_cos, int16_t *out_sin)
{
    uint32_t idx  = phase >> 24;
    int32_t  frac = (int32_t)((phase >> 16) & 0xFFu);

    int32_t s0 = k_sin256[idx];
    int32_t s1 = k_sin256[(idx + 1u) & 255u];
    *out_sin = (int16_t)(s0 + (((s1 - s0) * frac) >> 8));

    uint32_t cidx = (idx + 64u) & 255u;
    int32_t c0 = k_sin256[cidx];
    int32_t c1 = k_sin256[(cidx + 1u) & 255u];
    *out_cos = (int16_t)(c0 + (((c1 - c0) * frac) >> 8));
}

/* Complex derotation by exp(-j * phase): (I + jQ) * (cos - j*sin). */
static inline void derotate_q15(int16_t in_i, int16_t in_q, uint32_t phase,
                                int16_t *out_i, int16_t *out_q)
{
    int16_t c = 0, s = 0;
    sincos_q15(phase, &c, &s);
    int32_t ri = ((int32_t)in_i * (int32_t)c + (int32_t)in_q * (int32_t)s) >> 15;
    int32_t rq = ((int32_t)in_q * (int32_t)c - (int32_t)in_i * (int32_t)s) >> 15;
    *out_i = sat16(ri);
    *out_q = sat16(rq);
}

/*
 * 4-point Farrow cubic Lagrange interpolator on y[0..3] at fractional offset
 * mu_q15 in [0, 32767] between y[1] (mu=0) and y[2] (mu=1).
 * Uses exact integer multiply-shift for /6 (10923 / 65536 = 1/6.000).
 */
static inline int16_t farrow_cubic_q15(const int16_t y[4], int32_t mu_q15)
{
    int32_t y0 = y[0], y1 = y[1], y2 = y[2], y3 = y[3];
    int32_t c0 = y1;
    int32_t n1 = -2 * y0 - 3 * y1 + 6 * y2 - y3;
    int32_t c1 = (n1 * 10923) >> 16;
    int32_t c2 = (y0 - 2 * y1 + y2) >> 1;
    int32_t n3 = -y0 + 3 * y1 - 3 * y2 + y3;
    int32_t c3 = (n3 * 10923) >> 16;

    int32_t acc = ((c3 * mu_q15) >> 15) + c2;
    acc = ((acc * mu_q15) >> 15) + c1;
    acc = ((acc * mu_q15) >> 15) + c0;
    return sat16(acc);
}

static void compute_rrc_taps(int16_t taps[GOES_DEMOD_RRC_TAPS],
                             double sps, double alpha)
{
    double h[GOES_DEMOD_RRC_TAPS];
    const int half = (int)(GOES_DEMOD_RRC_TAPS / 2u);
    double sum = 0.0;

    for (int n = 0; n < (int)GOES_DEMOD_RRC_TAPS; n++) {
        double t = (double)(n - half) / sps;
        double v;
        if (fabs(t) < 1e-12) {
            v = 1.0 - alpha + (4.0 * alpha / M_PI);
        } else if (alpha > 1e-6 && fabs(fabs(4.0 * alpha * t) - 1.0) < 1e-6) {
            double a = (1.0 + 2.0 / M_PI) * sin(M_PI / (4.0 * alpha));
            double b = (1.0 - 2.0 / M_PI) * cos(M_PI / (4.0 * alpha));
            v = (alpha / sqrt(2.0)) * (a + b);
        } else {
            double num = sin(M_PI * t * (1.0 - alpha)) +
                         4.0 * alpha * t * cos(M_PI * t * (1.0 + alpha));
            double den = M_PI * t * (1.0 - 16.0 * alpha * alpha * t * t);
            v = num / den;
        }
        h[n] = v;
        sum += v;
    }

    if (fabs(sum) < 1e-9) sum = 1.0;
    for (int n = 0; n < (int)GOES_DEMOD_RRC_TAPS; n++) {
        long q = lround((h[n] / sum) * 32767.0);
        taps[n] = sat16((int32_t)q);
    }
}

/* Compute critically-damped (zeta = 0.707) 2nd-order loop alpha & beta. */
static void compute_loop_gains(double bn_ts, double *out_alpha, double *out_beta)
{
    const double zeta = 0.7071067811865475;
    double denom = 1.0 + 2.0 * zeta * bn_ts + bn_ts * bn_ts;
    *out_alpha = (4.0 * zeta * bn_ts) / denom;
    *out_beta  = (4.0 * bn_ts * bn_ts) / denom;
}

goes_demod_cfg_t goes_demod_default_cfg(void)
{
    goes_demod_cfg_t cfg;
    cfg.sample_rate_hz = GOES_HRIT_DEFAULT_FS_HZ;
    cfg.symbol_rate_hz = GOES_HRIT_SYMBOL_RATE_HZ;
    cfg.rrc_alpha      = 0.3f;
    cfg.offset_tune_hz = 0;
    cfg.max_freq_hz    = 30000;
    cfg.costas_bw_acq  = 0.025f;
    cfg.costas_bw_trk  = 0.006f;
    cfg.ted_bw         = 0.002f;
    cfg.ted_mode       = GOES_TED_MM;
    cfg.loop_order     = GOES_ORDER_RRC_COSTAS;
    cfg.dc_block       = true;
    return cfg;
}

void goes_demod_init(goes_demod_t *d, const goes_demod_cfg_t *cfg)
{
    if (!d) return;
    memset(d, 0, sizeof(*d));
    d->cfg = cfg ? *cfg : goes_demod_default_cfg();

    if (d->cfg.sample_rate_hz == 0u) d->cfg.sample_rate_hz = GOES_HRIT_DEFAULT_FS_HZ;
    if (d->cfg.symbol_rate_hz == 0u) d->cfg.symbol_rate_hz = GOES_HRIT_SYMBOL_RATE_HZ;
    if (d->cfg.rrc_alpha < 0.05f || d->cfg.rrc_alpha > 1.0f) d->cfg.rrc_alpha = 0.3f;
    if (d->cfg.max_freq_hz <= 0) d->cfg.max_freq_hz = 30000;

    double sps = (double)d->cfg.sample_rate_hz / (double)d->cfg.symbol_rate_hz;
    if (sps < 2.0) sps = 2.0;

    compute_rrc_taps(d->rrc_taps, sps, (double)d->cfg.rrc_alpha);

    /* Offset-tune NCO step: derotate_q15 multiplies by exp(-j*phase), so positive step mixes +offset_tune_hz down to DC. */
    double off_norm = (double)d->cfg.offset_tune_hz / (double)d->cfg.sample_rate_hz;
    d->off_step = (int32_t)llround(off_norm * 4294967296.0);

    /* Timing loop parameters in Q8.24 samples/symbol (+/- 250 ppm clamp: ~0.02 ppm/LSB). */
    d->omega_nom_q24 = (int32_t)llround(sps * 16777216.0);
    int32_t span = (int32_t)llround(sps * 0.00025 * 16777216.0);
    if (span < 256) span = 256;
    d->omega_min_q24 = d->omega_nom_q24 - span;
    d->omega_max_q24 = d->omega_nom_q24 + span;

    double ta = 0.0, tb = 0.0;
    compute_loop_gains((double)d->cfg.ted_bw, &ta, &tb);
    /* TED error is normalized to ~[-1, +1] in Q13 (8192 = 1.0); scale to Q8.24 samples. */
    d->ted_alpha_q24 = (int32_t)llround(ta * sps * 16777216.0);
    d->ted_beta_q24  = (int32_t)llround(tb * sps * 16777216.0);

    /*
     * Costas loop gains:
     *   - RRC->Costas runs NCO at symbol rate (phase_step = rad/sym).
     *   - Costas->RRC runs NCO at sample rate (phase_step = rad/sample, updated at symbol rate).
     * Error e = sign(I) * Q normalized to ~Q13 (8192 = 1 rad).
     * Scaling by (2^32 / (2*pi)) converts radians -> Q32 phase units.
     */
    double rad_to_q32 = 4294967296.0 / (2.0 * M_PI);
    double ca_a = 0.0, cb_a = 0.0, ca_t = 0.0, cb_t = 0.0;
    compute_loop_gains((double)d->cfg.costas_bw_acq, &ca_a, &cb_a);
    compute_loop_gains((double)d->cfg.costas_bw_trk, &ca_t, &cb_t);

    if (d->cfg.loop_order == GOES_ORDER_RRC_COSTAS) {
        d->costas_alpha_acq = (int32_t)llround(ca_a * rad_to_q32);
        d->costas_beta_acq  = (int32_t)llround(cb_a * rad_to_q32);
        d->costas_alpha_trk = (int32_t)llround(ca_t * rad_to_q32);
        d->costas_beta_trk  = (int32_t)llround(cb_t * rad_to_q32);
        d->costas_freq_max  = (int32_t)llround(((double)d->cfg.max_freq_hz / (double)d->cfg.symbol_rate_hz) * 4294967296.0);
    } else {
        /* Costas->RRC (goestools topology): sample-rate Costas NCO + PED ahead of RRC
         * (zero transport delay); scale loop bandwidth from symbol rate to sample rate. */
        double ca_s = 0.0, cb_s = 0.0, ca_st = 0.0, cb_st = 0.0;
        compute_loop_gains((double)d->cfg.costas_bw_acq / sps, &ca_s, &cb_s);
        compute_loop_gains((double)d->cfg.costas_bw_trk / sps, &ca_st, &cb_st);
        d->costas_alpha_acq = (int32_t)llround(ca_s * rad_to_q32);
        d->costas_beta_acq  = (int32_t)llround(cb_s * rad_to_q32);
        d->costas_alpha_trk = (int32_t)llround(ca_st * rad_to_q32);
        d->costas_beta_trk  = (int32_t)llround(cb_st * rad_to_q32);
        d->costas_freq_max  = (int32_t)llround(((double)d->cfg.max_freq_hz / (double)d->cfg.sample_rate_hz) * 4294967296.0);
    }

    goes_demod_reset(d);
}

void goes_demod_reset(goes_demod_t *d)
{
    if (!d) return;
    memset(d->fir_i, 0, sizeof(d->fir_i));
    memset(d->fir_q, 0, sizeof(d->fir_q));
    d->fir_pos = 0u;
    d->dc_i = 0;
    d->dc_q = 0;
    d->off_phase = 0u;
    d->agc_gain_q8 = 256u;
    d->agc_env_q8 = 8192u << 8;
    memset(d->interp_i, 0, sizeof(d->interp_i));
    memset(d->interp_q, 0, sizeof(d->interp_q));
    d->omega_q24 = d->omega_nom_q24;
    d->mu_q24 = 0;
    d->prev_i = 0;
    d->prev_q = 0;
    d->mid_i = 0;
    d->mid_q = 0;
    d->gardner_is_mid = false;
    d->costas_phase = 0u;
    d->costas_freq = 0;
    d->locked = false;
    d->mean_abs_i_q8 = 8192u << 8;
    d->var_q_q8 = 1024u << 8;
    d->symbols_out = 0u;
    d->const_decim = 0u;
    d->const_wr = 0u;
    memset(d->constellation, 0, sizeof(d->constellation));
}

void goes_demod_set_locked(goes_demod_t *d, bool locked)
{
    if (!d) return;
    d->locked = locked;
}

/* Folded 31-tap symmetric RRC FIR: 16 multiplies per I/Q sample. */
static inline void rrc_push_and_eval(goes_demod_t *d, int16_t xi, int16_t xq,
                                     int16_t *yi, int16_t *yq)
{
    const uint32_t N = GOES_DEMOD_RRC_TAPS;
    uint32_t pos = d->fir_pos;
    d->fir_i[pos] = xi;
    d->fir_q[pos] = xq;

    /* Newest sample is at pos, oldest at (pos+1)%N; exact center is (pos+16)%N. */
    uint32_t mid = (pos + 16u) % N;
    int32_t acc_i = (int32_t)d->rrc_taps[15] * (int32_t)d->fir_i[mid];
    int32_t acc_q = (int32_t)d->rrc_taps[15] * (int32_t)d->fir_q[mid];

    for (uint32_t k = 0u; k < 15u; k++) {
        uint32_t a = (pos + N - k) % N;
        uint32_t b = (pos + 1u + k) % N;
        int32_t tap = (int32_t)d->rrc_taps[k];
        acc_i += tap * ((int32_t)d->fir_i[a] + (int32_t)d->fir_i[b]);
        acc_q += tap * ((int32_t)d->fir_q[a] + (int32_t)d->fir_q[b]);
    }

    d->fir_pos = (uint8_t)((pos + 1u) % N);
    *yi = sat16(acc_i >> 15);
    *yq = sat16(acc_q >> 15);
}

static inline void costas_update(goes_demod_t *d, int16_t si, int16_t sq)
{
    /*
     * BPSK Costas phase error detector: e = sign(I) * Q, normalized by
     * AGC target (8192 = Q13 unit amplitude). Positive e => NCO phase behind.
     */
    int32_t err_q13 = (si >= 0) ? (int32_t)sq : -(int32_t)sq;
    if (err_q13 > 8192) err_q13 = 8192;
    if (err_q13 < -8192) err_q13 = -8192;

    int32_t alpha = d->locked ? d->costas_alpha_trk : d->costas_alpha_acq;
    int32_t beta  = d->locked ? d->costas_beta_trk  : d->costas_beta_acq;

    int32_t df = (int32_t)(((int64_t)err_q13 * (int64_t)beta  + 4096) >> 13);
    int32_t dp = (int32_t)(((int64_t)err_q13 * (int64_t)alpha + 4096) >> 13);

    int32_t nf = d->costas_freq + df;
    if (nf > d->costas_freq_max) nf = d->costas_freq_max;
    if (nf < -d->costas_freq_max) nf = -d->costas_freq_max;
    d->costas_freq = nf;
    d->costas_phase += (uint32_t)(nf + dp);
}

static inline void timing_update(goes_demod_t *d, int32_t ted_q13)
{
    if (ted_q13 > 8192) ted_q13 = 8192;
    if (ted_q13 < -8192) ted_q13 = -8192;

    int32_t dw = (int32_t)(((int64_t)ted_q13 * (int64_t)d->ted_beta_q24  + 4096) >> 13);
    int32_t dm = (int32_t)(((int64_t)ted_q13 * (int64_t)d->ted_alpha_q24 + 4096) >> 13);

    int32_t nw = d->omega_q24 + dw;
    if (nw > d->omega_max_q24) nw = d->omega_max_q24;
    if (nw < d->omega_min_q24) nw = d->omega_min_q24;
    d->omega_q24 = nw;
    d->mu_q24 += dm;
}

size_t goes_demod_process_iq(goes_demod_t *d,
                             const uint8_t *iq_u8, size_t n_iq,
                             int8_t *out_syms, size_t max_out)
{
    if (!d || (!iq_u8 && n_iq > 0u)) return 0;

    size_t produced = 0;
    const bool do_offset = (d->off_step != 0);
    const bool pre_costas = (d->cfg.loop_order == GOES_ORDER_COSTAS_RRC);
    const bool use_gardner = (d->cfg.ted_mode == GOES_TED_GARDNER);

    for (size_t n = 0; n < n_iq; n++) {
        /* 1. Unpack unsigned 8-bit IQ symmetrically to Q15. */
        int32_t xi = ((int32_t)iq_u8[2u * n] - 128) * 256 + 128;
        int32_t xq = ((int32_t)iq_u8[2u * n + 1u] - 128) * 256 + 128;

        /* 2. 1-pole IIR DC spike blocker (~373 Hz corner at 2.4 MS/s). */
        if (d->cfg.dc_block) {
            int32_t mi = d->dc_i >> 10;
            int32_t mq = d->dc_q >> 10;
            d->dc_i += (xi - mi);
            d->dc_q += (xq - mq);
            xi -= mi;
            xq -= mq;
        }

        int16_t si = sat16(xi);
        int16_t sq = sat16(xq);

        /* 3. Optional E4000 offset-tune NCO mix to baseband. */
        if (do_offset) {
            int16_t oi = 0, oq = 0;
            derotate_q15(si, sq, d->off_phase, &oi, &oq);
            d->off_phase += (uint32_t)d->off_step;
            si = oi;
            sq = oq;
        }

        /* 4. Slow power-tracking AGC targeting Q15 RMS = 8192 (0x2000). */
        int32_t gi = ((int32_t)si * (int32_t)d->agc_gain_q8) >> 8;
        int32_t gq = ((int32_t)sq * (int32_t)d->agc_gain_q8) >> 8;
        si = sat16(gi);
        sq = sat16(gq);

        uint32_t abs_sum = (uint32_t)((si < 0 ? -si : si) + (sq < 0 ? -sq : sq));
        d->agc_env_q8 += (abs_sum - (d->agc_env_q8 >> 8));
        if ((n & 15u) == 0u) {
            uint32_t env = d->agc_env_q8 >> 8;
            /* Target |I|+|Q| mean ~ 9200 -> Q15 RMS ~ 8192. */
            if (env > 9600u && d->agc_gain_q8 > 16u) {
                uint32_t step = d->agc_gain_q8 >> 6;
                d->agc_gain_q8 -= (step > 0u ? step : 1u);
            } else if (env < 8800u && d->agc_gain_q8 < 16384u) {
                uint32_t step = d->agc_gain_q8 >> 6;
                d->agc_gain_q8 += (step > 0u ? step : 1u);
            }
        }

        /* 5a. Costas->RRC ordering (goestools): zero-delay sample-rate Costas ahead of RRC. */
        if (pre_costas) {
            int16_t ci = 0, cq = 0;
            derotate_q15(si, sq, d->costas_phase, &ci, &cq);
            costas_update(d, ci, cq);
            si = ci;
            sq = cq;
        }

        /* 5b. 31-tap symmetric RRC matched filter. */
        int16_t fi = 0, fq = 0;
        rrc_push_and_eval(d, si, sq, &fi, &fq);

        /* Shift 4-sample cubic interpolator delay line. */
        d->interp_i[0] = d->interp_i[1];
        d->interp_i[1] = d->interp_i[2];
        d->interp_i[2] = d->interp_i[3];
        d->interp_i[3] = fi;

        d->interp_q[0] = d->interp_q[1];
        d->interp_q[1] = d->interp_q[2];
        d->interp_q[2] = d->interp_q[3];
        d->interp_q[3] = fq;

        /* 6. Fractional timing strobe: fire whenever mu_q24 < 16777216 (1.0 sample). */
        while (d->mu_q24 < 16777216) {
            int32_t mu_clamped = d->mu_q24;
            if (mu_clamped < 0) mu_clamped = 0;
            int32_t mu_q15 = mu_clamped >> 9;

            int16_t yi = farrow_cubic_q15(d->interp_i, mu_q15);
            int16_t yq = farrow_cubic_q15(d->interp_q, mu_q15);

            if (use_gardner) {
                /*
                 * Gardner TED evaluates at 2x symbol rate:
                 *   gardner_is_mid == true  -> half-symbol midpoint (mid_i, mid_q)
                 *   gardner_is_mid == false -> on-time symbol (yi, yq)
                 * Note: Gardner TED is carrier-phase invariant, so it runs on
                 * the pre-Costas complex samples cleanly before derotation!
                 */
                if (d->gardner_is_mid) {
                    d->mid_i = yi;
                    d->mid_q = yq;
                    d->gardner_is_mid = false;
                    d->mu_q24 += (d->omega_q24 >> 1);
                    continue;
                }

                /* On-time symbol: compute Gardner error in Q13 (early => >0). */
                int32_t di = (int32_t)d->prev_i - (int32_t)yi;
                int32_t dq = (int32_t)d->prev_q - (int32_t)yq;
                int32_t ted_q13 = (int32_t)(((int64_t)d->mid_i * di + (int64_t)d->mid_q * dq) >> 13);
                d->prev_i = yi;
                d->prev_q = yq;
                d->gardner_is_mid = true;

                /* Derotate symbol & update symbol-rate Costas if RRC->Costas ordering. */
                int16_t sym_i = yi, sym_q = yq;
                if (!pre_costas) {
                    derotate_q15(yi, yq, d->costas_phase, &sym_i, &sym_q);
                    costas_update(d, sym_i, sym_q);
                }

                timing_update(d, ted_q13);
                d->mu_q24 += (d->omega_q24 - (d->omega_q24 >> 1));

                /* Emit soft symbol & update telemetry. */
                int8_t soft_i = sat8_sym(((int32_t)sym_i * 64) >> 13);
                int8_t soft_q = sat8_sym(((int32_t)sym_q * 64) >> 13);
                if (out_syms && produced < max_out) {
                    out_syms[produced++] = soft_i;
                }
                d->symbols_out++;

                uint32_t ai = (uint32_t)(sym_i < 0 ? -sym_i : sym_i);
                uint32_t q2 = (uint32_t)(((int32_t)sym_q * (int32_t)sym_q) >> 8);
                d->mean_abs_i_q8 += (ai - (d->mean_abs_i_q8 >> 8));
                d->var_q_q8      += (q2 - (d->var_q_q8 >> 8));
                if ((++d->const_decim & 255u) == 0u) {
                    d->constellation[d->const_wr].i = soft_i;
                    d->constellation[d->const_wr].q = soft_q;
                    d->const_wr = (uint8_t)((d->const_wr + 1u) & (GOES_DEMOD_CONSTELLATION_N - 1u));
                }
            } else {
                /*
                 * Mueller-Müller TED runs at 1x symbol rate on Costas-derotated I:
                 *   e_MM = sign(I_{k-1}) * I_k - sign(I_k) * I_{k-1}
                 * Early => e_MM > 0 => increase mu.
                 */
                int16_t sym_i = yi, sym_q = yq;
                if (!pre_costas) {
                    derotate_q15(yi, yq, d->costas_phase, &sym_i, &sym_q);
                    costas_update(d, sym_i, sym_q);
                }

                int32_t s_prev = (d->prev_i >= 0) ? 1 : -1;
                int32_t s_curr = (sym_i >= 0) ? 1 : -1;
                int32_t ted_q13 = (s_prev * (int32_t)sym_i) - (s_curr * (int32_t)d->prev_i);
                d->prev_i = sym_i;
                d->prev_q = sym_q;

                timing_update(d, ted_q13);
                d->mu_q24 += d->omega_q24;

                int8_t soft_i = sat8_sym(((int32_t)sym_i * 64) >> 13);
                int8_t soft_q = sat8_sym(((int32_t)sym_q * 64) >> 13);
                if (out_syms && produced < max_out) {
                    out_syms[produced++] = soft_i;
                }
                d->symbols_out++;

                uint32_t ai = (uint32_t)(sym_i < 0 ? -sym_i : sym_i);
                uint32_t q2 = (uint32_t)(((int32_t)sym_q * (int32_t)sym_q) >> 8);
                d->mean_abs_i_q8 += (ai - (d->mean_abs_i_q8 >> 8));
                d->var_q_q8      += (q2 - (d->var_q_q8 >> 8));
                if ((++d->const_decim & 255u) == 0u) {
                    d->constellation[d->const_wr].i = soft_i;
                    d->constellation[d->const_wr].q = soft_q;
                    d->const_wr = (uint8_t)((d->const_wr + 1u) & (GOES_DEMOD_CONSTELLATION_N - 1u));
                }
            }
        }

        d->mu_q24 -= 16777216;
    }

    return produced;
}

void goes_demod_get_stats(const goes_demod_t *d, goes_demod_stats_t *out)
{
    if (!d || !out) return;
    memset(out, 0, sizeof(*out));

    double mu_i = (double)(d->mean_abs_i_q8 >> 8);
    /* var_q_q8 accumulates (sym_q^2 >> 8) with 256-sample EMA -> E[Q^2] = var_q_q8. */
    double var_q = (double)d->var_q_q8;
    if (var_q < 1.0) var_q = 1.0;
    /* For BPSK locked on I: Es = mu_i^2, N0/2 = var_q -> Es/N0 = mu_i^2 / (2 * var_q). */
    double es_n0 = (mu_i * mu_i) / (2.0 * var_q);
    out->snr_db = (es_n0 > 1e-4) ? (float)(10.0 * log10(es_n0)) : -40.0f;

    double rate_hz = (d->cfg.loop_order == GOES_ORDER_RRC_COSTAS)
                         ? (double)d->cfg.symbol_rate_hz
                         : (double)d->cfg.sample_rate_hz;
    out->freq_offset_hz = (int32_t)llround(((double)d->costas_freq / 4294967296.0) * rate_hz);
    out->clock_ppm = (float)(((double)(d->omega_nom_q24 - d->omega_q24) / (double)d->omega_nom_q24) * 1e6);
    out->agc_gain_q8 = d->agc_gain_q8;
    out->symbols_out = d->symbols_out;
}

size_t goes_demod_copy_constellation(const goes_demod_t *d,
                                     goes_iq8_t *out, size_t max_pts)
{
    if (!d || !out || max_pts == 0u) return 0;
    size_t n = (max_pts < GOES_DEMOD_CONSTELLATION_N) ? max_pts : GOES_DEMOD_CONSTELLATION_N;
    for (size_t i = 0; i < n; i++) {
        uint8_t idx = (uint8_t)((d->const_wr + GOES_DEMOD_CONSTELLATION_N - n + i) &
                                (GOES_DEMOD_CONSTELLATION_N - 1u));
        out[i] = d->constellation[idx];
    }
    return n;
}
