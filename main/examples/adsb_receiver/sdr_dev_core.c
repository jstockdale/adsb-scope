// sdr_dev_core.c - see sdr_dev_core.h.
#include "sdr_dev_core.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

bool sdr_parse_hz(const char *s, uint32_t *out)
{
    if (!s || !out || !*s) return false;
    uint64_t ip = 0;     // integer part
    uint64_t fp = 0;     // fraction digits, as an integer
    int fdig = 0;        // how many
    const char *p = s;
    if (!isdigit((unsigned char)*p)) return false;
    while (isdigit((unsigned char)*p)) {
        ip = ip * 10 + (uint64_t)(*p - '0');
        if (ip > 10000000000ULL) return false;
        p++;
    }
    if (*p == '.') {
        p++;
        if (!isdigit((unsigned char)*p)) return false;
        while (isdigit((unsigned char)*p)) {
            if (fdig == 6) return false;
            fp = fp * 10 + (uint64_t)(*p - '0');
            fdig++;
            p++;
        }
    }
    uint64_t mult = 1;
    switch (*p) {
        case '\0': break;
        case 'k': case 'K': mult = 1000ULL; p++; break;
        case 'm': case 'M': mult = 1000000ULL; p++; break;
        case 'g': case 'G': mult = 1000000000ULL; p++; break;
        default: return false;
    }
    if (*p != '\0') return false;
    uint64_t scale = 1;
    for (int i = 0; i < fdig; i++) scale *= 10;
    // A fraction must come out whole in Hz.
    if (fdig > 0 && (fp * mult) % scale != 0) return false;
    uint64_t hz = ip * mult + fp * mult / scale;
    if (hz > 0xFFFFFFFFULL) return false;
    *out = (uint32_t)hz;
    return true;
}

bool sdr_rate_ok(uint32_t sps)
{
    return (sps > 225000 && sps <= 300000) || (sps > 900000 && sps <= 3200000);
}

bool sdr_freq_ok(uint32_t hz)
{
    return hz >= 24000000u && hz <= 2200000000u;
}

bool sdr_parse_gain(const char *s, int *tenths)
{
    if (!s || !tenths || !*s) return false;
    int sign = 1;
    const char *p = s;
    if (*p == '-') { sign = -1; p++; }
    if (!isdigit((unsigned char)*p)) return false;
    int v = 0;
    while (isdigit((unsigned char)*p)) {
        v = v * 10 + (*p - '0');
        if (v > 100) return false;
        p++;
    }
    v *= 10;
    if (*p == '.') {
        p++;
        if (!isdigit((unsigned char)*p)) return false;
        v += *p - '0';
        p++;
    }
    if (*p != '\0') return false;
    *tenths = sign * v;
    return true;
}

// Next word of 'rest' into w (at most wlen-1 characters); returns the text
// after it, or NULL at the end.
static const char *next_word(const char *rest, char *w, size_t wlen, bool *too_long)
{
    w[0] = '\0';
    if (too_long) *too_long = false;
    if (!rest) return NULL;
    while (*rest == ' ' || *rest == '\t') rest++;
    if (!*rest) return NULL;
    size_t n = 0;
    while (*rest && *rest != ' ' && *rest != '\t') {
        if (n + 1 < wlen) w[n++] = *rest;
        else if (too_long) *too_long = true;
        rest++;
    }
    w[n] = '\0';
    return rest;
}

static bool fail(char *err, size_t err_len, const char *why)
{
    if (err && err_len) snprintf(err, err_len, "%s", why);
    return false;
}

static bool parse_seconds(const char *w, uint32_t max, uint32_t *out)
{
    if (!*w) return false;
    uint32_t v = 0;
    for (const char *p = w; *p; p++) {
        if (!isdigit((unsigned char)*p)) return false;
        v = v * 10 + (uint32_t)(*p - '0');
        if (v > max) return false;
    }
    if (v == 0) return false;
    *out = v;
    return true;
}

