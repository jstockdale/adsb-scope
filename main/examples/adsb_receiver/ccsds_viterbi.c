#include "ccsds_viterbi.h"

#include <string.h>

/*
 * Precomputed expected output bit pairs (c1 << 1) | c2 for the 32 even
 * predecessor butterfly entries reg00 = (0 << 6) | (2 * j), j = 0..31,
 * under G1 = 171_8 (0x79) and G2 = 133_8 (0x5B).
 *
 * Because both G1 and G2 include bit 6 (x^0) and bit 0 (x^6):
 *   (2*j   -> j)      and (2*j+1 -> j+32) share branch metric +bm
 *   (2*j+1 -> j)      and (2*j   -> j+32) share branch metric -bm
 */
static const uint8_t k_branch_tab[32] = {
    0, 1, 0, 1, 3, 2, 3, 2, 3, 2, 3, 2, 0, 1, 0, 1,
    2, 3, 2, 3, 1, 0, 1, 0, 1, 0, 1, 0, 2, 3, 2, 3,
};

static inline uint8_t parity7(uint8_t x)
{
    x &= 0x7Fu;
    x ^= (uint8_t)(x >> 4);
    x ^= (uint8_t)(x >> 2);
    x ^= (uint8_t)(x >> 1);
    return (uint8_t)(x & 1u);
}

static inline int16_t clamp_sym(int8_t s)
{
    return (s == -128) ? (int16_t)(-127) : (int16_t)s;
}

/* ---- Convolutional encoder ---- */

void ccsds_conv_enc_init(ccsds_conv_enc_t *enc, bool invert_g2)
{
    if (!enc) return;
    enc->state = 0u;
    enc->invert_g2 = invert_g2;
}

void ccsds_conv_enc_bit(ccsds_conv_enc_t *enc, uint8_t in_bit,
                        uint8_t *out_c1, uint8_t *out_c2)
{
    if (!enc) return;
    uint8_t u = (uint8_t)(in_bit & 1u);
    uint8_t reg = (uint8_t)((u << 6) | (enc->state & 0x3Fu));
    uint8_t c1 = parity7((uint8_t)(reg & CCSDS_VIT_G1_OCT));
    uint8_t c2 = parity7((uint8_t)(reg & CCSDS_VIT_G2_OCT));
    if (enc->invert_g2) {
        c2 ^= 1u;
    }
    enc->state = (uint8_t)(reg >> 1);
    if (out_c1) *out_c1 = c1;
    if (out_c2) *out_c2 = c2;
}

void ccsds_conv_enc_bytes_soft(ccsds_conv_enc_t *enc, const uint8_t *in_bytes,
                               size_t nbytes, int8_t amp, int8_t *out_syms)
{
    if (!enc || (!in_bytes && nbytes > 0u) || (!out_syms && nbytes > 0u)) return;
    int8_t pos = (amp == -128) ? 127 : (amp < 0 ? (int8_t)(-amp) : amp);
    int8_t neg = (int8_t)(-pos);

    size_t idx = 0;
    for (size_t i = 0; i < nbytes; i++) {
        uint8_t byte = in_bytes[i];
        for (int b = 7; b >= 0; b--) {
            uint8_t c1 = 0u, c2 = 0u;
            ccsds_conv_enc_bit(enc, (uint8_t)((byte >> b) & 1u), &c1, &c2);
            out_syms[idx++] = c1 ? pos : neg;
            out_syms[idx++] = c2 ? pos : neg;
        }
    }
}

/* ---- Soft-decision Viterbi decoder ---- */

static void vit_init_common(ccsds_vit_t *v, bool invert_g2, bool zero_state)
{
    if (!v) return;
    memset(v, 0, sizeof(*v));
    v->cur_metrics = v->metrics_a;
    v->next_metrics = v->metrics_b;
    v->invert_g2 = invert_g2;
    if (zero_state) {
        v->cur_metrics[0] = 0;
        for (unsigned s = 1u; s < CCSDS_VIT_STATES; s++) {
            v->cur_metrics[s] = -8192;
        }
    }
}

