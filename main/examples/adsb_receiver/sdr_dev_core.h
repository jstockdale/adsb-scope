// sdr_dev_core.h - the pure part of the developer SDR command (`sdr`).
//
// What `sdr` is for. The GOES HRIT work (docs/DESIGN-GOES-HRIT.md, Step 0
// and section 8.3) needs measurements that the ADS-B firmware could not
// take: does the tuner's PLL lock at 1694.1 MHz (M3a), does the USB stream
// hold at 2.4 and 2.048 Msps for hours without a dropped transfer (M3b),
// and a raw I/Q recording from the dish, made on the P4 itself, to set
// beside one made with SatDump on a PC. `sdr tune` takes the dongle away
// from the ADS-B decoder and tunes it anywhere; `sdr rec` writes the raw
// samples to the SD card; `sdr soak` counts them without writing; `sdr
// adsb` gives the dongle back.
//
// This file holds what can be tested on a PC: reading the console's
// arguments, the limits of the RTL2832 and its tuners, the bookkeeping
// that keeps a recording's sample count true across lost USB transfers,
// and the text of the file written next to each recording.
//
// Pure C11 with no ESP-IDF dependencies: tested on a PC (harness/test_sdr_dev.c).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- frequencies, sample rates, gains ----

// A frequency or rate in Hz: "1694100000", "1694.1M", "2.4M", "2048k",
// "1.6941G" (a suffix k, M or G, either case; at most 6 decimals). False
// for anything else, or above 4.29 GHz.
bool sdr_parse_hz(const char *s, uint32_t *out);

// Sample rates the RTL2832U accepts: 225001..300000 and 900001..3200000 S/s.
bool sdr_rate_ok(uint32_t sps);

// Centre frequencies any supported tuner covers at all (24 MHz..2.2 GHz).
// The tuner itself is the final judge: an E4000 has a gap near 1.1 GHz,
// and a frequency it cannot lock to fails when it is set.
bool sdr_freq_ok(uint32_t hz);

// A gain in dB, to tenths: "42", "42.1", "-1.5". False otherwise.
bool sdr_parse_gain(const char *s, int *tenths);

// ---- the command line ----

typedef enum {
    SDR_CMD_STATUS = 0,  // sdr | sdr status
    SDR_CMD_TUNE,        // sdr tune <freq> [rate <sps>] [gain <dB>]
    SDR_CMD_GAIN,        // sdr gain <dB>
    SDR_CMD_REC,         // sdr rec <seconds> [name]
    SDR_CMD_SOAK,        // sdr soak <seconds>
    SDR_CMD_STOP,        // sdr stop
    SDR_CMD_ADSB,        // sdr adsb
} sdr_cmd_kind_t;

#define SDR_NAME_MAX 40         // a recording's name, as given (sanitised later)
#define SDR_REC_MAX_S   3600    // longest recording
#define SDR_SOAK_MAX_S  86400   // longest soak

typedef struct {
    sdr_cmd_kind_t kind;
    uint32_t freq_hz;      // TUNE
    uint32_t rate_sps;     // TUNE, if has_rate
    int      gain_tenths;  // TUNE, if has_gain; GAIN
    bool     has_rate, has_gain;
    uint32_t seconds;      // REC, SOAK
    char     name[SDR_NAME_MAX + 1];  // REC, may be empty
} sdr_cmd_t;

// sub: the word after `sdr` (NULL for none); rest: the rest of the line
// (NULL for none). On false, err says why in a few words.
bool sdr_parse_cmd(const char *sub, const char *rest, sdr_cmd_t *out,
                   char *err, size_t err_len);

// ---- a recording's bookkeeping ----
//
// The USB reader stores each transfer in a ring; when the ring is full, or
// the dongle was not read for a while, samples are lost and the ring says
// so before the next stored run: a gap, with the number of samples lost
// (0 when unknown). A recording keeps its timing true by writing that many
// samples of silence (SDR_PAD_BYTE in I and Q) in their place, so sample n
// of the file is still n / rate seconds after its start. An unknown loss
// cannot be filled; it is counted, and the file says so.

#define SDR_PAD_BYTE 0x80   // mid-scale of unsigned 8-bit I/Q

