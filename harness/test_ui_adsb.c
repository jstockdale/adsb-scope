// test_ui_adsb.c - host unit tests for ADS-B list sorting, formatting,
// stats formatting, and ui_model triple-buffer round-trip (plan S4b).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui_model.h"
#include "ui_adsb_fmt.h"

static int fails;
static long checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static ui_adsb_snap_t make_sample_snap(void)
{
    ui_adsb_snap_t s;
    memset(&s, 0, sizeof(s));
    s.initialized = true;
    s.rtlsdr_connected = true;
    s.msg_rate = 142.5f;
    s.total_messages = 987654u;
    s.df18_total = 120u;
    s.df18_last_min = 7u;
    s.rx_fix_valid = true;
    s.rx_lat = 37.6213;
    s.rx_lon = -122.3790;
    s.rx_sats = 11;
    s.active_aircraft = 4;
    s.count = 4;
    s.nearest_icao = 0xA00002u;
    s.nearest_dist_nm = 5.4f;
    s.nearest_alt = 4200;
    strcpy(s.nearest_callsign, "SWA100");

    // [0] Far, heading 0 (due north, valid!), full fields
    s.aircraft[0].icao = 0xA00003u;
    strcpy(s.aircraft[0].callsign, "UAL888");
    s.aircraft[0].altitude = 36000;
    s.aircraft[0].speed = 480;
    s.aircraft[0].heading = 0;
    s.aircraft[0].has_position = 1;
    s.aircraft[0].has_heading = 1;
    s.aircraft[0].dist_km = 50.0f;   // 27.0 nm

    // [1] Nearest, mid altitude, heading 270
    s.aircraft[1].icao = 0xA00002u;
    strcpy(s.aircraft[1].callsign, "SWA100");
    s.aircraft[1].altitude = 4200;
    s.aircraft[1].speed = 220;
    s.aircraft[1].heading = 270;
    s.aircraft[1].has_position = 1;
    s.aircraft[1].has_heading = 1;
    s.aircraft[1].dist_km = 10.0f;   // 5.4 nm

    // [2] No position (dist_km=1e9f), no callsign, no alt/spd/hdg
    s.aircraft[2].icao = 0xA00001u;
    s.aircraft[2].callsign[0] = '\0';
    s.aircraft[2].altitude = 0;
    s.aircraft[2].speed = 0;
    s.aircraft[2].heading = 0;
    s.aircraft[2].has_position = 0;
    s.aircraft[2].has_heading = 0;
    s.aircraft[2].dist_km = 1e9f;

    // [3] Same altitude as [1] (tie-break stability test!), heading 90
    s.aircraft[3].icao = 0xA00004u;
    strcpy(s.aircraft[3].callsign, "DAL42");
    s.aircraft[3].altitude = 4200;
    s.aircraft[3].speed = 250;
    s.aircraft[3].heading = 90;
    s.aircraft[3].has_position = 1;
    s.aircraft[3].has_heading = 1;
    s.aircraft[3].dist_km = 20.0f;   // 10.8 nm

    return s;
}

