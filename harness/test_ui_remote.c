// test_ui_remote.c - touch gestures from the serial console
// (main/examples/adsb_receiver/ui_remote.c): parsing `ui ...` and the touch
// points a gesture gives over time. Run by `make check`.
#include <stdio.h>
#include <string.h>
#include "ui_remote.h"

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static ui_gesture_t parse_ok(const char *args)
{
    ui_gesture_t g; char err[96] = "";
    bool ok = ui_gesture_parse(args, &g, err, sizeof err);
    CHECK(ok, "'%s' refused: %s", args, err);
    return g;
}

static void parse_bad(const char *args)
{
    ui_gesture_t g; char err[96] = "";
    CHECK(!ui_gesture_parse(args, &g, err, sizeof err) && err[0], "'%s' accepted", args ? args : "(null)");
}

static void test_parse(void)
{
    ui_gesture_t g = parse_ok("tap 100 200");
    CHECK(g.kind == UI_GESTURE_TAP && g.x1 == 100 && g.y1 == 200 && g.ms == UI_TAP_MS, "tap");
    g = parse_ok("press 5 6 1500");
    CHECK(g.kind == UI_GESTURE_PRESS && g.ms == 1500, "press");
    g = parse_ok("swipe 0 600 500 600");
    CHECK(g.kind == UI_GESTURE_SWIPE && g.x2 == 500 && g.ms == UI_SWIPE_MS_DEFAULT && !g.edge, "swipe default ms");
    g = parse_ok("swipe 0 600 500 600 200 edge");
    CHECK(g.ms == 200 && g.edge, "swipe ms + edge");
    g = parse_ok("swipe  0  600 500 600   edge");
    CHECK(g.ms == UI_SWIPE_MS_DEFAULT && g.edge, "swipe edge, default ms, extra spaces");
    g = parse_ok("pinch 284 400 100 300");
    CHECK(g.kind == UI_GESTURE_PINCH && g.x2 == 100 && g.y2 == 300 && g.ms == UI_PINCH_MS_DEFAULT, "pinch");

    parse_bad(NULL);
    parse_bad("");
    parse_bad("tap");
    parse_bad("tap 1");
    parse_bad("tap 1 2 3");
    parse_bad("tap -1 2");
    parse_bad("tap 1 4096");
    parse_bad("tap 1x 2");
    parse_bad("press 1 2");
    parse_bad("press 1 2 0");
    parse_bad("press 1 2 10001");
    parse_bad("swipe 1 2 3");
    parse_bad("swipe 1 2 3 4 0");
    parse_bad("swipe 1 2 3 4 5 6");
    parse_bad("pinch 1 2 1 50");
    parse_bad("wiggle 1 2");
    char longarg[200]; memset(longarg, '1', sizeof longarg - 1); longarg[sizeof longarg - 1] = 0;
    parse_bad(longarg);
}

static void test_sample(void)
{
    ui_touch_sample_t s;
    ui_gesture_t g = parse_ok("tap 100 200");
    CHECK(ui_gesture_sample(&g, 0, &s) && s.fingers == 1 && s.x[0] == 100 && s.y[0] == 200, "tap at 0");
    CHECK(ui_gesture_sample(&g, UI_TAP_MS, &s) && s.fingers == 1, "tap at its end still down");
    CHECK(ui_gesture_sample(&g, UI_TAP_MS + 1, &s) && s.fingers == 0, "tap released after");
    CHECK(ui_gesture_sample(&g, UI_TAP_MS + UI_RELEASE_MS, &s) && s.fingers == 0, "release lasts UI_RELEASE_MS");
    CHECK(!ui_gesture_sample(&g, UI_TAP_MS + UI_RELEASE_MS + 1, &s), "tap over");

    g = parse_ok("swipe 0 600 500 100 400 edge");
    CHECK(ui_gesture_sample(&g, 0, &s) && s.x[0] == 0 && s.y[0] == 600 && s.edge, "swipe start");
    CHECK(ui_gesture_sample(&g, 200, &s) && s.x[0] == 250 && s.y[0] == 350, "swipe half way: %d,%d", s.x[0], s.y[0]);
    CHECK(ui_gesture_sample(&g, 400, &s) && s.x[0] == 500 && s.y[0] == 100, "swipe end");
    CHECK(ui_gesture_sample(&g, 401, &s) && s.fingers == 0 && !s.edge, "swipe released, no edge flag");
    // Monotonic: x never goes back
    int16_t last = -1;
    for (uint32_t t = 0; t <= 400; t++) {
        ui_gesture_sample(&g, t, &s);
        CHECK(s.x[0] >= last, "swipe x went back at %u ms", t);
        last = s.x[0];
    }

    g = parse_ok("pinch 284 400 100 300 500");
    CHECK(ui_gesture_sample(&g, 0, &s) && s.fingers == 2 && s.x[1] - s.x[0] == 100 && s.y[0] == 400 && s.y[1] == 400,
          "pinch start %d..%d", s.x[0], s.x[1]);
    CHECK((s.x[0] + s.x[1]) / 2 == 284, "pinch centred");
    CHECK(ui_gesture_sample(&g, 500, &s) && s.x[1] - s.x[0] == 300, "pinch end apart %d", s.x[1] - s.x[0]);
    CHECK(ui_gesture_sample(&g, 250, &s) && s.x[1] - s.x[0] == 200, "pinch half way apart %d", s.x[1] - s.x[0]);
    g = parse_ok("pinch 10 400 300 100");
    CHECK(ui_gesture_sample(&g, 0, &s) && s.x[0] == 0 && s.x[1] == 160, "pinch near the edge stays on the panel: %d %d", s.x[0], s.x[1]);

    ui_gesture_t none; memset(&none, 0, sizeof none);
    CHECK(!ui_gesture_sample(&none, 0, &s) && !ui_gesture_sample(NULL, 0, &s), "no gesture");
}

int main(void)
{
    test_parse();
    test_sample();
    printf("test_ui_remote: %d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
