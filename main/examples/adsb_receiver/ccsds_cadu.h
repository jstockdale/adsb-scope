#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ccsds_rs.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * CCSDS 131.0-B §2/§3/§10 CADU frame synchronizer, pseudo-derandomizer, and
 * NRZ-M differential codec (docs/DESIGN-GOES-HRIT.md §§2.2, 3.1, 3.2).
 *
 * Frame geometry:
 *   - 32-bit Attached Sync Marker (ASM): 0x1ACFFC1D (inv: 0xE53003E2)
 *   - 1020-byte randomized RS(255,223) I=4 payload
 *   - Total CADU = 1024 bytes = 8192 bits (MSB-first bit stream)
 *
 * Pure C11, zero dynamic allocation, zero ESP-IDF dependencies.
 */

#define CCSDS_ASM           0x1ACFFC1Du
#define CCSDS_ASM_INV       0xE53003E2u
#define CCSDS_ASM_BYTES     4u
#define CCSDS_ASM_BITS      32u
#define CCSDS_CADU_BYTES    (CCSDS_ASM_BYTES + CCSDS_CADU_PAYLOAD_BYTES) /* 1024 */
#define CCSDS_CADU_BITS     (CCSDS_CADU_BYTES * 8u)                      /* 8192 */
#define CCSDS_PAYLOAD_BITS  (CCSDS_CADU_PAYLOAD_BYTES * 8u)              /* 8160 */
#define CCSDS_PN_PERIOD     255u

/* ---- NRZ-M differential codec (post-Viterbi, pre-ASM) ---- */

typedef struct {
    uint8_t prev_bit;
} ccsds_nrzm_t;

void    ccsds_nrzm_init(ccsds_nrzm_t *st);
uint8_t ccsds_nrzm_decode_bit(ccsds_nrzm_t *st, uint8_t in_bit);
uint8_t ccsds_nrzm_encode_bit(ccsds_nrzm_t *st, uint8_t in_bit);
void    ccsds_nrzm_decode_bytes(ccsds_nrzm_t *st, const uint8_t *in,
                                uint8_t *out, size_t nbytes);
void    ccsds_nrzm_encode_bytes(ccsds_nrzm_t *st, const uint8_t *in,
                                uint8_t *out, size_t nbytes);

/* ---- CCSDS 131.0-B §10 pseudo-randomizer (symmetric XOR) ---- */

void ccsds_pn_xor(uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES]);
const uint8_t *ccsds_pn_table_255(void);

/* ---- CADU frame synchronizer (SEARCH / VERIFY / LOCKED) ---- */

typedef enum {
    CCSDS_SYNC_SEARCH = 0,
    CCSDS_SYNC_VERIFY = 1,
    CCSDS_SYNC_LOCKED = 2,
} ccsds_sync_state_t;

typedef struct {
    uint8_t search_max_err;   /* SEARCH -> VERIFY threshold (default 1) */
    uint8_t verify_max_err;   /* VERIFY match threshold (default 2) */
    uint8_t verify_frames;    /* consecutive VERIFY matches to LOCK (default 2) */
    uint8_t lock_max_err;     /* LOCKED flywheel match threshold (default 4) */
    uint8_t lock_max_misses;  /* consecutive LOCKED misses -> SEARCH (default 4) */
    bool    allow_inverted;   /* lock on 0xE53003E2 & invert payload (default false) */
    bool    derandomize;      /* XOR payload with CCSDS PN before callback (default true) */
} ccsds_cadu_cfg_t;

typedef void (*ccsds_cadu_cb_t)(const uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES],
                                uint8_t asm_err, bool inverted, void *ctx);

typedef struct {
    ccsds_cadu_cfg_t   cfg;
    ccsds_cadu_cb_t    cb;
    void              *cb_ctx;

    ccsds_sync_state_t state;
    uint32_t           shift_reg;      /* sliding 32-bit window */
    uint32_t           bits_seen;      /* saturating counter for initial 32-bit fill */
    uint16_t           bit_pos;        /* 0..8191 inside frame: 0..8159 payload, 8160..8191 next ASM */
    uint8_t            cur_byte;       /* accumulator for current payload byte */
    uint8_t            verify_ok;      /* consecutive VERIFY ASM matches */
    uint8_t            misses;         /* consecutive LOCKED ASM misses */
    uint8_t            cur_asm_err;    /* Hamming distance of current frame's leading ASM */
    uint8_t            last_asm_err;   /* Hamming distance of most recently checked ASM */
    bool               inverted;       /* true if locked on inverted ASM */

    /* Telemetry counters */
    uint32_t           frames_emitted;
    uint32_t           lock_acquisitions;
    uint32_t           lock_losses;
    uint32_t           inv_asm_hits;   /* diagnostic counter for 0xE53003E2 in SEARCH */
    uint32_t           gap_resets;

    uint8_t            buf[CCSDS_CADU_PAYLOAD_BYTES];
} ccsds_cadu_sync_t;

ccsds_cadu_cfg_t ccsds_cadu_default_cfg(void);
void ccsds_cadu_init(ccsds_cadu_sync_t *s, const ccsds_cadu_cfg_t *cfg,
                     ccsds_cadu_cb_t cb, void *ctx);

/*
 * Signal an upstream sample_ring / demodulator discontinuity.
 * Immediately drops back to SEARCH and discards any partial frame.
 */
void ccsds_cadu_reset_gap(ccsds_cadu_sync_t *s);

/* Feed post-Viterbi (and post-NRZ-M) bits MSB-first. */
void ccsds_cadu_feed_bit(ccsds_cadu_sync_t *s, uint8_t bit);
void ccsds_cadu_feed_bytes(ccsds_cadu_sync_t *s, const uint8_t *bytes, size_t nbytes);

/*
 * Convenience helper for tests/transmitters: build a complete 1024-byte CADU
 * (4-byte ASM + optionally PN-randomized 1020-byte payload).
 */
void ccsds_cadu_build_frame(const uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES],
                            bool randomize,
                            uint8_t out_cadu[CCSDS_CADU_BYTES]);

#ifdef __cplusplus
}
#endif
