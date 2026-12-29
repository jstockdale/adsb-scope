// ui_adsb_fmt.h - pure-C11 sorting and text formatting for the ADS-B screen
// (plan S4b, DESIGN-UI.md §2.3).
//
// No LVGL, no FreeRTOS, no ESP-IDF: compiled on the device and on the host
// (harness/test_ui_adsb.c) from the same source.
#ifndef UI_ADSB_FMT_H
#define UI_ADSB_FMT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_model.h"

#ifdef __cplusplus
extern "C" {
#endif

// Sort columns for the on-device aircraft list.
typedef enum {
    UI_ADSB_SORT_DIST  = 0,  // default (nearest first when ascending)
    UI_ADSB_SORT_ICAO  = 1,
    UI_ADSB_SORT_CALL  = 2,
    UI_ADSB_SORT_ALT   = 3,
    UI_ADSB_SORT_SPD   = 4,
    UI_ADSB_SORT_HDG   = 5,
    UI_ADSB_SORT_COUNT = 6,
} ui_adsb_sort_col_t;

// Formatted buffer sizes: one row of UI_ADSB_LIST_ROW_LEN chars per aircraft
// plus the 80-byte loop margin + rounding slack.
#define UI_ADSB_LIST_ROW_LEN   37
#define UI_ADSB_LIST_BUF_SIZE  (UI_ADSB_MAX_AIRCRAFT * UI_ADSB_LIST_ROW_LEN + 128)
#define UI_ADSB_STATS_BUF_SIZE 512

// Stable insertion sort of aircraft indices [0..count-1] from snap into order[].
// Returns number of indices written (<= max_order).
int ui_adsb_sort_indices(const ui_adsb_snap_t *snap,
                         ui_adsb_sort_col_t col, bool ascending,
                         uint16_t *order, int max_order);

// Format the aircraft table into buf (always NUL-terminated if buf_sz > 0).
// Returns the number of aircraft rows written into buf (0 if empty or uninit).
int ui_adsb_format_list(const ui_adsb_snap_t *snap,
                        ui_adsb_sort_col_t col, bool ascending,
                        char *buf, size_t buf_sz);

// Format the ADS-B stats panel into buf (always NUL-terminated if buf_sz > 0).
// Returns the number of characters written (excluding the NUL terminator).
int ui_adsb_format_stats(const ui_adsb_snap_t *snap,
                         bool has_utc, int utc_h, int utc_m, int utc_s,
                         char *buf, size_t buf_sz);

#ifdef __cplusplus
}
#endif

#endif // UI_ADSB_FMT_H
