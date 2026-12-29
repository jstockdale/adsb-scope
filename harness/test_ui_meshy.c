// test_ui_meshy.c - host unit tests for Meshy redraw-on-change-only state
// machine, line selection, line color classification, auto-scroll logic, and
// ui_model Meshy triple-buffer round-trip (plan S4d).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui_model.h"
#include "ui_meshy_fmt.h"

static int fails;
static long checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void fill_snap(ui_meshy_snap_t *s, bool mc, const char *stats, const char *msgs, uint32_t seq)
{
    memset(s, 0, sizeof(*s));
    s->running = true;
    s->mc_mode = mc;
    s->msg_seq = seq;
    snprintf(s->stats_text, sizeof(s->stats_text), "%s", stats);
    snprintf(s->msg_text, sizeof(s->msg_text), "%s", msgs);
    s->msg_len = (uint32_t)strlen(s->msg_text);
    s->stats_hash = ui_meshy_fnv1a(s->stats_text, strlen(s->stats_text));
    s->msg_hash = ui_meshy_fnv1a(s->msg_text, s->msg_len);
}

static void test_fnv1a(void)
{
    uint32_t h0 = ui_meshy_fnv1a("", 0);
    uint32_t h1 = ui_meshy_fnv1a("hello", 5);
    uint32_t h2 = ui_meshy_fnv1a("hello", 5);
    uint32_t h3 = ui_meshy_fnv1a("hellp", 5);
    CHECK(h0 == 2166136261u, "empty FNV-1a offset basis");
    CHECK(h1 == h2, "deterministic hash");
    CHECK(h1 != h3 && h1 != h0, "distinct strings hash differently");
}

static void test_select_lines(void)
{
    ui_meshy_line_t lines[16];

    // Empty / NULL
    CHECK(ui_meshy_select_lines(NULL, lines, 16, 10) == 0, "NULL text");
    CHECK(ui_meshy_select_lines("", lines, 16, 10) == 0, "empty text");

    // Trailing newline does not emit an extra empty line
    const char *two = "line1\nline2\n";
    int n = ui_meshy_select_lines(two, lines, 16, 10);
    CHECK(n == 2, "two lines with trailing NL: got %d", n);
    CHECK(lines[0].len == 5 && memcmp(lines[0].start, "line1", 5) == 0, "line 0");
    CHECK(lines[1].len == 5 && memcmp(lines[1].start, "line2", 5) == 0, "line 1");

    // No trailing newline still keeps final line
    const char *no_nl = "alpha\nbeta\ngamma";
    n = ui_meshy_select_lines(no_nl, lines, 16, 10);
    CHECK(n == 3, "three lines no trailing NL: got %d", n);
    CHECK(lines[2].len == 5 && memcmp(lines[2].start, "gamma", 5) == 0, "last line");

    // Keep only newest K lines when history exceeds K
    const char *five = "m1\nm2\nm3\nm4\nm5\n";
    n = ui_meshy_select_lines(five, lines, 16, 2);
    CHECK(n == 2, "keep newest 2 of 5: got %d", n);
    CHECK(lines[0].len == 2 && memcmp(lines[0].start, "m4", 2) == 0, "newest-2[0] = m4");
    CHECK(lines[1].len == 2 && memcmp(lines[1].start, "m5", 2) == 0, "newest-2[1] = m5");

    // Output buffer smaller than keep_newest caps cleanly at max_out
    n = ui_meshy_select_lines(five, lines, 3, 10);
    CHECK(n == 3, "capped by max_out=3: got %d", n);
    CHECK(memcmp(lines[0].start, "m3", 2) == 0 && memcmp(lines[2].start, "m5", 2) == 0, "max_out keeps newest 3");
}

