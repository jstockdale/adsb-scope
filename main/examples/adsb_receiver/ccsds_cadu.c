#include "ccsds_cadu.h"

#include <string.h>

/*
 * CCSDS 131.0-B §10 pseudo-randomizer byte table.
 * Polynomial h(x) = x^8 + x^7 + x^5 + x^3 + 1, LFSR initialized to 0xFF at the
 * first bit immediately following the 4-byte ASM. Because gcd(255, 8) = 1, the
 * byte-aligned period is 255 bytes (1020 = 4 * 255 exact).
 */
static const uint8_t k_pn255[CCSDS_PN_PERIOD] = {
    0xFF, 0x48, 0x0E, 0xC0, 0x9A, 0x0D, 0x70, 0xBC, 0x8E, 0x2C, 0x93, 0xAD, 0xA7, 0xB7, 0x46, 0xCE,
    0x5A, 0x97, 0x7D, 0xCC, 0x32, 0xA2, 0xBF, 0x3E, 0x0A, 0x10, 0xF1, 0x88, 0x94, 0xCD, 0xEA, 0xB1,
    0xFE, 0x90, 0x1D, 0x81, 0x34, 0x1A, 0xE1, 0x79, 0x1C, 0x59, 0x27, 0x5B, 0x4F, 0x6E, 0x8D, 0x9C,
    0xB5, 0x2E, 0xFB, 0x98, 0x65, 0x45, 0x7E, 0x7C, 0x14, 0x21, 0xE3, 0x11, 0x29, 0x9B, 0xD5, 0x63,
    0xFD, 0x20, 0x3B, 0x02, 0x68, 0x35, 0xC2, 0xF2, 0x38, 0xB2, 0x4E, 0xB6, 0x9E, 0xDD, 0x1B, 0x39,
    0x6A, 0x5D, 0xF7, 0x30, 0xCA, 0x8A, 0xFC, 0xF8, 0x28, 0x43, 0xC6, 0x22, 0x53, 0x37, 0xAA, 0xC7,
    0xFA, 0x40, 0x76, 0x04, 0xD0, 0x6B, 0x85, 0xE4, 0x71, 0x64, 0x9D, 0x6D, 0x3D, 0xBA, 0x36, 0x72,
    0xD4, 0xBB, 0xEE, 0x61, 0x95, 0x15, 0xF9, 0xF0, 0x50, 0x87, 0x8C, 0x44, 0xA6, 0x6F, 0x55, 0x8F,
    0xF4, 0x80, 0xEC, 0x09, 0xA0, 0xD7, 0x0B, 0xC8, 0xE2, 0xC9, 0x3A, 0xDA, 0x7B, 0x74, 0x6C, 0xE5,
    0xA9, 0x77, 0xDC, 0xC3, 0x2A, 0x2B, 0xF3, 0xE0, 0xA1, 0x0F, 0x18, 0x89, 0x4C, 0xDE, 0xAB, 0x1F,
    0xE9, 0x01, 0xD8, 0x13, 0x41, 0xAE, 0x17, 0x91, 0xC5, 0x92, 0x75, 0xB4, 0xF6, 0xE8, 0xD9, 0xCB,
    0x52, 0xEF, 0xB9, 0x86, 0x54, 0x57, 0xE7, 0xC1, 0x42, 0x1E, 0x31, 0x12, 0x99, 0xBD, 0x56, 0x3F,
    0xD2, 0x03, 0xB0, 0x26, 0x83, 0x5C, 0x2F, 0x23, 0x8B, 0x24, 0xEB, 0x69, 0xED, 0xD1, 0xB3, 0x96,
    0xA5, 0xDF, 0x73, 0x0C, 0xA8, 0xAF, 0xCF, 0x82, 0x84, 0x3C, 0x62, 0x25, 0x33, 0x7A, 0xAC, 0x7F,
    0xA4, 0x07, 0x60, 0x4D, 0x06, 0xB8, 0x5E, 0x47, 0x16, 0x49, 0xD6, 0xD3, 0xDB, 0xA3, 0x67, 0x2D,
    0x4B, 0xBE, 0xE6, 0x19, 0x51, 0x5F, 0x9F, 0x05, 0x08, 0x78, 0xC4, 0x4A, 0x66, 0xF5, 0x58,
};

