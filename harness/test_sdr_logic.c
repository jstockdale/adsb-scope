// test_sdr_logic.c - the dongle code's decisions (main/examples/adsb_receiver/
// sdr_logic.c), off the device: the USB enumeration watch (PR #16) and the
// gain table built from a tuner's steps (PR #15). Run by `make check`.
#include <stdio.h>
#include <string.h>
#include "sdr_logic.h"

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ── USB enumeration watch ────────────────────────────────────────────────

// One second, as the task sees it: the task resets the watch itself when a
// dongle is open (before taking the lock, which it can then skip); step()
// resets it too, for a dongle that opened in between.
static usb_enum_action_t tick(usb_enum_watch_t *w, bool host_up, bool attached, bool active)
{
    if (active) { usb_enum_watch_reset(w); return USB_ENUM_WAIT; }
    return usb_enum_watch_step(w, host_up, attached, active);
}

// Seconds until the next action other than WAIT, at most `limit`.
static int until_action(usb_enum_watch_t *w, bool host_up, bool attached,
                        usb_enum_action_t *got, int limit)
{
    for (int s = 1; s <= limit; s++) {
        *got = tick(w, host_up, attached, false);
        if (*got != USB_ENUM_WAIT) return s;
    }
    *got = USB_ENUM_WAIT;
    return -1;
}

static void test_usb_enum_watch(void)
{
    usb_enum_watch_t w;
    usb_enum_action_t a;

    // An empty port is never touched.
    usb_enum_watch_reset(&w);
    CHECK(until_action(&w, true, false, &a, 600) == -1, "empty port: an action within 10 min");

    // A stuck device: a restart every USB_ENUM_STUCK_S seconds, tries 1..5,
    // then one give-up, then nothing more.
    usb_enum_watch_reset(&w);
    for (int t = 1; t <= USB_ENUM_MAX_TRIES; t++) {
        int s = until_action(&w, true, true, &a, 60);
        CHECK(s == USB_ENUM_STUCK_S && a == USB_ENUM_RESTART && w.tries == t,
              "stuck, try %d: after %d s action %d tries %d", t, s, a, w.tries);
    }
    int s = until_action(&w, true, true, &a, 60);
    CHECK(s == USB_ENUM_STUCK_S && a == USB_ENUM_GIVE_UP, "give-up after %d s, action %d", s, a);
    CHECK(until_action(&w, true, true, &a, 600) == -1, "a second give-up or restart after giving up");

    // After each restart the port reads empty for a moment (the host is
    // re-enumerating): that must not start the count over, or a dongle that
    // keeps failing would be retried forever.
    usb_enum_watch_reset(&w);
    for (int round = 0; round < 20; round++) {
        until_action(&w, true, true, &a, 60);
        for (int e = 0; e < USB_ENUM_EMPTY_S - 1; e++) tick(&w, true, false, false);
    }
    CHECK(w.tries == USB_ENUM_MAX_TRIES + 1, "brief empties reset the count: tries %d", w.tries);

    // A replug (empty for USB_ENUM_EMPTY_S s) gives fresh tries...
    for (int e = 0; e < USB_ENUM_EMPTY_S; e++) tick(&w, true, false, false);
    CHECK(w.tries == 0, "replug: tries %d", w.tries);
    s = until_action(&w, true, true, &a, 60);
    CHECK(s == USB_ENUM_STUCK_S && a == USB_ENUM_RESTART && w.tries == 1, "after a replug: %d s, %d, tries %d", s, a, w.tries);

    // ...and so does `adsb off` (host down), but only once it is back up.
    tick(&w, false, false, false);
    CHECK(w.tries == 0 && w.stuck_s == 0 && w.empty_s == 0, "host down: not reset");
    for (int i = 0; i < 600; i++)
        CHECK(tick(&w, false, false, false) == USB_ENUM_WAIT, "action while the host is down");

    // A dongle that opens resets everything, so a later failure (a replug of
    // another dongle) starts from try 1.
    usb_enum_watch_reset(&w);
    until_action(&w, true, true, &a, 60);
    until_action(&w, true, true, &a, 60);
    CHECK(w.tries == 2, "two restarts: tries %d", w.tries);
    tick(&w, true, true, true);
    CHECK(w.tries == 0 && w.stuck_s == 0, "dongle open: not reset");

    // A dongle that opens between the task's check and the step: no restart,
    // and the step itself starts everything over.
    usb_enum_watch_reset(&w);
    until_action(&w, true, true, &a, 60);
    tick(&w, true, true, false);
    CHECK(w.tries == 1 && w.stuck_s == 1, "setup: tries %d stuck %d", w.tries, w.stuck_s);
    CHECK(usb_enum_watch_step(&w, true, true, true) == USB_ENUM_WAIT && w.tries == 0 && w.stuck_s == 0 && w.empty_s == 0,
          "step with a dongle open: tries %d stuck %d", w.tries, w.stuck_s);
    for (int i = 0; i < 60; i++)
        CHECK(usb_enum_watch_step(&w, true, true, true) == USB_ENUM_WAIT, "restart with a dongle open");

    // Stuck time does not add up across an empty moment: 2 s stuck, 1 s
    // empty, 2 s stuck is no restart.
    usb_enum_watch_reset(&w);
    tick(&w, true, true, false); tick(&w, true, true, false);
    tick(&w, true, false, false);
    CHECK(tick(&w, true, true, false) == USB_ENUM_WAIT && tick(&w, true, true, false) == USB_ENUM_WAIT,
          "stuck time carried across an empty second");
}

