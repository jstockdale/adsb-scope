// hackrf_proto.h - the pure part of the HackRF receive backend.
//
// HackRF boards (Great Scott Gadgets) tune themselves: their own MCU drives
// the RF chips, and a host only sends a handful of USB vendor requests and
// reads samples from bulk endpoint 0x81, as from an RTL-SDR. librtlsdr.c
// takes a HackRF behind the same rtlsdr_* calls the rest of the firmware
// uses (open, tune, sample rate, gain, bias-T, stream); this file holds what
// can be tested on a PC: the device IDs, the request numbers and payloads,
// the sample-rate and baseband-filter arithmetic, the gain table and how a
// gain splits between the LNA and the VGA, and the sample conversion.
//
// RECEIVE ONLY. A HackRF can transmit; this firmware never lets it. The
// only transceiver modes defined here are OFF and RECEIVE, and
// hackrf_mode_allowed() refuses every other value, so no code path can
// send the transmit mode. No transmit request (TX VGA, TX mode) is defined.
//
// Protocol facts (request numbers, payload layouts, the MAX2837 filter
// table) are as libhackrf documents them (host/libhackrf, BSD-3-Clause,
// Copyright Great Scott Gadgets, Jared Boone, Benjamin Vernoux); the code
// here is our own.
//
// Pure C11 with no ESP-IDF dependencies: tested on a PC (harness/test_hackrf.c).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HACKRF_VID              0x1d50
#define HACKRF_PID_ONE          0x6089
#define HACKRF_PID_JAWBREAKER   0x604b
#define HACKRF_PID_RAD1O        0xcc15
#define HACKRF_EP_RX            0x81

// Vendor requests used here (bRequest). Recipient: device.
#define HACKRF_REQ_SET_TRANSCEIVER_MODE        1   // OUT, wValue = mode
#define HACKRF_REQ_SAMPLE_RATE_SET             6   // OUT, 8 bytes {u32 freq_hz, u32 divider} LE
#define HACKRF_REQ_BASEBAND_FILTER_BW_SET      7   // OUT, wValue = bw & 0xffff, wIndex = bw >> 16
#define HACKRF_REQ_BOARD_ID_READ              14   // IN, 1 byte
#define HACKRF_REQ_VERSION_STRING_READ        15   // IN, up to 255 bytes
#define HACKRF_REQ_SET_FREQ                   16   // OUT, 8 bytes {u32 mhz, u32 hz} LE
#define HACKRF_REQ_AMP_ENABLE                 17   // OUT, wValue = 0/1
#define HACKRF_REQ_SET_LNA_GAIN               19   // IN, wIndex = dB (0..40, step 8), 1 byte: non-zero = ok
#define HACKRF_REQ_SET_VGA_GAIN               20   // IN, wIndex = dB (0..62, step 2), 1 byte: non-zero = ok
#define HACKRF_REQ_ANTENNA_ENABLE             23   // OUT, wValue = 0/1 (3.3 V on the antenna port)

#define HACKRF_BMREQ_OUT  0x40   // host to device, vendor, device
#define HACKRF_BMREQ_IN   0xC0   // device to host, vendor, device

// Transceiver modes. Transmit is deliberately not defined.
#define HACKRF_MODE_OFF      0
#define HACKRF_MODE_RECEIVE  1

// The documented sample-rate range.
#define HACKRF_RATE_MIN   2000000u
#define HACKRF_RATE_MAX  20000000u

// The board's name if vid:pid is a HackRF, else NULL.
const char *hackrf_board_name(uint16_t vid, uint16_t pid);

// True only for OFF and RECEIVE.
bool hackrf_mode_allowed(int mode);

// SET_FREQ payload for a frequency in Hz.
void hackrf_pack_freq(uint64_t hz, uint8_t out[8]);

// SAMPLE_RATE_SET: (freq_hz, divider) for a rate in whole S/s: the rate
// itself with divider 1 (libhackrf's search for a divider only matters for
// fractional rates). False outside HACKRF_RATE_MIN..HACKRF_RATE_MAX.
bool hackrf_rate_params(uint32_t sps, uint32_t *freq_hz, uint32_t *divider);
void hackrf_pack_rate(uint32_t freq_hz, uint32_t divider, uint8_t out[8]);

// The MAX2837 baseband filter for a wanted bandwidth: the narrowest
// available one that is at least 'want', unless that is wider than 'want'
// and a narrower one exists, then that narrower one (libhackrf's rounding).
uint32_t hackrf_baseband_bw(uint32_t want);
// The filter libhackrf sets with a sample rate: for 3/4 of the rate.
uint32_t hackrf_baseband_bw_for_rate(uint32_t sps);

// The gain steps offered to the rest of the firmware, in tenths of a dB:
// 0..100 dB in 4 dB steps (26 entries; GAIN_TABLE_MAX is 32). Returns the
// count; writes up to max entries if tenths is not NULL.
int hackrf_gain_table(int *tenths, int max);

// How a gain (tenths of a dB) is set: the nearest table step, LNA first in
// its 8 dB steps (up to 40), the rest on the VGA in 2 dB steps (up to 62).
// The RF amplifier stays off. Writes the step actually set, in tenths.
void hackrf_gain_split(int tenths, int *lna_db, int *vga_db, int *set_tenths);

// HackRF samples are signed 8-bit I/Q; the firmware's are unsigned
// (RTL-SDR, cu8). Flip the top bit of every byte, in place.
void hackrf_iq_to_u8(uint8_t *buf, size_t len);
// The same into another buffer (the USB transfer's own buffer is left as the
// DMA wrote it: writing into it would leave dirty cache lines over memory
// the next transfer is filling).
void hackrf_iq_copy_u8(uint8_t *dst, const uint8_t *src, size_t len);

#ifdef __cplusplus
}
#endif
