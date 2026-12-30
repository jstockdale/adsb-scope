// sdr_dev.c - the developer SDR command (`sdr`): see sdr_dev.h and
// sdr_dev_core.h.
//
// `sdr rec` and `sdr soak` run one job at a time in their own task. The
// job owns a ring in PSRAM that the USB reader fills; the job drains it in
// runs of up to SDR_RUN_MAX bytes. A recording copies each run through a
// buffer in internal DMA-capable RAM to the SD card (the card's driver
// would otherwise bounce PSRAM through one sector at a time), holding the
// card for one buffer at a time.
//
// The card is slower than the dongle: in SPI mode it takes about 1.1 MB/s,
// and 2.4 Msps is 4.8 MB/s. So a recording that fits in PSRAM gets a ring
// that holds all of it (sdr_ring_slots): nothing is dropped, and the card
// catches up after the dongle is done - about 2.5 s at 2.4 Msps. A longer
// one gets the biggest ring that fits; when the card falls behind for
// longer than the ring lasts, the reader drops transfers, the ring says
// how many samples went, and the recording fills them with silence
// (sdr_rec_plan), so its timing stays true. The ring and the buffer exist
// only while a job runs.
#include "sdr_dev.h"
#include "sdr_dev_core.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb_stream.h"   // ADSB_USB_XFER_BYTES

extern bool sd_io_take(uint32_t timeout_ms);
extern void sd_io_give(void);

#define SDR_MIN_SLOTS    192                    // x 5632 B = 1.1 MB: a soak, or a recording's least
#define SDR_PSRAM_SPARE  (3u * 1024 * 1024)     // left to the rest of the firmware
#define SDR_RUN_MAX      (64 * ADSB_USB_XFER_BYTES)
#define SDR_IO_BUF       (32 * 1024)            // internal DMA RAM, while recording
#define SDR_TASK_STACK   (6 * 1024)
#define SDR_TASK_PRIO    4
#define SDR_STALL_MS     3000                   // no samples this long: the stream stopped
#define SDR_DIR          "/sdcard/iq"
#define SDR_REQ_MS       3000

typedef struct {
    volatile bool running;
    volatile bool stop;
    bool soak;
    uint32_t seconds;
    sdr_rec_t rec;               // written by the job task
    sdr_iq_stats_t iq;           // levels of the samples taken
    char stem[96];
    char path[128];
    char ended[64];
    adsb_sdr_state_t at_start;   // tuner state when the job started
    char start_utc[24];
    int64_t t_first_us, t_last_us;
    int64_t captured_us;         // when the dongle's part was done (all in the ring), or 0
    uint32_t drops0, starved0;   // counters when the job started
    sample_ring_t ring;
    void *ring_mem;
    bool ring_held;              // the reader may still point at the ring: never free it
} sdr_job_t;

static sdr_job_t s_job;

static const char *firmware_version(void)
{
    const esp_app_desc_t *d = esp_app_get_description();
    return d ? d->version : "unknown";
}

static void utc_stamp(char *iso, size_t iso_len, char *compact, size_t compact_len)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm tm;
    gmtime_r(&tv.tv_sec, &tm);
    if (tm.tm_year + 1900 < 2024) {
        if (iso) snprintf(iso, iso_len, "unknown");
        if (compact) snprintf(compact, compact_len, "t%lld", (long long)(esp_timer_get_time() / 1000000));
        return;
    }
    if (iso) strftime(iso, iso_len, "%Y-%m-%dT%H:%M:%SZ", &tm);
    if (compact) strftime(compact, compact_len, "%Y%m%dT%H%M%SZ", &tm);
}

// Write n bytes from PSRAM through the internal buffer; false on error.
static bool write_through(FILE *f, uint8_t *io, const uint8_t *src, uint32_t n)
{
    while (n) {
        uint32_t k = n > SDR_IO_BUF ? SDR_IO_BUF : n;
        memcpy(io, src, k);
        if (!sd_io_take(5000)) return false;
        size_t w = fwrite(io, 1, k, f);
        sd_io_give();
        if (w != k) return false;
        src += k;
        n -= k;
    }
    return true;
}

static bool write_pad(FILE *f, uint8_t *io, uint64_t n)
{
    memset(io, SDR_PAD_BYTE, SDR_IO_BUF);
    while (n) {
        uint32_t k = n > SDR_IO_BUF ? SDR_IO_BUF : (uint32_t)n;
        if (!sd_io_take(5000)) return false;
        size_t w = fwrite(io, 1, k, f);
        sd_io_give();
        if (w != k) return false;
        n -= k;
    }
    return true;
}