typedef struct {
    uint64_t target_bytes;    // seconds * rate * 2 (I and Q)
    uint64_t written_bytes;   // samples and padding, so far
    uint64_t padded_samples;  // silence written for known losses
    uint32_t gaps;            // gaps seen
    uint32_t unknown_gaps;    // ... of which the size was unknown (not filled)
} sdr_rec_t;

void sdr_rec_init(sdr_rec_t *r, uint32_t rate_sps, uint32_t seconds);

// A run of run_bytes sample bytes is next, after a gap (if gap) of
// lost_samples samples (0 = unknown). Says how many padding bytes to write
// first and how many of the run's bytes to take, both cut at the target,
// and counts them as written. An odd run_bytes is taken one byte short.
void sdr_rec_plan(sdr_rec_t *r, bool gap, uint32_t lost_samples, uint32_t run_bytes,
                  uint64_t *pad_bytes, uint32_t *take_bytes);

bool sdr_rec_done(const sdr_rec_t *r);

// How many slots a job's ring gets. The SD card is slower than the
// dongle at full rate (SPI mode: about 1.1 MB/s against 4.8 MB/s at
// 2.4 Msps), so a recording that fits in memory gets a ring that holds all
// of it: the USB side then never drops a transfer, and the card catches up
// after. One that does not fit gets what the budget allows, and is padded
// where transfers drop. *whole says which. target_bytes 0 (a soak) gets
// min_slots. Each slot costs xfer_bytes + per_slot_overhead of the budget.
// Returns 0 if not even min_slots fit (or 2 slots, for a small recording).
uint32_t sdr_ring_slots(uint64_t target_bytes, uint32_t xfer_bytes, uint32_t per_slot_overhead,
                        uint64_t budget_bytes, uint32_t min_slots, bool *whole);

// ---- the samples' levels ----
//
// Measured on everything recorded (not on padding), so the text beside a
// recording says whether the gain was right: the DC offset of I and Q
// (centre 127.5), the RMS level about that centre, and how many samples hit
// the ends of the 8-bit range.
typedef struct {
    uint64_t n;          // samples (I/Q pairs)
    uint64_t sum_i, sum_q;
    uint64_t sum_sq;     // sum over I and Q of (2v - 255)^2, i.e. (4x) the square about 127.5
    uint64_t clipped;    // samples with I or Q at 0 or 255
} sdr_iq_stats_t;

void sdr_iq_stats_add(sdr_iq_stats_t *st, const uint8_t *iq, uint32_t bytes);
// Mean of I and Q minus 127.5, and RMS about 127.5 (per component), in counts.
void sdr_iq_stats_get(const sdr_iq_stats_t *st, double *dc_i, double *dc_q, double *rms);

// ---- names and the text beside a recording ----

// A file name stem: the given name (letters, digits, '-', '_' kept, the
// rest made '_'), or "iq" if empty, then _<freq in kHz>k_<rate>sps_<stamp>.
// stamp is e.g. "20261229T235900Z"; it is sanitised too.
void sdr_make_stem(char *out, size_t out_len, const char *name,
                   uint32_t freq_hz, uint32_t rate_sps, const char *stamp);

typedef struct {
    const char *file;          // the recording's file name
    uint32_t center_hz;
    uint32_t rate_sps;         // as asked
    uint32_t rate_actual_sps;  // as the RTL2832 resampler gives it
    int      gain_tenths;
    const char *tuner;         // "E4000", "R820T", ...
    bool     pll_locked;
    bool     bias_tee;
    const char *start_utc;     // ISO 8601, or "unknown"
    const char *firmware;      // version string
    uint32_t seconds;          // as asked
    const sdr_rec_t *rec;
    uint32_t ring_drops;       // transfers dropped because the ring was full (SD too slow)
    uint32_t usb_starved;      // times the USB endpoint ran dry
    uint32_t elapsed_ms;       // wall time from first to last sample written
    const char *ended;         // "complete", "stopped", or the error
    const sdr_iq_stats_t *iq;  // levels of the recorded samples, or NULL
} sdr_sidecar_t;

// The text file written beside each recording: key: value lines, for
// people and for scripts. Returns the length (as snprintf).
int sdr_format_sidecar(const sdr_sidecar_t *s, char *buf, size_t buf_len);

#ifdef __cplusplus
}
#endif
