/**
 * meshtastic_task.cpp — FreeRTOS Meshtastic RX/TX for T-Display-P4.
 *
 * Uses the Cpp_Bus_Driver SX1262 API (not RadioLib directly) to interface
 * with the HPD16A LoRa module. Meshtastic protocol handling via meshtastic-lite.
 *
 * Hardware notes:
 *   - SPI1 (GPIO 2/3/4) is dedicated to SX1262 — no SPI mutex needed
 *   - DIO1 routed through XL9535 I2C expander (XL9535_SX1262_DIO1) — polled
 *   - DIO2 used as RF switch internally by HPD16A (set via chip config)
 *   - SKY13453 RF switch: VCTL HIGH = TX path, LOW = RX path
 *
 * Part of ADS-B Receiver / Meshy — T-Display-P4.
 */

#include "meshtastic_task.h"
#include "meshy_dm_picker.h"
#include "sd_logger.h"

#include <atomic>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <sys/unistd.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_heap_caps.h"
#include "device_settings.h"

// Trusted time check — true when GPS, NTP, or PPS has synced.
extern "C" bool time_manager_is_trusted_fn(void);
extern "C" bool sd_msc_is_active_fn(void);
extern "C" bool sd_is_mounted(void);
// sd_io_take/give, sd_safe_shutdown, sd_remount now called by sd_logger.c
#include "meshy_channels.h"
#include "serial_console.h"
#include "sd_config.h"

// Cpp_Bus_Driver includes
#include "cpp_bus_driver_library.h"
#include "t_display_p4_config.h"

// Meshtastic protocol library: meshy (components/meshy, github.com/jstockdale/meshy,
// pin in VENDOR.md). Up to coh8 a pre-release copy of it lived in this
// directory as meshtastic_*.h, with an encryption of direct messages of the
// application's own (meshtastic_pkc.c).
//
// meshy has one random-number generator for the whole program (packet ids,
// the extra nonce of direct messages, ACKs). The RX and TX tasks both reach
// it, so it is locked; the library never takes the lock twice. The lock is
// created on first use, before any task can race for it.
static SemaphoreHandle_t meshy_rng_mutex(void) {
    static StaticSemaphore_t buf;
    static SemaphoreHandle_t m = nullptr;
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    taskENTER_CRITICAL(&mux);
    if (!m) m = xSemaphoreCreateMutexStatic(&buf);
    taskEXIT_CRITICAL(&mux);
    return m;
}
#define MESHY_RNG_LOCK()   xSemaphoreTake(meshy_rng_mutex(), portMAX_DELAY)
#define MESHY_RNG_UNLOCK() xSemaphoreGive(meshy_rng_mutex())
#include <meshy/meshy.h>
#define MESHTASTIC_DM_IMPLEMENTATION
#include "meshtastic_dm.h"
#include "meshcore_node.h"
static_assert(MESHY_MC_MAX_TEXT == mcnode::kTextMax, "the console names this limit");
#include "meshcore_public_channel.inc"
#include <new>
#include "esp_random.h"
#include "esp_attr.h"   // EXT_RAM_BSS_ATTR

static const char *TAG = "MESHY";

// Cyan info log — matches ESP_LOG format but routes through serial_console_print
#define MESHY_LOGI(fmt, ...) do { \
    char _ts[32]; log_format_timestamp(_ts, sizeof(_ts)); \
    serial_console_print("\033[0;36m%s%s: " fmt "\033[0m\n", _ts, TAG, ##__VA_ARGS__); \
} while(0)

// A string that came over the radio (a text message, a node's names), made
// safe to print as part of one console line. Anyone on the mesh chooses these
// bytes, and a newline among them would start a line of the sender's making,
// which the web app and the log tools would take for the device's own: an
// aircraft, a position, a reply to a command. Control characters and DEL
// become \n, \r, \t or \xNN, and a backslash becomes \\, so the original can be
// recovered; everything else, UTF-8 included, is kept. The result is cut
// short, never in the middle of an escape, to fit out_size (4 * len + 1 always
// fits). Stops at a NUL. Returns out.
static const char *meshy_console_safe(char *out, size_t out_size, const char *in, size_t len)
{
    size_t o = 0;
    if (out_size == 0) return out;
    for (size_t i = 0; i < len && in[i] != '\0'; i++) {
        const unsigned char c = (unsigned char)in[i];
        char e[5];
        size_t n = 2;
        e[0] = '\\';
        if (c == '\n')      e[1] = 'n';
        else if (c == '\r') e[1] = 'r';
        else if (c == '\t') e[1] = 't';
        else if (c == '\\') e[1] = '\\';
        else if (c < 0x20 || c == 0x7f) {
            static const char hex[] = "0123456789abcdef";
            e[1] = 'x'; e[2] = hex[c >> 4]; e[3] = hex[c & 15];
            n = 4;
        } else {
            e[0] = (char)c;
            n = 1;
        }
        if (o + n >= out_size) break;
        memcpy(out + o, e, n);
        o += n;
    }
    out[o] = '\0';
    return out;
}

// ─── Hardware References (set by meshy_init_hw) ─────────────────────────────

static Cpp_Bus_Driver::Sx126x  *s_sx1262  = nullptr;
static Cpp_Bus_Driver::Xl95x5  *s_xl9535  = nullptr;

// ─── Meshtastic Session ─────────────────────────────────────────────────────

static MeshSession s_session;
static bool s_running = false;
// MeshSession is not reentrant (meshy docs/API.md, "Threading"): the RX task
// (processRx) and the TX task (the builders, packet ids) take this around
// every call. Up to coh8 nothing did, and both used the packet history and
// the id generator at once.
static SemaphoreHandle_t s_session_mutex = nullptr;

// ─── MeshCore mode ──────────────────────────────────────────────────────────
// g_settings.meshy_protocol == 1: the radio is tuned to a MeshCore network
// (mcnode::kPresets) and every frame goes to meshcore_node.h instead of the
// Meshtastic session; texts, direct messages and the periodic announcement
// (an ADVERT instead of a NODEINFO) are MeshCore's. The two protocols use
// different sync words, so the radio hears one or the other, never both.
// s_mc is about 10 kB, in PSRAM; the RX and TX tasks use it under
// s_session_mutex.
static bool          s_mc_mode = false;
static mcnode::Node *s_mc = nullptr;
static uint32_t      s_mc_node_num = 0;
// The ids (first four bytes of the packet hash) of the last frames this node
// sent in MeshCore mode: a copy relayed back by a repeater is logged as an
// echo, the evidence that the frame was heard and passed on.
static uint32_t      s_mc_sent[8];
static int           s_mc_sent_w = 0;
static void meshy_mc_note_sent(uint32_t id) { s_mc_sent[s_mc_sent_w] = id; s_mc_sent_w = (s_mc_sent_w + 1) % 8; }
static bool meshy_mc_was_sent(uint32_t id) {
    for (int i = 0; i < 8; i++) if (id && s_mc_sent[i] == id) return true;
    return false;
}

static inline uint32_t meshy_our_node(void) { return s_mc_mode ? s_mc_node_num : s_session.node_num; }

extern "C" int meshy_mc_preset_count(void) { return mcnode::kPresetCount; }
extern "C" const char *meshy_mc_preset_name(int i) { return mcnode::preset(i).name; }
extern "C" void meshy_mc_preset_info(int i, uint32_t *freq_hz, uint32_t *bw_hz, uint8_t *sf) {
    const mcnode::Preset &p = mcnode::preset(i);
    if (freq_hz) *freq_hz = p.freq_hz;
    if (bw_hz) *bw_hz = p.bw_hz;
    if (sf) *sf = p.sf;
}
extern "C" bool meshy_mc_active(void) { return s_mc_mode; }
extern "C" uint32_t meshy_mc_node_num(void) { return s_mc_node_num; }
extern "C" uint32_t meshy_own_node_num(void) { return meshy_our_node(); }

