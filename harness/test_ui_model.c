// test_ui_model.c - the UI data model's transports (ui_seqlock.h, ui_tbuf.h)
// and the snapshots in ui_model.c.
//
// Plain cases first, then a writer and a reader on two threads for a while:
// the reader must never see a torn snapshot (every word of one snapshot comes
// from the same write) and never go back to an older one. Built twice by the
// Makefile: plain, and with -fsanitize=thread (test_ui_model_tsan), which
// reports any data race the transports have.
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ui_seqlock.h"
#include "ui_tbuf.h"
#include "ui_model.h"

static _Atomic int fails;
static _Atomic long checks;
#define CHECK(c, ...) do { atomic_fetch_add(&checks, 1); if (!(c)) { atomic_fetch_add(&fails, 1); \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double run_s = 1.0;   // per stress test; TEST_UI_MODEL_SECONDS overrides

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

// ── seqlock: plain cases ─────────────────────────────────────────────────
typedef struct { uint32_t a, b, c; uint8_t tail; } small_t;   // 13 bytes: not a word multiple

static void seqlock_plain(void)
{
    _Atomic uint32_t words[UI_SEQLOCK_WORDS(sizeof(small_t))];
    ui_seqlock_t l;
    ui_seqlock_init(&l, words, UI_SEQLOCK_WORDS(sizeof(small_t)));
    uint32_t last = 0;
    small_t out;
    memset(&out, 0xAA, sizeof(out));

    CHECK(!ui_seqlock_read(&l, &out, sizeof(out), &last), "nothing written yet");
    small_t in = { 1, 2, 3, 4 };
    ui_seqlock_write(&l, &in, sizeof(in));
    CHECK(ui_seqlock_read(&l, &out, sizeof(out), &last), "first write is read");
    CHECK(out.a == 1 && out.b == 2 && out.c == 3 && out.tail == 4, "values");
    CHECK(!ui_seqlock_read(&l, &out, sizeof(out), &last), "no second read without a write");
    in.a = 10; ui_seqlock_write(&l, &in, sizeof(in));
    in.a = 11; ui_seqlock_write(&l, &in, sizeof(in));
    CHECK(ui_seqlock_read(&l, &out, sizeof(out), &last) && out.a == 11, "two writes, the newest read");
    uint32_t other = 0;
    CHECK(ui_seqlock_read(&l, &out, sizeof(out), &other) && out.a == 11, "a second reader with its own counter");
}

// ── seqlock: two threads ─────────────────────────────────────────────────
#define BIG_WORDS 64
typedef struct { uint32_t w[BIG_WORDS]; } big_t;   // every word = the write number
static _Atomic uint32_t s_big_words[BIG_WORDS];
static ui_seqlock_t s_big;
static _Atomic int s_stop;

static void *seq_writer(void *arg)
{
    (void)arg;
    big_t b;
    for (uint32_t k = 1; !atomic_load(&s_stop); k++) {
        for (int i = 0; i < BIG_WORDS; i++) b.w[i] = k;
        ui_seqlock_write(&s_big, &b, sizeof(b));
        // Bursts of back-to-back writes (reads overlap them) with short
        // pauses: a reader gives up for the round after UI_SEQLOCK_READ_TRIES
        // tries against a writer that never stops, and the real writers
        // publish once a second.
        if (k % 100 == 0) nanosleep(&(struct timespec){ 0, 20000 }, NULL);   // bursts of 100, 20 us apart
    }
    return NULL;
}

static void seqlock_threads(void)
{
    ui_seqlock_init(&s_big, s_big_words, BIG_WORDS);
    atomic_store(&s_stop, 0);
    pthread_t th;
    pthread_create(&th, NULL, seq_writer, NULL);
    uint32_t last = 0, prev_k = 0;
    long reads = 0, torn = 0, back = 0;
    big_t b;
    double end = now_s() + run_s;
    while (now_s() < end) {
        if (!ui_seqlock_read(&s_big, &b, sizeof(b), &last)) continue;
        reads++;
        for (int i = 1; i < BIG_WORDS; i++)
            if (b.w[i] != b.w[0]) { torn++; break; }
        if (b.w[0] < prev_k) back++;
        prev_k = b.w[0];
    }
    atomic_store(&s_stop, 1);
    pthread_join(th, NULL);
    CHECK(reads > 20, "seqlock: only %ld reads", reads);
    CHECK(torn == 0, "seqlock: %ld torn snapshots of %ld", torn, reads);
    CHECK(back == 0, "seqlock: went back %ld times", back);
    printf("  seqlock, two threads: %ld snapshots read, writer at %u\n", reads, prev_k);
}

