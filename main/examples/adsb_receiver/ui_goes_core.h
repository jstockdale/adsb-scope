// ui_goes_core.h - pure-C11 GOES HRIT UI telemetry rules, BPSK constellation
// renderer, synthetic Full-Disk image preview renderer, IR color LUT, and
// dummy data generator (plan G1, DESIGN-GOES-HRIT.md §7.4).
//
// Zero LVGL / FreeRTOS / ESP-IDF headers: compiled identically on device and
// in harness/test_ui_goes.c.
#ifndef UI_GOES_CORE_H
#define UI_GOES_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ui_model.h"

#ifdef __cplusplus
extern "C" {
#endif

// Active view tabs inside the GOES app shell.
typedef enum {
    UI_GOES_TAB_AIM   = 0,  // Dish aiming: LOCK/SNR/vit_avg + BPSK constellation
    UI_GOES_TAB_IMAGE = 1,  // Full-Disk viewer: band selector + IR palette
    UI_GOES_TAB_EMWIN = 2,  // Scrollable EMWIN alert & bulletin ticker
    UI_GOES_TAB_COUNT = 3,
} ui_goes_tab_t;

// goestools-familiar Viterbi error quality bands (DESIGN-GOES-HRIT.md §7.4).
typedef enum {
    UI_GOES_VIT_SOLID   = 0,  // <= 100: solid lock, zero RS failures (green)
    UI_GOES_VIT_FRAGILE = 1,  // 101..400: locked, fragile (yellow)
    UI_GOES_VIT_EDGE    = 2,  // 401..1000: sporadic / dish edge (orange)
    UI_GOES_VIT_NOSIG   = 3,  // > 1000: no signal / off-satellite (red)
} ui_goes_vit_band_t;

// ABI bands shown in the Image tab.
typedef enum {
    UI_GOES_BAND_B13 = 0,  // Band 13 Clean IR (10.3 um, 24/7)
    UI_GOES_BAND_B02 = 1,  // Band 2 Red Visible (0.64 um)
    UI_GOES_BAND_B08 = 2,  // Band 8 Upper-Level Water Vapor (6.2 um)
    UI_GOES_BAND_COUNT = 3,
} ui_goes_band_t;

// False-color enhancement palettes for ABI imagery.
typedef enum {
    UI_GOES_PAL_GRAY     = 0,  // Classic grayscale IR / Vis
    UI_GOES_PAL_ENHANCED = 1,  // Enhanced IR (cold cloud tops highlighted)
    UI_GOES_PAL_COUNT    = 2,
} ui_goes_palette_t;

// EMWIN alert entry for the ticker view.
typedef struct {
    uint8_t     vcid;        // 20 = Priority 1-2, 22 = Priority 3-4, 0 = Admin
    uint8_t     priority;    // 1 = Urgent warning, 2 = Watch/Advisory, 3 = Info/Admin
    const char *utc_time;    // "18:42Z"
    const char *title;
    const char *body;
} ui_goes_emwin_item_t;

// Classify vit_avg into its quality band and return the RGB888 display hex color.
ui_goes_vit_band_t ui_goes_vit_band(uint16_t vit_avg);
uint32_t           ui_goes_vit_color_hex(uint16_t vit_avg);
const char        *ui_goes_vit_label(uint16_t vit_avg);

// Map SNR (0..12 dB) into a clamped 0..100% progress bar value.
int ui_goes_snr_pct(float snr_db);

// Convert an 8-bit grayscale radiance/temp value (0 = warm/dark, 255 = cold/bright)
// into an LVGL RGB565 pixel under the selected palette.
uint16_t ui_goes_ir_color_rgb565(uint8_t val, ui_goes_palette_t pal);

// Band & palette short display names.
const char *ui_goes_band_name(ui_goes_band_t band);
const char *ui_goes_band_meta(ui_goes_band_t band);
const char *ui_goes_palette_name(ui_goes_palette_t pal);

// Render the 128x128 BPSK constellation plot into an RGB565 canvas buffer.
// stride_px is row stride in uint16_t pixels (>= w).
void ui_goes_render_constellation(uint16_t *rgb565, int w, int h, int stride_px,
                                  const ui_goes_snap_t *snap, uint32_t seed);

// Render a synthetic GOES-18 Full-Disk preview into an RGB565 canvas buffer.
// stride_px is row stride in uint16_t pixels (>= w).
void ui_goes_render_demo_disk(uint16_t *rgb565, int w, int h, int stride_px,
                              ui_goes_band_t band, ui_goes_palette_t pal);

// Generate a deterministic dummy telemetry snapshot for G1 demo mode.
void ui_goes_demo_snapshot(uint32_t tick, ui_goes_snap_t *out);

// Access the static dummy EMWIN alert list for G1 demo mode.
size_t                      ui_goes_demo_emwin_count(void);
const ui_goes_emwin_item_t *ui_goes_demo_emwin_get(size_t idx);

// Format the multi-line Aim telemetry readout block.
int ui_goes_format_telemetry(const ui_goes_snap_t *snap, char *buf, size_t buf_sz);

#ifdef __cplusplus
}
#endif

#endif // UI_GOES_CORE_H
