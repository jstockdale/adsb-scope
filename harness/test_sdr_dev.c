// test_sdr_dev.c - host tests for sdr_dev_core (the `sdr` console command's
// pure part), and for a recording made through the real sample ring: lost
// transfers become silence of the right length, so a file's timing holds.
#include "sdr_dev_core.h"
#include "sample_ring.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void test_parse_hz(void)
{
    uint32_t v;
    CHECK(sdr_parse_hz("1694100000", &v) && v == 1694100000u);
    CHECK(sdr_parse_hz("1694.1M", &v) && v == 1694100000u);
    CHECK(sdr_parse_hz("1694.1m", &v) && v == 1694100000u);
    CHECK(sdr_parse_hz("1.6941G", &v) && v == 1694100000u);
    CHECK(sdr_parse_hz("2.4M", &v) && v == 2400000u);
    CHECK(sdr_parse_hz("2048k", &v) && v == 2048000u);
    CHECK(sdr_parse_hz("2.048M", &v) && v == 2048000u);
    CHECK(sdr_parse_hz("1090M", &v) && v == 1090000000u);
    CHECK(sdr_parse_hz("0", &v) && v == 0);
    CHECK(sdr_parse_hz("4294.967295M", &v) && v == 4294967295u);
    CHECK(!sdr_parse_hz("4294.967296M", &v));
    CHECK(!sdr_parse_hz("4.294967295G", &v));   // 9 decimals
    CHECK(!sdr_parse_hz("5G", &v));
    CHECK(!sdr_parse_hz("", &v));
    CHECK(!sdr_parse_hz(NULL, &v));
    CHECK(!sdr_parse_hz("M", &v));
    CHECK(!sdr_parse_hz(".5M", &v));
    CHECK(!sdr_parse_hz("1.M", &v));
    CHECK(!sdr_parse_hz("1694.1MHz", &v));
    CHECK(!sdr_parse_hz("1694,1M", &v));
    CHECK(!sdr_parse_hz("-1M", &v));
    CHECK(!sdr_parse_hz("1.5", &v));          // not a whole number of Hz
    CHECK(!sdr_parse_hz("1.0000001M", &v));   // 7 decimals
    CHECK(sdr_parse_hz("1.000001M", &v) && v == 1000001u);
    CHECK(!sdr_parse_hz("99999999999", &v));
}

static void test_limits(void)
{
    CHECK(!sdr_rate_ok(225000));
    CHECK(sdr_rate_ok(225001));
    CHECK(sdr_rate_ok(300000));
    CHECK(!sdr_rate_ok(300001));
    CHECK(!sdr_rate_ok(900000));
    CHECK(sdr_rate_ok(900001));
    CHECK(sdr_rate_ok(2048000));
    CHECK(sdr_rate_ok(2400000));
    CHECK(sdr_rate_ok(3200000));
    CHECK(!sdr_rate_ok(3200001));
    CHECK(!sdr_rate_ok(0));
    CHECK(!sdr_freq_ok(23999999));
    CHECK(sdr_freq_ok(24000000));
    CHECK(sdr_freq_ok(1694100000));
    CHECK(sdr_freq_ok(2200000000u));
    CHECK(!sdr_freq_ok(2200000001u));

    int t;
    CHECK(sdr_parse_gain("42", &t) && t == 420);
    CHECK(sdr_parse_gain("42.1", &t) && t == 421);
    CHECK(sdr_parse_gain("0", &t) && t == 0);
    CHECK(sdr_parse_gain("-1.5", &t) && t == -15);
    CHECK(!sdr_parse_gain("42.15", &t));
    CHECK(!sdr_parse_gain("42.", &t));
    CHECK(!sdr_parse_gain("abc", &t));
    CHECK(!sdr_parse_gain("", &t));
    CHECK(!sdr_parse_gain("101", &t));
    CHECK(!sdr_parse_gain("-", &t));
}