// ── triple buffer: plain cases ───────────────────────────────────────────
static void tbuf_plain(void)
{
    static uint32_t s0[4], s1[4], s2[4];
    ui_tbuf_t t;
    ui_tbuf_init(&t, s0, s1, s2, sizeof(s0));
    bool fresh = true;
    CHECK(ui_tbuf_read(&t, &fresh) == NULL && !fresh, "nothing published yet");

    uint32_t *w = (uint32_t *)ui_tbuf_write_slot(&t);
    w[0] = 7;
    ui_tbuf_publish(&t);
    const uint32_t *r = (const uint32_t *)ui_tbuf_read(&t, &fresh);
    CHECK(r && r[0] == 7 && fresh, "first publish read");
    const uint32_t *r2 = (const uint32_t *)ui_tbuf_read(&t, &fresh);
    CHECK(r2 == r && !fresh, "no publish: the same slot, not fresh");

    // The producer never writes the slot being read, through many publishes.
    for (int k = 0; k < 10; k++) {
        uint32_t *ws = (uint32_t *)ui_tbuf_write_slot(&t);
        CHECK((const void *)ws != (const void *)r, "write slot is the read slot");
        ws[0] = 100 + k;
        ui_tbuf_publish(&t);
    }
    r = (const uint32_t *)ui_tbuf_read(&t, &fresh);
    CHECK(r && r[0] == 109 && fresh, "latest of many publishes");
    CHECK(ui_tbuf_gen(&t) == 11, "gen counts publishes");

    // The window inside a first publish: the slot is swapped in but gen not
    // yet counted. A read takes it; a second read must not say "none".
    ui_tbuf_t u;
    ui_tbuf_init(&u, s0, s1, s2, sizeof(s0));
    ((uint32_t *)ui_tbuf_write_slot(&u))[0] = 42;
    uint32_t old = atomic_exchange_explicit(&u.ready, u.write_idx | UI_TBUF_DIRTY, memory_order_acq_rel);
    u.write_idx = old & UI_TBUF_IDX;   // publish's first half only
    const uint32_t *a = (const uint32_t *)ui_tbuf_read(&u, &fresh);
    CHECK(a && a[0] == 42 && fresh, "mid-publish: the first read takes it");
    const uint32_t *b = (const uint32_t *)ui_tbuf_read(&u, &fresh);
    CHECK(b == a && !fresh, "mid-publish: a second read keeps it, not NULL");
}

// ── triple buffer: two threads ───────────────────────────────────────────
#define SLOT_WORDS 4096   // 16 KB slots, like a small ADS-B table
static uint32_t s_slots[3][SLOT_WORDS];
static ui_tbuf_t s_tb;

static void *tb_writer(void *arg)
{
    (void)arg;
    for (uint32_t k = 1; !atomic_load(&s_stop); k++) {
        uint32_t *w = (uint32_t *)ui_tbuf_write_slot(&s_tb);
        for (int i = 0; i < SLOT_WORDS; i++) w[i] = k;
        ui_tbuf_publish(&s_tb);
    }
    return NULL;
}

static void tbuf_threads(void)
{
    ui_tbuf_init(&s_tb, s_slots[0], s_slots[1], s_slots[2], sizeof(s_slots[0]));
    atomic_store(&s_stop, 0);
    pthread_t th;
    pthread_create(&th, NULL, tb_writer, NULL);
    uint32_t prev_k = 0;
    long reads = 0, torn = 0, back = 0;
    double end = now_s() + run_s;
    while (now_s() < end) {
        bool fresh;
        const uint32_t *r = (const uint32_t *)ui_tbuf_read(&s_tb, &fresh);
        if (!r || !fresh) continue;
        reads++;
        uint32_t k = r[0];
        // the slot is ours until the next read: check it twice over a moment
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < SLOT_WORDS; i++)
                if (r[i] != k) { torn++; pass = 2; break; }
        if (k < prev_k) back++;
        prev_k = k;
    }
    atomic_store(&s_stop, 1);
    pthread_join(th, NULL);
    CHECK(reads > 100, "tbuf: only %ld reads", reads);
    CHECK(torn == 0, "tbuf: %ld slots changed under the reader of %ld", torn, reads);
    CHECK(back == 0, "tbuf: went back %ld times", back);
    printf("  triple buffer, two threads: %ld snapshots read, writer at %u\n", reads, prev_k);
}

