// test_ui_goes.c - host unit tests for the GOES HRIT app shell core
// (plan G1, DESIGN-GOES-HRIT.md §7.4): vit_avg quality bands, SNR bar mapping,
// IR RGB565 palettes, BPSK constellation renderer, synthetic Full-Disk preview
// renderer, dummy data generator, EMWIN catalog, and ui_model GOES seqlock.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui_model.h"
#include "ui_goes_core.h"

static int fails;
static long checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_vit_bands(void)
{
    // Solid lock: <= 100 (green)
    CHECK(ui_goes_vit_band(0) == UI_GOES_VIT_SOLID, "vit 0 solid");
    CHECK(ui_goes_vit_band(42) == UI_GOES_VIT_SOLID, "vit 42 solid");
    CHECK(ui_goes_vit_band(100) == UI_GOES_VIT_SOLID, "vit 100 boundary solid");
    CHECK(ui_goes_vit_color_hex(100) == 0x22C55Eu, "solid green");

    // Fragile: 101..400 (yellow)
    CHECK(ui_goes_vit_band(101) == UI_GOES_VIT_FRAGILE, "vit 101 fragile");
    CHECK(ui_goes_vit_band(400) == UI_GOES_VIT_FRAGILE, "vit 400 boundary fragile");
    CHECK(ui_goes_vit_color_hex(400) == 0xEAB308u, "fragile yellow");

    // Dish edge: 401..1000 (orange)
    CHECK(ui_goes_vit_band(401) == UI_GOES_VIT_EDGE, "vit 401 edge");
    CHECK(ui_goes_vit_band(1000) == UI_GOES_VIT_EDGE, "vit 1000 boundary edge");
    CHECK(ui_goes_vit_color_hex(1000) == 0xF97316u, "edge orange");

    // No signal: > 1000 (red)
    CHECK(ui_goes_vit_band(1001) == UI_GOES_VIT_NOSIG, "vit 1001 nosig");
    CHECK(ui_goes_vit_band(2000) == UI_GOES_VIT_NOSIG, "vit 2000 nosig");
    CHECK(ui_goes_vit_color_hex(2000) == 0xEF4444u, "nosig red");

    CHECK(strcmp(ui_goes_vit_label(50), "SOLID LOCK") == 0, "solid label");
    CHECK(strcmp(ui_goes_vit_label(2000), "NO SIGNAL") == 0, "nosig label");
}

static void test_snr_and_palettes(void)
{
    CHECK(ui_goes_snr_pct(-3.0f) == 0, "neg snr clamps to 0");
    CHECK(ui_goes_snr_pct(0.0f) == 0, "0 dB = 0%%");
    CHECK(ui_goes_snr_pct(6.0f) == 50, "6 dB = 50%%");
    CHECK(ui_goes_snr_pct(12.0f) == 100, "12 dB = 100%%");
    CHECK(ui_goes_snr_pct(18.5f) == 100, "high snr clamps to 100");

    // Grayscale palette is strictly monotonic in RGB565 value
    uint16_t prev = 0;
    for (int v = 0; v <= 255; v++) {
        uint16_t c = ui_goes_ir_color_rgb565((uint8_t)v, UI_GOES_PAL_GRAY);
        CHECK(c >= prev, "grayscale monotonic at %d", v);
        prev = c;
    }
    CHECK(ui_goes_ir_color_rgb565(0, UI_GOES_PAL_GRAY) == 0x0000u, "gray 0 black");
    CHECK(ui_goes_ir_color_rgb565(255, UI_GOES_PAL_GRAY) == 0xFFFFu, "gray 255 white");

    // Enhanced IR highlights cold cloud tops differently from grayscale
    uint16_t enh_mid  = ui_goes_ir_color_rgb565(150, UI_GOES_PAL_ENHANCED);
    uint16_t gray_mid = ui_goes_ir_color_rgb565(150, UI_GOES_PAL_GRAY);
    uint16_t enh_cold = ui_goes_ir_color_rgb565(220, UI_GOES_PAL_ENHANCED);
    CHECK(enh_mid != gray_mid, "enhanced mid cloud differs from grayscale");
    CHECK(enh_cold != enh_mid, "enhanced cold cloud differs from mid cloud");
}