static void test_cmd(void)
{
    sdr_cmd_t c;
    char err[96];

    CHECK(sdr_parse_cmd(NULL, NULL, &c, err, sizeof err) && c.kind == SDR_CMD_STATUS);
    CHECK(sdr_parse_cmd("status", NULL, &c, err, sizeof err) && c.kind == SDR_CMD_STATUS);
    CHECK(!sdr_parse_cmd("status", "x", &c, err, sizeof err) && err[0]);
    CHECK(sdr_parse_cmd("stop", NULL, &c, err, sizeof err) && c.kind == SDR_CMD_STOP);
    CHECK(sdr_parse_cmd("adsb", "  ", &c, err, sizeof err) && c.kind == SDR_CMD_ADSB);
    CHECK(!sdr_parse_cmd("adsb", "now", &c, err, sizeof err));

    CHECK(sdr_parse_cmd("tune", "1694.1M", &c, err, sizeof err));
    CHECK(c.kind == SDR_CMD_TUNE && c.freq_hz == 1694100000u && !c.has_rate && !c.has_gain);
    CHECK(sdr_parse_cmd("tune", "1694.1M rate 2.4M gain 42.1", &c, err, sizeof err));
    CHECK(c.freq_hz == 1694100000u && c.has_rate && c.rate_sps == 2400000u && c.has_gain && c.gain_tenths == 421);
    CHECK(sdr_parse_cmd("tune", "  1090M   gain 20  rate 2048k ", &c, err, sizeof err));
    CHECK(c.freq_hz == 1090000000u && c.rate_sps == 2048000u && c.gain_tenths == 200);
    CHECK(!sdr_parse_cmd("tune", NULL, &c, err, sizeof err) && strstr(err, "frequency"));
    CHECK(!sdr_parse_cmd("tune", "3G", &c, err, sizeof err) && strstr(err, "outside"));
    CHECK(!sdr_parse_cmd("tune", "1694.1M rate 500k", &c, err, sizeof err) && strstr(err, "rate must"));
    CHECK(!sdr_parse_cmd("tune", "1694.1M rate", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("tune", "1694.1M gain", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("tune", "1694.1M ppm 3", &c, err, sizeof err));

    CHECK(sdr_parse_cmd("gain", "38.6", &c, err, sizeof err) && c.kind == SDR_CMD_GAIN && c.gain_tenths == 386);
    CHECK(!sdr_parse_cmd("gain", NULL, &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("gain", "38 40", &c, err, sizeof err));

    CHECK(sdr_parse_cmd("rec", "10", &c, err, sizeof err) && c.kind == SDR_CMD_REC && c.seconds == 10 && c.name[0] == '\0');
    CHECK(sdr_parse_cmd("rec", "30 goes18_dish", &c, err, sizeof err) && c.seconds == 30 && strcmp(c.name, "goes18_dish") == 0);
    CHECK(sdr_parse_cmd("rec", "3600", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("rec", "3601", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("rec", "0", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("rec", "1.5", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("rec", NULL, &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("rec", "10 a b", &c, err, sizeof err));
    CHECK(sdr_parse_cmd("rec", "10 0123456789012345678901234567890123456789", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("rec", "10 01234567890123456789012345678901234567890", &c, err, sizeof err) && strstr(err, "40"));

    CHECK(sdr_parse_cmd("soak", "7200", &c, err, sizeof err) && c.kind == SDR_CMD_SOAK && c.seconds == 7200);
    CHECK(sdr_parse_cmd("soak", "86400", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("soak", "86401", &c, err, sizeof err));
    CHECK(!sdr_parse_cmd("soak", "10 x", &c, err, sizeof err));

    CHECK(!sdr_parse_cmd("record", "10", &c, err, sizeof err) && strstr(err, "unknown"));
    CHECK(sdr_parse_cmd("tune", "1694.1M", &c, NULL, 0));
    CHECK(!sdr_parse_cmd("tune", "x", &c, NULL, 0));
}

static void test_rec_plan(void)
{
    sdr_rec_t r;
    uint64_t pad; uint32_t take;

    sdr_rec_init(&r, 2400000, 10);
    CHECK(r.target_bytes == 48000000ULL);

    // A gap before the first sample is not a gap in the file.
    sdr_rec_plan(&r, true, 1000, 5632, &pad, &take);
    CHECK(pad == 0 && take == 5632 && r.gaps == 0 && r.written_bytes == 5632);

    // A known loss is filled with silence; an unknown one is counted.
    sdr_rec_plan(&r, true, 2816, 5632, &pad, &take);
    CHECK(pad == 5632 && take == 5632 && r.gaps == 1 && r.unknown_gaps == 0 && r.padded_samples == 2816);
    sdr_rec_plan(&r, true, 0, 5632, &pad, &take);
    CHECK(pad == 0 && take == 5632 && r.gaps == 2 && r.unknown_gaps == 1);

    // An odd run is taken one byte short.
    sdr_rec_plan(&r, false, 0, 101, &pad, &take);
    CHECK(take == 100);

    // The end: cut at the target, padding first.
    sdr_rec_init(&r, 1000, 1);    // 2000 bytes
    sdr_rec_plan(&r, false, 0, 1500, &pad, &take);
    CHECK(take == 1500 && !sdr_rec_done(&r));
    sdr_rec_plan(&r, true, 200, 1500, &pad, &take);
    CHECK(pad == 400 && take == 100 && sdr_rec_done(&r) && r.written_bytes == 2000);
    sdr_rec_plan(&r, false, 0, 1500, &pad, &take);
    CHECK(pad == 0 && take == 0 && r.written_bytes == 2000);

    // Padding alone can reach the target.
    sdr_rec_init(&r, 1000, 1);
    sdr_rec_plan(&r, false, 0, 1000, &pad, &take);
    sdr_rec_plan(&r, true, 100000, 1000, &pad, &take);
    CHECK(pad == 1000 && take == 0 && sdr_rec_done(&r) && r.padded_samples == 500);
}

// A recording through the real ring, as the device makes it: a producer
// stores transfers (some dropped when the consumer falls behind, some lost
// before they reach the ring), a consumer drains runs and writes what
// sdr_rec_plan says. Each sample carries its own index (mod 256) in I, so
// the file shows whether every sample sits where its time says it should.
#define XFER 5632u
#define SLOTS 8u
static void test_ring_recording(void)
{
    sample_ring_t ring;
    void *mem = aligned_alloc(8, (sample_ring_mem_size(SLOTS, XFER) + 7) & ~(size_t)7);
    CHECK(mem && sample_ring_init(&ring, mem, SLOTS, XFER));

    const uint32_t rate = 100000, seconds = 3;
    sdr_rec_t rec;
    sdr_rec_init(&rec, rate, seconds);
    uint8_t *file = malloc((size_t)rec.target_bytes);
    uint64_t fpos = 0;

    uint8_t xfer[XFER];
    uint64_t sample_no = 0;          // on-air index of the next sample produced
    uint64_t first_sample = 0;       // on-air index of the file's first sample
    bool started = false;
    unsigned step = 0;
    uint32_t known_lost = 0;

    while (!sdr_rec_done(&rec) && step < 100000) {
        step++;
        // Every 7th transfer is lost before the ring (the endpoint ran
        // dry) with its size known; every 23rd with its size unknown.
        if (step % 7 == 0) {
            sample_ring_note_loss(&ring, XFER / 2);
            known_lost += XFER / 2;
            sample_no += XFER / 2;
            continue;
        }
        for (uint32_t i = 0; i < XFER / 2; i++) {
            xfer[2 * i] = (uint8_t)(sample_no + i);
            xfer[2 * i + 1] = 0x55;
        }
        if (step % 23 == 0) {
            sample_ring_note_loss(&ring, 0);   // unknown: file timing breaks here
        }
        sample_ring_put(&ring, xfer, XFER, (int64_t)step);
        sample_no += XFER / 2;

        // The consumer falls behind now and then (the SD card was slow)
        // for ten transfers, so the ring fills and drops some.
        if ((step / 10) % 6 == 5) continue;
        for (;;) {
            const uint8_t *d; uint32_t bytes, lost; bool gap; int64_t t;
            uint32_t n = sample_ring_peek(&ring, 4 * XFER, &d, &bytes, &gap, &lost, &t);
            if (n == 0) break;
            uint64_t pad; uint32_t take;
            sdr_rec_plan(&rec, gap, lost, bytes, &pad, &take);
            if (!started && take) {
                started = true;
                first_sample = (uint64_t)d[0];   // mod 256 is enough
            }
            memset(file + fpos, SDR_PAD_BYTE, (size_t)pad);
            fpos += pad;
            memcpy(file + fpos, d, take);
            fpos += take;
            sample_ring_release(&ring, n);
            if (sdr_rec_done(&rec)) break;
        }
    }
    CHECK(sdr_rec_done(&rec));
    CHECK(fpos == rec.target_bytes);
    CHECK(rec.gaps > 0 && rec.unknown_gaps > 0 && rec.padded_samples > 0);
    CHECK(ring.dropped > 0);

    // Every sample is either a real one (Q = 0x55) or padding.
    uint64_t bad = 0, real = 0, pads = 0;
    for (uint64_t s = 0; s < fpos / 2; s++) {
        uint8_t i = file[2 * s], q = file[2 * s + 1];
        if (i == SDR_PAD_BYTE && q == SDR_PAD_BYTE) pads++;
        else if (q == 0x55) real++;
        else bad++;
    }
    CHECK(bad == 0);
    CHECK(pads == rec.padded_samples);
    CHECK(real + pads == fpos / 2);

    // Every real sample sits at its own index (mod 256) counted from the
    // file's first: padding kept time. Only an unknown gap may break it,
    // so the walk may re-sync no more often than there were unknown gaps.
    // Ring drops and losses of known size cost no re-sync.
    uint8_t expect;
    uint64_t resync = 0;
    expect = (uint8_t)first_sample;
    for (uint64_t s = 0; s < fpos / 2; s++) {
        uint8_t i = file[2 * s];
        if (i == SDR_PAD_BYTE && file[2 * s + 1] == SDR_PAD_BYTE) { expect++; continue; }
        if (i != expect) { resync++; expect = i; }
        expect++;
    }
    CHECK(resync <= rec.unknown_gaps);
    printf("  ring recording: %llu samples, %u gaps (%u unknown), %llu padded, %u transfers dropped, %llu re-syncs, %u lost upstream\n",
           (unsigned long long)(fpos / 2), rec.gaps, rec.unknown_gaps,
           (unsigned long long)rec.padded_samples, ring.dropped,
           (unsigned long long)resync, known_lost);
    free(file);
    free(mem);
}

static void test_ring_slots(void)
{
    bool whole;
    const uint32_t X = 5632, O = 24;
    // 2 s at 2.4 Msps = 9.6 MB: fits a 12 MB budget whole.
    uint32_t n = sdr_ring_slots(9600000ULL, X, O, 12000000ULL, 192, &whole);
    CHECK(whole && n == (9600000u + X - 1) / X + 3);
    CHECK((uint64_t)(n - 1) * X >= 9600000ULL);       // holds the whole recording, one slot spare
    // 10 s does not: as many as fit, not fewer than the minimum.
    n = sdr_ring_slots(48000000ULL, X, O, 12000000ULL, 192, &whole);
    CHECK(!whole && n == 12000000u / (X + O));
    CHECK(sdr_ring_slots(48000000ULL, X, O, 100000ULL, 192, &whole) == 0 && !whole);
    // A soak: the minimum.
    CHECK(sdr_ring_slots(0, X, O, 12000000ULL, 192, &whole) == 192 && !whole);
    CHECK(sdr_ring_slots(0, X, O, 1000ULL, 192, &whole) == 0);
    // Tiny recording: small ring, whole.
    n = sdr_ring_slots(100, X, O, 12000000ULL, 192, &whole);
    CHECK(whole && n == 4);
    CHECK(sdr_ring_slots(100, 0, O, 12000000ULL, 192, &whole) == 0);
}

static void test_iq_stats(void)
{
    sdr_iq_stats_t st = {0};
    double dci, dcq, rms;
    sdr_iq_stats_get(&st, &dci, &dcq, &rms);
    CHECK(dci == 0 && dcq == 0 && rms == 0);
    // I alternating 127/128 (mean 127.5, rms 0.5), Q constant 137.5? use 137/138
    uint8_t b[8] = {127, 137, 128, 138, 127, 137, 128, 138};
    sdr_iq_stats_add(&st, b, sizeof b);
    sdr_iq_stats_get(&st, &dci, &dcq, &rms);
    CHECK(st.n == 4 && st.clipped == 0);
    CHECK(fabs(dci - 0.0) < 1e-9 && fabs(dcq - 10.0) < 1e-9);
    // rms over I (0.5) and Q (10.0 +/- 0.5): sqrt((0.25 + 100.25)/2)
    CHECK(fabs(rms - sqrt((0.25 + 100.25) / 2.0)) < 1e-9);
    uint8_t c[4] = {0, 128, 255, 255};
    sdr_iq_stats_add(&st, c, sizeof c);
    CHECK(st.n == 6 && st.clipped == 2);
    // An odd byte count ignores the last byte.
    sdr_iq_stats_add(&st, c, 3);
    CHECK(st.n == 7 && st.clipped == 3);
}

static void test_names(void)
{
    char b[96];
    sdr_make_stem(b, sizeof b, "goes18 dish!", 1694100000u, 2400000u, "20261229T235900Z");
    CHECK(strcmp(b, "goes18_dish__1694100k_2400000sps_20261229T235900Z") == 0);
    sdr_make_stem(b, sizeof b, "", 1090000000u, 2048000u, "");
    CHECK(strcmp(b, "iq_1090000k_2048000sps") == 0);
    sdr_make_stem(b, sizeof b, NULL, 1090000000u, 2048000u, "a/b");
    CHECK(strcmp(b, "iq_1090000k_2048000sps_a_b") == 0);
    sdr_make_stem(b, 10, "abc", 1090000000u, 2048000u, "x");
    CHECK(strlen(b) == 9);

    sdr_rec_t r;
    sdr_rec_init(&r, 2400000, 10);
    r.written_bytes = 48000000; r.gaps = 2; r.unknown_gaps = 1; r.padded_samples = 2816;
    sdr_sidecar_t s = {
        .file = "iq_x.cu8", .center_hz = 1694100000u, .rate_sps = 2400000u,
        .rate_actual_sps = 2400000u, .gain_tenths = 421, .tuner = "E4000",
        .pll_locked = true, .bias_tee = true, .start_utc = "2026-12-29T23:59:00Z",
        .firmware = "abc1234", .seconds = 10, .rec = &r, .ring_drops = 3,
        .usb_starved = 4, .elapsed_ms = 10012, .ended = "complete",
    };
    sdr_iq_stats_t iq = {0};
    uint8_t lv[4] = {137, 117, 255, 128};
    sdr_iq_stats_add(&iq, lv, sizeof lv);
    s.iq = &iq;
    char t[1024];
    int n = sdr_format_sidecar(&s, t, sizeof t);
    CHECK(strstr(t, "dc_i: +68.50\n") && strstr(t, "clipped_pct: 50.0000\n"));
    CHECK(n > 0 && (size_t)n < sizeof t);
    CHECK(strstr(t, "center_hz: 1694100000\n"));
    CHECK(strstr(t, "samples: 24000000\n"));
    CHECK(strstr(t, "duration_ms: 10000\n"));
    CHECK(strstr(t, "gain_db: 42.1\n"));
    CHECK(strstr(t, "pll_locked: yes\n"));
    CHECK(strstr(t, "gaps: 2\n") && strstr(t, "gaps_unknown_size: 1\n"));
    CHECK(strstr(t, "padded_samples: 2816\n"));
    CHECK(strstr(t, "ring_drops: 3\n") && strstr(t, "usb_starved: 4\n"));
    CHECK(strstr(t, "ended: complete\n") && strstr(t, "firmware: abc1234\n"));
    s.gain_tenths = -5;
    sdr_format_sidecar(&s, t, sizeof t);
    CHECK(strstr(t, "gain_db: -0.5\n"));
    s.gain_tenths = -15;
    sdr_format_sidecar(&s, t, sizeof t);
    CHECK(strstr(t, "gain_db: -1.5\n"));
    // A short buffer is cut, not overrun.
    char small[16];
    n = sdr_format_sidecar(&s, small, sizeof small);
    CHECK(n > 16 && strlen(small) == 15);
}

int main(void)
{
    test_parse_hz();
    test_limits();
    test_cmd();
    test_rec_plan();
    test_ring_recording();
    test_ring_slots();
    test_iq_stats();
    test_names();
    printf("test_sdr_dev: %d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