// This node's MeshCore identity: a 32-byte Ed25519 seed, made once and kept
// in NVS (namespace of the Meshtastic channels, key "mc_seed"). The public key
// and the number shown for it follow from the seed.
#define MESHY_MC_SEED_KEY "mc_seed"
// Reading NVS turns the flash cache off just as writing does, and PSRAM is
// reached through that cache: from a task whose stack is in PSRAM either one
// restarts the device (cache_utils.c:152, esp_task_stack_is_sane_cache_disabled).
// meshy_start() runs on such tasks (the LVGL task, when the Meshy settings
// restart the radio): the read of the seed from there restarted the device
// once the seed existed (before that NVS answers "not found" from RAM). So
// both go through nvs_safe_run, and the seed passes through s_mc_seed_io, in
// internal RAM, not through the caller's stack. Callers hold the control
// lock (meshy_start), so one at a time.
static uint8_t s_mc_seed_io[32];
static bool    s_mc_seed_io_ok;
static void meshy_mc_seed_load_now(void *arg) {
    (void)arg;
    s_mc_seed_io_ok = false;
    nvs_handle_t nvs;
    if (nvs_open(MESHY_CH_NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) return;
    size_t len = sizeof s_mc_seed_io;
    esp_err_t err = nvs_get_blob(nvs, MESHY_MC_SEED_KEY, s_mc_seed_io, &len);
    nvs_close(nvs);
    s_mc_seed_io_ok = (err == ESP_OK && len == sizeof s_mc_seed_io);
}
static void meshy_mc_seed_save_now(void *arg) {
    (void)arg;
    nvs_handle_t nvs;
    if (nvs_open(MESHY_CH_NVS_NAMESPACE, NVS_READWRITE, &nvs) != ESP_OK) return;
    if (nvs_set_blob(nvs, MESHY_MC_SEED_KEY, s_mc_seed_io, sizeof s_mc_seed_io) == ESP_OK) nvs_commit(nvs);
    nvs_close(nvs);
}
static bool meshy_mc_seed(uint8_t seed[32]) {
    if (nvs_safe_run(meshy_mc_seed_load_now, NULL) && s_mc_seed_io_ok) {
        memcpy(seed, s_mc_seed_io, 32);
        meshy::meshcore::secure_zero(s_mc_seed_io, sizeof s_mc_seed_io);
        return true;
    }
    meshy::meshcore::Identity id;
    if (meshy::meshcore::generate_identity(id) != meshy::meshcore::Status::Ok) return false;
    memcpy(seed, id.seed, 32);
    memcpy(s_mc_seed_io, id.seed, 32);
    meshy::meshcore::secure_zero(&id, sizeof id);
    nvs_safe_run(meshy_mc_seed_save_now, NULL);      // a flash write: on an internal-RAM stack
    meshy::meshcore::secure_zero(s_mc_seed_io, sizeof s_mc_seed_io);
    MESHY_LOGI("MeshCore identity created and saved");
    return true;
}

// The id this application logs for a MeshCore frame: the first four bytes of
// its packet hash (the frame has no packet id of its own).
static uint32_t meshy_mc_frame_id(const uint8_t *frame, size_t len) {
    meshy::meshcore::Frame f;
    uint8_t h[8];
    if (meshy::meshcore::decode_frame(meshy::meshcore::const_byte_span{ frame, len }, f) != meshy::meshcore::Status::Ok ||
        meshy::meshcore::packet_hash(f, h) != meshy::meshcore::Status::Ok) return 0;
    return (uint32_t)h[0] << 24 | (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
}

// ─── Task Handles ───────────────────────────────────────────────────────────

static TaskHandle_t s_rx_task_hdl = nullptr;
static TaskHandle_t s_tx_task_hdl = nullptr;

// ─── Queues ─────────────────────────────────────────────────────────────────

static QueueHandle_t s_tx_queue  = nullptr;  // tx_request_t → TX task

// SPI bus mutex — shared between RX and TX tasks for SX1262 access
static SemaphoreHandle_t s_spi_mutex = nullptr;

typedef struct {
    uint32_t to;
    uint8_t  channel_idx;
    bool     pkc;                      // direct message, encrypted for `to` alone
    char     text[MESHY_MAX_TEXT];
} tx_request_t;

// Direct messages sent and not yet answered: the addressee's acknowledgement
// (a Routing packet naming the id) is matched against these.
#define MESHY_DM_SENT 6
static struct { bool used; uint32_t id, to, sent_ms; } s_dm_sent[MESHY_DM_SENT];
static portMUX_TYPE s_dm_mux = portMUX_INITIALIZER_UNLOCKED;   // TX task files, RX task matches

static int  s_pkc_selftest = -1;       // meshy_pkc_selftest() at start: 0 passed
static bool s_pkc_key_ok   = false;    // stored public key belongs to the private key

// ─── Node Table ─────────────────────────────────────────────────────────────

static meshy_node_t *s_nodes = nullptr;  // allocated in PSRAM by meshy_start()
static int s_node_count = 0;
static SemaphoreHandle_t s_node_mutex = nullptr;

// ─── Stats ──────────────────────────────────────────────────────────────────

static meshy_stats_t s_stats;

// ─── Message History (ring buffer for UI display, PSRAM-backed) ─────────────

#define MESHY_MSG_HISTORY 1000
static meshy_msg_t *s_msg_history = nullptr;  // allocated in PSRAM by meshy_start()
static int s_msg_write_idx = 0;
static int s_msg_count = 0;
static std::atomic<uint32_t> s_msg_seq{0};

extern "C" uint32_t meshy_msg_seq(void) {
    return s_msg_seq.load(std::memory_order_acquire);
}

// ─── SD Card Logging ────────────────────────────────────────────────────────
// Uses shared sd_logger module for flush/recovery coordination with ADS-B.

#define MESHY_SD_BUFSIZE     (32 * 1024)
#define MESHY_SD_SYNC_US       4500000LL    // flush every 4.5s
#define MESHY_SD_ADSB_GAP_US    500000LL    // require 0.5s gap after last ADS-B flush
#define MESHY_SD_MAX_US       10000000LL    // hard max: 10s (if ADS-B not running)
#define MESHY_SD_MIN_BYTES     512           // min data for time-based flush

static sd_log_ch_t meshy_ch;
static char  *meshy_sd_buf = nullptr;
static int    meshy_sd_buf_pos = 0;
static int64_t meshy_sd_last_sync = 0;

static char meshy_sd_filename_buf[64];  // scratch for filename generation

extern "C" bool meshy_sd_is_active(void) {
    return meshy_ch.initialized;
}

static const char *meshy_sd_pick_filename(void) {
    time_t now;
    struct tm timeinfo;
    time(&now);
    gmtime_r(&now, &timeinfo);
    if (!time_manager_is_trusted_fn() || now < 1704067200LL) {
        // No GPS/NTP fix yet — use boot-numbered name.
        // Will be renamed to UTC timestamp when trusted time arrives.
        snprintf(meshy_sd_filename_buf, sizeof(meshy_sd_filename_buf),
            "/sdcard/logs/mesh_boot%s.csv", sd_config_boot_id());
    } else {
        strftime(meshy_sd_filename_buf, sizeof(meshy_sd_filename_buf),
            "/sdcard/logs/mesh_%Y-%m-%dT%H%M%SZ.csv", &timeinfo);
    }
    return meshy_sd_filename_buf;
}

#define MESHY_CSV_HEADER \
    "timestamp_utc,from_hex,to_hex,packet_id,channel,rssi,snr," \
    "hop_limit,hop_start,portnum,port_name," \
    "text,lat,lon,altitude_m," \
    "long_name,short_name," \
    "battery_pct,voltage,ch_util_pct,air_util_pct," \
    "rx_count,is_pki\n"

static void meshy_sd_create(void) {
    const char *fn = meshy_sd_pick_filename();
    if (!sd_log_ch_open(&meshy_ch, fn, MESHY_CSV_HEADER)) return;
    meshy_sd_last_sync = esp_timer_get_time();
    // NOTE: meshy_sd_buf_pos intentionally NOT zeroed — buffer may contain
    // valid CSV rows from before a failure.  Caller flushes after create/reopen.
}

static void meshy_sd_flush(void) {
    if (!meshy_ch.initialized || meshy_sd_buf_pos == 0) return;
    int n = meshy_sd_buf_pos;
    // Cleared only when the rows are on the card: a busy card or a failed
    // write keeps them for the next flush (up to coh8 they were dropped).
    if (sd_log_ch_flush(&meshy_ch, meshy_sd_buf, n) == 1) {
        meshy_sd_buf_pos = 0;
        meshy_sd_last_sync = esp_timer_get_time();
        sd_log_record_flush(SD_FLUSH_CH_MESHY);
    }
}

// Close the meshy log permanently (for MSC mode / shutdown).
extern "C" void meshy_sd_close(void) {
    if (!meshy_ch.initialized) return;
    meshy_sd_flush();
    sd_log_ch_close(&meshy_ch);
}

// Close current log and create a fresh one with a new timestamp.
extern "C" void meshy_sd_create_new(void) {
    if (meshy_ch.initialized) meshy_sd_close();
    meshy_sd_create();
}

// Escape commas and quotes in text for CSV
static int meshy_csv_escape(char *dst, int dst_size, const char *src) {
    bool needs_quote = false;
    for (const char *p = src; *p; p++) {
        if (*p == ',' || *p == '"' || *p == '\n' || *p == '\r') { needs_quote = true; break; }
    }
    int pos = 0;
    if (needs_quote && pos < dst_size) dst[pos++] = '"';
    for (const char *p = src; *p && pos < dst_size - 2; p++) {
        if (*p == '"' && pos < dst_size - 3) { dst[pos++] = '"'; dst[pos++] = '"'; }
        else if (*p == '\n' || *p == '\r') { /* skip newlines */ }
        else dst[pos++] = *p;
    }
    if (needs_quote && pos < dst_size) dst[pos++] = '"';
    dst[pos] = '\0';
    return pos;
}

static void meshy_sd_log_msg(const meshy_msg_t *msg) {
    if (!g_settings.meshy_sd_logging) return;

    // Don't write to SD while USB MSC owns the card
    if (sd_msc_is_active_fn()) return;

    // Lazy init — allocate buffer and create file on first message
    if (!meshy_sd_buf) {
        meshy_sd_buf = (char *)heap_caps_malloc(MESHY_SD_BUFSIZE, MALLOC_CAP_SPIRAM);
        if (!meshy_sd_buf) {
            ESP_LOGW(TAG, "Meshy SD: failed to alloc %d bytes PSRAM", MESHY_SD_BUFSIZE);
            return;
        }
        meshy_sd_buf_pos = 0;
        sd_log_ch_init(&meshy_ch, TAG);
    }
    if (!meshy_ch.initialized) {
        // If the FAT is structurally corrupt, stop retrying entirely.
        // User must reformat the card and run 'mount'.
        if (sd_log_bus_failed()) return;

        static int64_t last_meshy_retry = 0;
        int64_t now_us = esp_timer_get_time();
        if (now_us - last_meshy_retry < 5000000LL) return;  // 5s throttle
        last_meshy_retry = now_us;

        // 1. If we have a previous filename and card is mounted, try reopen
        if (meshy_ch.filename[0] && sd_is_mounted()) {
            sd_log_ch_reopen(&meshy_ch);
            if (meshy_ch.initialized && meshy_sd_buf_pos > 0) {
                meshy_sd_flush();
            }
        }

        // 2. Card mounted but reopen failed (or no previous file) → new file
        if (!meshy_ch.initialized && sd_is_mounted()) {
            meshy_sd_create();
            if (meshy_ch.initialized && meshy_sd_buf_pos > 0) {
                meshy_sd_flush();
            }
        }

        // 3. Card not mounted → try recovery, then reopen or create
        if (!meshy_ch.initialized) {
            if (sd_log_try_recovery(TAG)) {
                if (meshy_ch.filename[0]) {
                    sd_log_ch_reopen(&meshy_ch);
                }
                if (!meshy_ch.initialized) {
                    meshy_sd_create();
                }
                if (meshy_ch.initialized && meshy_sd_buf_pos > 0) {
                    meshy_sd_flush();
                }
            }
        }

        // 4. Card is mounted but we still can't create files → FAT is
        //    structurally corrupt (zombie card).  Stop retrying to avoid
        //    an infinite 5s loop of failed fopen() calls.
        if (!meshy_ch.initialized && sd_is_mounted()) {
            sd_log_bus_fail("Card mounted but cannot create files "
                            "— FAT corrupted, reformat card and run 'mount'");
        }

        if (!meshy_ch.initialized) return;
    }

    // Check if trusted time arrived and we should rename the file
    if (time_manager_is_trusted_fn() && strstr(meshy_ch.filename, "_boot")) {
        struct tm timeinfo;
        time_t fix_time;
        time(&fix_time);
        gmtime_r(&fix_time, &timeinfo);
        char new_filename[64];
        strftime(new_filename, sizeof(new_filename),
            "/sdcard/logs/mesh_%Y-%m-%dT%H%M%SZ.csv", &timeinfo);
        if (sd_log_ch_rename(&meshy_ch, new_filename,
                             meshy_sd_buf, meshy_sd_buf_pos)) {
            meshy_sd_buf_pos = 0;  // buffer was flushed by rename
        } else {
            // Rename failed — channel is now uninitialized.  Create a fresh
            // file (meshy_sd_create picks a new timestamp name + writes header).
            meshy_sd_buf_pos = 0;
            meshy_sd_create();
        }
    }

    // Format timestamp (static to keep off 4KB stack)
    static char ts[32];
    struct tm timeinfo;
    time_t now;
    time(&now);
    gmtime_r(&now, &timeinfo);
    if (now >= 1704067200LL) {
        strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", &timeinfo);
    } else {
        snprintf(ts, sizeof(ts), "boot+%lums", (unsigned long)msg->rx_time_ms);
    }

    // Port name
    const char *port = "OTHER";
    switch (msg->portnum) {
        case PORT_TEXT_MESSAGE: port = "TEXT"; break;
        case PORT_POSITION:    port = "POS"; break;
        case PORT_NODEINFO:    port = "NODE"; break;
        case PORT_TELEMETRY:   port = "TELEM"; break;
    }

    // Escape text content (static — only called from single RX task)
    static char escaped_text[MESHY_MAX_TEXT + 4];
    escaped_text[0] = '\0';
    if (msg->text_len > 0) {
        meshy_csv_escape(escaped_text, sizeof(escaped_text), msg->text);
    }

    static char escaped_long[44];
    escaped_long[0] = '\0';
    if (msg->has_nodeinfo && msg->long_name[0]) {
        meshy_csv_escape(escaped_long, sizeof(escaped_long), msg->long_name);
    }

    // Format CSV row (static — single-threaded access from RX task)
    static char row[512];
    int n = snprintf(row, sizeof(row),
        "%s,%08lx,%08lx,%lu,%d,%.1f,%.1f,%d,%d,%d,%s,"
        "%s,"                                           // text
        "%.6f,%.6f,%ld,"                                // lat,lon,alt
        "%s,%s,"                                        // long_name,short_name
        "%lu,%.2f,%.1f,%.1f,"                           // battery,voltage,ch_util,air_util
        "%d,%d\n",
        ts,
        (unsigned long)msg->from, (unsigned long)msg->to,
        (unsigned long)msg->id, msg->channel_idx,
        msg->rssi, msg->snr,
        msg->hop_limit, msg->hop_start,
        msg->portnum, port,
        escaped_text,
        msg->has_position ? msg->lat : 0.0,
        msg->has_position ? msg->lon : 0.0,
        msg->has_position ? (long)msg->altitude : 0L,
        escaped_long,
        msg->has_nodeinfo ? msg->short_name : "",
        msg->has_telemetry ? (unsigned long)msg->battery_level : 0UL,
        msg->has_telemetry ? msg->voltage : 0.0f,
        msg->has_telemetry ? msg->channel_util : 0.0f,
        msg->has_telemetry ? msg->air_util_tx : 0.0f,
        msg->rx_count,
        msg->is_pki ? 1 : 0);

    // Append to buffer
    if (meshy_sd_buf_pos + n < MESHY_SD_BUFSIZE) {
        memcpy(meshy_sd_buf + meshy_sd_buf_pos, row, n);
        meshy_sd_buf_pos += n;
    }

    // Periodic flush — interleaved with ADS-B:
    //   • Buffer nearly full → immediate (safety)
    //   • ≥4.5s since own last flush AND ≥0.5s since last ADS-B flush
    //     → slots meshy between two consecutive ADS-B 1s flushes
    //   • ≥10s hard max (if ADS-B not running)
    //   • All time-based triggers require ≥512 bytes (one full sector)
    int64_t now_us = esp_timer_get_time();
    int64_t since_self = now_us - meshy_sd_last_sync;
    int64_t other_ts = sd_log_other_flush_time(SD_FLUSH_CH_MESHY);
    int64_t since_adsb = (other_ts > 0) ? (now_us - other_ts) : INT64_MAX;
    bool buf_critical = meshy_sd_buf_pos > MESHY_SD_BUFSIZE - 512;
    bool has_block = meshy_sd_buf_pos >= MESHY_SD_MIN_BYTES;

    bool should_flush = false;
    if (buf_critical) {
        should_flush = true;
    } else if (since_self >= MESHY_SD_MAX_US && meshy_sd_buf_pos > 0) {
        should_flush = true;                                          // 10s hard max
    } else if (since_self >= MESHY_SD_SYNC_US && has_block &&
               since_adsb >= MESHY_SD_ADSB_GAP_US) {
        should_flush = true;                                          // 4.5s + gap
    }

    if (should_flush) {
        meshy_sd_flush();
    }
}

// ─── Node Table Helpers ─────────────────────────────────────────────────────

static meshy_node_t* find_or_create_node(uint32_t node_num) {
    // Find existing
    for (int i = 0; i < s_node_count; i++) {
        if (s_nodes[i].node_num == node_num) return &s_nodes[i];
    }
    // Create new
    if (s_node_count < MESHY_MAX_NODES) {
        meshy_node_t *n = &s_nodes[s_node_count++];
        memset(n, 0, sizeof(meshy_node_t));
        n->node_num = node_num;
        return n;
    }
    // Table full — evict oldest
    int oldest_idx = 0;
    uint32_t oldest_time = UINT32_MAX;
    for (int i = 0; i < s_node_count; i++) {
        if (s_nodes[i].last_seen_ms < oldest_time) {
            oldest_time = s_nodes[i].last_seen_ms;
            oldest_idx = i;
        }
    }
    meshy_node_t *n = &s_nodes[oldest_idx];
    memset(n, 0, sizeof(meshy_node_t));
    n->node_num = node_num;
    return n;
}

static void update_node_from_packet(const MeshRxResult *result) {
    xSemaphoreTake(s_node_mutex, portMAX_DELAY);

    meshy_node_t *node = find_or_create_node(result->packet.from);
    node->last_rssi = result->packet.rssi;
    node->last_snr  = result->packet.snr;
    node->last_seen_ms = esp_log_timestamp();

    // Update from decoded content
    if (result->data.portnum == PORT_NODEINFO) {
        MeshUser user;
        if (meshDecodeUser(result->data.payload, result->data.payload_len, &user)) {
            strncpy(node->long_name, user.long_name, sizeof(node->long_name) - 1);
            strncpy(node->short_name, user.short_name, sizeof(node->short_name) - 1);
            node->hw_model = user.hw_model;
            // The key the session holds for this node (meshy's key store) is
            // the first one heard; a NODEINFO with another one is reported and
            // not taken, since anyone can send a NODEINFO under any node number.
            // Up to coh8 the newest key replaced the old one.
            if (result->key_mismatch) {
                MESHY_LOGI("PKI: !%08lx announced a public key other than the one held for it - the held key is kept",
                           (unsigned long)node->node_num);
            } else if (user.public_key_len == 32) {
                memcpy(node->public_key, user.public_key, 32);
                node->public_key_len = 32;
            }
            // Names as the sender chose them, made safe for the console (RX task only)
            static char ln[4 * sizeof(node->long_name) + 1], sn[4 * sizeof(node->short_name) + 1];
            MESHY_LOGI("Node !%08lx: %s (%s)%s", (unsigned long)node->node_num,
                     meshy_console_safe(ln, sizeof(ln), node->long_name, sizeof(node->long_name)),
                     meshy_console_safe(sn, sizeof(sn), node->short_name, sizeof(node->short_name)),
                     node->public_key_len == 32 ? " [PKI]" : "");
        }
    } else if (result->data.portnum == PORT_POSITION) {
        MeshPosition pos;
        if (meshDecodePosition(result->data.payload, result->data.payload_len, &pos)) {
            if (pos.latitude_i != 0 || pos.longitude_i != 0) {
                node->has_position = true;
                node->lat = pos.latitude();
                node->lon = pos.longitude();
                node->altitude = pos.altitude;
            }
        }
    } else if (result->data.portnum == PORT_TELEMETRY) {
        MeshTelemetry tel;
        if (meshDecodeTelemetry(result->data.payload, result->data.payload_len, &tel)) {
            if (tel.has_device_metrics) {
                node->battery_level = tel.device_metrics.battery_level;
            }
        }
    }

    s_stats.known_nodes = s_node_count;
    xSemaphoreGive(s_node_mutex);
}

// Direct messages (PKI) are opened by MeshSession::processRx, which tries a
// frame addressed to this node with channel hash 0 as one before the
// channels, with the key pair loaded into s_session.pki and the sender's key
// from its NODEINFO (s_session.node_keys).

// ─── Build meshy_msg_t from MeshRxResult ────────────────────────────────────

static void build_msg(const MeshRxResult *result, meshy_msg_t *msg) {
    memset(msg, 0, sizeof(meshy_msg_t));

    msg->from        = result->packet.from;
    msg->to          = result->packet.to;
    msg->id          = result->packet.id;
    msg->channel_idx = result->channel_idx;
    msg->rssi        = result->packet.rssi;
    msg->snr         = result->packet.snr;
    msg->hop_limit   = result->packet.hop_limit;
    msg->hop_start   = result->packet.hop_start;
    msg->portnum     = result->data.portnum;
    msg->rx_time_ms  = esp_log_timestamp();
    msg->rx_count    = 1;
    msg->is_pki      = result->is_pki;

    switch (result->data.portnum) {
        case PORT_TEXT_MESSAGE: {
            size_t tlen = result->data.payload_len;
            if (tlen >= MESHY_MAX_TEXT) tlen = MESHY_MAX_TEXT - 1;
            memcpy(msg->text, result->data.payload, tlen);
            msg->text[tlen] = '\0';
            msg->text_len = tlen;
            break;
        }
        case PORT_POSITION: {
            MeshPosition pos;
            if (meshDecodePosition(result->data.payload, result->data.payload_len, &pos)) {
                msg->has_position = true;
                msg->lat = pos.latitude();
                msg->lon = pos.longitude();
                msg->altitude = pos.altitude;
            }
            break;
        }
        case PORT_NODEINFO: {
            MeshUser user;
            if (meshDecodeUser(result->data.payload, result->data.payload_len, &user)) {
                msg->has_nodeinfo = true;
                strncpy(msg->long_name, user.long_name, sizeof(msg->long_name) - 1);
                strncpy(msg->short_name, user.short_name, sizeof(msg->short_name) - 1);
            }
            break;
        }
        case PORT_TELEMETRY: {
            MeshTelemetry tel;
            if (meshDecodeTelemetry(result->data.payload, result->data.payload_len, &tel)) {
                if (tel.has_device_metrics) {
                    msg->has_telemetry = true;
                    msg->battery_level = tel.device_metrics.battery_level;
                    msg->voltage = tel.device_metrics.voltage;
                    msg->channel_util = tel.device_metrics.channel_utilization;
                    msg->air_util_tx = tel.device_metrics.air_util_tx;
                }
            }
            break;
        }
        default:
            break;
    }
}

// ─── SX1262 Configuration for Meshtastic ────────────────────────────────────

// Map meshtastic BW (kHz) → Cpp_Bus_Driver enum
static Cpp_Bus_Driver::Sx126x::Lora_Bw meshBwToEnum(float bw_khz) {
    if (bw_khz >= 500.0f) return Cpp_Bus_Driver::Sx126x::Lora_Bw::BW_500000HZ;
    if (bw_khz >= 250.0f) return Cpp_Bus_Driver::Sx126x::Lora_Bw::BW_250000HZ;
    if (bw_khz >= 125.0f) return Cpp_Bus_Driver::Sx126x::Lora_Bw::BW_125000HZ;
    return Cpp_Bus_Driver::Sx126x::Lora_Bw::BW_62500HZ;     // MeshCore's narrow networks
}

// Map meshtastic SF (7-12) → Cpp_Bus_Driver enum
static Cpp_Bus_Driver::Sx126x::Sf meshSfToEnum(uint8_t sf) {
    switch (sf) {
        case 7:  return Cpp_Bus_Driver::Sx126x::Sf::SF7;
        case 8:  return Cpp_Bus_Driver::Sx126x::Sf::SF8;
        case 9:  return Cpp_Bus_Driver::Sx126x::Sf::SF9;
        case 10: return Cpp_Bus_Driver::Sx126x::Sf::SF10;
        case 11: return Cpp_Bus_Driver::Sx126x::Sf::SF11;
        case 12: return Cpp_Bus_Driver::Sx126x::Sf::SF12;
        default: return Cpp_Bus_Driver::Sx126x::Sf::SF9;
    }
}

// Map meshtastic CR denominator (5-8) → Cpp_Bus_Driver enum
static Cpp_Bus_Driver::Sx126x::Cr meshCrToEnum(uint8_t cr) {
    switch (cr) {
        case 5:  return Cpp_Bus_Driver::Sx126x::Cr::CR_4_5;
        case 6:  return Cpp_Bus_Driver::Sx126x::Cr::CR_4_6;
        case 7:  return Cpp_Bus_Driver::Sx126x::Cr::CR_4_7;
        case 8:  return Cpp_Bus_Driver::Sx126x::Cr::CR_4_8;
        default: return Cpp_Bus_Driver::Sx126x::Cr::CR_4_5;
    }
}

// Convert single-byte LoRa sync word to SX126x 2-byte register format
static uint16_t meshSyncWordToSx126x(uint8_t sw) {
    uint8_t hi = (sw & 0xF0) | 0x04;
    uint8_t lo = ((sw & 0x0F) << 4) | 0x04;
    return ((uint16_t)hi << 8) | lo;
}

static bool configure_radio(void) {
    if (!s_sx1262 || !s_xl9535) return false;

    const char *ch_name = s_session.channels.effectiveName(0);
    int8_t tx_pwr = (int8_t)g_settings.meshy_tx_power;
    MeshRadioConfig rc = s_session.radioConfig(tx_pwr);
    if (s_mc_mode) {
        // MeshCore: sync word, preamble, CRC and header fixed by the
        // specification; frequency, bandwidth, SF from the chosen network
        const mcnode::Preset &mp = mcnode::preset(g_settings.meshcore_preset);
        rc.frequency_mhz    = (float)(mp.freq_hz / 1e6);
        rc.bandwidth_khz    = mp.bw_hz / 1000.0f;
        rc.spreading_factor = mp.sf;
        rc.coding_rate      = meshy::meshcore::kDefaultCodingRate;
        rc.sync_word        = meshy::meshcore::kLoRaSyncWord;
        rc.preamble_length  = meshy::meshcore::kLoRaPreambleSymbols;
        ch_name = mp.name;
    }

    MESHY_LOGI("Configuring SX1262: %.3f MHz, BW%.0f, SF%d, CR4/%d, SW 0x%02X, %ddBm",
             rc.frequency_mhz, rc.bandwidth_khz, rc.spreading_factor,
             rc.coding_rate, rc.sync_word, rc.tx_power_dbm);

    // RF switch: LOW = RX path for the SKY13453
    s_xl9535->pin_write(XL9535_SKY13453_VCTL, Cpp_Bus_Driver::Xl95x5::Value::LOW);

    // Configure LoRa parameters via Cpp_Bus_Driver API
    if (!s_sx1262->config_lora_params(
            rc.frequency_mhz,
            meshBwToEnum(rc.bandwidth_khz),
            140.0f,                    // current limit mA
            rc.tx_power_dbm,
            meshSfToEnum(rc.spreading_factor),
            meshCrToEnum(rc.coding_rate),
            Cpp_Bus_Driver::Sx126x::Lora_Crc_Type::ON,
            rc.preamble_length,
            meshSyncWordToSx126x(rc.sync_word)))
    {
        ESP_LOGE(TAG, "config_lora_params failed");
        return false;
    }

    // Put radio into continuous RX
    s_sx1262->clear_buffer();
    // The preamble length is passed every time: the driver's default (8) is
    // written into the packet parameters and every later TX used it (coh8 and
    // earlier sent 8-symbol preambles; Meshtastic uses MESH_PREAMBLE_LENGTH, 16).
    s_sx1262->start_lora_transmit(Cpp_Bus_Driver::Sx126x::Chip_Mode::RX, 0xFFFFFF,
                                   Cpp_Bus_Driver::Sx126x::Fallback_Mode::STDBY_XOSC, MESH_PREAMBLE_LENGTH);
    s_sx1262->set_irq_pin_mode(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);
    s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);

    s_stats.freq_mhz = rc.frequency_mhz;
    MESHY_LOGI("Radio configured, listening on %.3f MHz (ch: %s)", rc.frequency_mhz, ch_name);
    return true;
}

// ─── RX Task ────────────────────────────────────────────────────────────────

// ─── Relay (rebroadcast), and a raw log of what could not be decoded ────────
//
// Relay - off unless g_settings.meshy_rebroadcast is set ("meshy relay on"):
// a packet heard for the first time, not from us, not addressed to us, with
// hops left, is transmitted again as it is - still encrypted, whether or not
// we could read it - with its hop limit one lower and our node's last byte as
// relay_node. By role:
//   Client      waits longer the better it heard the packet (0 to 2 s by SNR,
//               plus up to 0.5 s), so that far nodes go first, and gives up
//               its turn if it hears the packet again meanwhile
//   ClientMute  never relays
//   RouterLate  always relays, 3 to 4 s after hearing it
// This follows Meshtastic's flooding in outline. It is not its contention
// window: the delays are not derived from slot times.
//
// Raw log - off unless "meshy undecoded on" (not kept across a reboot): each
// packet that neither a channel key nor PKI could open is printed with its
// header fields and all of its bytes.
#define MESHY_RELAY_SEEN     64
#define MESHY_RELAY_PENDING  4
typedef struct { bool used; uint8_t len; uint32_t from, id, due_ms; uint8_t frame[256]; } meshy_relay_slot_t;
static struct { uint32_t from, id; } s_relay_seen[MESHY_RELAY_SEEN];
static int s_relay_seen_n = 0, s_relay_seen_w = 0;
static meshy_relay_slot_t s_relay[MESHY_RELAY_PENDING];
static portMUX_TYPE s_relay_mux = portMUX_INITIALIZER_UNLOCKED;   // RX task files, TX task sends
static uint32_t s_relay_sent = 0, s_relay_yielded = 0, s_relay_dropped = 0;
static volatile bool s_log_undecoded = false;

extern "C" void meshy_set_log_undecoded(bool on) { s_log_undecoded = on; }
extern "C" bool meshy_get_log_undecoded(void) { return s_log_undecoded; }
extern "C" void meshy_relay_stats(uint32_t *sent, uint32_t *yielded, uint32_t *dropped) {
    if (sent) *sent = s_relay_sent;
    if (yielded) *yielded = s_relay_yielded;
    if (dropped) *dropped = s_relay_dropped;
}

static inline uint32_t meshy_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Every received packet passes here, decoded or not. Header: to, from, id
// (4 bytes each, little-endian), flags (hop limit in bits 0-2), channel hash,
// next_hop, relay_node.
static void meshy_relay_consider(const uint8_t *raw, size_t len, float snr) {
    if (len < 16 || len > 255) return;
    uint32_t to = meshy_le32(raw), from = meshy_le32(raw + 4), id = meshy_le32(raw + 8);
    uint8_t flags = raw[12], hop_limit = flags & 0x07;

    for (int i = 0; i < s_relay_seen_n; i++) {
        if (s_relay_seen[i].from != from || s_relay_seen[i].id != id) continue;
        // Heard before: somebody relayed it. A client that was about to gives up its turn.
        if (g_settings.meshy_role == 0) {
            bool yielded = false;
            taskENTER_CRITICAL(&s_relay_mux);
            for (int k = 0; k < MESHY_RELAY_PENDING; k++)
                if (s_relay[k].used && s_relay[k].from == from && s_relay[k].id == id) { s_relay[k].used = false; yielded = true; }
            taskEXIT_CRITICAL(&s_relay_mux);
            if (yielded) { s_relay_yielded++; MESHY_LOGI("[RELAY] !%08lx id:%08lx heard again - not relayed", (unsigned long)from, (unsigned long)id); }
        }
        return;
    }
    s_relay_seen[s_relay_seen_w].from = from; s_relay_seen[s_relay_seen_w].id = id;
    s_relay_seen_w = (s_relay_seen_w + 1) % MESHY_RELAY_SEEN;
    if (s_relay_seen_n < MESHY_RELAY_SEEN) s_relay_seen_n++;

    if (!g_settings.meshy_rebroadcast || g_settings.meshy_role == 1) return;       // off, or ClientMute
    if (from == s_session.node_num || to == s_session.node_num || hop_limit == 0) return;

    uint32_t wait_ms;
    if (g_settings.meshy_role == 2) wait_ms = 3000 + (uint32_t)(rand() % 1000);       // RouterLate
    else {
        float w = (snr + 20.0f) / 30.0f;                                              // -20 dB: at once ... +10 dB: 2 s
        if (w < 0) w = 0;
        if (w > 1) w = 1;
        wait_ms = (uint32_t)(w * 2000.0f) + (uint32_t)(rand() % 500);
    }
    bool filed = false;
    taskENTER_CRITICAL(&s_relay_mux);
    for (int k = 0; k < MESHY_RELAY_PENDING && !filed; k++) {
        if (s_relay[k].used) continue;
        memcpy(s_relay[k].frame, raw, len);
        s_relay[k].frame[12] = (uint8_t)((flags & ~0x07) | (hop_limit - 1));
        s_relay[k].frame[15] = (uint8_t)(s_session.node_num & 0xFF);
        s_relay[k].len = (uint8_t)len; s_relay[k].from = from; s_relay[k].id = id;
        s_relay[k].due_ms = esp_log_timestamp() + wait_ms;
        s_relay[k].used = true; filed = true;
    }
    taskEXIT_CRITICAL(&s_relay_mux);
    if (!filed) s_relay_dropped++;                                                   // four are waiting already
}

static void meshy_log_undecoded(const uint8_t *raw, size_t len, float rssi, float snr) {
    if (len < 16) { MESHY_LOGI("[RX?] %d bytes, shorter than a header", (int)len); }
    else MESHY_LOGI("[RX?] to:!%08lx from:!%08lx id:%08lx hop:%d/%d ch:0x%02x len:%d rssi:%.0f snr:%.1f",
                    (unsigned long)meshy_le32(raw), (unsigned long)meshy_le32(raw + 4), (unsigned long)meshy_le32(raw + 8),
                    raw[12] & 0x07, (raw[12] >> 5) & 0x07, raw[13], (int)len, rssi, snr);
    char hex[2 * 32 + 1];
    for (size_t off = 0; off < len; off += 32) {
        size_t n = len - off < 32 ? len - off : 32;
        for (size_t i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", raw[off + i]);
        MESHY_LOGI("  +%03d %s", (int)off, hex);
    }
}

// ─── Direct messages: what became of the ones we sent ───────────────────────

static const char *meshy_routing_error_name(uint32_t e) {
    switch (e) {                       // meshtastic.Routing.Error
        case 0:  return "none";
        case 1:  return "no route";
        case 2:  return "got a NAK";
        case 3:  return "timeout";
        case 4:  return "no interface";
        case 5:  return "gave up after retransmitting";
        case 6:  return "no channel - the other node could not decrypt it";
        case 7:  return "too large";
        case 8:  return "no response";
        case 9:  return "duty cycle limit";
        case 32: return "bad request";
        case 33: return "not authorized";
        case 34: return "PKI failed";
        case 35: return "the other node does not have this node's public key yet (it comes with our NodeInfo)";
        case 38: return "rate limit exceeded";
        case 39: return "PKI send failed: public key";
        default: return "?";
    }
}

// A Routing packet addressed to us that names one of our direct messages.
static void meshy_dm_note_routing(const MeshRxResult *r) {
    if (r->data.portnum != PORT_ROUTING || r->packet.to != s_session.node_num) return;
    if (r->data.request_id == 0) return;

    uint32_t to = 0, sent_ms = 0;
    bool found = false;
    taskENTER_CRITICAL(&s_dm_mux);
    for (int i = 0; i < MESHY_DM_SENT; i++) {
        if (s_dm_sent[i].used && s_dm_sent[i].id == r->data.request_id) {
            to = s_dm_sent[i].to; sent_ms = s_dm_sent[i].sent_ms;
            // Keep the entry when the answer is from a relay: the addressee's may still come.
            if (r->packet.from == to) s_dm_sent[i].used = false;
            found = true;
            break;
        }
    }
    taskEXIT_CRITICAL(&s_dm_mux);
    if (!found) return;

    MeshRouting routing;
    uint32_t reason = meshDecodeRouting(r->data.payload, r->data.payload_len, &routing)
                      ? (uint32_t)routing.error : 0;

    uint32_t took = esp_log_timestamp() - sent_ms;
    if (reason == 0 && r->packet.from == to) {
        MESHY_LOGI("[DM] id:%08lx delivered to !%08lx (acknowledged after %lu ms)",
                   (unsigned long)r->data.request_id, (unsigned long)to, (unsigned long)took);
    } else if (reason == 0) {
        MESHY_LOGI("[DM] id:%08lx acknowledged by !%08lx, which is not the addressee !%08lx",
                   (unsigned long)r->data.request_id, (unsigned long)r->packet.from, (unsigned long)to);
    } else {
        MESHY_LOGI("[DM] id:%08lx to !%08lx NOT delivered - !%08lx answered error %lu: %s",
                   (unsigned long)r->data.request_id, (unsigned long)to, (unsigned long)r->packet.from,
                   (unsigned long)reason, meshy_routing_error_name(reason));
    }
}

// Direct-message encryption, checked once the radio's own task runs:
// known answers through this build's own X25519, SHA-256 and AES-CCM
// (mbedTLS, with the P4's hardware AES and SHA), once per boot, and whether
// the stored public key is the one that belongs to the private key - other
// nodes encrypt to what our NodeInfo tells them. Returns 0, or the step that
// failed.
//
// The answers come from another implementation: the RFC 7748 section 6.1
// example, and one whole direct-message frame of harness/meshy/pkc_vectors.h
// (gen_pkc_vectors.py: Python 'cryptography'), the shortest with ok_to_mqtt.
static int meshy_pkc_selftest(void) {
    static const uint8_t alice_priv[32] = {
        0x77, 0x07, 0x6d, 0x0a, 0x73, 0x18, 0xa5, 0x7d, 0x3c, 0x16, 0xc1, 0x72, 0x51, 0xb2, 0x66, 0x45,
        0xdf, 0x4c, 0x2f, 0x87, 0xeb, 0xc0, 0x99, 0x2a, 0xb1, 0x77, 0xfb, 0xa5, 0x1d, 0xb9, 0x2c, 0x2a };
    static const uint8_t alice_pub[32] = {
        0x85, 0x20, 0xf0, 0x09, 0x89, 0x30, 0xa7, 0x54, 0x74, 0x8b, 0x7d, 0xdc, 0xb4, 0x3e, 0xf7, 0x5a,
        0x0d, 0xbf, 0x3a, 0x0d, 0x26, 0x38, 0x1a, 0xf4, 0xeb, 0xa4, 0xa9, 0x8e, 0xaa, 0x9b, 0x4e, 0x6a };
    static const uint8_t priv_a[32] = { 0xf9, 0x74, 0x2e, 0xaa, 0xb0, 0x4f, 0x5b, 0xc4, 0xb4, 0xa0, 0x2f, 0x98, 0x85, 0x85, 0xe4, 0xd8, 0x61, 0x8c, 0x42, 0xe0, 0x8a, 0xb3, 0xb8, 0x20, 0x72, 0x0d, 0x32, 0xb4, 0xec, 0x1a, 0x02, 0xf7 };
    static const uint8_t pub_a[32]  = { 0x87, 0x0e, 0xcb, 0x2e, 0xd6, 0x79, 0x81, 0x11, 0xc0, 0x5c, 0xed, 0x44, 0xd6, 0x47, 0x18, 0x52, 0x57, 0x22, 0x0e, 0xb5, 0xb8, 0x5b, 0x5d, 0xf0, 0x70, 0x91, 0x60, 0x1c, 0x5f, 0xcc, 0x08, 0x32 };
    static const uint8_t priv_b[32] = { 0x05, 0x0f, 0xfa, 0x9e, 0x0b, 0x71, 0xc4, 0x3f, 0xd8, 0x55, 0x56, 0x76, 0xe6, 0x13, 0x5f, 0x49, 0x7c, 0x6b, 0x8a, 0x1b, 0x19, 0x63, 0xd8, 0xdd, 0xd2, 0x4c, 0xf4, 0x6d, 0xea, 0x72, 0x44, 0x49 };
    static const uint8_t pub_b[32]  = { 0x39, 0x0d, 0x6c, 0x0a, 0x97, 0xa7, 0xd7, 0x21, 0x2a, 0x48, 0xc3, 0xa2, 0x4c, 0x69, 0x42, 0x5a, 0xef, 0x62, 0xe4, 0xd5, 0x35, 0x6e, 0xac, 0x10, 0x1f, 0x33, 0x65, 0x80, 0xf8, 0x3b, 0x43, 0x59 };
    static const uint8_t extra[4]   = { 0x59, 0x79, 0x2b, 0xc0 };
    static const uint8_t text[]     = { 0x74, 0x65, 0x73, 0x74 };
    static const uint8_t want[]     = { 0x75, 0xf8, 0xbc, 0xcb, 0x3d, 0x61, 0x40, 0x32, 0x4c, 0xa3, 0xc8, 0xc7, 0x29, 0x00, 0x00, 0x00, 0x6a, 0x87, 0xb7, 0xb5, 0x15, 0xe3, 0x19, 0xe3, 0x81, 0xcd, 0x12, 0xf8, 0x13, 0x6b, 0x2f, 0xad, 0xf0, 0x2d, 0x59, 0x79, 0x2b, 0xc0 };
    static const uint8_t base[32]   = { 9 };
    uint8_t out[MESH_MAX_PAYLOAD];

    if (!meshX25519DH(alice_priv, base, out) || memcmp(out, alice_pub, 32) != 0) return 1;
    size_t n = meshBuildDmFrame(out, 0xcbbcf875u, 0x3240613du, 0xc7c8a34cu, 1, priv_a, pub_b, meshReadU32LE(extra),
                                PORT_TEXT_MESSAGE, text, sizeof text, true);
    if (n != sizeof want || memcmp(out, want, n) != 0) return 2;
    uint8_t plain[MESH_MAX_PAYLOAD];
    MeshData data;
    size_t m = meshPkiDecrypt(priv_b, pub_a, 0x3240613du, 0xc7c8a34cu, want + MESH_HEADER_LEN, sizeof want - MESH_HEADER_LEN, plain);
    if (m == 0 || !meshDecodeData(plain, m, &data) || data.payload_len != sizeof text ||
        memcmp(data.payload, text, sizeof text) != 0) return 3;
    out[MESH_HEADER_LEN] ^= 1;
    if (meshPkiDecrypt(priv_b, pub_a, 0x3240613du, 0xc7c8a34cu, out + MESH_HEADER_LEN, n - MESH_HEADER_LEN, plain) != 0) return 4;
    return 0;
}

extern "C" int meshy_pkc_status(bool *key_ok, uint8_t public_key[32]) {
    if (key_ok) *key_ok = s_pkc_key_ok;
    const uint8_t *pub = meshy_pki_public_key();
    if (public_key) { if (pub) memcpy(public_key, pub, 32); else memset(public_key, 0, 32); }
    return s_pkc_selftest;
}

static void meshy_pkc_check(void) {
    if (s_pkc_selftest != 0) {
        uint32_t t0 = esp_log_timestamp();
        s_pkc_selftest = meshy_pkc_selftest();
        if (s_pkc_selftest == 0) MESHY_LOGI("PKC self-test passed (%lu ms)", (unsigned long)(esp_log_timestamp() - t0));
        else ESP_LOGE(TAG, "PKC self-test FAILED at step %d - direct messages will not work", s_pkc_selftest);
    }
    const uint8_t *priv = meshy_pki_private_key();
    const uint8_t *pub  = meshy_pki_public_key();
    static const uint8_t base[32] = { 9 };
    uint8_t derived[32];
    s_pkc_key_ok = false;
    if (priv && pub) {
        s_pkc_key_ok = meshX25519DH(priv, base, derived) && memcmp(derived, pub, 32) == 0;
        memset(derived, 0, sizeof derived);
        if (s_pkc_key_ok) MESHY_LOGI("PKC key pair consistent");
        else ESP_LOGE(TAG, "PKC: the stored public key does not belong to the private key - "
                           "other nodes cannot reach this one with direct messages (reset the PKI key pair in Settings)");
    }
}

// The key pair the session decrypts and signs with, kept equal to the one in
// NVS (Settings can make a new one while the radio runs). Session lock held.
static void meshy_pki_sync(void) {
    const uint8_t *priv = meshy_pki_private_key(), *pub = meshy_pki_public_key();
    if (!priv || !pub) {
        if (s_session.pki.initialized) s_session.pki.wipe();
    } else if (!s_session.pki.initialized || memcmp(s_session.pki.public_key, pub, 32) != 0 ||
               memcmp(s_session.pki.private_key, priv, 32) != 0) {
        s_session.pki.load(pub, priv);
    }
}

// An acknowledgement the session built for a message addressed to us, waiting
// for the TX task. One slot, like the session's own: a newer one replaces it.
// MeshCore's answer to a text message (an ACK, or a PATH return carrying
// one) uses the same slot: it is due 200 ms after the message arrived, and
// is sent then without the random wait (specification author, Q2).
static struct { bool used; bool no_backoff; uint8_t len; uint32_t for_id, due_ms; uint8_t frame[MESH_MAX_PAYLOAD]; } s_ack;

// What this device does with a frame in MeshCore mode (RX task only). The
// log lines take the Meshtastic side's forms, so the web app and the log
// tools read them: a node is shown by the first four bytes of its key, a
// packet by the first four of its hash, hops as hop:0/<hops taken>.
// A text message's answer, from the RX task to the TX task (Session lock not
// needed: the event is the RX task's own).
static void meshcore_queue_reply(const mcnode::RxEvent &ev, uint32_t id, uint32_t arrived_ms) {
    if (ev.reply_len == 0) {
        if (ev.no_reply_why)
            MESHY_LOGI("[DM] id:%08lx from !%08lx not acknowledged: %s", (unsigned long)id, (unsigned long)ev.from,
                       ev.no_reply_why);
        return;
    }
    taskENTER_CRITICAL(&s_relay_mux);
    memcpy(s_ack.frame, ev.reply, ev.reply_len);
    s_ack.len = (uint8_t)ev.reply_len;
    s_ack.for_id = id;
    s_ack.due_ms = arrived_ms + mcnode::kAckDelayMs;
    s_ack.no_backoff = true;
    s_ack.used = true;
    taskEXIT_CRITICAL(&s_relay_mux);
    MESHY_LOGI("[ACK] for id:%08lx from !%08lx: %s queued (%u bytes)", (unsigned long)id, (unsigned long)ev.from,
               ev.reply_how, (unsigned)ev.reply_len);
}

// A group text or a text message to us: into the history, the SD log and
// the console log (RX task only).
static void meshcore_deliver_text(const mcnode::RxEvent &ev, uint32_t id, float rssi, float snr) {
    static char name_safe[4 * (mcnode::kNameMax + 1)], text_safe[4 * (mcnode::kTextMax + 1)];
    s_stats.rx_decoded++;
    const bool dm = ev.kind == mcnode::Kind::DirectText;
    // A group text names its sender only inside the text: shown by the
    // contact of that name, else by a number made from the name.
    uint32_t from = ev.from;
    if (!dm) {
        int c = ev.name[0] ? mcnode::find_contact(*s_mc, ev.name) : -1;
        from = c >= 0 ? mcnode::node_num_of(s_mc->contacts[c].pubkey) : (meshDjb2Hash(ev.name) | 1u);
    }
    static meshy_msg_t msg;
    memset(&msg, 0, sizeof msg);
    msg.from = from;
    msg.to = dm ? s_mc_node_num : MESH_ADDR_BROADCAST;
    msg.id = id;
    msg.channel_idx = dm ? -1 : 0;
    msg.rssi = rssi; msg.snr = snr;
    msg.hop_limit = 0; msg.hop_start = ev.hops;
    msg.portnum = PORT_TEXT_MESSAGE;
    snprintf(msg.text, sizeof msg.text, "%s", ev.text);
    msg.text_len = strlen(msg.text);
    snprintf(msg.long_name, sizeof msg.long_name, "%s", ev.name);
    msg.rx_time_ms = esp_log_timestamp();
    msg.rx_count = 1;
    msg.is_pki = dm;
    meshy_sd_log_msg(&msg);
    s_msg_history[s_msg_write_idx] = msg;
    s_msg_write_idx = (s_msg_write_idx + 1) % MESHY_MSG_HISTORY;
    if (s_msg_count < MESHY_MSG_HISTORY) s_msg_count++;
    s_msg_seq.fetch_add(1, std::memory_order_release);
    meshy_console_safe(name_safe, sizeof name_safe, ev.name[0] ? ev.name : "?", sizeof ev.name);
    MESHY_LOGI("[TEXT] !%08lx (%s) id:%08lx RSSI:%.0f SNR:%.1f hop:0/%u ch:%s",
               (unsigned long)from, name_safe, (unsigned long)id, rssi, snr, ev.hops, dm ? "PKI" : "0");
    MESHY_LOGI("  \"%s\"", meshy_console_safe(text_safe, sizeof text_safe, ev.text, ev.text_len));
}

// What this device does with a frame in MeshCore mode (RX task only). The
// log lines take the Meshtastic side's forms, so the web app and the log
// tools read them: a node is shown by the first four bytes of its key, a
// packet by the first four of its hash, hops as hop:0/<hops taken>.
static void meshcore_on_frame(const uint8_t *raw, size_t len, float rssi, float snr) {
    static mcnode::RxEvent ev;            // ~0.6 kB (it carries the reply frame): RX task only
    const uint32_t arrived_ms = esp_log_timestamp();
    xSemaphoreTake(s_session_mutex, portMAX_DELAY);
    mcnode::handle_frame(*s_mc, raw, len, arrived_ms, ev);
    xSemaphoreGive(s_session_mutex);
    const uint32_t id = meshy_mc_frame_id(raw, len);
    static char name_safe[4 * (mcnode::kNameMax + 1)];

    switch (ev.kind) {
    case mcnode::Kind::Duplicate:
        s_stats.rx_duplicates++;
        if (meshy_mc_was_sent(id))
            MESHY_LOGI("[ECHO] our id:%08lx relayed back by a repeater (%u hops, RSSI:%.0f SNR:%.1f)",
                       (unsigned long)id, ev.hops, rssi, snr);
        return;
    case mcnode::Kind::Advert: {
        s_stats.rx_decoded++;
        char shortn[5];
        snprintf(shortn, sizeof shortn, "%04lx", (unsigned long)(ev.from >> 16));
        xSemaphoreTake(s_node_mutex, portMAX_DELAY);
        meshy_node_t *node = find_or_create_node(ev.from);
        node->last_rssi = rssi; node->last_snr = snr; node->last_seen_ms = esp_log_timestamp();
        snprintf(node->long_name, sizeof node->long_name, "%s", ev.name);
        memcpy(node->short_name, shortn, sizeof node->short_name);
        if (ev.has_pos) { node->has_position = true; node->lat = ev.lat; node->lon = ev.lon; }
        memcpy(node->public_key, s_mc->contacts[ev.contact].pubkey, 32);   // the Ed25519 key
        node->public_key_len = 32;
        s_stats.known_nodes = s_node_count;
        xSemaphoreGive(s_node_mutex);
        static const char *const types[] = { "none", "chat", "repeater", "room server", "sensor" };
        meshy_console_safe(name_safe, sizeof name_safe, ev.name, sizeof ev.name);
        MESHY_LOGI("[NODE] !%08lx (%s) id:%08lx RSSI:%.0f SNR:%.1f hop:0/%u ch:0",
                   (unsigned long)ev.from, shortn, (unsigned long)id, rssi, snr, ev.hops);
        MESHY_LOGI("Node !%08lx: %s (%s) [MeshCore %s]", (unsigned long)ev.from, name_safe, shortn,
                   ev.adv_type < 5 ? types[ev.adv_type] : "?");
        if (ev.has_pos) {
            MESHY_LOGI("[POS] !%08lx (%s) id:%08lx RSSI:%.0f SNR:%.1f hop:0/%u ch:0",
                       (unsigned long)ev.from, shortn, (unsigned long)id, rssi, snr, ev.hops);
            MESHY_LOGI("  pos:%.6f,%.6f alt:0", ev.lat, ev.lon);
        }
        // A message held because its sender had no ADVERT yet can be opened now.
        for (;;) {
            xSemaphoreTake(s_session_mutex, portMAX_DELAY);
            const bool got = mcnode::next_held(*s_mc, esp_log_timestamp(), ev);
            xSemaphoreGive(s_session_mutex);
            if (!got) break;
            MESHY_LOGI("[DM] a held message from !%08lx opens now that its ADVERT has come", (unsigned long)ev.from);
            meshcore_deliver_text(ev, id, rssi, snr);
            meshcore_queue_reply(ev, id, esp_log_timestamp());
        }
        return;
    }
    case mcnode::Kind::ChannelText:
        meshcore_deliver_text(ev, id, rssi, snr);
        return;
    case mcnode::Kind::DirectText:
        meshcore_deliver_text(ev, id, rssi, snr);
        meshcore_queue_reply(ev, id, arrived_ms);
        return;
    case mcnode::Kind::Held:
        MESHY_LOGI("[DM] id:%08lx for this node from a sender with no ADVERT yet: held %lu s for it",
                   (unsigned long)id, (unsigned long)(mcnode::kHoldMs / 1000));
        return;
    case mcnode::Kind::Ack:
        if (ev.ack_matched) {
            s_stats.rx_decoded++;
            MESHY_LOGI("[DM] delivered to !%08lx (%s): the ACK of attempt %u arrived", (unsigned long)ev.from,
                       meshy_console_safe(name_safe, sizeof name_safe, ev.name, sizeof ev.name), ev.attempt);
        }
        return;
    case mcnode::Kind::Route:
        MESHY_LOGI("MeshCore route to !%08lx (%s): %u hops", (unsigned long)ev.from,
                   meshy_console_safe(name_safe, sizeof name_safe, ev.name, sizeof ev.name), ev.hops);
        return;
    case mcnode::Kind::AdvertRefused:
        MESHY_LOGI("ADVERT from !%08lx refused: %s", (unsigned long)ev.from,
                   ev.status == meshy::meshcore::Status::SignatureInvalid ? "its signature does not verify"
                                                                          : "not newer than the last one from that key");
        return;
    default:
        // Includes group text under another key with the same channel byte:
        // routine, so not logged as an error (specification author, Q11).
        if (s_log_undecoded) {
            MESHY_LOGI("MeshCore frame %s: route %u type %u, %u hops, %u bytes (%s)", mcnode::kind_name(ev.kind),
                       ev.route_type, ev.payload_type, ev.hops, (unsigned)len, meshy::meshcore::to_string(ev.status));
            meshy_log_undecoded(raw, len, rssi, snr);
        }
        return;
    }
}

static void meshy_rx_task(void *arg) {
    ESP_LOGI(TAG, "RX task started");
    meshy_pkc_check();

    while (s_running) {
        // Poll DIO1 through XL9535 GPIO expander (I2C — no mutex needed)
        if (s_xl9535->pin_read(XL9535_SX1262_DIO1) == 1) {
            // ── SPI critical section: read IRQ, read data, read metrics ──
            xSemaphoreTake(s_spi_mutex, portMAX_DELAY);

            Cpp_Bus_Driver::Sx126x::Irq_Status irq;
            if (!s_sx1262->parse_irq_status(s_sx1262->get_irq_flag(), irq)) {
                s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);
                xSemaphoreGive(s_spi_mutex);
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }

            if (irq.all_flag.crc_error) {
                // The SX126x raises RX_DONE with CRC_ERROR. Up to coh8 only
                // CRC_ERROR was cleared: DIO1 stayed high, and the next poll
                // read the damaged frame as a good one (and could relay it).
                s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::CRC_ERROR);
                s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);
                s_stats.rx_crc_errors++;
                xSemaphoreGive(s_spi_mutex);
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }

            if (irq.all_flag.tx_rx_timeout) {
                s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::TIMEOUT);
                // Re-enter RX
                s_sx1262->start_lora_transmit(Cpp_Bus_Driver::Sx126x::Chip_Mode::RX, 0xFFFFFF,
                                   Cpp_Bus_Driver::Sx126x::Fallback_Mode::STDBY_XOSC, MESH_PREAMBLE_LENGTH);
                s_sx1262->set_irq_pin_mode(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);
                s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);
                xSemaphoreGive(s_spi_mutex);
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }

            if (irq.lora_reg_flag.header_error) {
                s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::HEADER_ERROR);
                xSemaphoreGive(s_spi_mutex);
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }

            // Only a completed reception is read. DIO1 can also read high
            // for no reason of the radio's: pin_read() turns an I2C error
            // into "high" (it returns -1 as a bool).
            if (!irq.all_flag.rx_done) {
                xSemaphoreGive(s_spi_mutex);
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }

            // Read received data
            static uint8_t raw[256];
            uint8_t len = s_sx1262->receive_data(raw);

            // Clear RX_DONE IRQ — must happen after read, or DIO1 stays asserted
            // and we re-read the same buffer every poll cycle
            s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);

            // Get RSSI/SNR
            float rssi = 0, snr = 0;
            Cpp_Bus_Driver::Sx126x::Packet_Metrics pm;
            if (s_sx1262->get_lora_packet_metrics(pm)) {
                rssi = pm.lora.rssi_instantaneous;
                snr  = pm.lora.snr;
            }

            // ── End SPI critical section ──
            xSemaphoreGive(s_spi_mutex);

            if (len == 0) {
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }

            s_stats.rx_packets++;
            if (s_mc_mode) {
                meshcore_on_frame(raw, len, rssi, snr);
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }
            meshy_relay_consider(raw, len, snr);

            // Process through Meshtastic protocol: parse, dedup, PKI then the
            // channels, key learning, and the acknowledgement for a message to us
            static MeshRxResult result;   // RX task only
            memset(&result, 0, sizeof(result));

            xSemaphoreTake(s_session_mutex, portMAX_DELAY);
            meshy_pki_sync();
            s_session.processRx(raw, len, rssi, snr, &result);
            if (s_session.pendingAckLen() > 0) {          // read before the next processRx
                taskENTER_CRITICAL(&s_relay_mux);
                memcpy(s_ack.frame, s_session.pendingAckBytes(), s_session.pendingAckLen());
                s_ack.len = (uint8_t)s_session.pendingAckLen();
                s_ack.for_id = result.packet.id;
                s_ack.due_ms = esp_log_timestamp();
                s_ack.no_backoff = false;
                s_ack.used = true;
                taskEXIT_CRITICAL(&s_relay_mux);
                s_session.clearPendingAck();
            }
            xSemaphoreGive(s_session_mutex);
            const bool decoded = result.decrypted;

            if (!decoded && s_log_undecoded) meshy_log_undecoded(raw, len, rssi, snr);

            if (decoded && result.is_duplicate) {
                s_stats.rx_duplicates++;
                // Heard before (a neighbour's relay, a retransmission) or our
                // own packet coming back: counted, not delivered again. Up to
                // coh8 each copy was logged to SD and queued for the UI again.
                if (result.is_own_echo) {
                    MESHY_LOGI("[ECHO] our id:%08lx relayed back by a neighbour (relay byte %02x, RSSI:%.0f)",
                               (unsigned long)result.packet.id, raw[15], rssi);
                } else if (s_msg_history) {
                    for (int i = 0; i < s_msg_count; i++) {
                        if (s_msg_history[i].id == result.packet.id && s_msg_history[i].from == result.packet.from) {
                            s_msg_history[i].rx_count++;
                            s_msg_seq.fetch_add(1, std::memory_order_release);
                            break;
                        }
                    }
                }
            } else if (decoded) {
                s_stats.rx_decoded++;

                // Update node table
                update_node_from_packet(&result);
                meshy_dm_note_routing(&result);

                // Build message for UI
                static meshy_msg_t msg;
                build_msg(&result, &msg);

                // Log to SD card
                meshy_sd_log_msg(&msg);


                // Store in ring buffer (a repeat never gets here: is_duplicate above)
                s_msg_history[s_msg_write_idx] = msg;
                s_msg_write_idx = (s_msg_write_idx + 1) % MESHY_MSG_HISTORY;
                if (s_msg_count < MESHY_MSG_HISTORY) s_msg_count++;
                s_msg_seq.fetch_add(1, std::memory_order_release);

                // Log decoded messages
                const char *port_name = "?";
                switch (result.data.portnum) {
                    case PORT_TEXT_MESSAGE: port_name = "TEXT"; break;
                    case PORT_POSITION:    port_name = "POS";  break;
                    case PORT_NODEINFO:    port_name = "NODE"; break;
                    case PORT_TELEMETRY:   port_name = "TELEM"; break;
                    case PORT_ROUTING:     port_name = "ROUTE"; break;
                    default: break;
                }

                // Look up sender name: copied, made safe for the console, under
                // the lock (the table entry can be replaced once it is released)
                char sender[4 * sizeof(s_nodes[0].short_name) + 1] = "?";
                xSemaphoreTake(s_node_mutex, portMAX_DELAY);
                for (int i = 0; i < s_node_count; i++) {
                    if (s_nodes[i].node_num == result.packet.from && s_nodes[i].short_name[0]) {
                        meshy_console_safe(sender, sizeof(sender), s_nodes[i].short_name, sizeof(s_nodes[i].short_name));
                        break;
                    }
                }
                xSemaphoreGive(s_node_mutex);

                if (result.is_pki) {
                    MESHY_LOGI("[%s] !%08lx (%s) id:%08lx RSSI:%.0f SNR:%.1f hop:%d/%d ch:PKI",
                             port_name, (unsigned long)result.packet.from, sender,
                             (unsigned long)result.packet.id,
                             rssi, snr, result.packet.hop_limit, result.packet.hop_start);
                } else {
                    MESHY_LOGI("[%s] !%08lx (%s) id:%08lx RSSI:%.0f SNR:%.1f hop:%d/%d ch:%d",
                             port_name, (unsigned long)result.packet.from, sender,
                             (unsigned long)result.packet.id,
                             rssi, snr, result.packet.hop_limit, result.packet.hop_start,
                             result.channel_idx);
                }

                if (result.data.portnum == PORT_TEXT_MESSAGE) {
                    static EXT_RAM_BSS_ATTR char text_safe[4 * MESHY_MAX_TEXT + 1];   // RX task only; PSRAM
                    MESHY_LOGI("  \"%s\"", meshy_console_safe(text_safe, sizeof(text_safe), msg.text, msg.text_len));
                } else if (result.data.portnum == PORT_POSITION && msg.has_position) {
                    MESHY_LOGI("  pos:%.6f,%.6f alt:%d", msg.lat, msg.lon, (int)msg.altitude);
                } else if (result.data.portnum == PORT_TELEMETRY && msg.has_telemetry) {
                    MESHY_LOGI("  bat:%lu%% %.2fV chUtil:%.1f%% airTx:%.1f%%",
                             (unsigned long)msg.battery_level, msg.voltage,
                             msg.channel_util, msg.air_util_tx);
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(50));  // 50ms poll — SF11/BW250 min airtime is ~230ms
    }

    ESP_LOGI(TAG, "RX task exiting");
    s_rx_task_hdl = nullptr;
    vTaskDeleteWithCaps(NULL);
}