static void write_sidecar(void)
{
    char txt[1024], file[112];
    snprintf(file, sizeof file, "%s.cu8", s_job.stem);
    sdr_sidecar_t sc = {
        .file = file,
        .center_hz = s_job.at_start.freq_hz,
        .rate_sps = s_job.at_start.rate_sps,
        .rate_actual_sps = s_job.at_start.rate_sps,
        .gain_tenths = s_job.at_start.gain_tenths,
        .tuner = s_job.at_start.tuner,
        .pll_locked = s_job.at_start.freq_rc == 0,
        .bias_tee = s_job.at_start.bias_tee,
        .start_utc = s_job.start_utc,
        .firmware = firmware_version(),
        .seconds = s_job.seconds,
        .rec = &s_job.rec,
        .ring_drops = s_job.ring.dropped,
        .elapsed_ms = (uint32_t)((s_job.t_last_us - s_job.t_first_us) / 1000),
        .ended = s_job.ended,
        .iq = &s_job.iq,
    };
    uint32_t starved = 0;
    adsb_sdr_usb_counters(&starved, NULL);
    sc.usb_starved = starved - s_job.starved0;
    int n = sdr_format_sidecar(&sc, txt, sizeof txt);
    if (n <= 0) return;
    char path[128];
    snprintf(path, sizeof path, "%s/%s.txt", SDR_DIR, s_job.stem);
    if (!sd_io_take(5000)) return;
    FILE *f = fopen(path, "w");
    if (f) {
        fwrite(txt, 1, (size_t)(n < (int)sizeof txt ? n : (int)sizeof txt - 1), f);
        fclose(f);
    }
    sd_io_give();
}