void ccsds_vit_init(ccsds_vit_t *v, bool invert_g2)
{
    vit_init_common(v, invert_g2, false);
}

void ccsds_vit_init_zero_state(ccsds_vit_t *v, bool invert_g2)
{
    vit_init_common(v, invert_g2, true);
}

void ccsds_vit_reset(ccsds_vit_t *v)
{
    if (!v) return;
    bool inv = v->invert_g2;
    vit_init_common(v, inv, false);
}

uint64_t ccsds_vit_acs_scalar(const int16_t old_m[CCSDS_VIT_STATES],
                              int16_t new_m[CCSDS_VIT_STATES],
                              int16_t s0, int16_t s1)
{
    /*
     * 4 possible signed branch metrics indexed by (c1 << 1) | c2:
     *   0 -> (-s0 - s1), 1 -> (-s0 + s1), 2 -> (+s0 - s1), 3 -> (+s0 + s1)
     */
    const int16_t bm_lut[4] = {
        (int16_t)(-s0 - s1),
        (int16_t)(-s0 + s1),
        (int16_t)( s0 - s1),
        (int16_t)( s0 + s1),
    };

    uint64_t dec = 0u;
    for (unsigned j = 0u; j < 32u; j++) {
        int16_t m0 = old_m[2u * j];
        int16_t m1 = old_m[2u * j + 1u];
        int16_t bm = bm_lut[k_branch_tab[j]];

        /* Destination state j (input u = 0). */
        int16_t a0 = (int16_t)(m0 + bm);
        int16_t a1 = (int16_t)(m1 - bm);
        if (a1 > a0) {
            new_m[j] = a1;
            dec |= (UINT64_C(1) << j);
        } else {
            new_m[j] = a0;
        }

        /* Destination state j + 32 (input u = 1). */
        int16_t b0 = (int16_t)(m0 - bm);
        int16_t b1 = (int16_t)(m1 + bm);
        if (b1 > b0) {
            new_m[j + 32u] = b1;
            dec |= (UINT64_C(1) << (j + 32u));
        } else {
            new_m[j + 32u] = b0;
        }
    }
    return dec;
}

static void update_reenc_telemetry(ccsds_vit_t *v, uint8_t dec_bit, uint8_t rx_pair)
{
    uint8_t reg = (uint8_t)(((dec_bit & 1u) << 6) | (v->reenc_state & 0x3Fu));
    v->reenc_state = (uint8_t)(reg >> 1);

    if (v->reenc_warmup < (CCSDS_VIT_K - 1u)) {
        v->reenc_warmup++;
        return;
    }

    uint8_t exp_c1 = parity7((uint8_t)(reg & CCSDS_VIT_G1_OCT));
    uint8_t exp_c2 = parity7((uint8_t)(reg & CCSDS_VIT_G2_OCT));
    uint8_t exp_pair = (uint8_t)((exp_c1 << 1) | exp_c2);
    uint8_t diff = (uint8_t)(exp_pair ^ rx_pair);
    uint32_t errs = (uint32_t)((diff & 1u) + ((diff >> 1) & 1u));

    v->win_sym_errors += errs;
    v->win_bits++;
    v->total_sym_errors += errs;
    v->total_bits++;

    if (v->win_bits >= CCSDS_VIT_FRAME_BITS) {
        v->last_vit_avg = v->win_sym_errors;
        v->win_sym_errors = 0u;
        v->win_bits = 0u;
    }
}

