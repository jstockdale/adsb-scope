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

// Meshy snapshot (plan S4d, DESIGN-UI.md §2.3).
// The 1800 px canvas displays at most ~42 messages; 16 KiB holds the newest 56
// messages even at maximum 280 B/line length (3 slots = ~50 KB PSRAM total).
#define UI_MESHY_MAX_MESSAGES   56
#define UI_MESHY_STATS_BUF_SIZE 256
#define UI_MESHY_MSG_BUF_SIZE   16384

typedef struct {
    bool     mc_mode;           // true = MeshCore, false = Meshtastic
    bool     running;
    float    freq_mhz;
    uint32_t rx_decoded;
    uint32_t known_nodes;
    uint32_t tx_packets;
    uint32_t msg_seq;           // monotonic message-history revision
    uint32_t msg_hash;          // FNV-1a hash of msg_text
    uint32_t stats_hash;        // FNV-1a hash of stats_text
    uint32_t msg_len;           // byte length of msg_text
    char     stats_text[UI_MESHY_STATS_BUF_SIZE];
    char     msg_text[UI_MESHY_MSG_BUF_SIZE];
} ui_meshy_snap_t;

// Meshy triple-buffer accessors (PSRAM on ESP32-P4).
// Producer fills ui_model_meshy_write_slot(), then calls ui_model_meshy_publish().
// LVGL task calls ui_model_meshy_read(&fresh) — returns latest slot or NULL.
ui_meshy_snap_t *ui_model_meshy_write_slot(void);
void ui_model_meshy_publish(void);
const ui_meshy_snap_t *ui_model_meshy_read(bool *fresh);

// GOES HRIT receiver telemetry snapshot (plan G1, DESIGN-GOES-HRIT.md §7.4).
// Small fixed-size snapshot transported via seqlock (zero PSRAM slots).
// Writer: future goes_dsp/goes_proto task; when never published, the GOES app
// shell renders deterministic demo data marked DEMO.
typedef struct {
    bool     live;                // false = dummy/demo data, true = live GOES receiver
    bool     locked;              // true = CADU ASM frame sync LOCKED
    uint8_t  scid;                // spacecraft ID (e.g. 18 = GOES-18, 19 = GOES-19)
    float    snr_db;              // estimated BPSK Es/N0 in dB
    uint16_t vit_avg;             // avg Viterbi bit corrections per CADU (<=100 solid, ~2000 off-sat)
    float    cadu_per_sec;        // decoded CADUs/s (target 56.58)
    uint32_t rs_ok;               // RS-verified VCDUs since lock/start
    uint32_t rs_fail;             // uncorrectable VCDUs dropped
    int32_t  freq_offset_hz;      // carrier offset in Hz
    int16_t  gain_tenths;         // tuner gain in tenths of dB
    uint32_t products_rx;         // completed xRIT/EMWIN products saved
    char     satellite[16];       // e.g. "GOES-18 (West)"
    char     last_product[48];    // e.g. "OR_ABI-L2-FD-B13_1800Z"
} ui_goes_snap_t;

void ui_model_goes_publish(const ui_goes_snap_t *s);
bool ui_model_goes_read(ui_goes_snap_t *out, uint32_t *last_seq);

#ifdef __cplusplus
}
#endif

#endif
