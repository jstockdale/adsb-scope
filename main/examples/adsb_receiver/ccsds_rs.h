#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * CCSDS 131.0-B §4 Reed-Solomon RS(255,223) outer FEC (I = 4 interleave)
 * in Berlekamp dual-basis representation.
 *
 * Shared pure-C11 DSP building block for GOES-18/19 HRIT, METEOR-M LRPT,
 * and LMS6-403 radiosondes (docs/DESIGN-GOES-HRIT.md §3.3, ROADMAP-SDR.md §3).
 *
 * Parameters (CCSDS 131.0-B §4.3):
 *   - Field GF(2^8): F(x) = x^8 + x^7 + x^2 + x + 1 (0x187)
 *   - Code primitive element: gamma = alpha^11 (PRIM = 11)
 *   - Code generator: g(x) = prod_{j=112..143} (x - gamma^j) (FCR = 112, 2E = 32)
 *   - Dual basis: z_j = Tr(u * (alpha^117)^j), j = 0..7 (z_0 = MSB)
 *   - Interleave depth I = 4: 1020-byte CADU payload <-> 892-byte VCDU
 *
 * Zero dynamic allocation, zero mutable global state (all LUTs live in flash).
 */

#define CCSDS_RS_N                255u
#define CCSDS_RS_K                223u
#define CCSDS_RS_PARITY           32u
#define CCSDS_RS_T                16u
#define CCSDS_RS_INTERLEAVE       4u
#define CCSDS_CADU_PAYLOAD_BYTES  (CCSDS_RS_N * CCSDS_RS_INTERLEAVE) /* 1020 */
#define CCSDS_VCDU_BYTES          (CCSDS_RS_K * CCSDS_RS_INTERLEAVE) /* 892  */

/* Basis conversions (CCSDS 131.0-B Annex F: Taltab / Tal1tab). */
uint8_t ccsds_rs_conv_to_dual(uint8_t conv);
uint8_t ccsds_rs_dual_to_conv(uint8_t dual);

/*
 * Systematic dual-basis RS(255,223) encoder.
 * Computes the 32 dual-basis parity bytes for 223 dual-basis data bytes.
 */
void ccsds_rs_encode_block(const uint8_t data[CCSDS_RS_K],
                           uint8_t parity[CCSDS_RS_PARITY]);

/*
 * In-place dual-basis RS(255,223) decoder (Berlekamp-Massey + Chien + Forney
 * + post-correction syndrome verification).
 *
 * Returns:
 *   0..16 : number of symbol errors corrected in place
 *   -1    : uncorrectable block (block[] is left unmodified)
 */
int ccsds_rs_decode_block(uint8_t block[CCSDS_RS_N]);

/*
 * Interleaved I = 4 CADU payload encoder: 892-byte VCDU -> 1020-byte payload
 * (payload[4*p + i] = codeword[i][p], matching CCSDS 131.0-B §4.4).
 */
void ccsds_rs_encode_cadu(const uint8_t vcdu[CCSDS_VCDU_BYTES],
                          uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES]);

/*
 * Interleaved I = 4 CADU payload decoder: 1020-byte derandomized payload ->
 * 892-byte VCDU.
 *
 * If cw_errors != NULL, writes each codeword's result (0..16 or -1).
 * Returns total corrected symbols (0..64) if all 4 codewords succeed,
 * or -1 if any codeword is uncorrectable (vcdu_out is not written on failure).
 */
int ccsds_rs_decode_cadu(const uint8_t payload[CCSDS_CADU_PAYLOAD_BYTES],
                         uint8_t vcdu_out[CCSDS_VCDU_BYTES],
                         int cw_errors[CCSDS_RS_INTERLEAVE]);

#ifdef __cplusplus
}
#endif
