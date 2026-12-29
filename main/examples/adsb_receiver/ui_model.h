// ui_model.h - the UI's data model: typed snapshots that the device tasks
// publish and the LVGL task reads (plan S4a, DESIGN-UI.md §2).
//
// Rule T1: a device task publishes here and never takes the LVGL lock for
// these values; only the LVGL task turns them into widgets. One writer per
// snapshot. Reads never wait (ui_seqlock.h for these small ones).
//
// Plain C and C++: the atomics live in ui_model.c.
#ifndef UI_MODEL_H
#define UI_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The clock shown in the status bar and on Home. Writer: the RTC task.
typedef struct {
    uint16_t year;        // e.g. 2026
    uint8_t  month;       // 1..12
    uint8_t  day;         // 1..31
    uint8_t  hour;        // 0..23, local
    uint8_t  minute;
    uint8_t  second;
    uint8_t  weekday;     // 0 = Sunday .. 6 = Saturday
} ui_clock_snap_t;

// The status bar's indicators. Writer: the 1 Hz battery/status task.
typedef struct {
    uint16_t battery_pct;       // 0..100
    bool     gps_fix;
    uint8_t  gps_sats;
    bool     rtlsdr_connected;
    bool     rtlsdr_error;
    uint16_t active_aircraft;
    uint8_t  wifi_state;        // 0 off, 1 wanted but not there, 2 there
    uint8_t  mqtt_state;        // the same
    bool     sd_mounted;
    bool     sd_logging;
    bool     sd_msc_active;
} ui_status_snap_t;

void ui_model_init(void);

void ui_model_clock_publish(const ui_clock_snap_t *s);
// LVGL task: true and *out filled when newer than *last_seq (start at 0).
bool ui_model_clock_read(ui_clock_snap_t *out, uint32_t *last_seq);

void ui_model_status_publish(const ui_status_snap_t *s);
bool ui_model_status_read(ui_status_snap_t *out, uint32_t *last_seq);

#ifdef __cplusplus
}
#endif

#endif
