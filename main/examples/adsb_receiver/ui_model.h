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

// Maximum aircraft in an ADS-B UI snapshot — matches ADSB_MAX_AIRCRAFT
// (checked by _Static_assert in class_driver.c).
#define UI_ADSB_MAX_AIRCRAFT 256

// One active aircraft row for the ADS-B list screen (32 bytes).
typedef struct {
    uint32_t icao;
    float    dist_km;           // >= 1e8f when no position or no receiver fix
    int32_t  altitude;          // feet (0 = unknown)
    int32_t  speed;             // knots (<= 0 = unknown)
    int16_t  heading;           // degrees 0..359 (valid only if has_heading != 0)
    uint8_t  has_position;
    uint8_t  has_heading;
    char     callsign[9];       // NUL-terminated, empty if unknown
} ui_aircraft_t;

// ADS-B receiver stats and active aircraft table (plan S4b, DESIGN-UI.md §2.3).
// Writer: device_adsb_app_task via the PSRAM triple buffer (ui_tbuf_t).
typedef struct {
    uint32_t total_messages;
    uint32_t df18_total;
    uint32_t df18_last_min;
    float    msg_rate;
    double   rx_lat;
    double   rx_lon;
    int32_t  rx_sats;
    bool     rx_fix_valid;
    bool     rtlsdr_connected;
    bool     rtlsdr_error;
    bool     initialized;       // false if the receiver table mutex is not yet up
    uint16_t active_aircraft;
    uint16_t count;             // valid entries in aircraft[0..count-1]
    uint32_t nearest_icao;      // 0 if none
    float    nearest_dist_nm;
    int32_t  nearest_alt;
    char     nearest_callsign[9];
    ui_aircraft_t aircraft[UI_ADSB_MAX_AIRCRAFT];
} ui_adsb_snap_t;

void ui_model_init(void);

void ui_model_clock_publish(const ui_clock_snap_t *s);
// LVGL task: true and *out filled when newer than *last_seq (start at 0).
bool ui_model_clock_read(ui_clock_snap_t *out, uint32_t *last_seq);

void ui_model_status_publish(const ui_status_snap_t *s);
bool ui_model_status_read(ui_status_snap_t *out, uint32_t *last_seq);

// ADS-B snapshot (triple buffer, ~8.3 KB/slot in PSRAM on ESP32-P4).
// Producer fills ui_model_adsb_write_slot(), then calls ui_model_adsb_publish().
// LVGL task calls ui_model_adsb_read(&fresh) — returns latest slot or NULL.
ui_adsb_snap_t *ui_model_adsb_write_slot(void);
void ui_model_adsb_publish(void);
const ui_adsb_snap_t *ui_model_adsb_read(bool *fresh);

#ifdef __cplusplus
}
#endif

#endif