// ── the model's own snapshots ────────────────────────────────────────────
static void model_snapshots(void)
{
    ui_model_init();
    uint32_t cl = 0, st = 0;
    ui_clock_snap_t c;
    ui_status_snap_t s;
    CHECK(!ui_model_clock_read(&c, &cl), "clock: nothing yet");
    CHECK(!ui_model_status_read(&s, &st), "status: nothing yet");
    ui_clock_snap_t ci = { 2026, 12, 29, 9, 30, 15, 2 };
    ui_model_clock_publish(&ci);
    CHECK(ui_model_clock_read(&c, &cl) && memcmp(&c, &ci, sizeof(c)) == 0, "clock round trip");
    ui_status_snap_t si = { 97, true, 8, true, false, 12, 2, 1, true, true, false };
    ui_model_status_publish(&si);
    CHECK(ui_model_status_read(&s, &st) && memcmp(&s, &si, sizeof(s)) == 0, "status round trip");
    CHECK(!ui_model_status_read(&s, &st), "status: nothing new");

    // ADS-B triple-buffered snapshot
    bool fresh = true;
    CHECK(ui_model_adsb_read(&fresh) == NULL && !fresh, "adsb: nothing yet");
    ui_adsb_snap_t *w = ui_model_adsb_write_slot();
    CHECK(w != NULL, "adsb: write slot non-NULL");
    memset(w, 0, sizeof(*w));
    w->initialized = true;
    w->rtlsdr_connected = true;
    w->active_aircraft = 1;
    w->count = 1;
    w->aircraft[0].icao = 0xA12345u;
    strcpy(w->aircraft[0].callsign, "UAL123");
    w->aircraft[0].altitude = 35000;
    ui_model_adsb_publish();

    const ui_adsb_snap_t *r = ui_model_adsb_read(&fresh);
    CHECK(r != NULL && fresh && r->count == 1 && r->aircraft[0].icao == 0xA12345u, "adsb: first publish read");
    const ui_adsb_snap_t *r2 = ui_model_adsb_read(&fresh);
    CHECK(r2 == r && !fresh, "adsb: second read keeps slot, not fresh");

    // Meshy triple-buffered snapshot
    fresh = true;
    CHECK(ui_model_meshy_read(&fresh) == NULL && !fresh, "meshy: nothing yet");
    ui_meshy_snap_t *mw = ui_model_meshy_write_slot();
    CHECK(mw != NULL, "meshy: write slot non-NULL");
    memset(mw, 0, sizeof(*mw));
    mw->running = true;
    mw->mc_mode = true;
    mw->msg_seq = 42;
    strcpy(mw->stats_text, "MeshCore | us-ca");
    strcpy(mw->msg_text, "12:34 [You] hello\n");
    mw->msg_len = (uint32_t)strlen(mw->msg_text);
    ui_model_meshy_publish();

    const ui_meshy_snap_t *mr = ui_model_meshy_read(&fresh);
    CHECK(mr != NULL && fresh && mr->mc_mode && mr->msg_seq == 42 && strcmp(mr->msg_text, "12:34 [You] hello\n") == 0,
          "meshy: first publish read");
    const ui_meshy_snap_t *mr2 = ui_model_meshy_read(&fresh);
    CHECK(mr2 == mr && !fresh, "meshy: second read keeps slot, not fresh");

    // GOES seqlock snapshot
    uint32_t gs = 0;
    ui_goes_snap_t go, gi;
    memset(&gi, 0, sizeof(gi));
    CHECK(!ui_model_goes_read(&go, &gs), "goes: nothing yet");
    gi.live = true;
    gi.locked = true;
    gi.scid = 18;
    gi.snr_db = 7.4f;
    gi.vit_avg = 42;
    gi.rs_ok = 1234;
    strcpy(gi.satellite, "GOES-18");
    ui_model_goes_publish(&gi);
    CHECK(ui_model_goes_read(&go, &gs) && memcmp(&go, &gi, sizeof(go)) == 0, "goes round trip");
    CHECK(!ui_model_goes_read(&go, &gs), "goes: nothing new");
}

int main(void)
{
    const char *e = getenv("TEST_UI_MODEL_SECONDS");
    if (e) run_s = atof(e);
    seqlock_plain();
    tbuf_plain();
    model_snapshots();
    seqlock_threads();
    tbuf_threads();
    printf("test_ui_model: %ld/%ld checks passed\n", atomic_load(&checks) - atomic_load(&fails), atomic_load(&checks));
    return atomic_load(&fails) ? 1 : 0;
}