bool sdr_parse_cmd(const char *sub, const char *rest, sdr_cmd_t *out,
                   char *err, size_t err_len)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (err && err_len) err[0] = '\0';
    char w[48];
    bool long_word;

    if (!sub || !*sub || strcmp(sub, "status") == 0) {
        if (next_word(rest, w, sizeof w, NULL)) return fail(err, err_len, "status takes no arguments");
        out->kind = SDR_CMD_STATUS;
        return true;
    }
    if (strcmp(sub, "stop") == 0 || strcmp(sub, "adsb") == 0) {
        if (next_word(rest, w, sizeof w, NULL)) return fail(err, err_len, "takes no arguments");
        out->kind = sub[0] == 's' ? SDR_CMD_STOP : SDR_CMD_ADSB;
        return true;
    }
    if (strcmp(sub, "tune") == 0) {
        out->kind = SDR_CMD_TUNE;
        rest = next_word(rest, w, sizeof w, NULL);
        if (!rest) return fail(err, err_len, "tune needs a frequency (e.g. 1694.1M)");
        if (!sdr_parse_hz(w, &out->freq_hz)) return fail(err, err_len, "frequency not understood (e.g. 1694.1M or 1694100000)");
        if (!sdr_freq_ok(out->freq_hz)) return fail(err, err_len, "frequency outside 24 MHz..2.2 GHz");
        while ((rest = next_word(rest, w, sizeof w, NULL)) != NULL) {
            if (strcmp(w, "rate") == 0) {
                rest = next_word(rest, w, sizeof w, NULL);
                if (!rest || !sdr_parse_hz(w, &out->rate_sps)) return fail(err, err_len, "rate needs a value (e.g. 2.4M or 2048k)");
                if (!sdr_rate_ok(out->rate_sps)) return fail(err, err_len, "rate must be 225001..300000 or 900001..3200000 S/s");
                out->has_rate = true;
            } else if (strcmp(w, "gain") == 0) {
                rest = next_word(rest, w, sizeof w, NULL);
                if (!rest || !sdr_parse_gain(w, &out->gain_tenths)) return fail(err, err_len, "gain needs dB (e.g. 42 or 42.1)");
                out->has_gain = true;
            } else {
                return fail(err, err_len, "after the frequency: rate <sps> and/or gain <dB>");
            }
        }
        return true;
    }
    if (strcmp(sub, "gain") == 0) {
        out->kind = SDR_CMD_GAIN;
        rest = next_word(rest, w, sizeof w, NULL);
        if (!rest || !sdr_parse_gain(w, &out->gain_tenths)) return fail(err, err_len, "gain needs dB (e.g. 42 or 42.1)");
        if (next_word(rest, w, sizeof w, NULL)) return fail(err, err_len, "gain takes one value");
        out->has_gain = true;
        return true;
    }
    if (strcmp(sub, "rec") == 0 || strcmp(sub, "soak") == 0) {
        const bool rec = sub[0] == 'r';
        out->kind = rec ? SDR_CMD_REC : SDR_CMD_SOAK;
        rest = next_word(rest, w, sizeof w, NULL);
        if (!rest || !parse_seconds(w, rec ? SDR_REC_MAX_S : SDR_SOAK_MAX_S, &out->seconds))
            return fail(err, err_len, rec ? "rec needs seconds, 1..3600" : "soak needs seconds, 1..86400");
        if (rec) {
            rest = next_word(rest, out->name, sizeof out->name, &long_word);
            if (rest && long_word) return fail(err, err_len, "name longer than 40 characters");
        }
        if (next_word(rest, w, sizeof w, NULL)) return fail(err, err_len, rec ? "rec takes seconds and a name" : "soak takes seconds");
        return true;
    }
    return fail(err, err_len, "unknown: try sdr status|tune|gain|rec|soak|stop|adsb");
}

void sdr_rec_init(sdr_rec_t *r, uint32_t rate_sps, uint32_t seconds)
{
    memset(r, 0, sizeof(*r));
    r->target_bytes = (uint64_t)rate_sps * 2ULL * (uint64_t)seconds;
}

void sdr_rec_plan(sdr_rec_t *r, bool gap, uint32_t lost_samples, uint32_t run_bytes,
                  uint64_t *pad_bytes, uint32_t *take_bytes)
{
    uint64_t pad = 0;
    uint32_t take = 0;
    // Nothing before the first sample is a gap: the recording starts there.
    if (gap && r->written_bytes > 0) {
        r->gaps++;
        if (lost_samples == 0) r->unknown_gaps++;
        else pad = (uint64_t)lost_samples * 2ULL;
    }
    uint64_t room = r->target_bytes - r->written_bytes;
    if (pad > room) pad = room;
    room -= pad;
    take = run_bytes & ~1u;
    if (take > room) take = (uint32_t)room;
    r->written_bytes += pad + take;
    r->padded_samples += pad / 2;
    *pad_bytes = pad;
    *take_bytes = take;
}

bool sdr_rec_done(const sdr_rec_t *r)
{
    return r->written_bytes >= r->target_bytes;
}

uint32_t sdr_ring_slots(uint64_t target_bytes, uint32_t xfer_bytes, uint32_t per_slot_overhead,
                        uint64_t budget_bytes, uint32_t min_slots, bool *whole)
{
    if (whole) *whole = false;
    if (xfer_bytes == 0) return 0;
    const uint64_t per = (uint64_t)xfer_bytes + per_slot_overhead;
    const uint64_t fit = budget_bytes / per;
    if (target_bytes > 0) {
        // One slot always stays empty, and the first and last transfers
        // may be partly outside the recording.
        uint64_t need = (target_bytes + xfer_bytes - 1) / xfer_bytes + 3;
        if (need <= fit && need <= 0xFFFFFFFFULL) {
            if (whole) *whole = true;
            return (uint32_t)need;
        }
        if (fit < min_slots) return 0;
        return fit > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)fit;
    }
    return fit >= min_slots ? min_slots : 0;
}

