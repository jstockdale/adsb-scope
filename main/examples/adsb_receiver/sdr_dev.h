// sdr_dev.h - the developer SDR command (`sdr`) on the device.
//
// See sdr_dev_core.h for what it is for. Two halves:
//
//  - class_driver.c owns the dongle (only its reader task may talk to it)
//    and gives the dongle away on request: adsb_sdr_request() asks the
//    reader task to tune it, set the sample rate and gain, or hand it back
//    to the ADS-B decoder; adsb_sdr_set_sink() points the USB stream at a
//    caller's ring instead of the decoder's. Both are applied by the reader
//    task between USB polls, so they never race a sample callback, and both
//    wait for it to answer.
//
//  - sdr_dev.c is the console command and the task that drains that ring
//    to the SD card (`sdr rec`) or only counts it (`sdr soak`).
//
// While the dongle is away the ADS-B decoder gets no samples: no aircraft,
// no MQTT, no logging of aircraft, as during `adsb replay`. The two
// exclude each other.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sample_ring.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ADSB_SDR_TUNE = 1,   // take the dongle (if not already) and set freq/rate/gain
    ADSB_SDR_ADSB,       // give it back: 1090 MHz, the decoder's rate and gain
    ADSB_SDR_SINK,       // set the sink ring (NULL: none)
} adsb_sdr_op_t;

typedef struct {
    uint32_t freq_hz;      // TUNE: 0 keeps the current one
    uint32_t rate_sps;     // TUNE: 0 keeps the current one
    bool     has_gain;     // TUNE
    int      gain_tenths;  // TUNE: snapped to the tuner's nearest step
} adsb_sdr_req_t;

typedef struct {
    bool     sdr_mode;       // the dongle is away from the decoder
    int      freq_rc;        // rtlsdr_set_center_freq(): 0 = tuned, PLL locked
    int      rate_rc;
    int      gain_rc;
    uint32_t freq_hz;        // as the dongle reports them now
    uint32_t rate_sps;
    int      gain_tenths;
    const char *tuner;       // "E4000", "R820T", ...
    bool     bias_tee;
} adsb_sdr_state_t;

// class_driver.c. False (with err) if the receiver is not running, a replay
// is, or the reader task did not answer within timeout_ms.
bool adsb_sdr_request(adsb_sdr_op_t op, const adsb_sdr_req_t *req,
                      uint32_t timeout_ms, char *err, size_t err_len);
bool adsb_sdr_set_sink(sample_ring_t *ring, uint32_t timeout_ms);
void adsb_sdr_get_state(adsb_sdr_state_t *out);
// USB counters since boot: times the endpoint ran dry, and the capture of
// the last 5 s window (in thousandths).
void adsb_sdr_usb_counters(uint32_t *starved, uint32_t *capture_permille);
bool adsb_sdr_mode(void);

// sdr_dev.c: the console command. sub and rest as the console splits them.
void sdr_dev_command(const char *sub, const char *rest);

#ifdef __cplusplus
}
#endif
