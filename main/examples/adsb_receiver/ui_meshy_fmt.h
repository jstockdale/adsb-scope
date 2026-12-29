// ui_meshy_fmt.h - pure-C11 change detection, line selection, color coding,
// and auto-scroll decisions for the Meshy chat screen (plan S4d).
//
// No LVGL, no FreeRTOS, no ESP-IDF: compiled on the device and on the host
// (harness/test_ui_meshy.c) from the same source.
#ifndef UI_MESHY_FMT_H
#define UI_MESHY_FMT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_model.h"

#ifdef __cplusplus
extern "C" {
#endif

// Line colors matching the Meshy canvas theme.
#define UI_MESHY_COLOR_DM      0xE5C07Bu  // encrypted DM — warm amber
#define UI_MESHY_COLOR_TX      0x00E5A0u  // our own TX — accent green
#define UI_MESHY_COLOR_RX_TEXT 0xFFFFFFu  // RX text message — white
#define UI_MESHY_COLOR_OTHER   0x88DDAAu  // position / telemetry / join — dim green

// Deterministic 32-bit FNV-1a hash used to detect stats and message changes.
uint32_t ui_meshy_fnv1a(const void *data, size_t len);

// Slice pointing into a snapshot's msg_text buffer (no copy).
typedef struct {
    const char *start;
    size_t      len;
} ui_meshy_line_t;

// Parse '\n'-delimited lines from msg_text and keep up to keep_newest of the
// newest lines (capped at max_out). Returns the number of lines written to out.
int ui_meshy_select_lines(const char *msg_text,
                          ui_meshy_line_t *out, int max_out,
                          int keep_newest);

// Classify a single formatted Meshy line into its display RGB hex color.
uint32_t ui_meshy_line_color_hex(const char *line, size_t len);

// Per-visit consumer state tracking what is currently painted on screen.
typedef struct {
    bool     stats_drawn;
    bool     msg_drawn;
    bool     last_mc_mode;
    uint32_t last_stats_hash;
    uint32_t last_msg_hash;
    uint32_t last_msg_len;
} ui_meshy_view_state_t;

// Independent dirty flags so an idle or stats-only tick never redraws the
// ~1.9 MB emoji message canvas.
typedef struct {
    bool update_mode;     // protocol flipped (Meshtastic <-> MeshCore)
    bool update_stats;    // stats_label text changed
    bool redraw_messages; // canvas / fallback label must be redrawn
} ui_meshy_diff_t;

// Compute which parts of the Meshy screen need updating for snap.
ui_meshy_diff_t ui_meshy_diff(const ui_meshy_view_state_t *st,
                              const ui_meshy_snap_t *snap,
                              bool force);

// Record that the requested updates in diff have been applied to the screen.
void ui_meshy_view_commit(ui_meshy_view_state_t *st,
                          const ui_meshy_snap_t *snap,
                          const ui_meshy_diff_t *diff);

// True if the message panel viewport is at/near the bottom of the previous
// content (or content fits in the panel), so a redraw should auto-scroll.
bool ui_meshy_should_autoscroll(int32_t scroll_y, int32_t panel_h, int32_t prev_content_y);

#ifdef __cplusplus
}
#endif

#endif // UI_MESHY_FMT_H