// ─── TX Task ────────────────────────────────────────────────────────────────

// NODEINFO state
static bool     s_nodeinfo_sent = false;
static uint32_t s_nodeinfo_next_ms = 0;

/**
 * Transmit a raw frame over SX1262.
 * Handles the full send_data → set_tx → poll → return-to-RX sequence.
 * Returns true on success (TX_DONE received within 5s).
 */
// ─── Channel activity detection (MeshCore mode) ─────────────────────────────
//
// Before a MeshCore frame goes out, the radio looks for a LoRa preamble on
// the channel (SX126x CAD, datasheet 13.1.8): busy, it goes back to
// receiving (the frame on the air is wanted) and tries again 120 to 360 ms
// later; clear, the frame is sent at once (specification author, Q15).
// Parameters by spreading factor: Semtech AN1200.48 "SX126x CAD Performance
// Evaluation" (Rev 2.1, November 2019), Table 1 "CAD/PER Best Settings",
// section 4.1.1.1, for 125 kHz: cadDetMin 10; cadDetPeak 22, 22, 23, 24, 25,
// 28 and cadSymbolNum 2, 2, 4, 4, 4, 4 for SF7 to SF12. The note measures
// 125 and 500 kHz only; at 62.5 kHz (us-ca) these are an extrapolation.
// Measured with `meshy cad` on the board: about 1 % false detections at
// SF7 / 62.5 kHz on a quiet frequency, 2-3 % on the live network.
static void radio_cad_params(uint8_t sf, Cpp_Bus_Driver::Sx126x::Cad_Symbol_Num *num, uint8_t *peak) {
    using N = Cpp_Bus_Driver::Sx126x::Cad_Symbol_Num;
    *num = sf <= 8 ? N::ON_2_SYMB : N::ON_4_SYMB;
    *peak = sf <= 8 ? 22 : sf == 9 ? 23 : sf == 10 ? 24 : sf == 11 ? 25 : 28;
}