static inline uint8_t popcount32(uint32_t v)
{
#if defined(__GNUC__) || defined(__clang__)
    return (uint8_t)__builtin_popcount(v);
#else
    v = v - ((v >> 1) & 0x55555555u);
    v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
    return (uint8_t)((((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24);
#endif
}

/* ---- NRZ-M ---- */

void ccsds_nrzm_init(ccsds_nrzm_t *st)
{
    if (st) st->prev_bit = 0u;
}

uint8_t ccsds_nrzm_decode_bit(ccsds_nrzm_t *st, uint8_t in_bit)
{
    uint8_t b = in_bit & 1u;
    uint8_t out = (uint8_t)(b ^ st->prev_bit);
    st->prev_bit = b;
    return out;
}

uint8_t ccsds_nrzm_encode_bit(ccsds_nrzm_t *st, uint8_t in_bit)
{
    uint8_t b = in_bit & 1u;
    uint8_t out = (uint8_t)(b ^ st->prev_bit);
    st->prev_bit = out;
    return out;
}

void ccsds_nrzm_decode_bytes(ccsds_nrzm_t *st, const uint8_t *in,
                             uint8_t *out, size_t nbytes)
{
    uint8_t prev = st->prev_bit;
    for (size_t i = 0; i < nbytes; i++) {
        uint8_t x = in[i];
        /* MSB-first: out_bit[7] = x[7] ^ prev, out_bit[k] = x[k] ^ x[k+1]. */
        out[i] = (uint8_t)(x ^ (uint8_t)((x >> 1) | (prev << 7)));
        prev = x & 1u;
    }
    st->prev_bit = prev;
}

void ccsds_nrzm_encode_bytes(ccsds_nrzm_t *st, const uint8_t *in,
                             uint8_t *out, size_t nbytes)
{
    for (size_t i = 0; i < nbytes; i++) {
        uint8_t x = in[i];
        uint8_t y = 0u;
        for (int b = 7; b >= 0; b--) {
            y = (uint8_t)((y << 1) | ccsds_nrzm_encode_bit(st, (uint8_t)((x >> b) & 1u)));
        }
        out[i] = y;
    }
}

/* ---- PN derandomizer ---- */

void ccsds_pn_xor(uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES])
{
    for (unsigned blk = 0; blk < 4u; blk++) {
        uint8_t *dst = &payload[blk * CCSDS_PN_PERIOD];
        for (unsigned i = 0; i < CCSDS_PN_PERIOD; i++) {
            dst[i] ^= k_pn255[i];
        }
    }
}

const uint8_t *ccsds_pn_table_255(void)
{
    return k_pn255;
}

/* ---- CADU synchronizer ---- */

ccsds_cadu_cfg_t ccsds_cadu_default_cfg(void)
{
    ccsds_cadu_cfg_t cfg;
    cfg.search_max_err  = 1u;
    cfg.verify_max_err  = 2u;
    cfg.verify_frames   = 2u;
    cfg.lock_max_err    = 4u;
    cfg.lock_max_misses = 4u;
    cfg.allow_inverted  = false;
    cfg.derandomize     = true;
    return cfg;
}

void ccsds_cadu_init(ccsds_cadu_sync_t *s, const ccsds_cadu_cfg_t *cfg,
                     ccsds_cadu_cb_t cb, void *ctx)
{
    memset(s, 0, sizeof(*s));
    s->cfg = cfg ? *cfg : ccsds_cadu_default_cfg();
    if (s->cfg.verify_frames == 0u) {
        s->cfg.verify_frames = 1u;
    }
    if (s->cfg.lock_max_misses == 0u) {
        s->cfg.lock_max_misses = 1u;
    }
    s->cb = cb;
    s->cb_ctx = ctx;
    s->state = CCSDS_SYNC_SEARCH;
}

void ccsds_cadu_reset_gap(ccsds_cadu_sync_t *s)
{
    if (!s) return;
    if (s->state == CCSDS_SYNC_LOCKED) {
        s->lock_losses++;
    }
    s->state = CCSDS_SYNC_SEARCH;
    s->shift_reg = 0u;
    s->bits_seen = 0u;
    s->bit_pos = 0u;
    s->cur_byte = 0u;
    s->verify_ok = 0u;
    s->misses = 0u;
    s->inverted = false;
    s->gap_resets++;
}

static void emit_frame(ccsds_cadu_sync_t *s, uint8_t asm_err)
{
    if (s->inverted) {
        for (unsigned i = 0; i < CCSDS_CADU_PAYLOAD_BYTES; i++) {
            s->buf[i] = (uint8_t)(~s->buf[i]);
        }
    }
    if (s->cfg.derandomize) {
        ccsds_pn_xor(s->buf);
    }
    s->frames_emitted++;
    if (s->cb) {
        s->cb(s->buf, asm_err, s->inverted, s->cb_ctx);
    }
}

static void check_search_asm(ccsds_cadu_sync_t *s)
{
    if (s->bits_seen < CCSDS_ASM_BITS) {
        return;
    }
    uint8_t err_norm = popcount32(s->shift_reg ^ CCSDS_ASM);
    uint8_t err_inv  = popcount32(s->shift_reg ^ CCSDS_ASM_INV);

    if (err_inv <= s->cfg.search_max_err) {
        s->inv_asm_hits++;
    }

    if (err_norm <= s->cfg.search_max_err) {
        s->state = CCSDS_SYNC_VERIFY;
        s->inverted = false;
        s->verify_ok = 0u;
        s->misses = 0u;
        s->bit_pos = 0u;
        s->cur_byte = 0u;
        s->cur_asm_err = err_norm;
        s->last_asm_err = err_norm;
    } else if (s->cfg.allow_inverted && err_inv <= s->cfg.search_max_err) {
        s->state = CCSDS_SYNC_VERIFY;
        s->inverted = true;
        s->verify_ok = 0u;
        s->misses = 0u;
        s->bit_pos = 0u;
        s->cur_byte = 0u;
        s->cur_asm_err = err_inv;
        s->last_asm_err = err_inv;
    }
}

void ccsds_cadu_feed_bit(ccsds_cadu_sync_t *s, uint8_t bit)
{
    if (!s) return;
    uint8_t b = bit & 1u;
    s->shift_reg = (s->shift_reg << 1) | b;
    if (s->bits_seen < CCSDS_ASM_BITS) {
        s->bits_seen++;
    }

    if (s->state == CCSDS_SYNC_SEARCH) {
        check_search_asm(s);
        return;
    }

    /* Inside VERIFY or LOCKED: bits 0..8159 = payload, 8160..8191 = next ASM. */
    if (s->bit_pos < CCSDS_PAYLOAD_BITS) {
        s->cur_byte = (uint8_t)((s->cur_byte << 1) | b);
        uint16_t next_pos = (uint16_t)(s->bit_pos + 1u);
        if ((next_pos & 7u) == 0u) {
            s->buf[(next_pos >> 3) - 1u] = s->cur_byte;
            s->cur_byte = 0u;
        }
        s->bit_pos = next_pos;

        if (s->bit_pos == CCSDS_PAYLOAD_BITS && s->state == CCSDS_SYNC_LOCKED) {
            emit_frame(s, s->cur_asm_err);
        }
        return;
    }

    /* Collecting the 32-bit ASM for the following frame (bits 8160..8191). */
    s->bit_pos++;
    if (s->bit_pos < CCSDS_CADU_BITS) {
        return;
    }

    /* End of 8192-bit frame cadence: evaluate next ASM in shift_reg. */
    uint32_t expected = s->inverted ? CCSDS_ASM_INV : CCSDS_ASM;
    uint8_t err = popcount32(s->shift_reg ^ expected);
    s->last_asm_err = err;

    if (s->state == CCSDS_SYNC_VERIFY) {
        if (err <= s->cfg.verify_max_err) {
            s->verify_ok++;
            if (s->verify_ok >= s->cfg.verify_frames) {
                /* Frame just buffered in s->buf was bounded by verified ASMs. */
                s->state = CCSDS_SYNC_LOCKED;
                s->lock_acquisitions++;
                s->misses = 0u;
                emit_frame(s, s->cur_asm_err);
            }
            s->cur_asm_err = err;
            s->bit_pos = 0u;
            s->cur_byte = 0u;
        } else {
            /* Failed verification: drop to SEARCH and re-evaluate shift_reg. */
            s->state = CCSDS_SYNC_SEARCH;
            s->verify_ok = 0u;
            s->bit_pos = 0u;
            s->cur_byte = 0u;
            s->inverted = false;
            check_search_asm(s);
        }
    } else {
        /* CCSDS_SYNC_LOCKED */
        if (err <= s->cfg.lock_max_err) {
            s->misses = 0u;
            s->cur_asm_err = err;
            s->bit_pos = 0u;
            s->cur_byte = 0u;
        } else {
            s->misses++;
            if (s->misses >= s->cfg.lock_max_misses) {
                s->state = CCSDS_SYNC_SEARCH;
                s->lock_losses++;
                s->misses = 0u;
                s->verify_ok = 0u;
                s->bit_pos = 0u;
                s->cur_byte = 0u;
                s->inverted = false;
                check_search_asm(s);
            } else {
                /* Flywheel across a noisy ASM: keep exact 8192-bit cadence. */
                s->cur_asm_err = err;
                s->bit_pos = 0u;
                s->cur_byte = 0u;
            }
        }
    }
}

void ccsds_cadu_feed_bytes(ccsds_cadu_sync_t *s, const uint8_t *bytes, size_t nbytes)
{
    if (!s || (!bytes && nbytes > 0u)) return;
    for (size_t i = 0; i < nbytes; i++) {
        uint8_t byte = bytes[i];
        for (int b = 7; b >= 0; b--) {
            ccsds_cadu_feed_bit(s, (uint8_t)((byte >> b) & 1u));
        }
    }
}

void ccsds_cadu_build_frame(const uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES],
                            bool randomize,
                            uint8_t out_cadu[CCSDS_CADU_BYTES])
{
    out_cadu[0] = (uint8_t)(CCSDS_ASM >> 24);
    out_cadu[1] = (uint8_t)(CCSDS_ASM >> 16);
    out_cadu[2] = (uint8_t)(CCSDS_ASM >> 8);
    out_cadu[3] = (uint8_t)(CCSDS_ASM);
    memcpy(&out_cadu[CCSDS_ASM_BYTES], payload, CCSDS_CADU_PAYLOAD_BYTES);
    if (randomize) {
        ccsds_pn_xor(&out_cadu[CCSDS_ASM_BYTES]);
    }
}