int ccsds_vit_decode_pair(ccsds_vit_t *v, int8_t s0_in, int8_t s1_in, uint8_t *out_bit)
{
    if (!v) return 0;

    int16_t s0 = clamp_sym(s0_in);
    int16_t s1 = clamp_sym(s1_in);
    if (v->invert_g2) {
        s1 = (int16_t)(-s1);
    }

    uint32_t t = v->step;
    uint32_t slot = t & (CCSDS_VIT_TB_DEPTH - 1u);

    /* Save incoming hard signs (after G2 inversion normalization) for vit_avg. */
    uint8_t rx_pair = (uint8_t)(((s0 >= 0) ? 2u : 0u) | ((s1 >= 0) ? 1u : 0u));
    v->sign_hist[slot] = rx_pair;

    /* Run 32-butterfly ACS and record 64 decision bits. */
    v->decisions[slot] = ccsds_vit_acs_scalar(v->cur_metrics, v->next_metrics, s0, s1);

    /* Swap metric buffers. */
    int16_t *tmp = v->cur_metrics;
    v->cur_metrics = v->next_metrics;
    v->next_metrics = tmp;

    /* Find best state and renormalize if approaching int16_t headroom. */
    int16_t best_m = v->cur_metrics[0];
    uint8_t best_s = 0u;
    for (unsigned s = 1u; s < CCSDS_VIT_STATES; s++) {
        if (v->cur_metrics[s] > best_m) {
            best_m = v->cur_metrics[s];
            best_s = (uint8_t)s;
        }
    }
    if (best_m > 16384 || best_m < -16384) {
        for (unsigned s = 0u; s < CCSDS_VIT_STATES; s++) {
            int32_t shifted = (int32_t)v->cur_metrics[s] - (int32_t)best_m;
            if (shifted < -30000) shifted = -30000;
            v->cur_metrics[s] = (int16_t)shifted;
        }
    }

    v->step = t + 1u;
    if (t < CCSDS_VIT_LATENCY) {
        return 0;
    }

    /* Traceback 63 transitions from best_s to recover bit emitted at (t - 63). */
    uint8_t s = best_s;
    for (unsigned k = 0u; k < CCSDS_VIT_LATENCY; k++) {
        uint32_t idx = (t - k) & (CCSDS_VIT_TB_DEPTH - 1u);
        uint8_t d = (uint8_t)((v->decisions[idx] >> s) & 1u);
        s = (uint8_t)(((s & 31u) << 1) | d);
    }

    uint8_t dec_bit = (uint8_t)((s >> 5) & 1u);
    uint32_t delayed_slot = (t - CCSDS_VIT_LATENCY) & (CCSDS_VIT_TB_DEPTH - 1u);
    update_reenc_telemetry(v, dec_bit, v->sign_hist[delayed_slot]);

    if (out_bit) {
        *out_bit = dec_bit;
    }
    return 1;
}

size_t ccsds_vit_decode_pairs(ccsds_vit_t *v, const int8_t *syms, size_t npairs,
                              uint8_t *out_bits)
{
    if (!v || (!syms && npairs > 0u)) return 0;
    size_t emitted = 0;
    for (size_t i = 0; i < npairs; i++) {
        uint8_t bit = 0u;
        if (ccsds_vit_decode_pair(v, syms[2u * i], syms[2u * i + 1u], &bit)) {
            if (out_bits) {
                out_bits[emitted] = bit;
            }
            emitted++;
        }
    }
    return emitted;
}

uint32_t ccsds_vit_get_vit_avg(const ccsds_vit_t *v)
{
    if (!v) return 0u;
    if (v->total_bits >= CCSDS_VIT_FRAME_BITS) {
        return v->last_vit_avg;
    }
    if (v->win_bits == 0u) {
        return 0u;
    }
    return (uint32_t)(((uint64_t)v->win_sym_errors * CCSDS_VIT_FRAME_BITS) / v->win_bits);
}

float ccsds_vit_get_ber(const ccsds_vit_t *v)
{
    if (!v) return 0.0f;
    return (float)ccsds_vit_get_vit_avg(v) / (float)CCSDS_VIT_FRAME_SYMS;
}