// One detection, with s_spi_mutex held. Returns 1 for activity, 0 for a
// clear channel, -1 if the radio did not report (no CadDone within 100 ms).
// Leaves the radio in standby: the caller transmits, or calls radio_rx().
static int radio_cad_once(void) {
    using S = Cpp_Bus_Driver::Sx126x;
    Cpp_Bus_Driver::Sx126x::Cad_Symbol_Num num;
    uint8_t peak;
    radio_cad_params(mcnode::preset(g_settings.meshcore_preset).sf, &num, &peak);
    s_sx1262->set_standby(S::Stdby_Config::STDBY_RC);
    s_sx1262->set_cad_params(num, peak, 10, S::Cad_Exit_Mode::ONLY, 0);
    // CadDone and CadDetected must be enabled as IRQs to be reported at all;
    // set_irq_pin_mode's fixed mask leaves them out.
    const uint16_t cad_irqs = (uint16_t)S::Irq_Mask_Flag::CAD_DONE | (uint16_t)S::Irq_Mask_Flag::CAD_DETECTED;
    s_sx1262->set_dio_irq_params(cad_irqs, (uint16_t)S::Irq_Mask_Flag::CAD_DONE, 0, 0);
    s_sx1262->clear_irq_flag(S::Irq_Mask_Flag::ALL);
    if (!s_sx1262->set_cad()) return -1;
    int result = -1;
    for (int i = 0; i < 100; i++) {                       // a few symbols: under 20 ms at the settings in use
        const uint16_t f = s_sx1262->get_irq_flag();
        if (f & (uint16_t)S::Irq_Mask_Flag::CAD_DONE) {
            result = (f & (uint16_t)S::Irq_Mask_Flag::CAD_DETECTED) ? 1 : 0;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    s_sx1262->clear_irq_flag(S::Irq_Mask_Flag::ALL);
    return result;
}

// Back to continuous receive, as configure_radio leaves it. s_spi_mutex held.
static void radio_rx(void) {
    s_sx1262->start_lora_transmit(Cpp_Bus_Driver::Sx126x::Chip_Mode::RX, 0xFFFFFF,
                                  Cpp_Bus_Driver::Sx126x::Fallback_Mode::STDBY_XOSC, MESH_PREAMBLE_LENGTH);
    s_sx1262->set_irq_pin_mode(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);
    s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);
}

// `meshy cad <seconds>` (MeshCore mode): detections back to back, about
// one every 20 ms, between which the radio receives as usual. Counts in
// *runs, *busy, *failed. Returns false if MeshCore mode is not running.
extern "C" bool meshy_mc_cad_probe(uint32_t seconds, uint32_t *runs, uint32_t *busy, uint32_t *failed) {
    *runs = *busy = *failed = 0;
    if (!s_running || !s_mc_mode || !s_sx1262) return false;
    const uint32_t end = esp_log_timestamp() + seconds * 1000u;
    while ((int32_t)(esp_log_timestamp() - end) < 0) {
        xSemaphoreTake(s_spi_mutex, portMAX_DELAY);
        const int r = radio_cad_once();
        radio_rx();
        xSemaphoreGive(s_spi_mutex);
        (*runs)++;
        if (r > 0) (*busy)++;
        else if (r < 0) (*failed)++;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return true;
}

static bool transmit_frame(const uint8_t *frame, size_t frame_len, bool no_backoff = false) {
    // A LoRa payload is 1..255 bytes. Up to coh8 a 256-byte frame (a
    // 233-byte text with ok_to_mqtt on) went to the radio as length 0.
    if (frame_len == 0 || frame_len > 255) {
        ESP_LOGE(TAG, "frame of %u bytes not sent: a LoRa frame holds 1 to 255 bytes", (unsigned)frame_len);
        return false;
    }

    // CSMA/CA random backoff (before taking mutex — don't block RX during backoff)
    // MeshCore: a random wait of 100 ms to 1 s before a frame this node
    // originates; not below 100 ms, where two nodes would clash (specification
    // author, Q15). Not before a reply that is due (Q2). Channel activity
    // detection after the wait, as the author describes, is not done yet.
    uint32_t delay = no_backoff ? 0u
                   : s_mc_mode ? 100u + esp_random() % 901u
                   : meshTxDelayMs(s_session.preset);
    if (delay > 0) {
        ESP_LOGI(TAG, "CSMA/CA backoff: %lu ms", (unsigned long)delay);
        vTaskDelay(pdMS_TO_TICKS(delay));
    }

    // ── SPI critical section: FIFO write → TX → poll → return to RX ──
    xSemaphoreTake(s_spi_mutex, portMAX_DELAY);

    // MeshCore: listen before talking (channel activity detection)
    if (s_mc_mode) {
        const uint32_t cad_start = esp_log_timestamp();
        uint32_t busy = 0;
        for (;;) {
            const int r = radio_cad_once();
            s_stats.tx_cad_checks++;
            if (r == 0) break;                            // clear: send now
            if (r < 0) {                                  // no answer: send anyway, as before CAD
                s_stats.tx_cad_failed++;
                ESP_LOGW(TAG, "CAD: no CadDone from the radio - sending without it");
                break;
            }
            busy++;
            s_stats.tx_cad_busy++;
            radio_rx();                                   // receive what is on the air
            xSemaphoreGive(s_spi_mutex);
            if ((int32_t)(esp_log_timestamp() - cad_start) > 15000) {
                MESHY_LOGI("frame of %u bytes not sent: the channel stayed busy for 15 s (%lu checks)",
                           (unsigned)frame_len, (unsigned long)busy);
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(120u * (1u + esp_random() % 3u)));
            xSemaphoreTake(s_spi_mutex, portMAX_DELAY);
        }
        if (busy) ESP_LOGI(TAG, "CAD: channel busy %lu time(s), then clear", (unsigned long)busy);
    }

    // Step 1: Write frame to SX1262 FIFO
    // send_data takes non-const uint8_t* (bus driver API), but does not modify
    if (!s_sx1262->send_data(const_cast<uint8_t *>(frame), (uint8_t)frame_len)) {
        ESP_LOGE(TAG, "send_data (buffer write) failed");
        xSemaphoreGive(s_spi_mutex);
        return false;
    }

    // Step 2: Switch RF antenna to TX path (SKY13453: HIGH = TX)
    s_xl9535->pin_write(XL9535_SKY13453_VCTL, Cpp_Bus_Driver::Xl95x5::Value::HIGH);

    // Step 3: Configure IRQ for TX_DONE on DIO1
    s_sx1262->set_irq_pin_mode(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::TX_DONE);
    s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::TX_DONE);

    // Step 4: Issue SetTx — radio starts transmitting from buffer NOW
    s_sx1262->set_tx(0);

    // Step 5: Wait for TX_DONE (poll DIO1), as long as the frame takes on
    // air at this preset, with margin. Up to coh8 a fixed 5 s: a 255-byte
    // frame on LongSlow takes ~14 s, and the radio was taken back to RX
    // in the middle of it.
    const uint32_t airtime_ms = s_mc_mode ? mcnode::airtime_ms(mcnode::preset(g_settings.meshcore_preset), frame_len)
                                          : meshPacketAirtimeMs(s_session.preset, frame_len);
    const uint32_t polls = (airtime_ms + airtime_ms / 2 + 1000) / 10;   // 1.5 x airtime + 1 s
    uint32_t timeout = 0;
    bool tx_ok = false;
    while (timeout < polls) {
        if (s_xl9535->pin_read(XL9535_SX1262_DIO1) == 1) {
            Cpp_Bus_Driver::Sx126x::Irq_Status irq;
            if (s_sx1262->parse_irq_status(s_sx1262->get_irq_flag(), irq)) {
                if (irq.all_flag.tx_done) {
                    tx_ok = true;
                    break;
                }
            }
        }
        timeout++;
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::TX_DONE);

    if (!tx_ok) {
        ESP_LOGE(TAG, "TX timeout after %lu ms (airtime %lu ms)", (unsigned long)(timeout * 10), (unsigned long)airtime_ms);
    }

    // Step 6: Return to RX
    s_xl9535->pin_write(XL9535_SKY13453_VCTL, Cpp_Bus_Driver::Xl95x5::Value::LOW);
    s_sx1262->start_lora_transmit(Cpp_Bus_Driver::Sx126x::Chip_Mode::RX, 0xFFFFFF,
                                   Cpp_Bus_Driver::Sx126x::Fallback_Mode::STDBY_XOSC, MESH_PREAMBLE_LENGTH);
    s_sx1262->set_irq_pin_mode(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);
    s_sx1262->clear_irq_flag(Cpp_Bus_Driver::Sx126x::Irq_Mask_Flag::RX_DONE);

    // ── End SPI critical section ──
    xSemaphoreGive(s_spi_mutex);

    return tx_ok;
}

/**
 * Build and transmit a NODEINFO broadcast.
 * Uses identity from NVS store (meshy_channels).
 */
// MeshCore's announcement: a signed ADVERT with this node's name. Receivers
// keep only one newer than the last they accepted from this key, so it is
// sent only with a clock that GPS, NTP or PPS has set.
// Zero-hop reaches the neighbours; a flood ADVERT, which crosses the mesh,
// goes out every 12 hours, the first 12 hours after start: the ADVERT at
// start-up is zero-hop, so a device that reboots often does not flood the
// mesh (specification author: Q9, local ADVERTs every 60 to 240 min, 90
// recommended, flood ones every 6 to 12 h; follow-up 4.2, zero-hop at
// start-up, flood on the schedule only).
static uint32_t s_mc_flood_advert_ms = 0;     // when the last flood ADVERT went out, or the start
#define MESHY_MC_FLOOD_ADVERT_MS (12u * 3600u * 1000u)
static bool transmit_advert(void) {
    if (!time_manager_is_trusted_fn()) {
        MESHY_LOGI("[TX:ADVERT] not sent: the clock is not set yet (GPS or NTP); MeshCore nodes would refuse it");
        return false;
    }
    const char *long_name = meshy_channels_long_name();
    static uint8_t frame[meshy::meshcore::kMaxFrameSize];
    const bool flood = (int32_t)(esp_log_timestamp() - s_mc_flood_advert_ms) >= (int32_t)MESHY_MC_FLOOD_ADVERT_MS;
    xSemaphoreTake(s_session_mutex, portMAX_DELAY);
    size_t frame_len = mcnode::build_advert(*s_mc, (uint32_t)time(nullptr), long_name, flood, frame);
    xSemaphoreGive(s_session_mutex);
    if (frame_len == 0) { ESP_LOGE(TAG, "Failed to build ADVERT"); return false; }
    if (!transmit_frame(frame, frame_len)) return false;
    s_stats.tx_packets++;
    meshy_mc_note_sent(meshy_mc_frame_id(frame, frame_len));
    if (flood) s_mc_flood_advert_ms = esp_log_timestamp();
    static char safe[4 * 40 + 1];
    MESHY_LOGI("[TX:ADVERT] \"%s\" (!%08lx, %s)", meshy_console_safe(safe, sizeof safe, long_name, 40),
               (unsigned long)s_mc_node_num, flood ? "by flood" : "zero-hop");
    return true;
}

static bool transmit_nodeinfo(void) {
    if (s_mc_mode) return transmit_advert();
    const char *long_name  = meshy_channels_long_name();
    const char *short_name = meshy_channels_short_name();
    bool ok_to_mqtt = g_settings.meshy_ok_to_mqtt;

    // Build "!XXXXXXXX" id string from our node_num
    char id_str[16];
    snprintf(id_str, sizeof(id_str), "!%08lx", (unsigned long)s_session.node_num);

    // Get PKI public key (NULL if not yet generated)
    const uint8_t *pub_key = meshy_pki_public_key();
    uint8_t pub_key_len = pub_key ? 32 : 0;

    static uint8_t frame[256];
    xSemaphoreTake(s_session_mutex, portMAX_DELAY);
    size_t frame_len = s_session.buildNodeInfoTx(
        0, MESH_ADDR_BROADCAST,
        id_str, long_name, short_name,
        255,  // PRIVATE_HW — not an official Meshtastic device
        false, ok_to_mqtt, frame,
        pub_key, pub_key_len,
        g_settings.meshy_hop_limit);
    xSemaphoreGive(s_session_mutex);

    if (frame_len == 0) {
        ESP_LOGE(TAG, "Failed to build NODEINFO frame");
        return false;
    }

    ESP_LOGI(TAG, "NODEINFO frame built: %zu bytes", frame_len);

    if (transmit_frame(frame, frame_len)) {
        s_stats.tx_packets++;
        MESHY_LOGI("[TX:NODE] \"%s\" (%s)", long_name, short_name);
        return true;
    }
    return false;
}

static uint32_t meshy_announce_period_ms(void) {
    uint32_t m = g_settings.meshy_nodeinfo_period_m;
    if (s_mc_mode) m = m < 90 ? 90 : m > 240 ? 240 : m;
    return m * 60u * 1000u;
}

static void meshy_tx_task(void *arg) {
    ESP_LOGI(TAG, "TX task started");
    s_nodeinfo_sent = false;
    s_nodeinfo_next_ms = esp_log_timestamp() + 60000u;   // first NODEINFO a minute after start
    s_mc_flood_advert_ms = esp_log_timestamp();   // the first flood ADVERT 12 h from now

    while (s_running) {
        // An acknowledgement owed to the sender of a message addressed to us
        {
            static uint8_t ack_frame[MESH_MAX_PAYLOAD];
            uint8_t ack_len = 0; uint32_t ack_for = 0;
            taskENTER_CRITICAL(&s_relay_mux);
            bool no_backoff = false;
            if (s_ack.used && (int32_t)(esp_log_timestamp() - s_ack.due_ms) >= 0) {
                ack_len = s_ack.len; ack_for = s_ack.for_id; no_backoff = s_ack.no_backoff;
                memcpy(ack_frame, s_ack.frame, ack_len);
                s_ack.used = false;
            }
            taskEXIT_CRITICAL(&s_relay_mux);
            if (ack_len && transmit_frame(ack_frame, ack_len, no_backoff)) {
                s_stats.tx_acks++; s_stats.tx_packets++;
                if (s_mc_mode) {
                    meshy_mc_note_sent(meshy_mc_frame_id(ack_frame, ack_len));
                    MESHY_LOGI("[ACK] sent for id:%08lx", (unsigned long)ack_for);
                } else {
                    MESHY_LOGI("[ACK] for id:%08lx to !%08lx", (unsigned long)ack_for,
                               (unsigned long)meshReadU32LE(ack_frame));
                }
            }
        }

        // MeshCore: our text messages with no ACK yet, repeated with the next
        // attempt when their wait is over, until attempt 7 (Q5)
        if (s_mc_mode && s_mc) {
            static uint8_t retry_frame[meshy::meshcore::kMaxFrameSize];
            int c = -1; uint8_t att = 0; bool gave_up = false, direct = false;
            uint32_t to = 0;
            xSemaphoreTake(s_session_mutex, portMAX_DELAY);
            const size_t rl = mcnode::next_retry(*s_mc, esp_log_timestamp(), retry_frame, &c, &att, &gave_up, &direct);
            if (c >= 0) to = mcnode::node_num_of(s_mc->contacts[c].pubkey);
            xSemaphoreGive(s_session_mutex);
            if (gave_up) {
                MESHY_LOGI("[DM] to !%08lx NOT delivered: no ACK after attempt %u - given up%s", (unsigned long)to, att,
                           direct ? "; its route is dropped, the next message goes by flood" : "");
            } else if (rl && transmit_frame(retry_frame, rl)) {
                s_stats.tx_packets++;
                const uint32_t rid = meshy_mc_frame_id(retry_frame, rl);
                meshy_mc_note_sent(rid);
                MESHY_LOGI("[TX:DM] to !%08lx id:%08lx repeated, attempt %u, %s (no ACK yet)", (unsigned long)to,
                           (unsigned long)rid, att, direct ? "direct" : "by flood");
            }
        }

        // Relays whose wait is over (meshy_relay_consider files them)
        for (int k = 0; k < MESHY_RELAY_PENDING; k++) {
            static uint8_t relay_frame[256];
            uint8_t relay_len = 0; uint32_t r_from = 0, r_id = 0;
            taskENTER_CRITICAL(&s_relay_mux);
            if (s_relay[k].used && (int32_t)(esp_log_timestamp() - s_relay[k].due_ms) >= 0) {
                relay_len = s_relay[k].len; r_from = s_relay[k].from; r_id = s_relay[k].id;
                memcpy(relay_frame, s_relay[k].frame, relay_len);
                s_relay[k].used = false;
            }
            taskEXIT_CRITICAL(&s_relay_mux);
            if (relay_len && g_settings.meshy_rebroadcast && transmit_frame(relay_frame, relay_len)) {
                s_relay_sent++; s_stats.tx_packets++;
                MESHY_LOGI("[RELAY] !%08lx id:%08lx hops left %d", (unsigned long)r_from, (unsigned long)r_id, relay_frame[12] & 0x07);
            }
        }

        static tx_request_t req;
        if (xQueueReceive(s_tx_queue, &req, pdMS_TO_TICKS(200)) == pdTRUE) {
            // ── First TX: send NODEINFO before the text message ──
            if (!s_nodeinfo_sent) {
                if (transmit_nodeinfo()) {
                    s_nodeinfo_sent = true;
                    s_nodeinfo_next_ms = esp_log_timestamp() + meshy_announce_period_ms();
                }
                vTaskDelay(pdMS_TO_TICKS(4000));  // let NODEINFO propagate before text
            }

            // ── Text message TX ──
            bool ok_to_mqtt = g_settings.meshy_ok_to_mqtt;

            ESP_LOGI(TAG, "TX build: ch=%d to=0x%08lx text_len=%d hop=%d mqtt=%d",
                     req.channel_idx, (unsigned long)req.to,
                     (int)strlen(req.text), g_settings.meshy_hop_limit, ok_to_mqtt);

            static uint8_t frame[256];
            size_t frame_len = 0;
            uint32_t tx_id = 0;
            xSemaphoreTake(s_session_mutex, portMAX_DELAY);
            if (s_mc_mode) {
                const uint32_t now_s = (uint32_t)time(nullptr);
                if (req.pkc) {
                    char who[12];
                    snprintf(who, sizeof who, "!%08lx", (unsigned long)req.to);
                    const int c = mcnode::find_contact(*s_mc, who);
                    if (c < 0) MESHY_LOGI("[DM] not sent: !%08lx is not a MeshCore contact (no ADVERT heard)", (unsigned long)req.to);
                    else frame_len = mcnode::build_direct_text(*s_mc, c, now_s, req.text, esp_log_timestamp(), frame);
                } else {
                    frame_len = mcnode::build_channel_text(*s_mc, now_s, meshy_channels_long_name(), req.text, frame);
                }
            } else if (req.pkc) {
                // Direct message: a Data protobuf, encrypted for the addressee
                // alone, with the key the session holds for it (meshy's store)
                uint8_t dest_pub[32];
                const uint8_t *held = s_session.node_keys.getKey(req.to);
                const bool have_key = held != nullptr;
                if (held) memcpy(dest_pub, held, 32);
                const uint8_t *our_priv = meshy_pki_private_key();

                if (!have_key || !our_priv) {
                    MESHY_LOGI("[DM] not sent: no public key for !%08lx any more", (unsigned long)req.to);
                } else if (!s_session.txReady()) {
                    MESHY_LOGI("[DM] not sent: no random source for packet ids");
                } else {
                    uint32_t pkt_id = s_session.id_gen.next();
                    frame_len = meshBuildDmFrame(frame, req.to, s_session.node_num, pkt_id,
                                                 g_settings.meshy_hop_limit, our_priv, dest_pub, esp_random(),
                                                 PORT_TEXT_MESSAGE,
                                                 (const uint8_t *)req.text, strlen(req.text), ok_to_mqtt);
                    if (frame_len) {
                        // so that its echo is known for ours, and its id never reused
                        s_session.noteOutboundPacket(pkt_id, frame[12] & 0x07);
                        taskENTER_CRITICAL(&s_dm_mux);
                        int slot = 0;                       // a free slot, else the oldest
                        for (int i = 0; i < MESHY_DM_SENT; i++) {
                            if (!s_dm_sent[i].used) { slot = i; break; }
                            if ((int32_t)(s_dm_sent[i].sent_ms - s_dm_sent[slot].sent_ms) < 0) slot = i;
                        }
                        s_dm_sent[slot].used = true; s_dm_sent[slot].id = pkt_id;
                        s_dm_sent[slot].to = req.to; s_dm_sent[slot].sent_ms = esp_log_timestamp();
                        taskEXIT_CRITICAL(&s_dm_mux);
                    } else {
                        MESHY_LOGI("[DM] not sent: the text is too long for one packet");
                    }
                }
            } else {
                frame_len = s_session.buildTextTx(
                    req.channel_idx, req.to, req.text, false, ok_to_mqtt, frame,
                    g_settings.meshy_hop_limit);
            }
            xSemaphoreGive(s_session_mutex);
            if (s_mc_mode) tx_id = meshy_mc_frame_id(frame, frame_len);
            else if (frame_len >= MESH_HEADER_LEN) tx_id = meshReadU32LE(frame + 8);   // the header's packet id

            if (frame_len == 0) {
                ESP_LOGE(TAG, "Failed to build TX frame");
                continue;
            }

            ESP_LOGI(TAG, "TX frame built: %zu bytes", frame_len);

            if (transmit_frame(frame, frame_len)) {
                s_stats.tx_packets++;
                if (s_mc_mode) meshy_mc_note_sent(tx_id);
                // Escaped like received text, so the log reads one way (TX task only)
                static EXT_RAM_BSS_ATTR char tx_safe[4 * MESHY_MAX_TEXT + 1];   // PSRAM
                meshy_console_safe(tx_safe, sizeof(tx_safe), req.text, sizeof(req.text));
                if (req.pkc) {
                    MESHY_LOGI("[TX:DM] to !%08lx id:%08lx \"%s\" (encrypted for that node; waiting for its acknowledgement)",
                              (unsigned long)req.to,
                              (unsigned long)tx_id, tx_safe);
                } else {
                    MESHY_LOGI("[TX] !%08lx id:%08lx \"%s\"",
                              (unsigned long)meshy_our_node(),
                              (unsigned long)tx_id, tx_safe);
                }

                // Echo sent message into history so it appears on screen
                if (s_msg_history) {
                    meshy_msg_t echo;
                    memset(&echo, 0, sizeof(echo));
                    echo.from = meshy_our_node();
                    echo.to = req.to;
                    echo.id = tx_id;  // match actual TX packet ID
                    echo.portnum = PORT_TEXT_MESSAGE;
                    strncpy(echo.text, req.text, MESHY_MAX_TEXT - 1);
                    echo.text_len = strlen(req.text);
                    echo.rx_time_ms = esp_log_timestamp();
                    echo.rx_count = 1;
                    echo.is_pki = req.pkc;
                    if (req.pkc) echo.channel_idx = -1;

                    s_msg_history[s_msg_write_idx] = echo;
                    s_msg_write_idx = (s_msg_write_idx + 1) % MESHY_MSG_HISTORY;
                    if (s_msg_count < MESHY_MSG_HISTORY) s_msg_count++;
                    s_msg_seq.fetch_add(1, std::memory_order_release);

                    // Also log to SD
                    meshy_sd_log_msg(&echo);
                }
            }
        } else {
            // ── Queue timeout (200ms) — NODEINFO when due ──
            // Due 60 s after the radio starts (meshy_tx_task sets that), then
            // every meshy_nodeinfo_period_m; a failed send is retried after a
            // minute. Up to coh8 the first NODEINFO waited for the first text
            // sent, so a device that only listened never announced its public
            // key and could not be sent a direct message; the comparison was
            // not wrap-safe (49.7 days) and a failed send retried every 200 ms.
            if ((int32_t)(esp_log_timestamp() - s_nodeinfo_next_ms) >= 0) {
                const bool sent = transmit_nodeinfo();
                if (sent) s_nodeinfo_sent = true;
                s_nodeinfo_next_ms = esp_log_timestamp() + (sent ? meshy_announce_period_ms() : 60000u);
            }
        }
    }

    ESP_LOGI(TAG, "TX task exiting");
    s_tx_task_hdl = nullptr;
    vTaskDeleteWithCaps(NULL);
}

// ─── Public API ─────────────────────────────────────────────────────────────

// Map device_settings indices to meshtastic-lite enums.
// The settings UI presents a curated subset in display order;
// the radio library uses a different numbering.

static MeshModemPreset settings_to_preset(uint8_t idx) {
    static const MeshModemPreset map[] = {
        MODEM_LONG_FAST,    // 0: LongFast
        MODEM_LONG_SLOW,    // 1: LongSlow
        MODEM_MEDIUM_FAST,  // 2: MediumFast
        MODEM_MEDIUM_SLOW,  // 3: MediumSlow
        MODEM_SHORT_FAST,   // 4: ShortFast
        MODEM_SHORT_SLOW,   // 5: ShortSlow
    };
    return (idx < sizeof(map)/sizeof(map[0])) ? map[idx] : MODEM_MEDIUM_FAST;
}

static MeshRegion settings_to_region(uint8_t idx) {
    static const MeshRegion map[] = {
        REGION_US,       // 0:  US
        REGION_EU_868,   // 1:  EU_868
        REGION_EU_433,   // 2:  EU_433
        REGION_CN,       // 3:  CN
        REGION_JP,       // 4:  JP
        REGION_ANZ,      // 5:  ANZ
        REGION_KR,       // 6:  KR
        REGION_TW,       // 7:  TW
        REGION_RU,       // 8:  RU
        REGION_IN,       // 9:  IN
        REGION_NZ_865,   // 10: NZ
        REGION_TH,       // 11: TH
        REGION_UNSET,    // 12: UA (no dedicated band plan)
        REGION_UNSET,    // 13: MY
        REGION_UNSET,    // 14: SG
    };
    return (idx < sizeof(map)/sizeof(map[0])) ? map[idx] : REGION_US;
}

static MeshRole settings_to_role(uint8_t idx) {
    static const MeshRole map[] = {
        ROLE_CLIENT,       // 0: Client
        ROLE_CLIENT_MUTE,  // 1: Client Mute
        ROLE_ROUTER_LATE,  // 2: Router Late
    };
    return (idx < sizeof(map)/sizeof(map[0])) ? map[idx] : ROLE_CLIENT;
}

// These must be set before calling meshy_start().
// Call from main.cpp: meshy_set_hw(SX1262.get(), XL9535.get());
extern "C" void meshy_set_hw(void *sx1262_ptr, void *xl9535_ptr) {
    s_sx1262 = static_cast<Cpp_Bus_Driver::Sx126x *>(sx1262_ptr);
    s_xl9535 = static_cast<Cpp_Bus_Driver::Xl95x5 *>(xl9535_ptr);
}

// ── Start, stop and restart: one at a time ───────────────────────────
// The console, the UI and boot all start, stop or restart the radio; the
// control lock (recursive: a restart is a stop and a start) keeps two of them
// from interleaving. Created at the first call (boot, from app_main); the
// compare-and-swap covers a first call from two tasks at once.
static SemaphoreHandle_t s_ctl_mutex;
static void meshy_ctl_lock(void) {
    if (!s_ctl_mutex) {
        SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();
        SemaphoreHandle_t expected = NULL;
        if (m && !__atomic_compare_exchange_n(&s_ctl_mutex, &expected, m, false,
                                              __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            vSemaphoreDelete(m);
    }
    if (s_ctl_mutex) xSemaphoreTakeRecursive(s_ctl_mutex, portMAX_DELAY);
}
static void meshy_ctl_unlock(void) {
    if (s_ctl_mutex) xSemaphoreGiveRecursive(s_ctl_mutex);
}

static bool meshy_start_locked(void);
static void meshy_stop_locked(void);

extern "C" bool meshy_start(void) {
    meshy_ctl_lock();
    bool ok = meshy_start_locked();
    meshy_ctl_unlock();
    return ok;
}

static bool meshy_start_locked(void) {
    if (s_running) return true;
    if (!s_sx1262 || !s_xl9535) {
        ESP_LOGE(TAG, "Hardware not initialized — call meshy_set_hw() first");
        return false;
    }

    // Read settings
    MeshRegion      region = settings_to_region(g_settings.meshy_region);
    MeshModemPreset preset = settings_to_preset(g_settings.meshy_preset);
    MeshRole        role   = settings_to_role(g_settings.meshy_role);
    int8_t          tx_pwr = (int8_t)g_settings.meshy_tx_power;

    const char *region_name = settings_region_name(g_settings.meshy_region);
    const char *preset_name = settings_preset_name(g_settings.meshy_preset);
    const char *role_name   = settings_role_name(g_settings.meshy_role);

    // Initialize Meshtastic session
    // Node number: use lower 4 bytes of base MAC
    uint8_t mac[8];
    esp_read_mac(mac, ESP_MAC_EFUSE_FACTORY);

    // rand() picks the relay waits. Nothing seeded it up to coh8, when it
    // also picked the packet ids: every boot of every board started the same
    // sequence. meshy draws packet ids from its own generator now; rand() is
    // seeded from the hardware RNG, the time since boot and this board's MAC
    // so that boards do not back off in step.
    srand(esp_random() ^ (uint32_t)esp_timer_get_time() ^
          ((uint32_t)mac[2] << 24 | (uint32_t)mac[3] << 16 | (uint32_t)mac[4] << 8 | mac[5]));
    uint32_t node_num = ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) |
                        ((uint32_t)mac[4] << 8) | mac[5];

    // freq_slot: 0=auto (hash-based), 1+=explicit override
    int32_t freq_slot = g_settings.meshy_freq_slot > 0
        ? (int32_t)(g_settings.meshy_freq_slot - 1)  // settings 1-based → 0-based slot
        : -1;                                          // -1 = hash-based auto

    if (!s_session_mutex) s_session_mutex = xSemaphoreCreateMutex();
    s_session.init(region, preset, role, node_num, freq_slot);
    if (!s_session.txReady())
        ESP_LOGE(TAG, "meshy has no random source for packet ids - nothing can be sent");
    s_session.channels.addDefaultChannel();

    // Add extra channels from NVS store
    int extra_added = 0;
    for (int i = 0; i < meshy_channels_count(); i++) {
        const meshy_channel_cfg_t *ch = meshy_channels_get(i);
        if (!ch || !ch->enabled) continue;
        int idx = s_session.channels.addChannel(
            ch->name, ch->psk, ch->psk_len, false);
        if (idx >= 0) extra_added++;
    }

    MESHY_LOGI("Session initialized: node=!%08lx region=%s preset=%s role=%s tx=%ddBm hop=%d slot=%s +%dch",
             (unsigned long)node_num, region_name, preset_name, role_name,
             tx_pwr, g_settings.meshy_hop_limit,
             g_settings.meshy_freq_slot > 0 ? "manual" : "auto",
             extra_added);

    // Ensure PKI keypair exists (generates on first boot, loads from NVS after)
    meshy_pki_ensure();
    meshy_pki_sync();

    // MeshCore mode: this node's identity and the public channel
    s_mc_mode = g_settings.meshy_protocol == 1;
    if (s_mc_mode) {
        if (!s_mc) {
            void *mem = heap_caps_calloc(1, sizeof(mcnode::Node), MALLOC_CAP_SPIRAM);
            if (mem) s_mc = new (mem) mcnode::Node();
        }
        uint8_t seed[32];
        if (!s_mc || !meshy_mc_seed(seed) ||
            mcnode::node_init(*s_mc, seed, kPublicChannelPsk, sizeof kPublicChannelPsk, esp_random) != meshy::meshcore::Status::Ok) {
            memset(seed, 0, sizeof seed);
            ESP_LOGE(TAG, "MeshCore mode: no identity (memory, NVS or Ed25519) - not started");
            return false;
        }
        memset(seed, 0, sizeof seed);
        s_mc_node_num = mcnode::node_num_of(s_mc->id.pubkey);
        const mcnode::Preset &mp = mcnode::preset(g_settings.meshcore_preset);
        MESHY_LOGI("MeshCore node: !%08lx network=%s (%.3f MHz, %lu Hz, SF%u) tx=%ddBm, public channel %02x",
                   (unsigned long)s_mc_node_num, mp.name, mp.freq_hz / 1e6, (unsigned long)mp.bw_hz, mp.sf,
                   tx_pwr, s_mc->chan_hash);
    }

    // The TX queue in PSRAM (tx_request_t is ~248 bytes x 8). Received
    // messages go to s_msg_history, which the UI reads. Up to coh8 they were
    // also copied into a 16-slot queue nothing read (meshy_recv had no
    // caller): it filled and every later copy failed.
    if (!s_tx_queue) s_tx_queue = xQueueCreateWithCaps(8, sizeof(tx_request_t), MALLOC_CAP_SPIRAM);
    if (!s_node_mutex) s_node_mutex = xSemaphoreCreateMutex();
    if (!s_spi_mutex)  s_spi_mutex  = xSemaphoreCreateMutex();
    if (!s_msg_history) {
        s_msg_history = (meshy_msg_t *)heap_caps_calloc(MESHY_MSG_HISTORY, sizeof(meshy_msg_t), MALLOC_CAP_SPIRAM);
        if (!s_msg_history) {
            ESP_LOGE(TAG, "Failed to allocate message history in PSRAM (%zu bytes)",
                     MESHY_MSG_HISTORY * sizeof(meshy_msg_t));
            return false;
        }
        MESHY_LOGI("Message history: %d slots in PSRAM (%zu bytes)",
                 MESHY_MSG_HISTORY, MESHY_MSG_HISTORY * sizeof(meshy_msg_t));
    }
    if (!s_nodes) {
        s_nodes = (meshy_node_t *)heap_caps_calloc(MESHY_MAX_NODES, sizeof(meshy_node_t), MALLOC_CAP_SPIRAM);
        if (!s_nodes) {
            ESP_LOGE(TAG, "Failed to allocate node table in PSRAM (%zu bytes)",
                     MESHY_MAX_NODES * sizeof(meshy_node_t));
            return false;
        }
        MESHY_LOGI("Node table: %d slots in PSRAM (%zu bytes)",
                 MESHY_MAX_NODES, MESHY_MAX_NODES * sizeof(meshy_node_t));
    }

    // Reset stats
    memset(&s_stats, 0, sizeof(s_stats));

    // Configure radio
    if (!configure_radio()) {
        ESP_LOGE(TAG, "Radio configuration failed");
        return false;
    }

    s_running = true;
    s_stats.running = true;

    // Meshy tasks do SPI transactions to the SX1262.
    // Previously required internal RAM stacks because SPI DMA accessed stack buffers.
    // Now safe for PSRAM stacks: hardware_spi.cpp pre-allocates DMA bounce buffers
    // in internal RAM and copies to/from them — task stack location doesn't matter.
    // Using PSRAM stacks frees ~10KB of internal RAM for other allocations.
    xTaskCreateWithCaps(meshy_rx_task, "meshy_rx", 6144, NULL, 3, &s_rx_task_hdl, MALLOC_CAP_SPIRAM);
    xTaskCreateWithCaps(meshy_tx_task, "meshy_tx", 6144, NULL, 2, &s_tx_task_hdl, MALLOC_CAP_SPIRAM);   // 6144 since coh8: X25519 for direct messages (the stack is in PSRAM)

    MESHY_LOGI("Meshy started — listening on %.3f MHz", s_stats.freq_mhz);
    return true;
}

extern "C" void meshy_stop(void) {
    meshy_ctl_lock();
    meshy_stop_locked();
    meshy_ctl_unlock();
}

static void meshy_stop_locked(void) {
    if (!s_running) return;
    s_running = false;
    s_stats.running = false;

    // Wait for tasks to exit
    for (int i = 0; i < 20 && (s_rx_task_hdl || s_tx_task_hdl); i++)
        vTaskDelay(pdMS_TO_TICKS(100));

    // Put radio to standby (actual power-down, not back into RX)
    if (s_sx1262) {
        s_sx1262->set_standby(Cpp_Bus_Driver::Sx126x::Stdby_Config::STDBY_RC);
    }

    // Flush any buffered SD log data
    meshy_sd_flush();

    MESHY_LOGI("Meshy stopped");
}

static void meshy_restart_now(void) {
    meshy_ctl_lock();
    MESHY_LOGI("Restarting with new settings...");
    meshy_stop_locked();
    vTaskDelay(pdMS_TO_TICKS(100));  // let tasks fully clean up
    meshy_start_locked();
    meshy_ctl_unlock();
}

// A restart takes about a second (the tasks stop, the radio is configured,
// the key pair is checked). Asked for from a task whose stack is in PSRAM -
// the UI's, every time a Meshy setting is tapped - it runs instead in a
// short-lived task with an internal-RAM stack, so the screen does not freeze
// and nothing in it runs on a PSRAM stack. Requests that come while one runs
// are folded into one more restart, not queued one by one. From an internal
// stack (the console) it runs at once, so what is printed after it is true.
#define MESHY_RESTART_STACK 8192
static uint32_t     s_restart_asked;
static bool         s_restart_busy;
static portMUX_TYPE s_restart_mux = portMUX_INITIALIZER_UNLOCKED;

static void meshy_restart_task(void *arg) {
    (void)arg;
    for (;;) {
        portENTER_CRITICAL(&s_restart_mux);
        uint32_t asked = s_restart_asked;
        portEXIT_CRITICAL(&s_restart_mux);
        meshy_restart_now();
        portENTER_CRITICAL(&s_restart_mux);
        bool more = s_restart_asked != asked;
        if (!more) s_restart_busy = false;
        portEXIT_CRITICAL(&s_restart_mux);
        if (!more) break;
    }
    vTaskDelete(NULL);
}

extern "C" void meshy_restart(void) {
    int here;                                    // where this task's stack is
    if (esp_ptr_internal(&here)) {
        meshy_restart_now();
        return;
    }
    portENTER_CRITICAL(&s_restart_mux);
    s_restart_asked++;
    bool start = !s_restart_busy;
    if (start) s_restart_busy = true;
    portEXIT_CRITICAL(&s_restart_mux);
    if (!start) return;                          // the running one restarts once more
    // xTaskCreate takes the stack from internal RAM
    if (xTaskCreate(meshy_restart_task, "meshy_restart", MESHY_RESTART_STACK, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "no internal RAM for the restart task - restarting from the caller");
        portENTER_CRITICAL(&s_restart_mux);
        s_restart_busy = false;
        portEXIT_CRITICAL(&s_restart_mux);
        meshy_restart_now();                     // its NVS access goes through nvs_safe_run
    }
}

extern "C" bool meshy_send_text(const char *text) {
    if (!s_running || !s_tx_queue) return false;

    tx_request_t req;
    req.to = MESH_ADDR_BROADCAST;
    req.channel_idx = 0;
    req.pkc = false;
    strncpy(req.text, text, MESHY_MAX_TEXT - 1);
    req.text[MESHY_MAX_TEXT - 1] = '\0';

    return xQueueSend(s_tx_queue, &req, pdMS_TO_TICKS(100)) == pdTRUE;
}

extern "C" meshy_dm_result_t meshy_send_dm(uint32_t dest_node, const char *text) {
    if (!s_running || !s_tx_queue || !s_node_mutex) return MESHY_DM_NOT_RUNNING;
    if (s_mc_mode) {
        if (strlen(text) > mcnode::kTextMax) return MESHY_DM_TOO_LONG;
        char who[12];
        snprintf(who, sizeof who, "!%08lx", (unsigned long)dest_node);
        xSemaphoreTake(s_session_mutex, portMAX_DELAY);
        const int c = mcnode::find_contact(*s_mc, who);
        xSemaphoreGive(s_session_mutex);
        if (c < 0) return MESHY_DM_UNKNOWN_NODE;
        tx_request_t req;
        memset(&req, 0, sizeof(req));
        req.to = dest_node;
        req.pkc = true;
        strncpy(req.text, text, MESHY_MAX_TEXT - 1);
        return xQueueSend(s_tx_queue, &req, pdMS_TO_TICKS(100)) == pdTRUE ? MESHY_DM_QUEUED : MESHY_DM_QUEUE_FULL;
    }
    if (!meshy_pki_private_key()) return MESHY_DM_NO_OWN_KEY;
    if (strlen(text) > MESHY_DM_MAX_TEXT) return MESHY_DM_TOO_LONG;

    bool known = false, has_key = false;
    xSemaphoreTake(s_node_mutex, portMAX_DELAY);
    for (int i = 0; i < s_node_count; i++) {
        if (s_nodes[i].node_num == dest_node) { known = true; break; }
    }
    xSemaphoreGive(s_node_mutex);
    if (s_session_mutex) {
        xSemaphoreTake(s_session_mutex, portMAX_DELAY);
        has_key = s_session.node_keys.hasKey(dest_node);
        xSemaphoreGive(s_session_mutex);
    }
    if (!known) return MESHY_DM_UNKNOWN_NODE;
    if (!has_key) return MESHY_DM_NO_KEY;

    tx_request_t req;
    memset(&req, 0, sizeof(req));
    req.to = dest_node;
    req.channel_idx = 0;
    req.pkc = true;
    strncpy(req.text, text, MESHY_MAX_TEXT - 1);

    return xQueueSend(s_tx_queue, &req, pdMS_TO_TICKS(100)) == pdTRUE ? MESHY_DM_QUEUED : MESHY_DM_QUEUE_FULL;
}

extern "C" int meshy_find_node(const char *who, uint32_t *node_num) {
    if (!who || !*who || !s_node_mutex) return 0;
    const char *hex = who[0] == '!' ? who + 1 : who;
    char *end = nullptr;
    unsigned long v = strtoul(hex, &end, 16);
    bool is_hex = strlen(hex) == 8 && end && *end == '\0';

    int matches = 0;
    xSemaphoreTake(s_node_mutex, portMAX_DELAY);
    for (int i = 0; i < s_node_count; i++) {
        if (is_hex && s_nodes[i].node_num == (uint32_t)v) { *node_num = s_nodes[i].node_num; matches = 1; break; }
    }
    if (!matches && who[0] != '!') {
        for (int i = 0; i < s_node_count; i++) {
            if (s_nodes[i].short_name[0] && strcasecmp(s_nodes[i].short_name, who) == 0) {
                if (matches == 0) *node_num = s_nodes[i].node_num;
                matches++;
            }
        }
    }
    xSemaphoreGive(s_node_mutex);
    return matches > 1 ? 2 : matches;
}

extern "C" int meshy_get_nodes(meshy_node_t *out, int max_count) {
    if (!s_node_mutex) return 0;
    xSemaphoreTake(s_node_mutex, portMAX_DELAY);
    int count = (s_node_count < max_count) ? s_node_count : max_count;
    memcpy(out, s_nodes, count * sizeof(meshy_node_t));
    xSemaphoreGive(s_node_mutex);
    return count;
}

extern "C" meshy_stats_t meshy_get_stats(void) {
    return s_stats;
}

extern "C" int meshy_format_nodes(char *buf, int bufsize) {
    int pos = 0;
    if (!s_node_mutex) return 0;

    xSemaphoreTake(s_node_mutex, portMAX_DELAY);
    for (int i = 0; i < s_node_count && pos < bufsize - 80; i++) {
        meshy_node_t *n = &s_nodes[i];
        const char *name = n->short_name[0] ? n->short_name : "???";
        uint32_t age_s = (esp_log_timestamp() - n->last_seen_ms) / 1000;

        pos += snprintf(buf + pos, bufsize - pos,
            "!%08lX %-4s %-16s RSSI:%.0f %lus ago%s\n",
            (unsigned long)n->node_num, name,
            n->long_name[0] ? n->long_name : "",
            n->last_rssi, (unsigned long)age_s,
            n->public_key_len == 32 ? " [key]" : "");
    }
    xSemaphoreGive(s_node_mutex);

    if (pos == 0) pos += snprintf(buf + pos, bufsize - pos, "No nodes heard");
    return s_node_count;
}

// `meshy contacts`: the MeshCore contacts, one a line, the name last (it may
// hold spaces) so that a reader can split the rest on spaces:
//   !1a2b3c4d [chat] route:2h 12s ago pos:37.80440,-122.27110 Alice
// route: direct (0 hops), <N>h, or flood (no route known); the age is from
// the node table ("?s ago" if the table no longer holds it); pos: or -.
// The contacts are copied under s_session_mutex, the ages read under
// s_node_mutex afterwards: the two locks are never held together.
extern "C" int meshy_format_contacts(char *buf, int bufsize, int *with_route) {
    if (with_route) *with_route = 0;
    if (!buf || bufsize < 2) return 0;
    buf[0] = '\0';
    if (!s_mc_mode || !s_mc || !s_session_mutex || !s_node_mutex) return -1;
    struct Row { uint32_t num; uint8_t type; int hops; bool has_pos; double lat, lon; char name[mcnode::kNameMax + 1]; };
    Row *rows = (Row *)heap_caps_malloc(sizeof(Row) * mcnode::kMaxContacts, MALLOC_CAP_SPIRAM);
    if (!rows) return -2;
    int n = 0;
    xSemaphoreTake(s_session_mutex, portMAX_DELAY);
    for (int i = 0; i < mcnode::kMaxContacts; i++) {
        const mcnode::Contact &k = s_mc->contacts[i];
        if (!k.used) continue;
        Row &r = rows[n++];
        r.num = mcnode::node_num_of(k.pubkey);
        r.type = k.type;
        r.hops = k.has_route ? (int)mcnode::mc::hop_count_from_path_byte(k.route_len_byte) : -1;
        r.has_pos = k.has_pos; r.lat = k.lat; r.lon = k.lon;
        memcpy(r.name, k.name, sizeof r.name);
        r.name[mcnode::kNameMax] = '\0';
    }
    xSemaphoreGive(s_session_mutex);

    static const char *const types[] = { "none", "chat", "repeater", "room server", "sensor" };
    int pos = 0;
    for (int i = 0; i < n && pos < bufsize - 1; i++) {
        const Row &r = rows[i];
        long age = -1;
        xSemaphoreTake(s_node_mutex, portMAX_DELAY);
        for (int j = 0; j < s_node_count; j++)
            if (s_nodes[j].node_num == r.num) { age = (long)((esp_log_timestamp() - s_nodes[j].last_seen_ms) / 1000); break; }
        xSemaphoreGive(s_node_mutex);
        char route[16], heard[16], where[40];
        if (r.hops < 0) snprintf(route, sizeof route, "flood");
        else if (r.hops == 0) snprintf(route, sizeof route, "direct");
        else snprintf(route, sizeof route, "%dh", r.hops);
        if (age < 0) snprintf(heard, sizeof heard, "?s");
        else snprintf(heard, sizeof heard, "%lds", age);
        if (r.has_pos) snprintf(where, sizeof where, "pos:%.5f,%.5f", r.lat, r.lon);
        else snprintf(where, sizeof where, "-");
        char name_safe[4 * (mcnode::kNameMax + 1)];
        meshy_console_safe(name_safe, sizeof name_safe, r.name, sizeof r.name);
        const int w = snprintf(buf + pos, bufsize - pos, "!%08lx [%s] route:%s %s ago %s %s\n",
                               (unsigned long)r.num, r.type < 5 ? types[r.type] : "?", route, heard, where, name_safe);
        if (w < 0 || w >= bufsize - pos) { buf[pos] = '\0'; break; }   // only whole lines
        pos += w;
        if (with_route && r.hops >= 0) (*with_route)++;
    }
    heap_caps_free(rows);
    return n;
}

static bool meshy_msg_is_displayable(const meshy_msg_t *m) {
    switch (m->portnum) {
        case PORT_TEXT_MESSAGE: return true;
        case PORT_POSITION:     return m->has_position;
        case PORT_NODEINFO:     return m->has_nodeinfo;
        case PORT_TELEMETRY:    return m->has_telemetry;
        default:                return false;
    }
}

extern "C" int meshy_format_recent_messages(char *buf, int bufsize, int max_recent) {
    if (!buf || bufsize <= 0) return 0;
    buf[0] = '\0';

    int pos = 0;
    int count = 0;
    const int msg_count = s_msg_count;
    const int write_idx = s_msg_write_idx;

    if (!s_msg_history || msg_count == 0) {
        snprintf(buf, bufsize, "No messages yet\nListening on %.3f MHz...", s_stats.freq_mhz);
        return 0;
    }

    // Compute wall-clock offset: current epoch minus boot ms
    time_t now_epoch;
    time(&now_epoch);
    uint32_t now_ms = esp_log_timestamp();
    bool have_time = (now_epoch > 1700000000);  // sanity: after ~2023

    // Walk ring buffer from oldest to newest (or just the newest max_recent
    // displayable messages so the newest lines are never truncated off the end).
    int start = (msg_count < MESHY_MSG_HISTORY) ? 0 : write_idx;
    int first_i = 0;
    if (max_recent > 0) {
        int found = 0;
        for (int i = msg_count - 1; i >= 0; i--) {
            int idx = (start + i) % MESHY_MSG_HISTORY;
            if (meshy_msg_is_displayable(&s_msg_history[idx])) {
                first_i = i;
                found++;
                if (found >= max_recent) break;
            }
        }
    }

    for (int i = first_i; i < msg_count && pos < bufsize - 120; i++) {
        int idx = (start + i) % MESHY_MSG_HISTORY;
        meshy_msg_t *m = &s_msg_history[idx];

        // Compute message timestamp
        char ts[8] = "";
        if (have_time) {
            time_t msg_epoch = now_epoch - (int32_t)(now_ms - m->rx_time_ms) / 1000;
            struct tm t;
            gmtime_r(&msg_epoch, &t);
            snprintf(ts, sizeof(ts), "%02d:%02d ", t.tm_hour, t.tm_min);
        }

        // Look up sender name — show "You" for our own TX echoes
        const char *name = m->long_name[0] && m->portnum == PORT_TEXT_MESSAGE ? m->long_name : "???";   // MeshCore text: its sender's name
        if (m->from == meshy_our_node()) {
            name = "You";
        } else if (s_node_mutex && !m->long_name[0]) {
            xSemaphoreTake(s_node_mutex, portMAX_DELAY);
            for (int j = 0; j < s_node_count; j++) {
                if (s_nodes[j].node_num == m->from && s_nodes[j].short_name[0]) {
                    name = s_nodes[j].short_name;
                    break;
                }
            }
            xSemaphoreGive(s_node_mutex);
        }

        // Repeat indicator suffix
        const char *rx_suffix = "";
        char rx_buf[12] = "";
        if (m->rx_count > 1) {
            snprintf(rx_buf, sizeof(rx_buf), " x%d", m->rx_count);
            rx_suffix = rx_buf;
        }

        switch (m->portnum) {
            case PORT_TEXT_MESSAGE:
                if (m->is_pki) {
                    if (m->from == meshy_our_node()) {
                        char dst_name[24];
                        snprintf(dst_name, sizeof(dst_name), "!%08lx", (unsigned long)m->to);
                        if (s_node_mutex) {
                            xSemaphoreTake(s_node_mutex, portMAX_DELAY);
                            for (int j = 0; j < s_node_count; j++) {
                                if (s_nodes[j].node_num == m->to) {
                                    const char *dn = (s_mc_mode && s_nodes[j].long_name[0]) ? s_nodes[j].long_name
                                                   : (s_nodes[j].short_name[0] ? s_nodes[j].short_name : s_nodes[j].long_name);
                                    if (dn && dn[0]) meshy_dm_copy_sanitized(dst_name, 21, dn);
                                    break;
                                }
                            }
                            xSemaphoreGive(s_node_mutex);
                        }
                        pos += snprintf(buf + pos, bufsize - pos,
                            "%s[DM You->%s] %s%s\n", ts, dst_name, m->text, rx_suffix);
                    } else {
                        pos += snprintf(buf + pos, bufsize - pos,
                            "%s[DM %s] %s%s\n", ts, name, m->text, rx_suffix);
                    }
                } else {
                    pos += snprintf(buf + pos, bufsize - pos,
                        "%s[%s] %s%s\n", ts, name, m->text, rx_suffix);
                }
                count++;
                break;
            case PORT_POSITION:
                if (m->has_position) {
                    pos += snprintf(buf + pos, bufsize - pos,
                        "%s[%s] @ %.4f,%.4f %dm%s\n",
                        ts, name, m->lat, m->lon, (int)m->altitude, rx_suffix);
                    count++;
                }
                break;
            case PORT_NODEINFO:
                if (m->has_nodeinfo) {
                    pos += snprintf(buf + pos, bufsize - pos,
                        "%s[%s] joined: %s%s\n", ts, m->short_name, m->long_name, rx_suffix);
                    count++;
                }
                break;
            case PORT_TELEMETRY:
                if (m->has_telemetry) {
                    pos += snprintf(buf + pos, bufsize - pos,
                        "%s[%s] bat:%lu%% %.1fV ch:%.0f%% air:%.0f%%%s\n",
                        ts, name, (unsigned long)m->battery_level, m->voltage,
                        m->channel_util, m->air_util_tx, rx_suffix);
                    count++;
                }
                break;
            default:
                break;
        }
        if (pos >= bufsize) {
            pos = bufsize - 1;
            buf[pos] = '\0';
            break;
        }
    }

    if (pos == 0) snprintf(buf, bufsize, "No messages yet\nListening on %.3f MHz...", s_stats.freq_mhz);
    return count;
}

extern "C" int meshy_format_messages(char *buf, int bufsize) {
    return meshy_format_recent_messages(buf, bufsize, 0);
}