static void test_line_colors(void)
{
    const char *dm_rx   = "12:00 [DM Alice] secret message";
    const char *dm_tx   = "12:01 [DM You->Alice] reply";
    const char *tx_pub  = "12:02 [You] hello mesh";
    const char *rx_txt  = "12:03 [Bob] anyone copy?";
    const char *pos_msg = "12:04 [Bob] @ 37.6213,-122.3790 12m";
    const char *join    = "12:05 [BOB] joined: Bob Radio";
    const char *telem   = "12:06 [Bob] bat:95% 4.1V ch:2% air:1%";
    const char *empty_s = "No messages yet";

    CHECK(ui_meshy_line_color_hex(dm_rx, strlen(dm_rx)) == UI_MESHY_COLOR_DM, "DM rx amber");
    CHECK(ui_meshy_line_color_hex(dm_tx, strlen(dm_tx)) == UI_MESHY_COLOR_DM, "DM tx amber");
    CHECK(ui_meshy_line_color_hex(tx_pub, strlen(tx_pub)) == UI_MESHY_COLOR_TX, "TX accent green");
    CHECK(ui_meshy_line_color_hex(rx_txt, strlen(rx_txt)) == UI_MESHY_COLOR_RX_TEXT, "RX text white");
    CHECK(ui_meshy_line_color_hex(pos_msg, strlen(pos_msg)) == UI_MESHY_COLOR_OTHER, "position dim green");
    CHECK(ui_meshy_line_color_hex(join, strlen(join)) == UI_MESHY_COLOR_OTHER, "join dim green");
    CHECK(ui_meshy_line_color_hex(telem, strlen(telem)) == UI_MESHY_COLOR_OTHER, "telemetry dim green");
    CHECK(ui_meshy_line_color_hex(empty_s, strlen(empty_s)) == UI_MESHY_COLOR_OTHER, "placeholder dim green");

    // Non-NUL-terminated slice (substring boundary check)
    const char *packed = "12:03 [Bob] hi\n12:04 [DM Alice] secret";
    CHECK(ui_meshy_line_color_hex(packed, 14) == UI_MESHY_COLOR_RX_TEXT, "bounded slice ignores next line");
}

static void test_redraw_on_change_only(void)
{
    ui_meshy_view_state_t st;
    memset(&st, 0, sizeof(st));
    st.last_mc_mode = false;

    static ui_meshy_snap_t s;
    fill_snap(&s, false, "Meshtastic | US\n906.875 MHz ACTIVE\nRX: 1 Nodes: 2 TX: 0",
              "12:00 [Bob] hello\n", 1);

    // 1. Initial open: must draw both stats and canvas
    ui_meshy_diff_t d = ui_meshy_diff(&st, &s, false);
    CHECK(!d.update_mode && d.update_stats && d.redraw_messages, "first draw updates stats+canvas");
    ui_meshy_view_commit(&st, &s, &d);

    // 2. Idle polls (identical snapshot): ZERO updates, ZERO canvas redraws!
    for (int i = 0; i < 20; i++) {
        d = ui_meshy_diff(&st, &s, false);
        CHECK(!d.update_mode && !d.update_stats && !d.redraw_messages, "idle tick %d does 0 redraws", i);
    }

    // 3. Stats-only update (e.g. RX/Nodes count changes, msg_text unchanged):
    //    updates stats_label ONLY, ZERO canvas redraws!
    fill_snap(&s, false, "Meshtastic | US\n906.875 MHz ACTIVE\nRX: 2 Nodes: 3 TX: 0",
              "12:00 [Bob] hello\n", 1);
    d = ui_meshy_diff(&st, &s, false);
    CHECK(!d.update_mode && d.update_stats && !d.redraw_messages, "stats-only skips 1.9 MB canvas redraw");
    ui_meshy_view_commit(&st, &s, &d);

    // 4. New message arrives: redraws canvas (stats unchanged -> stats skipped)
    fill_snap(&s, false, "Meshtastic | US\n906.875 MHz ACTIVE\nRX: 2 Nodes: 3 TX: 0",
              "12:00 [Bob] hello\n12:01 [You] hi!\n", 2);
    d = ui_meshy_diff(&st, &s, false);
    CHECK(!d.update_mode && !d.update_stats && d.redraw_messages, "new msg triggers canvas redraw");
    ui_meshy_view_commit(&st, &s, &d);

    // 5. Next idle tick: back to 0 redraws
    d = ui_meshy_diff(&st, &s, false);
    CHECK(!d.update_mode && !d.update_stats && !d.redraw_messages, "idle after new msg does 0 redraws");

    // 6. Protocol flip Meshtastic -> MeshCore triggers mode update
    fill_snap(&s, true, "MeshCore | us-ca | 22dBm\n910.525 MHz 62.5k SF7 ACTIVE\nRX: 0 Contacts: 0 TX: 0",
              "12:00 [Bob] hello\n12:01 [You] hi!\n", 2);
    d = ui_meshy_diff(&st, &s, false);
    CHECK(d.update_mode && d.update_stats && !d.redraw_messages, "protocol flip updates mode+stats");
    ui_meshy_view_commit(&st, &s, &d);

    // 7. Force flag forces both even when unchanged
    d = ui_meshy_diff(&st, &s, true);
    CHECK(d.update_stats && d.redraw_messages, "force redraws both");
}