static void test_sort_all_columns(void)
{
    ui_adsb_snap_t s = make_sample_snap();
    uint16_t ord[UI_ADSB_MAX_AIRCRAFT];

    // DIST ascending: 10 km ([1]), 20 km ([3]), 50 km ([0]), no-pos 1e9 ([2])
    CHECK(ui_adsb_sort_indices(&s, UI_ADSB_SORT_DIST, true, ord, UI_ADSB_MAX_AIRCRAFT) == 4, "dist asc count");
    CHECK(ord[0] == 1 && ord[1] == 3 && ord[2] == 0 && ord[3] == 2,
          "dist asc order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);

    // DIST descending: [2], [0], [3], [1]
    ui_adsb_sort_indices(&s, UI_ADSB_SORT_DIST, false, ord, UI_ADSB_MAX_AIRCRAFT);
    CHECK(ord[0] == 2 && ord[1] == 0 && ord[2] == 3 && ord[3] == 1,
          "dist desc order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);

    // ICAO ascending: A00001 ([2]), A00002 ([1]), A00003 ([0]), A00004 ([3])
    ui_adsb_sort_indices(&s, UI_ADSB_SORT_ICAO, true, ord, UI_ADSB_MAX_AIRCRAFT);
    CHECK(ord[0] == 2 && ord[1] == 1 && ord[2] == 0 && ord[3] == 3,
          "icao asc order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);

    // ICAO descending: [3], [0], [1], [2]
    ui_adsb_sort_indices(&s, UI_ADSB_SORT_ICAO, false, ord, UI_ADSB_MAX_AIRCRAFT);
    CHECK(ord[0] == 3 && ord[1] == 0 && ord[2] == 1 && ord[3] == 2,
          "icao desc order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);

    // CALL ascending: "" ([2]), "DAL42" ([3]), "SWA100" ([1]), "UAL888" ([0])
    ui_adsb_sort_indices(&s, UI_ADSB_SORT_CALL, true, ord, UI_ADSB_MAX_AIRCRAFT);
    CHECK(ord[0] == 2 && ord[1] == 3 && ord[2] == 1 && ord[3] == 0,
          "call asc order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);

    // ALT ascending (stability: [1] and [3] both 4200 -> [1] before [3])
    ui_adsb_sort_indices(&s, UI_ADSB_SORT_ALT, true, ord, UI_ADSB_MAX_AIRCRAFT);
    CHECK(ord[0] == 2 && ord[1] == 1 && ord[2] == 3 && ord[3] == 0,
          "alt asc stable order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);

    // ALT descending (stability: [1] before [3])
    ui_adsb_sort_indices(&s, UI_ADSB_SORT_ALT, false, ord, UI_ADSB_MAX_AIRCRAFT);
    CHECK(ord[0] == 0 && ord[1] == 1 && ord[2] == 3 && ord[3] == 2,
          "alt desc stable order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);

    // SPD ascending: 0 ([2]), 220 ([1]), 250 ([3]), 480 ([0])
    ui_adsb_sort_indices(&s, UI_ADSB_SORT_SPD, true, ord, UI_ADSB_MAX_AIRCRAFT);
    CHECK(ord[0] == 2 && ord[1] == 1 && ord[2] == 3 && ord[3] == 0,
          "spd asc order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);

    // HDG ascending: 0 ([0]), 0 ([2]), 90 ([3]), 270 ([1]) — stable tie between [0] and [2]
    ui_adsb_sort_indices(&s, UI_ADSB_SORT_HDG, true, ord, UI_ADSB_MAX_AIRCRAFT);
    CHECK(ord[0] == 0 && ord[1] == 2 && ord[2] == 3 && ord[3] == 1,
          "hdg asc stable order: %u %u %u %u", ord[0], ord[1], ord[2], ord[3]);
}

static void test_format_list_exact(void)
{
    char buf[UI_ADSB_LIST_BUF_SIZE];
    ui_adsb_snap_t s = make_sample_snap();

    // Uninitialized
    ui_adsb_snap_t uninit;
    memset(&uninit, 0, sizeof(uninit));
    CHECK(ui_adsb_format_list(&uninit, UI_ADSB_SORT_DIST, true, buf, sizeof(buf)) == 0, "uninit count");
    CHECK(strcmp(buf, "Not initialized") == 0, "uninit text: '%s'", buf);

    // Empty initialized
    ui_adsb_snap_t empty;
    memset(&empty, 0, sizeof(empty));
    empty.initialized = true;
    CHECK(ui_adsb_format_list(&empty, UI_ADSB_SORT_DIST, true, buf, sizeof(buf)) == 0, "empty count");
    CHECK(strcmp(buf, "No aircraft") == 0, "empty text: '%s'", buf);

    // Full sample sorted by DIST ascending:
    //   10.0 * 0.539957 = 5.39957 -> "  5.4"
    //   20.0 * 0.539957 = 10.79914 -> " 10.8"
    //   50.0 * 0.539957 = 26.99785 -> " 27.0"
    //   [0] has heading=0 with has_heading=1 -> "  0" (not "---"!)
    //   [2] has empty callsign -> "--------", alt=0 -> "  ----", spd=0 -> " ---", has_heading=0 -> "---", no pos -> "   --"
    int n = ui_adsb_format_list(&s, UI_ADSB_SORT_DIST, true, buf, sizeof(buf));
    CHECK(n == 4, "sample count: %d", n);

    const char *expected =
        "A00002 SWA100    4200  220 270   5.4\n"
        "A00004 DAL42     4200  250  90  10.8\n"
        "A00003 UAL888   36000  480   0  27.0\n"
        "A00001 --------  ----  --- ---    --\n";
    CHECK(strcmp(buf, expected) == 0,
          "exact list format mismatch:\ngot:\n%s\nwant:\n%s", buf, expected);

    // Without GPS fix: all distances become "   --"
    s.rx_fix_valid = false;
    n = ui_adsb_format_list(&s, UI_ADSB_SORT_ICAO, true, buf, sizeof(buf));
    CHECK(n == 4, "no-gps count");
    const char *expected_nogps =
        "A00001 --------  ----  --- ---    --\n"
        "A00002 SWA100    4200  220 270    --\n"
        "A00003 UAL888   36000  480   0    --\n"
        "A00004 DAL42     4200  250  90    --\n";
    CHECK(strcmp(buf, expected_nogps) == 0,
          "no-gps list format mismatch:\ngot:\n%s\nwant:\n%s", buf, expected_nogps);
}

static void test_format_list_capacity_and_truncation(void)
{
    // Full 256-aircraft table must fit completely in UI_ADSB_LIST_BUF_SIZE
    static ui_adsb_snap_t full;
    static char big[UI_ADSB_LIST_BUF_SIZE];
    memset(&full, 0, sizeof(full));
    full.initialized = true;
    full.rx_fix_valid = true;
    full.active_aircraft = UI_ADSB_MAX_AIRCRAFT;
    full.count = UI_ADSB_MAX_AIRCRAFT;
    for (int i = 0; i < UI_ADSB_MAX_AIRCRAFT; i++) {
        full.aircraft[i].icao = 0xA00000u + (uint32_t)i;
        snprintf(full.aircraft[i].callsign, sizeof(full.aircraft[i].callsign), "TST%04d", i);
        full.aircraft[i].altitude = 10000 + i * 100;
        full.aircraft[i].speed = 300 + (i % 200);
        full.aircraft[i].heading = (int16_t)(i % 360);
        full.aircraft[i].has_position = 1;
        full.aircraft[i].has_heading = 1;
        full.aircraft[i].dist_km = (float)(i + 1) * 1.5f;
    }

    int written = ui_adsb_format_list(&full, UI_ADSB_SORT_DIST, true, big, sizeof(big));
    CHECK(written == UI_ADSB_MAX_AIRCRAFT, "full 256 table wrote %d rows", written);
    // Count newlines
    int lines = 0;
    for (size_t i = 0; big[i]; i++)
        if (big[i] == '\n') lines++;
    CHECK(lines == UI_ADSB_MAX_AIRCRAFT, "full 256 table newlines: %d", lines);

    // Small buffer stops cleanly before margin and stays NUL-terminated
    char small[120];
    memset(small, 0x55, sizeof(small));
    int w_small = ui_adsb_format_list(&full, UI_ADSB_SORT_DIST, true, small, sizeof(small));
    CHECK(w_small >= 1 && w_small <= 2, "small buf rows: %d", w_small);
    CHECK(strlen(small) < sizeof(small), "small buf NUL-terminated");

    // Tiny buffer (<= 80) writes 0 rows without underflow and stays NUL-terminated
    char tiny[32];
    memset(tiny, 0x55, sizeof(tiny));
    CHECK(ui_adsb_format_list(&full, UI_ADSB_SORT_DIST, true, tiny, sizeof(tiny)) == 0, "tiny buf 0 rows");
    CHECK(tiny[0] == '\0', "tiny buf NUL-terminated");
}

static void test_format_stats_exact(void)
{
    char buf[UI_ADSB_STATS_BUF_SIZE];
    ui_adsb_snap_t s = make_sample_snap();

    // Full connected + GPS + nearest + UTC
    ui_adsb_format_stats(&s, true, 14, 5, 9, buf, sizeof(buf));
    const char *want_full =
        "RTL-SDR: connected   142.5 msg/s\n"
        "Aircraft: 4   Messages: 987654\n"
        "DF18: 120  (7/min)\n"
        "GPS: 37.6213, -122.3790 (11 sats)\n"
        "Nearest: A00002 SWA100  5.4nm  4200ft\n"
        "UTC: 14:05:09";
    CHECK(strcmp(buf, want_full) == 0,
          "stats full mismatch:\ngot:\n%s\nwant:\n%s", buf, want_full);

    // Error state, disconnected, no GPS, nearest with empty callsign, no UTC
    s.rtlsdr_error = true;
    s.rtlsdr_connected = false;
    s.rx_fix_valid = false;
    s.nearest_callsign[0] = '\0';
    ui_adsb_format_stats(&s, false, 0, 0, 0, buf, sizeof(buf));
    const char *want_err =
        "RTL-SDR: ERROR (buffer alloc failed)\n"
        "Aircraft: 4   Messages: 987654\n"
        "DF18: 120  (7/min)\n"
        "GPS: searching...\n"
        "Nearest: A00002 ----  5.4nm  4200ft";
    CHECK(strcmp(buf, want_err) == 0,
          "stats error mismatch:\ngot:\n%s\nwant:\n%s", buf, want_err);

    // Disconnected (no error), no nearest aircraft, no UTC
    s.rtlsdr_error = false;
    s.nearest_icao = 0;
    s.active_aircraft = 0;
    s.total_messages = 0;
    s.df18_total = 0;
    s.df18_last_min = 0;
    ui_adsb_format_stats(&s, false, 0, 0, 0, buf, sizeof(buf));
    const char *want_disc =
        "RTL-SDR: disconnected\n"
        "Aircraft: 0   Messages: 0\n"
        "DF18: 0  (0/min)\n"
        "GPS: searching...";
    CHECK(strcmp(buf, want_disc) == 0,
          "stats disc mismatch:\ngot:\n%s\nwant:\n%s", buf, want_disc);

    // NULL snap fallback
    ui_adsb_format_stats(NULL, false, 0, 0, 0, buf, sizeof(buf));
    CHECK(strcmp(buf, "Waiting for data...") == 0, "stats NULL fallback: '%s'", buf);

    // Truncated stats buffer stays NUL-terminated
    char short_buf[24];
    int len = ui_adsb_format_stats(&s, true, 1, 2, 3, short_buf, sizeof(short_buf));
    CHECK(len == 23 && short_buf[23] == '\0', "stats truncation len=%d", len);
}

static void test_model_adsb_roundtrip(void)
{
    ui_model_init();
    bool fresh = true;
    CHECK(ui_model_adsb_read(&fresh) == NULL && !fresh, "initial read NULL");

    ui_adsb_snap_t sample = make_sample_snap();
    ui_adsb_snap_t *w = ui_model_adsb_write_slot();
    CHECK(w != NULL, "write slot available");
    *w = sample;
    ui_model_adsb_publish();

    const ui_adsb_snap_t *r = ui_model_adsb_read(&fresh);
    CHECK(r != NULL && fresh, "first publish fresh");
    CHECK(r->count == 4 && r->nearest_icao == 0xA00002u, "snapshot fields match");

    // Re-read without new publish: same pointer, not fresh, still sortable in place
    const ui_adsb_snap_t *r2 = ui_model_adsb_read(&fresh);
    CHECK(r2 == r && !fresh, "cached slot retained");

    char buf1[UI_ADSB_LIST_BUF_SIZE], buf2[UI_ADSB_LIST_BUF_SIZE];
    CHECK(ui_adsb_format_list(r2, UI_ADSB_SORT_DIST, true, buf1, sizeof(buf1)) == 4, "format dist");
    CHECK(ui_adsb_format_list(r2, UI_ADSB_SORT_ALT, false, buf2, sizeof(buf2)) == 4, "re-sort alt desc");
    CHECK(strcmp(buf1, buf2) != 0, "in-place re-sort produces different order");
    CHECK(strncmp(buf2, "A00003 ", 7) == 0, "alt desc puts 36000ft first");
}

int main(void)
{
    test_sort_all_columns();
    test_format_list_exact();
    test_format_list_capacity_and_truncation();
    test_format_stats_exact();
    test_model_adsb_roundtrip();
    printf("test_ui_adsb: %ld/%ld checks passed (sizeof(ui_aircraft_t)=%zu, sizeof(ui_adsb_snap_t)=%zu)\n",
           checks - fails, checks, sizeof(ui_aircraft_t), sizeof(ui_adsb_snap_t));
    return fails ? 1 : 0;
}