// ── Gain table ───────────────────────────────────────────────────────────

// The tuners' steps as librtlsdr.c's rtlsdr_get_tuner_gains() reports them.
static const int e4k[]    = {-10, 15, 40, 65, 90, 115, 140, 165, 190, 215, 240, 290, 340, 420};
static const int r82xx[]  = {0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254,
                             280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496};
static const int fc0012[] = {-99, -40, 71, 179, 192};
static const int fc2580[] = {0};

#define FLOOR 197   // GAIN_FLOOR_TENTHS in class_driver.c
#define MAX   32    // GAIN_TABLE_MAX

static void test_gain_table(void)
{
    uint16_t g[MAX];
    int fl = -1, n;

    // The E4000 (NESDR SMArTee XTR); unit 3 logs
    // "Gain table: 13 steps, 1.5 to 42.0 dB, floor 21.5 dB".
    n = gain_table_build(e4k, 14, g, MAX, FLOOR, &fl);
    CHECK(n == 13 && g[0] == 15 && g[12] == 420 && g[fl] == 215, "E4000: %d steps, %d..%d, floor %d", n, g[0], g[n - 1], g[fl]);

    // The R820T (NESDR SMArt); unit 2 logs
    // "Gain table: 29 steps, 0.0 to 49.6 dB, floor 19.7 dB".
    n = gain_table_build(r82xx, 29, g, MAX, FLOOR, &fl);
    CHECK(n == 29 && g[0] == 0 && g[28] == 496 && g[fl] == 197 && fl == 11,
          "R820T: %d steps, %d..%d, floor %d at %d", n, g[0], g[n - 1], g[fl], fl);
    for (int i = 1; i < n; i++) CHECK(g[i] > g[i - 1], "R820T step %d not above the one before", i);

    // No step reaches the floor: the floor is the top step.
    n = gain_table_build(fc0012, 5, g, MAX, FLOOR, &fl);
    CHECK(n == 3 && g[0] == 71 && fl == 2, "FC0012: %d steps, from %d, floor index %d", n, g[0], fl);

    // One step (FC2580 reports none): not usable, floor left alone.
    fl = -7;
    n = gain_table_build(fc2580, 1, g, MAX, FLOOR, &fl);
    CHECK(n == 1 && fl == -7, "FC2580: %d steps, floor index %d", n, fl);
    CHECK(gain_table_build(fc2580, 0, g, MAX, FLOOR, &fl) == 0, "no steps");

    // Repeated and out-of-order steps are left out; the table only rises.
    const int odd[] = {100, 100, 50, 200, 150, 300, 300};
    n = gain_table_build(odd, 7, g, MAX, FLOOR, &fl);
    CHECK(n == 3 && g[0] == 100 && g[1] == 200 && g[2] == 300 && fl == 1, "odd: %d steps %d %d %d floor %d", n, g[0], g[1], g[2], fl);

    // More steps than the table holds: the lowest `max`, and nothing written past it.
    int many[40];
    for (int i = 0; i < 40; i++) many[i] = i * 20;
    uint16_t big[MAX + 4];
    for (int i = 0; i < MAX + 4; i++) big[i] = 0xBEEF;
    n = gain_table_build(many, 40, big, MAX, FLOOR, &fl);
    CHECK(n == MAX && big[MAX - 1] == (MAX - 1) * 20 && big[MAX] == 0xBEEF && big[fl] == 200,
          "40 steps into %d: %d, last %d, past end %#x, floor %d", MAX, n, big[MAX - 1], big[MAX], big[fl]);
}

int main(void)
{
    test_usb_enum_watch();
    test_gain_table();
    printf("test_sdr_logic: %d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