static void test_autoscroll(void)
{
    // Content fits inside panel -> always autoscroll
    CHECK(ui_meshy_should_autoscroll(0, 400, 200), "short content autoscrolls");
    CHECK(ui_meshy_should_autoscroll(0, 400, 400), "exact-fit content autoscrolls");

    // Tall content (1000 px) in 400 px panel:
    // At bottom (scroll_y = 600 -> viewport bottom 1000 >= 960) -> autoscroll
    CHECK(ui_meshy_should_autoscroll(600, 400, 1000), "at bottom autoscrolls");
    // Within 40 px tolerance (scroll_y = 560 -> 960 >= 960) -> autoscroll
    CHECK(ui_meshy_should_autoscroll(560, 400, 1000), "within 40px of bottom autoscrolls");
    // Scrolled up reading older history (scroll_y = 100 -> 500 < 960) -> DO NOT yank user
    CHECK(!ui_meshy_should_autoscroll(100, 400, 1000), "scrolled up preserves user scroll");
}

static void test_model_roundtrip(void)
{
    ui_model_init();
    bool fresh = true;
    CHECK(ui_model_meshy_read(&fresh) == NULL && !fresh, "initial read NULL");

    ui_meshy_snap_t *w = ui_model_meshy_write_slot();
    CHECK(w != NULL, "write slot available");
    fill_snap(w, false, "Meshtastic | US\n906.875 MHz ACTIVE\nRX: 5 Nodes: 4 TX: 1",
              "12:00 [You] ping\n12:01 [Bob] pong\n", 10);
    ui_model_meshy_publish();

    const ui_meshy_snap_t *r = ui_model_meshy_read(&fresh);
    CHECK(r != NULL && fresh && r->msg_seq == 10 && r->msg_len > 0, "first publish fresh");
    const ui_meshy_snap_t *r2 = ui_model_meshy_read(&fresh);
    CHECK(r2 == r && !fresh, "second read keeps slot, not fresh");

    // Verify line selection on snapshot from model
    ui_meshy_line_t lines[8];
    int n = ui_meshy_select_lines(r2->msg_text, lines, 8, 8);
    CHECK(n == 2, "model snapshot has 2 lines");
    CHECK(ui_meshy_line_color_hex(lines[0].start, lines[0].len) == UI_MESHY_COLOR_TX, "line 0 TX color");
    CHECK(ui_meshy_line_color_hex(lines[1].start, lines[1].len) == UI_MESHY_COLOR_RX_TEXT, "line 1 RX color");
}

int main(void)
{
    test_fnv1a();
    test_select_lines();
    test_line_colors();
    test_redraw_on_change_only();
    test_autoscroll();
    test_model_roundtrip();
    printf("test_ui_meshy: %ld/%ld checks passed (sizeof(ui_meshy_snap_t)=%zu)\n",
           checks - fails, checks, sizeof(ui_meshy_snap_t));
    return fails ? 1 : 0;
}