static void test_constellation_renderer(void)
{
    static uint16_t buf[128 * 136];  // stride > width to test non-packed strides
    ui_goes_snap_t locked_snap, unlocked_snap;
    ui_goes_demo_snapshot(25, &locked_snap);    // solid lock ~7.4 dB
    ui_goes_demo_snapshot(1, &unlocked_snap);   // searching ~0.95 dB

    CHECK(locked_snap.locked && locked_snap.vit_avg <= 100, "demo tick 25 is solid lock");
    CHECK(!unlocked_snap.locked && unlocked_snap.vit_avg > 1000, "demo tick 1 is unlocked");

    memset(buf, 0xAA, sizeof(buf));
    ui_goes_render_constellation(buf, 128, 128, 136, &locked_snap, 1234u);

    // Guard bytes past width (columns 128..135) must remain untouched
    bool stride_clean = true;
    for (int y = 0; y < 128; y++) {
        for (int x = 128; x < 136; x++) {
            if (buf[y * 136 + x] != 0xAAAAu) stride_clean = false;
        }
    }
    CHECK(stride_clean, "constellation respects stride without out-of-bounds write");

    // Count green dot pixels near the horizontal I axis (|y - 64| <= 24) vs far from it
    uint16_t bg = buf[0];
    int near_i_locked = 0, far_i_locked = 0;
    for (int y = 0; y < 128; y++) {
        for (int x = 0; x < 128; x++) {
            if (x == 64 || y == 64) continue;  // skip axis lines
            uint16_t p = buf[y * 136 + x];
            if (p != bg && p != buf[64 * 136 + 5]) {
                if (abs(y - 64) <= 22) near_i_locked++;
                else far_i_locked++;
            }
        }
    }
    CHECK(near_i_locked > 100, "locked constellation draws BPSK clusters (%d px)", near_i_locked);
    CHECK(near_i_locked > far_i_locked, "locked BPSK clusters hug I axis (%d near vs %d far)",
          near_i_locked, far_i_locked);

    // Unlocked renders differently from locked
    static uint16_t buf2[128 * 136];
    memcpy(buf2, buf, sizeof(buf2));
    ui_goes_render_constellation(buf, 128, 128, 136, &unlocked_snap, 1234u);
    CHECK(memcmp(buf, buf2, sizeof(buf)) != 0, "unlocked constellation differs from locked");
}

static void test_demo_disk_renderer(void)
{
    static uint16_t d1[160 * 164], d2[160 * 164], d3[160 * 164];
    memset(d1, 0x55, sizeof(d1));
    ui_goes_render_demo_disk(d1, 160, 160, 164, UI_GOES_BAND_B13, UI_GOES_PAL_ENHANCED);
    ui_goes_render_demo_disk(d2, 160, 160, 164, UI_GOES_BAND_B13, UI_GOES_PAL_GRAY);
    ui_goes_render_demo_disk(d3, 160, 160, 164, UI_GOES_BAND_B02, UI_GOES_PAL_GRAY);

    // Stride padding untouched
    bool pad_ok = true;
    for (int y = 0; y < 160; y++)
        for (int x = 160; x < 164; x++)
            if (d1[y * 164 + x] != 0x5555u) pad_ok = false;
    CHECK(pad_ok, "disk renderer respects stride");

    // Corner is deep space; center is illuminated Earth disk
    uint16_t corner = d1[0];
    uint16_t center = d1[80 * 164 + 80];
    CHECK(corner != center, "disk center differs from deep-space corner");

    // Different palettes & bands produce distinct imagery
    CHECK(memcmp(d1, d2, 160 * 160 * sizeof(uint16_t)) != 0, "enhanced vs gray palette differs");
    CHECK(memcmp(d2, d3, 160 * 160 * sizeof(uint16_t)) != 0, "B13 IR vs B02 Vis band differs");
}

static void test_demo_cycle_emwin_and_model(void)
{
    // Demo cycle visits all 4 vit_avg bands
    bool saw[4] = { false, false, false, false };
    for (uint32_t t = 0; t < 40; t++) {
        ui_goes_snap_t s;
        ui_goes_demo_snapshot(t, &s);
        saw[ui_goes_vit_band(s.vit_avg)] = true;
    }
    CHECK(saw[0] && saw[1] && saw[2] && saw[3], "demo cycle exercises all 4 vit_avg bands");

    // Telemetry formatting
    ui_goes_snap_t s;
    ui_goes_demo_snapshot(25, &s);
    char txt[256];
    int len = ui_goes_format_telemetry(&s, txt, sizeof(txt));
    CHECK(len > 40 && strstr(txt, "GOES-18") != NULL && strstr(txt, "1694.100 MHz") != NULL,
          "telemetry format: %s", txt);

    // EMWIN demo items valid and out-of-range returns NULL
    size_t n = ui_goes_demo_emwin_count();
    CHECK(n >= 4, "emwin demo count=%zu", n);
    for (size_t i = 0; i < n; i++) {
        const ui_goes_emwin_item_t *it = ui_goes_demo_emwin_get(i);
        CHECK(it != NULL && it->title && it->body && it->utc_time, "emwin item %zu valid", i);
    }
    CHECK(ui_goes_demo_emwin_get(n) == NULL, "emwin out-of-range NULL");

    // ui_model GOES seqlock round-trip
    ui_model_init();
    uint32_t seq = 0;
    ui_goes_snap_t out;
    CHECK(!ui_model_goes_read(&out, &seq), "goes model initially empty");
    s.live = true;
    s.rs_ok = 7777;
    ui_model_goes_publish(&s);
    CHECK(ui_model_goes_read(&out, &seq) && out.live && out.rs_ok == 7777, "goes model round-trip");
    CHECK(!ui_model_goes_read(&out, &seq), "goes model no duplicate read without publish");
}

int main(void)
{
    test_vit_bands();
    test_snr_and_palettes();
    test_constellation_renderer();
    test_demo_disk_renderer();
    test_demo_cycle_emwin_and_model();
    printf("test_ui_goes: %ld/%ld checks passed (sizeof(ui_goes_snap_t)=%zu)\n",
           checks - fails, checks, sizeof(ui_goes_snap_t));
    return fails ? 1 : 0;
}