void sdr_iq_stats_add(sdr_iq_stats_t *st, const uint8_t *iq, uint32_t bytes)
{
    uint64_t si = 0, sq = 0, ss = 0, clip = 0;
    const uint32_t n = bytes / 2;
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t i = iq[2 * k], q = iq[2 * k + 1];
        si += i;
        sq += q;
        const int32_t di = 2 * (int32_t)i - 255, dq = 2 * (int32_t)q - 255;
        ss += (uint64_t)(di * di) + (uint64_t)(dq * dq);
        clip += (i == 0 || i == 255 || q == 0 || q == 255);
    }
    st->n += n;
    st->sum_i += si;
    st->sum_q += sq;
    st->sum_sq += ss;
    st->clipped += clip;
}

void sdr_iq_stats_get(const sdr_iq_stats_t *st, double *dc_i, double *dc_q, double *rms)
{
    if (st->n == 0) { *dc_i = *dc_q = *rms = 0; return; }
    *dc_i = (double)st->sum_i / (double)st->n - 127.5;
    *dc_q = (double)st->sum_q / (double)st->n - 127.5;
    // sum_sq is of (2v-255)^2 = 4 (v-127.5)^2, over 2n components
    *rms = sqrt((double)st->sum_sq / (4.0 * 2.0 * (double)st->n));
}

static void sanitise(char *dst, size_t dst_len, const char *src)
{
    size_t n = 0;
    for (; src && *src && n + 1 < dst_len; src++) {
        unsigned char c = (unsigned char)*src;
        dst[n++] = (isalnum(c) || c == '-' || c == '_') ? (char)c : '_';
    }
    dst[n] = '\0';
}

void sdr_make_stem(char *out, size_t out_len, const char *name,
                   uint32_t freq_hz, uint32_t rate_sps, const char *stamp)
{
    char n[SDR_NAME_MAX + 1], st[24];
    sanitise(n, sizeof n, (name && *name) ? name : "iq");
    sanitise(st, sizeof st, stamp ? stamp : "");
    snprintf(out, out_len, "%s_%luk_%lusps%s%s", n,
             (unsigned long)(freq_hz / 1000u), (unsigned long)rate_sps,
             st[0] ? "_" : "", st);
}

int sdr_format_sidecar(const sdr_sidecar_t *s, char *buf, size_t buf_len)
{
    const sdr_rec_t *r = s->rec;
    const uint64_t samples = r ? r->written_bytes / 2 : 0;
    const uint32_t rate = s->rate_actual_sps ? s->rate_actual_sps : s->rate_sps;
    const uint64_t ms = rate ? samples * 1000ULL / rate : 0;
    const int g = s->gain_tenths < 0 ? -s->gain_tenths : s->gain_tenths;
    double dci = 0, dcq = 0, rms = 0, clip_pct = 0;
    if (s->iq && s->iq->n) {
        sdr_iq_stats_get(s->iq, &dci, &dcq, &rms);
        clip_pct = 100.0 * (double)s->iq->clipped / (double)s->iq->n;
    }
    int n = snprintf(buf, buf_len,
        "file: %s\n"
        "format: cu8 (unsigned 8-bit I/Q, interleaved I first)\n"
        "center_hz: %lu\n"
        "rate_sps: %lu\n"
        "rate_actual_sps: %lu\n"
        "gain_db: %s%d.%d\n"
        "tuner: %s\n"
        "pll_locked: %s\n"
        "bias_tee: %s\n"
        "start_utc: %s\n"
        "seconds_asked: %lu\n"
        "samples: %llu\n"
        "duration_ms: %llu\n"
        "gaps: %lu\n"
        "gaps_unknown_size: %lu\n"
        "padded_samples: %llu\n"
        "ring_drops: %lu\n"
        "usb_starved: %lu\n"
        "elapsed_ms: %lu\n"
        "ended: %s\n"
        "firmware: %s\n",
        s->file ? s->file : "",
        (unsigned long)s->center_hz,
        (unsigned long)s->rate_sps,
        (unsigned long)s->rate_actual_sps,
        s->gain_tenths < 0 ? "-" : "", g / 10, g % 10,
        s->tuner ? s->tuner : "unknown",
        s->pll_locked ? "yes" : "no",
        s->bias_tee ? "on" : "off",
        s->start_utc ? s->start_utc : "unknown",
        (unsigned long)s->seconds,
        (unsigned long long)samples,
        (unsigned long long)ms,
        (unsigned long)(r ? r->gaps : 0),
        (unsigned long)(r ? r->unknown_gaps : 0),
        (unsigned long long)(r ? r->padded_samples : 0),
        (unsigned long)s->ring_drops,
        (unsigned long)s->usb_starved,
        (unsigned long)s->elapsed_ms,
        s->ended ? s->ended : "unknown",
        s->firmware ? s->firmware : "unknown");
    if (n < 0 || !s->iq) return n;
    size_t used = (size_t)n < buf_len ? (size_t)n : (buf_len ? buf_len - 1 : 0);
    int m = snprintf(buf + used, buf_len > used ? buf_len - used : 0,
        "dc_i: %+.2f\n"
        "dc_q: %+.2f\n"
        "rms_counts: %.2f\n"
        "clipped_pct: %.4f\n",
        dci, dcq, rms, clip_pct);
    return m < 0 ? m : n + m;
}