static void sdr_job_task(void *arg)
{
    (void)arg;
    FILE *f = NULL;
    uint8_t *io = NULL;
    snprintf(s_job.ended, sizeof s_job.ended, "complete");

    if (!s_job.soak) {
        io = heap_caps_malloc(SDR_IO_BUF, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        if (!io) { snprintf(s_job.ended, sizeof s_job.ended, "no internal RAM for the write buffer"); goto out; }
        if (!sd_io_take(5000)) { snprintf(s_job.ended, sizeof s_job.ended, "the SD card stayed busy"); goto out; }
        mkdir(SDR_DIR, 0775);
        f = fopen(s_job.path, "wb");
        if (f) setvbuf(f, NULL, _IONBF, 0);
        sd_io_give();
        if (!f) { snprintf(s_job.ended, sizeof s_job.ended, "cannot create the file (errno %d)", errno); goto out; }
    }

    s_job.ring_held = true;      // from here until the reader confirms it let go
    if (!adsb_sdr_set_sink(&s_job.ring, SDR_REQ_MS)) {
        // It may still take it later: hand it back (or keep it held).
        if (adsb_sdr_set_sink(NULL, SDR_REQ_MS)) s_job.ring_held = false;
        snprintf(s_job.ended, sizeof s_job.ended, "the receiver did not take the ring");
        goto out;
    }
    s_job.t_first_us = s_job.t_last_us = 0;
    int64_t last_data_us = esp_timer_get_time();
    bool attached = true;
    while (!sdr_rec_done(&s_job.rec)) {
        if (s_job.stop) { snprintf(s_job.ended, sizeof s_job.ended, "stopped"); break; }
        // Every transfer the recording needs is in the ring (with no drops
        // so far, the stored count says so): let go of the stream, so that
        // the ring, sized for the recording, does not fill and drop the
        // samples after it. The card catches up from the ring.
        if (attached && !s_job.soak && s_job.ring.dropped == 0 &&
            (uint64_t)s_job.ring.stored * ADSB_USB_XFER_BYTES >= s_job.rec.target_bytes + 2ULL * ADSB_USB_XFER_BYTES) {
            if (adsb_sdr_set_sink(NULL, SDR_REQ_MS)) {
                attached = false;
                s_job.ring_held = false;
                s_job.captured_us = esp_timer_get_time();
            }
        }
        const uint8_t *d; uint32_t bytes, lost; bool gap; int64_t t;
        uint32_t n = sample_ring_peek(&s_job.ring, SDR_RUN_MAX, &d, &bytes, &gap, &lost, &t);
        int64_t now = esp_timer_get_time();
        if (n == 0) {
            if (!attached) {
                snprintf(s_job.ended, sizeof s_job.ended, "the ring ran out before the end (lost samples)");
                break;
            }
            if (now - last_data_us > (int64_t)SDR_STALL_MS * 1000) {
                snprintf(s_job.ended, sizeof s_job.ended, "no samples for %d s (dongle gone?)", SDR_STALL_MS / 1000);
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        last_data_us = now;
        if (s_job.t_first_us == 0) s_job.t_first_us = t;
        uint64_t pad; uint32_t take;
        sdr_rec_plan(&s_job.rec, gap, lost, bytes, &pad, &take);
        sdr_iq_stats_add(&s_job.iq, d, take);
        bool ok = true;
        if (f) {
            if (pad) ok = write_pad(f, io, pad);
            if (ok && take) ok = write_through(f, io, d, take);
        }
        sample_ring_release(&s_job.ring, n);
        s_job.t_last_us = now;
        if (!ok) { snprintf(s_job.ended, sizeof s_job.ended, "SD write failed (card full or busy?)"); break; }
    }
    if (attached && adsb_sdr_set_sink(NULL, SDR_REQ_MS)) s_job.ring_held = false;

out:
    if (f) {
        if (sd_io_take(5000)) { fclose(f); sd_io_give(); }
        else fclose(f);
        write_sidecar();
    }
    if (io) heap_caps_free(io);
    // The ring is freed by the console when it next starts a job or asks
    // for status, after the reader has let go of it; here only marked done.
    double dci, dcq, rms;
    sdr_iq_stats_get(&s_job.iq, &dci, &dcq, &rms);
    printf("\n  sdr %s: %s: %llu samples, %lu gaps (%lu unknown), %llu padded, %lu transfers dropped;"
           " DC %+.2f/%+.2f, RMS %.2f counts, %llu clipped\n",
           s_job.soak ? "soak" : "rec", s_job.ended,
           (unsigned long long)(s_job.rec.written_bytes / 2),
           (unsigned long)s_job.rec.gaps, (unsigned long)s_job.rec.unknown_gaps,
           (unsigned long long)s_job.rec.padded_samples, (unsigned long)s_job.ring.dropped,
           dci, dcq, rms, (unsigned long long)s_job.iq.clipped);
    s_job.running = false;
    vTaskDeleteWithCaps(NULL);
}

// The last job's ring, once its task is gone and the reader no longer
// points at it.
static void free_last_ring(void)
{
    if (!s_job.running && s_job.ring_mem && s_job.ring_held) {
        // The reader did not confirm it let go of the ring: keep it (7.9 MB
        // of PSRAM) rather than risk a write into freed memory. A new
        // reader (the dongle re-attached) starts without a sink.
        printf("  Note: the receiver did not release the last job's ring; its memory is kept\n");
        s_job.ring_held = false;
        s_job.ring_mem = NULL;
        return;
    }
    if (!s_job.running && s_job.ring_mem) {
        heap_caps_free(s_job.ring_mem);
        s_job.ring_mem = NULL;
    }
}

static void print_status(void)
{
    adsb_sdr_state_t st;
    adsb_sdr_get_state(&st);
    uint32_t starved = 0, cap = 0;
    adsb_sdr_usb_counters(&starved, &cap);
    if (st.rate_sps == 0) {
        printf("  Dongle:   none attached\n");
        return;
    }
    printf("  Dongle:   %s, %s\n", st.tuner, st.sdr_mode ? "in sdr mode (ADS-B paused)" : "on ADS-B");
    printf("  Tuned:    %lu Hz%s\n", (unsigned long)st.freq_hz,
           st.sdr_mode ? (st.freq_rc == 0 ? " (PLL locked)" : " (TUNING FAILED: PLL not locked?)") : "");
    printf("  Rate:     %lu S/s%s\n", (unsigned long)st.rate_sps, st.rate_rc ? " (last rate change FAILED)" : "");
    const int g = st.gain_tenths < 0 ? -st.gain_tenths : st.gain_tenths;
    printf("  Gain:     %s%d.%d dB%s\n", st.gain_tenths < 0 ? "-" : "", g / 10, g % 10,
           st.gain_rc ? " (last gain change FAILED)" : "");
    printf("  Bias-T:   %s\n", st.bias_tee ? "on" : "off");
    printf("  USB:      %.1f%% of samples arrived (last 5 s); endpoint ran dry %lu times since boot\n",
           cap / 10.0, (unsigned long)starved);
    if (s_job.running || s_job.rec.target_bytes) {
        const sdr_rec_t *r = &s_job.rec;
        uint32_t rate = s_job.at_start.rate_sps ? s_job.at_start.rate_sps : 1;
        printf("  %s %s: %llu of %llu s%s%s\n", s_job.soak ? "Soak" : "Rec ",
               s_job.running ? "running" : "done",
               (unsigned long long)(r->written_bytes / 2 / rate),
               (unsigned long long)(r->target_bytes / 2 / rate),
               s_job.soak ? "" : ", ", s_job.soak ? "" : s_job.path);
        printf("            ring %lu%% full now, %lu%% at most; %lu transfers dropped; %lu gaps (%lu unknown size), %llu samples padded\n",
               (unsigned long)(s_job.ring_mem ? sample_ring_fill(&s_job.ring) * 100 / (s_job.ring.slots - 1) : 0),
               (unsigned long)(s_job.ring.slots > 1 ? s_job.ring.max_fill * 100 / (s_job.ring.slots - 1) : 0),
               (unsigned long)s_job.ring.dropped, (unsigned long)r->gaps, (unsigned long)r->unknown_gaps,
               (unsigned long long)r->padded_samples);
        double dci, dcq, rms;
        sdr_iq_stats_get(&s_job.iq, &dci, &dcq, &rms);
        printf("            levels: DC I %+.2f, Q %+.2f counts; RMS %.2f counts; %.4f%% of samples clipped\n",
               dci, dcq, rms, s_job.iq.n ? 100.0 * (double)s_job.iq.clipped / (double)s_job.iq.n : 0.0);
        uint32_t st_now = 0;
        adsb_sdr_usb_counters(&st_now, NULL);
        printf("            endpoint ran dry %lu times during it%s%s\n",
               (unsigned long)(st_now - s_job.starved0),
               s_job.running ? "" : "; ended: ", s_job.running ? "" : s_job.ended);
    }
}

static void start_job(const sdr_cmd_t *c)
{
    if (s_job.running) { printf("  A %s is running: sdr stop first\n", s_job.soak ? "soak" : "recording"); return; }
    if (!adsb_sdr_mode()) { printf("  Tune first (sdr tune <freq> [rate <sps>] [gain <dB>]): the dongle is on ADS-B\n"); return; }
    free_last_ring();

    adsb_sdr_state_t st;
    adsb_sdr_get_state(&st);
    if (st.rate_sps == 0) { printf("  The dongle is not there (unplugged?)\n"); return; }
    if (st.freq_rc != 0) printf("  Note: the last tune FAILED (PLL not locked?); recording anyway\n");

    const uint64_t target = c->kind == SDR_CMD_SOAK ? 0 : (uint64_t)st.rate_sps * 2ULL * c->seconds;
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    const uint64_t budget = largest > SDR_PSRAM_SPARE ? largest - SDR_PSRAM_SPARE : 0;
    const uint32_t overhead = (uint32_t)(sample_ring_mem_size(1, ADSB_USB_XFER_BYTES) - ADSB_USB_XFER_BYTES);
    bool whole = false;
    uint32_t slots = sdr_ring_slots(target, ADSB_USB_XFER_BYTES, overhead + 8, budget, SDR_MIN_SLOTS, &whole);
    if (slots < 2) { printf("  Not enough PSRAM for the ring (largest free block %u kB)\n", (unsigned)(largest / 1024)); return; }
    size_t mem = sample_ring_mem_size(slots, ADSB_USB_XFER_BYTES);
    void *ring_mem = heap_caps_aligned_alloc(8, mem, MALLOC_CAP_SPIRAM);
    if (!ring_mem) { printf("  No PSRAM for the %u kB ring\n", (unsigned)(mem / 1024)); return; }

    memset(&s_job, 0, sizeof s_job);
    s_job.ring_mem = ring_mem;
    sample_ring_init(&s_job.ring, ring_mem, slots, ADSB_USB_XFER_BYTES);
    s_job.soak = c->kind == SDR_CMD_SOAK;
    s_job.seconds = c->seconds;
    s_job.at_start = st;
    sdr_rec_init(&s_job.rec, st.rate_sps, c->seconds);
    char compact[24];
    utc_stamp(s_job.start_utc, sizeof s_job.start_utc, compact, sizeof compact);
    adsb_sdr_usb_counters(&s_job.starved0, NULL);
    if (!s_job.soak) {
        sdr_make_stem(s_job.stem, sizeof s_job.stem, c->name, st.freq_hz, st.rate_sps, compact);
        snprintf(s_job.path, sizeof s_job.path, "%s/%s.cu8", SDR_DIR, s_job.stem);
    }
    s_job.running = true;
    if (xTaskCreateWithCaps(sdr_job_task, "sdr_job", SDR_TASK_STACK, NULL, SDR_TASK_PRIO, NULL,
                            MALLOC_CAP_SPIRAM) != pdPASS) {
        s_job.running = false;
        heap_caps_free(s_job.ring_mem);
        s_job.ring_mem = NULL;
        printf("  Could not start the job task\n");
        return;
    }
    if (s_job.soak)
        printf("  Soak started: %lu s at %lu S/s; counting samples, writing nothing. 'sdr' shows progress.\n",
               (unsigned long)c->seconds, (unsigned long)st.rate_sps);
    else {
        printf("  Recording %lu s at %lu S/s (%llu MB) to %s (+ .txt). 'sdr' shows progress.\n",
               (unsigned long)c->seconds, (unsigned long)st.rate_sps,
               (unsigned long long)(s_job.rec.target_bytes / 1000000ULL), s_job.path);
        const uint32_t ring_ms = (uint32_t)((uint64_t)slots * (ADSB_USB_XFER_BYTES / 2) * 1000ULL / st.rate_sps);
        if (whole)
            printf("  All of it fits in a %u kB ring: nothing will be dropped; the card catches up after.\n",
                   (unsigned)(mem / 1024));
        else
            printf("  It does not fit in memory (ring of %u kB, %lu ms). The SD card writes about 1 MB/s in SPI\n"
                   "  mode, so where it falls behind, transfers drop and are filled with silence (see the .txt).\n",
                   (unsigned)(mem / 1024), (unsigned long)ring_ms);
    }
}

void sdr_dev_command(const char *sub, const char *rest)
{
    sdr_cmd_t c;
    char err[96];
    if (!sdr_parse_cmd(sub, rest, &c, err, sizeof err)) {
        printf("  sdr: %s\n", err);
        return;
    }
    switch (c.kind) {
    case SDR_CMD_STATUS:
        free_last_ring();
        print_status();
        break;
    case SDR_CMD_TUNE:
    case SDR_CMD_GAIN: {
        if (s_job.running && c.kind == SDR_CMD_TUNE) {
            printf("  A %s is running: sdr stop first\n", s_job.soak ? "soak" : "recording");
            break;
        }
        if (c.kind == SDR_CMD_GAIN && !adsb_sdr_mode()) {
            printf("  Tune first: the dongle is on ADS-B (its gain is set with `gain`)\n");
            break;
        }
        adsb_sdr_req_t q = {
            .freq_hz = c.kind == SDR_CMD_TUNE ? c.freq_hz : 0,
            .rate_sps = c.has_rate ? c.rate_sps : 0,
            .has_gain = c.has_gain,
            .gain_tenths = c.gain_tenths,
        };
        if (!adsb_sdr_request(ADSB_SDR_TUNE, &q, SDR_REQ_MS, err, sizeof err)) {
            printf("  sdr: %s\n", err);
            break;
        }
        print_status();
        break;
    }
    case SDR_CMD_REC:
    case SDR_CMD_SOAK:
        start_job(&c);
        break;
    case SDR_CMD_STOP:
        if (s_job.running) { s_job.stop = true; printf("  Stop requested\n"); }
        else printf("  Nothing running\n");
        break;
    case SDR_CMD_ADSB:
        if (s_job.running) {
            s_job.stop = true;
            for (int i = 0; i < 100 && s_job.running; i++) vTaskDelay(pdMS_TO_TICKS(50));
        }
        if (!adsb_sdr_mode()) { printf("  The dongle is already on ADS-B\n"); break; }
        if (!adsb_sdr_request(ADSB_SDR_ADSB, NULL, SDR_REQ_MS, err, sizeof err)) {
            printf("  sdr: %s\n", err);
            break;
        }
        free_last_ring();
        print_status();
        break;
    }
}
