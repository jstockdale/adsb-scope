/*
 * serial_console.c – Interactive serial console for ADS-B receiver
 *
 * Architecture:
 *   - A FreeRTOS task polls stdin for input (non-blocking, 50ms timeout)
 *   - Two modes: LOG (streaming output) and CMD (interactive prompt)
 *   - Ctrl+C (0x03) switches from LOG → CMD at any time
 *   - "log" command switches from CMD → LOG
 *   - In CMD mode, ADS-B/GNSS output is suppressed
 *
 * Commands (CMD mode):
 *   help              – show available commands
 *   log               – return to streaming log mode
 *   ls [path]         – list directory (default: /sdcard)
 *   cat <file>        – print file contents to serial
 *   head <file> [n]   – print first n lines (default 20)
 *   tail <file> [n]   – print last n lines (default 20)
 *   rm <file>         – delete a file
 *   mv <src> <dst>    – rename/move a file
 *   cp <src> <dst>    – copy a file
 *   df                – show SD card free space
 *   status            – show receiver status (memory, uptime, GPS, aircraft count)
 *   version           – show firmware version and build info
 *   mount             – mount SD card
 *   unmount           – safely unmount SD card (aliases: eject)
 *   webapp            – dump built-in adsb_scope.htm to serial
 *   meshy_tx <text>   – send Meshtastic text broadcast (aliases: tx)
 *   nvs               – NVS management (list, dump, clear)
 *   reboot            – software reset
 */

#include "ui_remote.h"
#include "serial_console.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>   // strcasecmp
#include <stdarg.h>
#include <dirent.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#include "esp_vfs_fat.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "sdmmc_cmd.h"          // sdraw: sdmmc_read_sectors
#include "esp_log.h"
#include "esp_app_desc.h"

#include <math.h>

#include "class_driver.h"  // for adsb_get_receiver_pos, aircraft count
#include "sdr_dev.h"       // the developer `sdr` command
#include "mqtt_feeder.h"   // for mqtt_feeder_update_status
#include "tz_lookup.h"     // for timezone lookup and manual override
#include "device_settings.h"
#include "meshtastic_task.h"
#include "meshy_channels.h"
#include "sd_logger.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "console_link.h"
#include "wifi_hosted_api.h"
#include "sdkconfig.h"
#include "lwip/tcpip.h"     // wifi blackhole: the test aid below
#include "lwip/netif.h"
#if CONFIG_ESP_CONSOLE_UART
#include "hal/uart_ll.h"
#include "esp_private/periph_ctrl.h"
#include "esp_private/esp_clk.h"
#include "esp_rom_sys.h"
#endif

static const char *CONSOLE_TAG = "CONSOLE";

// Shared device timestamp — same format as ADS-B log lines.
// "[2026-03-28 20:45:36.127Z] " after trusted time, "[boot+818.793] " before.
// Trusted = GPS, NTP, or PPS has synced (not just RTC boot seed).
extern bool time_manager_is_trusted_fn(void);
extern bool sd_io_take(uint32_t timeout_ms);
extern void sd_io_give(void);

int log_format_timestamp(char *buf, int bufsize) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (time_manager_is_trusted_fn()) {
        struct tm t;
        gmtime_r(&tv.tv_sec, &t);
        return snprintf(buf, bufsize, "[%04d-%02d-%02d %02d:%02d:%02d.%03ldZ] ",
            t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
            t.tm_hour, t.tm_min, t.tm_sec, (long)(tv.tv_usec / 1000));
    } else {
        int64_t boot_ms = esp_timer_get_time() / 1000;
        return snprintf(buf, bufsize, "[boot+%lld.%03lld] ",
            (long long)(boot_ms / 1000), (long long)(boot_ms % 1000));
    }
}

// Embedded adsb_scope.htm — built into firmware via EMBED_TXTFILES in CMakeLists.txt
extern const uint8_t adsb_scope_htm_start[] asm("_binary_adsb_scope_htm_start");
extern const uint8_t adsb_scope_htm_end[]   asm("_binary_adsb_scope_htm_end");

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
typedef enum { MODE_LOG, MODE_CMD } console_mode_t;

static volatile console_mode_t s_mode = MODE_LOG;
static SemaphoreHandle_t s_mode_mutex = NULL;

#define CMD_BUF_SIZE 256
static char s_cmd_buf[CMD_BUF_SIZE];
static int  s_cmd_len = 0;

#define CTRL_C 0x03

// ---------------------------------------------------------------------------
// CMD-mode line buffer — stores log output produced while in CMD mode
// so the client gets caught up when returning to LOG mode.
// ---------------------------------------------------------------------------
#define REPLAY_MAX_LINES  500
#define REPLAY_LINE_MAX   384

static char **s_replay_buf = NULL;   // array of REPLAY_MAX_LINES char* pointers
static int    s_replay_head = 0;     // next write slot (circular)
static int    s_replay_count = 0;    // number of lines stored
static SemaphoreHandle_t s_replay_mutex = NULL;

static void replay_init(void) {
    if (!s_replay_buf) {
        s_replay_buf = heap_caps_calloc(REPLAY_MAX_LINES, sizeof(char *), MALLOC_CAP_SPIRAM);
    }
    if (!s_replay_mutex) {
        s_replay_mutex = xSemaphoreCreateMutex();
    }
}

static void replay_push(const char *line) {
    if (!s_replay_buf || !s_replay_mutex) return;
    xSemaphoreTake(s_replay_mutex, portMAX_DELAY);

    // Free old entry if slot is occupied (circular overwrite)
    if (s_replay_buf[s_replay_head]) {
        free(s_replay_buf[s_replay_head]);
        s_replay_buf[s_replay_head] = NULL;
    }

    // Allocate in PSRAM — truncate if too long
    int len = strlen(line);
    if (len > REPLAY_LINE_MAX - 1) len = REPLAY_LINE_MAX - 1;
    char *copy = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM);
    if (copy) {
        memcpy(copy, line, len);
        copy[len] = '\0';
        s_replay_buf[s_replay_head] = copy;
    }

    s_replay_head = (s_replay_head + 1) % REPLAY_MAX_LINES;
    if (s_replay_count < REPLAY_MAX_LINES) s_replay_count++;

    xSemaphoreGive(s_replay_mutex);
}

static void replay_flush(void) {
    if (!s_replay_buf || !s_replay_mutex || s_replay_count == 0) return;
    xSemaphoreTake(s_replay_mutex, portMAX_DELAY);

    // Read from oldest to newest
    int start = (s_replay_count < REPLAY_MAX_LINES)
              ? 0
              : s_replay_head;  // oldest slot when buffer wrapped

    int printed = 0;
    for (int i = 0; i < s_replay_count; i++) {
        int idx = (start + i) % REPLAY_MAX_LINES;
        if (s_replay_buf[idx]) {
            fputs(s_replay_buf[idx], stdout);
            free(s_replay_buf[idx]);
            s_replay_buf[idx] = NULL;
            printed++;
        }
    }
    s_replay_head = 0;
    s_replay_count = 0;

    xSemaphoreGive(s_replay_mutex);

    if (printed > 0) {
        printf("[%d buffered lines replayed]\n", printed);
        fflush(stdout);
    }
}

// ---------------------------------------------------------------------------
// ESP_LOG gating — intercept all ESP_LOGI/W/E output in CMD mode
// ---------------------------------------------------------------------------
static vprintf_like_t s_original_log_vprintf = NULL;

static int gated_log_vprintf(const char *fmt, va_list ap) {
    if (s_mode == MODE_LOG) {
        return s_original_log_vprintf(fmt, ap);
    }
    // CMD mode — buffer to replay ring
    static char log_tmp[REPLAY_LINE_MAX];
    static SemaphoreHandle_t log_mutex = NULL;
    if (!log_mutex) log_mutex = xSemaphoreCreateMutex();
    if (log_mutex) xSemaphoreTake(log_mutex, portMAX_DELAY);
    vsnprintf(log_tmp, sizeof(log_tmp), fmt, ap);
    replay_push(log_tmp);
    if (log_mutex) xSemaphoreGive(log_mutex);
    return 0;
}

// ---------------------------------------------------------------------------
// Mode query (called from other tasks)
// ---------------------------------------------------------------------------
bool serial_console_log_enabled(void) {
    return s_mode == MODE_LOG;
}

bool serial_console_print(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);

    if (s_mode == MODE_LOG) {
        vprintf(fmt, ap);
        va_end(ap);
        return true;
    }

    // CMD mode — format into static buffer (avoids 384 bytes on caller's stack,
    // which matters for Meshy RX/TX tasks with tight 6KB internal RAM stacks)
    static char tmp[REPLAY_LINE_MAX];
    static SemaphoreHandle_t print_mutex = NULL;
    if (!print_mutex) print_mutex = xSemaphoreCreateMutex();
    if (print_mutex) xSemaphoreTake(print_mutex, portMAX_DELAY);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    replay_push(tmp);
    if (print_mutex) xSemaphoreGive(print_mutex);
    return false;
}

// ---------------------------------------------------------------------------
// Console speed (console_link.h; docs/UPLINK.md section 9.8)
// ---------------------------------------------------------------------------
static console_link_t s_link = { .baud = CONSOLE_LINK_BASE_BAUD };
static volatile uint32_t s_link_baud = CONSOLE_LINK_BASE_BAUD;   // for other tasks
static volatile bool s_link_quiet = false;                       // for the log writer
static uint32_t s_link_apply = 0;        // `baud` asked for this speed: the task loop sets it after the prompt
static int64_t  s_link_next_armed_us = 0; // when a request for the next start was stored (0: none)

uint32_t serial_console_baud(void) { return s_link_baud; }
bool serial_console_link_quiet(void) { return s_link_quiet; }

#define LINK_NVS_NS   "console"
#define LINK_NVS_KEY  "baud_next"

// Store (baud != 0) or remove (0) the speed for the next start.
static bool link_next_store(uint32_t baud) {
    nvs_handle_t h;
    if (nvs_open(LINK_NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = baud ? nvs_set_u32(h, LINK_NVS_KEY, baud) : nvs_erase_key(h, LINK_NVS_KEY);
    if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}

// The speed stored for this start, removed as it is read: it counts once.
// Looked up read-only first, so an ordinary start writes nothing: opening a
// namespace read-write creates it when it is new, and that is a flash write.
static uint32_t link_next_take(void) {
    nvs_handle_t h;
    uint32_t baud = 0;
    if (nvs_open(LINK_NVS_NS, NVS_READONLY, &h) != ESP_OK) return 0;   // no namespace: nothing stored
    if (nvs_get_u32(h, LINK_NVS_KEY, &baud) != ESP_OK) baud = 0;
    nvs_close(h);
    if (baud && nvs_open(LINK_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, LINK_NVS_KEY);
        nvs_commit(h);
        nvs_close(h);
    }
    return baud;
}

#if CONFIG_ESP_CONSOLE_UART
#define CONSOLE_UART_HW  UART_LL_GET_HW(CONFIG_ESP_CONSOLE_UART_NUM)

// The console UART is clocked from the crystal (the ROM sets it up so, and
// ESP-IDF's start-up code computes its divider from that: cpu_start.c).
static uint32_t console_uart_clock_hz(void) { return (uint32_t)esp_clk_xtal_freq(); }

// Set the console UART's speed. Other tasks' output is held while the
// transmitter empties at the old speed. False (and nothing changed) if the
// UART is not clocked as this code assumes: its divider must read back as
// the speed the console is known to be at.
static bool console_uart_set_baud(uint32_t baud) {
    uart_dev_t *hw = CONSOLE_UART_HW;
    const uint32_t clk = console_uart_clock_hz();
    const uint32_t now_at = uart_ll_get_baudrate(hw, clk);
    const uint32_t expect = console_link_actual_baud(clk, s_link_baud);
    if (now_at < expect - expect / 50 || now_at > expect + expect / 50) {
        printf("  BAUD: not changed – the console UART reads back as %lu baud where %lu was expected (clock %lu Hz)\n",
               (unsigned long)now_at, (unsigned long)expect, (unsigned long)clk);
        return false;
    }
    flockfile(stdout);
    fflush(stdout);
    for (int i = 0; i < 2000 && !uart_ll_is_tx_idle(hw); i++) esp_rom_delay_us(100);   // a full FIFO at 115200 is 11 ms
    esp_rom_delay_us(200);   // the stop bit of the last character
    PERIPH_RCC_ATOMIC() {
        uart_ll_set_baudrate(hw, baud, clk);
    }
    // What was received before the change was received at the old speed.
    // After a reset into a remembered speed that is whatever the host sent
    // during the boot, at its speed while this UART was still at 115200:
    // arbitrary bytes, which must not be read as input (one of them could
    // be the goodbye byte).
    uart_ll_rxfifo_rst(hw);
    { uint8_t junk[32]; while (read(STDIN_FILENO, junk, sizeof(junk)) > 0) {} }
    s_link_baud = baud;
    funlockfile(stdout);
    return true;
}

// Measure the speed of what arrives, with the UART's own pulse counters,
// whatever speed the UART is set to. A diagnostic: it answers whether a host
// that opens the port at a higher speed could be recognised without being
// told (see UPLINK.md 9.8). The host sends a run of 'U' (alternating bits).
static void cmd_baud_probe(int ms) {
    uart_dev_t *hw = CONSOLE_UART_HW;
    if (ms < 200) ms = 200;
    if (ms > 10000) ms = 10000;
    printf("  BAUD: probe for %d ms – send 'U' characters now, at any speed\n", ms);
    fflush(stdout);
    uart_ll_set_autobaud_en(hw, false);
    uart_ll_set_autobaud_en(hw, true);    // the counters start again
    vTaskDelay(pdMS_TO_TICKS(ms));
    const uint32_t edges = uart_ll_get_rxd_edge_cnt(hw);
    const uint32_t lo = uart_ll_get_low_pulse_cnt(hw), hi = uart_ll_get_high_pulse_cnt(hw);
    const uint32_t pos = uart_ll_get_pos_pulse_cnt(hw), neg = uart_ll_get_neg_pulse_cnt(hw);
    uart_ll_set_autobaud_en(hw, false);
    // What arrived meanwhile was received at the wrong speed
    { uint8_t junk[64]; while (read(STDIN_FILENO, junk, sizeof(junk)) > 0) {} }
    const uint32_t clk = console_uart_clock_hz();
    const uint32_t est = (lo + hi) ? (uint32_t)(2ull * clk / (lo + hi)) : 0;
    printf("  BAUD: probe edges=%lu low=%lu high=%lu pos=%lu neg=%lu clock=%lu est=%lu\n",
           (unsigned long)edges, (unsigned long)lo, (unsigned long)hi, (unsigned long)pos,
           (unsigned long)neg, (unsigned long)clk, (unsigned long)est);
}
#else
static bool console_uart_set_baud(uint32_t baud) {
    (void)baud;
    printf("  BAUD: this build's console is not a UART – its speed cannot be changed\n");
    return false;
}
static void cmd_baud_probe(int ms) { (void)ms; printf("  BAUD: this build's console is not a UART\n"); }
#endif

static void link_publish(void) {
    s_link_quiet = console_link_quiet(&s_link);
}

// Go back to 115200 and say why, at 115200.
static void link_fall_back(console_link_why_t why, uint32_t from) {
    console_uart_set_baud(s_link.baud);
    link_publish();
    switch (why) {
        case CONSOLE_LINK_WHY_NO_CONFIRM:
            printf("BAUD: no 'baud ok' at %lu – back to %lu\n", (unsigned long)from, (unsigned long)s_link.baud);
            break;
        case CONSOLE_LINK_WHY_SILENT:
            printf("BAUD: host silent for %d s – back to %lu\n",
                   (int)(CONSOLE_LINK_SILENT_US / 1000000), (unsigned long)s_link.baud);
            break;
        default:
            printf("BAUD: host left – back to %lu\n", (unsigned long)s_link.baud);
            break;
    }
    fflush(stdout);
}

// Deadlines; called when the console task has nothing to read.
static void link_poll(void) {
    const int64_t now = esp_timer_get_time();
    console_link_why_t why;
    const uint32_t from = s_link.baud;
    if (console_link_poll(&s_link, now, &why) == CONSOLE_LINK_SET_BAUD) link_fall_back(why, from);
    link_publish();
    if (s_link_next_armed_us && now - s_link_next_armed_us > CONSOLE_LINK_NEXT_ARMED_US) {
        s_link_next_armed_us = 0;
        link_next_store(0);
        printf("BAUD: no reset followed – the request for the next start is dropped\n");
        fflush(stdout);
    }
}

// The host's keepalive byte: answered in either mode.
static void link_keepalive(void) {
    console_link_heard(&s_link, esp_timer_get_time());
    printf("BAUD: ok %lu\n", (unsigned long)s_link.baud);
    fflush(stdout);
}

// The host's goodbye byte.
static void link_goodbye(void) {
    const uint32_t from = s_link.baud;
    if (console_link_goodbye(&s_link) == CONSOLE_LINK_SET_BAUD) link_fall_back(CONSOLE_LINK_WHY_GOODBYE, from);
    link_publish();
}

// A speed asked for by `baud`: set after the reply and the prompt have been
// written, so that the host reads both at the old speed.
static void link_apply_pending(void) {
    if (!s_link_apply) return;
    const uint32_t to = s_link_apply;
    s_link_apply = 0;
    if (!console_uart_set_baud(to)) {
        // Not changed: the state machine goes back to where the UART is
        console_link_init(&s_link);
        s_link.baud = s_link_baud;
        if (s_link_baud != CONSOLE_LINK_BASE_BAUD) s_link.state = CONSOLE_LINK_STAY;
    }
    link_publish();
}

static void cmd_baud(const char *arg1, const char *arg2) {
    const int64_t now = esp_timer_get_time();
    if (!arg1) {
        const uint32_t *rates;
        const int n = console_link_rates(&rates);
        printf("  Console: %lu baud, %s", (unsigned long)s_link.baud, console_link_state_name(s_link.state));
        if (s_link.state == CONSOLE_LINK_UP)
            printf(" (falls back to %u if the host is silent for %d s; %lld s left)", CONSOLE_LINK_BASE_BAUD,
                   (int)(CONSOLE_LINK_SILENT_US / 1000000), (long long)((s_link.deadline_us - now) / 1000000));
        printf("\n  Speeds:  ");
        for (int i = 0; i < n; i++) printf("%lu%s", (unsigned long)rates[i], i + 1 < n ? " " : "\n");
        printf("  Since start: %lu changes, %lu confirmed; back to %u after no confirmation %lu, host silent %lu, host left %lu\n",
               (unsigned long)s_link.n_switch, (unsigned long)s_link.n_up, CONSOLE_LINK_BASE_BAUD,
               (unsigned long)s_link.n_no_confirm, (unsigned long)s_link.n_silent, (unsigned long)s_link.n_goodbye);
        printf("  baud <speed>        change, then send 'baud ok' at the new speed within %d s and a keepalive (byte 0x05) every few seconds\n"
               "  baud <speed> stay   change and stay (a person at a terminal): until 'baud %u' or a reset\n"
               "  baud <speed> next   start at <speed> after the next reset, once (for hosts whose port open resets the device)\n"
               "  baud probe [ms]     measure the speed of what arrives (diagnostic)\n",
               (int)(CONSOLE_LINK_CONFIRM_US / 1000000), CONSOLE_LINK_BASE_BAUD);
        return;
    }
    if (strcmp(arg1, "ok") == 0) {
        if (console_link_confirm(&s_link, now)) printf("  BAUD: up %lu\n", (unsigned long)s_link.baud);
        else printf("  BAUD: nothing to confirm (%lu baud, %s)\n", (unsigned long)s_link.baud, console_link_state_name(s_link.state));
        link_publish();
        return;
    }
    if (strcmp(arg1, "probe") == 0) {
        cmd_baud_probe(arg2 ? atoi(arg2) : 1500);
        return;
    }
    const uint32_t baud = (arg1[0] >= '0' && arg1[0] <= '9') ? (uint32_t)strtoul(arg1, NULL, 10) : 0;
    if (!console_link_rate_allowed(baud)) {
        printf("  BAUD: error: '%s' is not a speed this console offers ('baud' lists them)\n", arg1);
        return;
    }
    if (arg2 && strcmp(arg2, "next") == 0) {
        if (baud == CONSOLE_LINK_BASE_BAUD) {
            s_link_next_armed_us = 0;
            if (link_next_store(0)) printf("  BAUD: next start at %u (the default)\n", CONSOLE_LINK_BASE_BAUD);
            else printf("  BAUD: error: could not remove the stored request\n");
        } else if (link_next_store(baud)) {
            s_link_next_armed_us = now;
            printf("  BAUD: next %lu – a reset within %d s starts the console at %lu, once\n",
                   (unsigned long)baud, (int)(CONSOLE_LINK_NEXT_ARMED_US / 1000000), (unsigned long)baud);
        } else {
            printf("  BAUD: error: could not store the request\n");
        }
        return;
    }
    const bool stay = arg2 && strcmp(arg2, "stay") == 0;
    if (arg2 && !stay) {
        printf("  BAUD: error: '%s' – use 'stay' or 'next', or nothing\n", arg2);
        return;
    }
    const int act = console_link_request(&s_link, baud, stay, now);
    if (act == CONSOLE_LINK_SET_BAUD) {
        if (s_link.state == CONSOLE_LINK_PENDING)
            printf("  BAUD: switching to %lu – send 'baud ok' at that speed within %d s\n",
                   (unsigned long)baud, (int)(CONSOLE_LINK_CONFIRM_US / 1000000));
        else
            printf("  BAUD: switching to %lu\n", (unsigned long)baud);
        s_link_apply = baud;   // after the prompt (serial_console_task)
    } else if (s_link.state == CONSOLE_LINK_PENDING) {
        printf("  BAUD: already at %lu – send 'baud ok' within %d s\n",
               (unsigned long)baud, (int)(CONSOLE_LINK_CONFIRM_US / 1000000));
    } else {
        printf("  BAUD: already at %lu (%s)\n", (unsigned long)baud, console_link_state_name(s_link.state));
    }
    link_publish();
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static void print_prompt(void) {
    printf("\033[33madsb>\033[0m ");  // yellow prompt
    fflush(stdout);
}

// Current working directory for file commands
static char s_cwd[128] = "/sdcard";

// Resolve path: absolute paths pass through, relative paths prepend cwd
static void resolve_path(const char *input, char *out, size_t out_sz) {
    if (input[0] == '/') {
        snprintf(out, out_sz, "%s", input);
    } else {
        // Append to cwd
        if (strcmp(s_cwd, "/") == 0)
            snprintf(out, out_sz, "/%s", input);
        else
            snprintf(out, out_sz, "%s/%s", s_cwd, input);
    }
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------
static void cmd_help(void) {
    printf(
        "\n"
        "  \033[1mADS-B Receiver Serial Console\033[0m\n"
        "\n"
        "  \033[33m── Modes ──\033[0m\n"
        "  \033[32mlog\033[0m               return to streaming log mode\n"
        "\n"
        "  \033[33m── Filesystem ──\033[0m\n"
        "  \033[32mls\033[0m [path]         list directory (default: cwd)\n"
        "  \033[32mcat\033[0m <file>        print file contents\n"
        "  \033[32mhead\033[0m <file> [n]   print first n lines (default 20)\n"
        "  \033[32mtail\033[0m <file> [n]   print last n lines (default 20)\n"
        "  \033[32mrm\033[0m <file>         delete a file\n"
        "  \033[32mmv\033[0m <src> <dst>    rename/move a file\n"
        "  \033[32mcp\033[0m <src> <dst>    copy a file\n"
        "  \033[32mcd\033[0m [path]         change directory (default: /sdcard)\n"
        "  \033[32mpwd\033[0m               print working directory\n"
        "  \033[32mmkdir\033[0m <path>      create directory\n"
        "  \033[32mrmdir\033[0m <path>      remove empty directory\n"
        "  \033[32mdf\033[0m                show SD card free space\n"
        "  \033[32msdtest\033[0m [s]        write, read back and compare on the SD card for s seconds (60); error counters\n"
        "  \033[32msdraw\033[0m <lba> [n]     n raw sectors of the card, read-only (forensics; adsb-sdimage.py)\n"
        "  \033[32msdreadcheck\033[0m [s]   read-only: do reads return the sector asked for, through every kind of buffer? (30 s)\n"
        "  \033[32msdwrites\033[0m [reset]  the writes to the card since boot, by region (FAT1, FAT2, data)\n"
        "  \033[32mmount\033[0m             mount SD card\n"
        "  \033[32munmount\033[0m           safely unmount SD card\n"
        "\n"
        "  \033[33m── Services ──\033[0m\n"
        "  \033[32madsb\033[0m [on|off|status]  ADS-B receiver control\n"
        "  \033[32madsb replay\033[0m <file>|stop  decode a recorded sample file (raw 8-bit I/Q); no argument: progress\n"
        "  \033[32madsb dec\033[0m [default|soft|fix2]  error correction: 1-bit only, + soft rescue, + soft rescue and 2-bit\n"
        "  \033[32madsb coh\033[0m [on|off]    coherent second look at frames that fail their CRC; no argument: show\n"
        "  \033[32msdr\033[0m [status]      developer: the dongle's tuning, and the recording or soak running\n"
        "  \033[32msdr tune\033[0m <freq> [rate <sps>] [gain <dB>]  developer: take the dongle from ADS-B and tune it (e.g. 1694.1M rate 2.4M)\n"
        "  \033[32msdr gain\033[0m <dB>      developer: tuner gain while tuned (nearest step)\n"
        "  \033[32msdr rec\033[0m <s> [name]  developer: raw 8-bit I/Q to /sdcard/iq/<name>_<freq>_<rate>_<utc>.cu8 (+ .txt)\n"
        "  \033[32msdr soak\033[0m <s>       developer: count samples for s seconds without writing (USB endurance)\n"
        "  \033[32msdr stop\033[0m | \033[32msdr adsb\033[0m  stop the recording or soak | give the dongle back to ADS-B\n"
        "  \033[32mdiag\033[0m [mark]       everything a field report needs, in one block; mark: restart its checks\n"
        "  \033[32mmeshy\033[0m [on|off|status|relay [on|off]|undecoded [on|off]]  Meshtastic radio; relay of received packets (default off); raw log of undecoded packets\n"
        "  \033[32mmeshy nodes\033[0m       nodes heard; [key] marks those that can be sent a direct message\n"
        "  \033[32mmeshy contacts\033[0m    MeshCore contacts: type, route, last heard, position, name\n"
        "  \033[32mmeshy dm\033[0m <node> <text>  encrypted direct message to one node (!1a2b3c4d or short name)\n"
        "  \033[32mmeshy key\033[0m         this device's public key, and the encryption self-test\n"
        "  \033[32mmeshy protocol\033[0m [meshtastic|meshcore]  which mesh the radio speaks (MeshCore: adverts, public channel, direct messages)\n"
        "  \033[32mmeshy mcnet\033[0m [<network>]  MeshCore network settings (us-ca, au-narrow, eu-uk-narrow, ...); no argument: list\n"
        "  \033[32musb\033[0m [status]          USB host status\n"
        "  \033[32mwifi\033[0m [on|off|status|list|scan|add <name> [pw]|remove <n>|prio <n> <pos>|use <n>|cycle]  WiFi and its saved networks\n"
        "  \033[32mmqtt\033[0m [on|off|status|server <h>|port <n>|user <u>|pass <p>|id <id>]\n"
        "\n"
        "  \033[33m── Info ──\033[0m\n"
        "  \033[32mstatus\033[0m            show receiver status\n"
        "  \033[32mversion\033[0m           show firmware version\n"
        "  \033[32mtime\033[0m              show time source status\n"
        "  \033[32mgain\033[0m [auto|<dB>|band [<low> <high>]|restart]  tuner gain control\n"
        "  \033[32mgain sweep\033[0m [secs|stop]  measure what each gain step yields\n"
        "\n"
        "  \033[33m── Config ──\033[0m\n"
        "  \033[32mtimezone\033[0m [auto|UTC±N|info|reload|builtin]  show/set TZ or table\n"
        "  \033[32mheartbeat\033[0m [on|off|5-255] show/set console heartbeat\n"
        "  \033[32mbaud\033[0m [<speed> [stay|next]|ok|probe]  console speed for this session (always starts at 115200)\n"
        "  \033[32mntp\033[0m [server] [poll_s]  show/set NTP config\n"
        "  \033[32mgps\033[0m [basic|strict]  show/set GPS time integrity mode\n"
        "\n"
        "  \033[33m── Meshtastic ──\033[0m\n"
        "  \033[32mmeshy_tx\033[0m <text>   send text message (broadcast)\n"
        "  \033[32mchannels\033[0m [list|reset|add|remove]  manage channels\n"
        "  \033[32midentity\033[0m [<long> [<short>]]  show/set node identity\n"
        "\n"
        "  \033[33m── Advanced ──\033[0m\n"
        "  \033[32mnvs\033[0m [list|dump|clear] [device|meshy|pki|all]  NVS management\n"
        "  \033[32mmsc\033[0m               enter USB Mass Storage mode (stops logging)\n"
        "  \033[32mcdc\033[0m               exit USB Mass Storage mode (resumes logging)\n"
        "  \033[32mwebapp\033[0m            dump built-in adsb_scope.htm to serial\n"
        "  \033[32mscreenshot\033[0m        save screen as PNG to SD card\n"
        "  \033[32mscreenshot send\033[0m   send last screenshot as base64 over serial\n"
        "  \033[32mui tap X Y\033[0m        touch the screen there (panel coordinates, as screenshots)\n"
        "  \033[32mui press X Y MS\033[0m   hold a touch there for MS\n"
        "  \033[32mui swipe X1 Y1 X2 Y2 [MS] [edge]\033[0m  drag; edge: as from the screen edge (back)\n"
        "  \033[32mui pinch X Y FROM TO [MS]\033[0m  two fingers from FROM to TO apart\n"
        "  \033[32mui shot\033[0m           screenshot and send it\n"
        "  \033[32mrecv\033[0m <path> <size>  receive file via base64 (used by webapp)\n"
        "  \033[32mverify_crc32\033[0m <path> <hex>  verify file CRC32 on SD card\n"
        "  \033[32mstat\033[0m <path>         show file size (for webapp pre-check)\n"
        "  \033[32mreboot\033[0m            software reset\n"
        "\n"
        "  Ctrl+C to escape from log mode to command mode\n"
        "  Relative paths resolve from cwd (default: /sdcard)\n"
        "\n"
    );
}

// ── wifi blackhole: a test aid for the MQTT link ────────────────────
// For s seconds the station's gateway is its own address: what it sends
// beyond the LAN waits for an ARP answer that never comes and is dropped,
// and nothing comes back, but the WiFi link, the IP address and every TCP
// connection stay up and no error reaches a socket - the connection that
// went dead without a FIN or a RST (a NAT that forgot it, an upstream
// outage), which the client can only find out from its own keepalive.
// (A gateway of 0.0.0.0, tried first, is not that: lwIP fails each send at
// once with a routing error, which the client sees at its next write.)
// Nothing outside the device changes, and the gateway comes back after s
// seconds (or `wifi blackhole 0`; a reboot or a new DHCP lease also
// restores it). Setting the gateway raises a GOT_IP event both ways, which
// makes the MQTT feeder resume - a real outage has no such event.
static ip4_addr_t s_bh_gw;
static struct netif *s_bh_netif;
static esp_timer_handle_t s_bh_timer;
static void bh_set(void *on) {      // in the TCP/IP thread
    if (on) {
        struct netif *n = netif_default;
        if (!n || s_bh_netif) return;
        s_bh_netif = n;
        s_bh_gw = *netif_ip4_gw(n);
        netif_set_gw(n, netif_ip4_addr(n));
    } else if (s_bh_netif) {
        // unless DHCP has set a gateway of its own meanwhile
        if (ip4_addr_cmp(netif_ip4_gw(s_bh_netif), netif_ip4_addr(s_bh_netif))) netif_set_gw(s_bh_netif, &s_bh_gw);
        s_bh_netif = NULL;
    }
}
static void bh_end(void *arg) {
    (void)arg;
    tcpip_callback(bh_set, NULL);
    ESP_LOGW(CONSOLE_TAG, "wifi blackhole: the gateway is back");
}
static void cmd_wifi_blackhole(const char *a_secs) {
    const int secs = a_secs ? atoi(a_secs) : -1;
    if (secs < 0 || secs > 3600) { printf("  usage: wifi blackhole <seconds>     (0 ends it now; at most 3600)\n"); return; }
    if (!s_bh_timer) {
        const esp_timer_create_args_t a = { .callback = bh_end, .name = "wifi_bh" };
        if (esp_timer_create(&a, &s_bh_timer) != ESP_OK) { printf("  wifi blackhole: no timer\n"); return; }
    }
    esp_timer_stop(s_bh_timer);
    if (secs == 0) { bh_end(NULL); printf("  wifi blackhole: ended\n"); return; }
    if (!netif_default) { printf("  wifi blackhole: no network interface up\n"); return; }
    tcpip_callback(bh_set, (void *)1);
    esp_timer_start_once(s_bh_timer, (uint64_t)secs * 1000000ULL);
    ESP_LOGW(CONSOLE_TAG, "wifi blackhole: for %d s the gateway is this device - traffic beyond the LAN goes nowhere, silently", secs);
}

// For a command that prints for seconds: console output waits for the UART
// in a loop, so a long listing keeps CPU 0 busy and IDLE0 out (the task
// watchdog). Every 50 ms of that, give the other tasks 5 ms. A 1-tick pause
// every 32 lines was tried on that card and the watchdog still fired.
static void console_breathe(void) {
    static int64_t last;
    const int64_t now = esp_timer_get_time();
    if (now - last < 50000) return;
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(5));
    last = esp_timer_get_time();
}

static void cmd_ls(const char *path) {
    char resolved[128];
    resolve_path(path && path[0] ? path : s_cwd, resolved, sizeof(resolved));

    DIR *dir = opendir(resolved);
    if (!dir) {
        printf("  error: cannot open %s: %s\n", resolved, strerror(errno));
        return;
    }

    printf("  \033[1m%s/\033[0m\n", resolved);

    struct dirent *entry;
    int count = 0;
    long long total_size = 0;

    while ((entry = readdir(dir)) != NULL) {
        // A big directory (one card has 3,000 boot_* folders) took 14 s
        // here and starved IDLE0 into the task watchdog: console output
        // waits for the UART in a loop (no driver), 4.5 ms a line at
        // 115200. Pause now and then, and skip the stat() for folders: the
        // FAT VFS fills d_type, and each stat() searches the directory again.
        console_breathe();
        if (entry->d_type == DT_DIR) {
            printf("  \033[34m%-32s\033[0m  <dir>\n", entry->d_name);
            count++;
            continue;
        }

        char fpath[384];
        snprintf(fpath, sizeof(fpath), "%s/%s", resolved, entry->d_name);

        struct stat st;
        if (stat(fpath, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                printf("  \033[34m%-32s\033[0m  <dir>\n", entry->d_name);
            } else {
                const char *unit = "B";
                float size = st.st_size;
                if (size > 1024*1024) { size /= 1024*1024; unit = "MB"; }
                else if (size > 1024) { size /= 1024; unit = "KB"; }
                printf("  %-32s  %8.1f %s\n", entry->d_name, size, unit);
                total_size += st.st_size;
            }
            count++;
        } else {
            printf("  %-32s  (stat failed)\n", entry->d_name);
            count++;
        }
    }
    closedir(dir);

    const char *tunit = "B";
    float tsize = total_size;
    if (tsize > 1024*1024) { tsize /= 1024*1024; tunit = "MB"; }
    else if (tsize > 1024) { tsize /= 1024; tunit = "KB"; }
    printf("  ─── %d entries, %.1f %s total\n", count, tsize, tunit);
}

static void cmd_cat(const char *path) {
    if (!path || !path[0]) { printf("  usage: cat <file>\n"); return; }

    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));

    FILE *f = fopen(resolved, "r");
    if (!f) {
        printf("  error: cannot open %s: %s\n", resolved, strerror(errno));
        return;
    }

    char buf[4096];
    size_t n, total = 0;
    int chunks = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        fwrite(buf, 1, n, stdout);
        total += n;
        // Yield every 8 chunks (~32KB) to let other tasks breathe
        if (++chunks % 8 == 0) {
            fflush(stdout);
            vTaskDelay(1);  // must be ≥1 tick to let IDLE feed WDT
        }
    }
    fflush(stdout);
    fclose(f);
    printf("\n");
}

static void cmd_head(const char *path, int n) {
    if (!path || !path[0]) { printf("  usage: head <file> [n]\n"); return; }

    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));

    FILE *f = fopen(resolved, "r");
    if (!f) {
        printf("  error: cannot open %s: %s\n", resolved, strerror(errno));
        return;
    }

    char line[512];
    int count = 0;
    while (count < n && fgets(line, sizeof(line), f)) {
        fputs(line, stdout);
        count++;
    }
    fclose(f);
    if (count == n) printf("  ─── (showing first %d lines)\n", n);
}

static void cmd_tail(const char *path, int n) {
    if (!path || !path[0]) { printf("  usage: tail <file> [n]\n"); return; }

    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));

    FILE *f = fopen(resolved, "r");
    if (!f) {
        printf("  error: cannot open %s: %s\n", resolved, strerror(errno));
        return;
    }

    // Count total lines
    char line[512];
    int total = 0;
    while (fgets(line, sizeof(line), f)) total++;

    // Seek back and print last n
    rewind(f);
    int skip = total > n ? total - n : 0;
    int cur = 0;
    while (fgets(line, sizeof(line), f)) {
        if (cur >= skip) fputs(line, stdout);
        cur++;
    }
    fclose(f);
    if (skip > 0) printf("  ─── (showing last %d of %d lines)\n", n, total);
}

static void cmd_rm(const char *path) {
    if (!path || !path[0]) { printf("  usage: rm <file>\n"); return; }

    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));

    if (remove(resolved) == 0) {
        printf("  deleted %s\n", resolved);
    } else {
        printf("  error: %s: %s\n", resolved, strerror(errno));
    }
}

static void cmd_mv(const char *src, const char *dst) {
    if (!src || !src[0] || !dst || !dst[0]) { printf("  usage: mv <src> <dst>\n"); return; }

    char rsrc[128], rdst[128];
    resolve_path(src, rsrc, sizeof(rsrc));
    resolve_path(dst, rdst, sizeof(rdst));

    if (rename(rsrc, rdst) == 0) {
        printf("  %s → %s\n", rsrc, rdst);
    } else {
        printf("  error: %s\n", strerror(errno));
    }
}

static void cmd_cp(const char *src, const char *dst) {
    if (!src || !src[0] || !dst || !dst[0]) { printf("  usage: cp <src> <dst>\n"); return; }

    char rsrc[128], rdst[128];
    resolve_path(src, rsrc, sizeof(rsrc));
    resolve_path(dst, rdst, sizeof(rdst));

    FILE *fin = fopen(rsrc, "rb");
    if (!fin) { printf("  error: cannot open %s: %s\n", rsrc, strerror(errno)); return; }

    FILE *fout = fopen(rdst, "wb");
    if (!fout) { printf("  error: cannot create %s: %s\n", rdst, strerror(errno)); fclose(fin); return; }

    char buf[4096];
    size_t n, total = 0;
    int chunks = 0;
    while ((n = fread(buf, 1, sizeof(buf), fin)) > 0) {
        fwrite(buf, 1, n, fout);
        total += n;
        if (++chunks % 8 == 0) vTaskDelay(1);
    }
    fclose(fin);
    fclose(fout);

    const char *unit = "B";
    float sz = total;
    if (sz > 1024*1024) { sz /= 1024*1024; unit = "MB"; }
    else if (sz > 1024) { sz /= 1024; unit = "KB"; }
    printf("  copied %.1f %s → %s\n", sz, unit, rdst);
}

// ---- sdtest: does what is written to the card read back the same? ----
// Writes a pseudo-random pattern (xorshift32 from the offset and a seed) to
// /sdcard/sdtest.bin (256 kB a pass) in 4 kB chunks, each under the SD lock,
// opening and closing the file for every chunk so that FAT and directory
// entries are written all the time too; then reads the whole file back and
// compares every byte. The other SD users (the
// ADS-B and Meshy logs) keep writing between chunks, as in normal use. Prints
// the counters of the ESP-IDF patch (PATCHES.md): sectors, retries and
// failures in the FAT layer, and SDHOST interrupts - the ESP-Hosted SDIO
// link to the WiFi co-processor, the suspected source of the trouble.
extern void diskio_sdmmc_get_stats(uint32_t *wr_sectors, uint32_t *rd_sectors,
                                   uint32_t *wr_retries, uint32_t *rd_retries,
                                   uint32_t *wr_fails,   uint32_t *rd_fails);
extern bool diskio_card_needs_reset(void);
extern void sdmmc_host_get_isr_stats(uint32_t *count, int64_t *last_us);

#define SDTEST_PATH   "/sdcard/sdtest.bin"
#define SDTEST_CHUNK  4096
#define SDTEST_FILE   (256 * 1024)

static uint32_t sdtest_word(uint32_t seed, uint32_t word_index) {
    uint32_t x = seed ^ (word_index * 0x9E3779B9u) ^ 0xA5A5A5A5u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return x ? x : 0x1u;
}
static void sdtest_fill(uint32_t *buf, uint32_t seed, uint32_t byte_off) {
    for (int i = 0; i < SDTEST_CHUNK / 4; i++) buf[i] = sdtest_word(seed, byte_off / 4 + (uint32_t)i);
}

typedef struct { uint32_t ws, rs, wr, rr, wf, rf, isr; } sdtest_ctr_t;
static sdtest_ctr_t sdtest_ctr(void) {
    sdtest_ctr_t c = {0};
    diskio_sdmmc_get_stats(&c.ws, &c.rs, &c.wr, &c.rr, &c.wf, &c.rf);
    int64_t last = 0;
    sdmmc_host_get_isr_stats(&c.isr, &last);
    return c;
}

static void cmd_sdtest(const char *arg) {
    int secs = arg && *arg ? atoi(arg) : 60;
    if (secs < 5) secs = 5;
    if (secs > 3600) secs = 3600;
    uint32_t *wbuf = heap_caps_malloc(SDTEST_CHUNK, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    uint32_t *rbuf = heap_caps_malloc(SDTEST_CHUNK, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!wbuf || !rbuf) { printf("  sdtest: no memory\n"); free(wbuf); free(rbuf); return; }
    const sdtest_ctr_t c0 = sdtest_ctr();
    const int64_t t0 = esp_timer_get_time(), t_end = t0 + (int64_t)secs * 1000000;
    uint32_t passes = 0, bytes_w = 0, bytes_r = 0, io_err = 0, bad_chunks = 0, bad_bytes = 0, busy = 0;
    long first_bad = -1;
    printf("  sdtest: %d s of write, read back and compare (%d kB a pass)...\n", secs, SDTEST_FILE / 1024);
    while (esp_timer_get_time() < t_end) {
        const uint32_t seed = esp_random();
        // write
        bool ok = true;
        for (uint32_t off = 0; off < SDTEST_FILE && ok; off += SDTEST_CHUNK) {
            sdtest_fill(wbuf, seed, off);
            if (!sd_io_take(5000)) { busy++; ok = false; break; }
            FILE *f = fopen(SDTEST_PATH, off == 0 ? "wb" : "r+b");
            if (f && fseek(f, (long)off, SEEK_SET) == 0 && fwrite(wbuf, 1, SDTEST_CHUNK, f) == SDTEST_CHUNK) bytes_w += SDTEST_CHUNK;
            else { io_err++; ok = false; }
            if (f && fclose(f) != 0) { io_err++; ok = false; }
            sd_io_give();
            vTaskDelay(pdMS_TO_TICKS(10));   // the SD transfers poll (PATCHES.md): leave the core to others
        }
        // read back and compare
        for (uint32_t off = 0; off < SDTEST_FILE && ok; off += SDTEST_CHUNK) {
            if (!sd_io_take(5000)) { busy++; break; }
            FILE *f = fopen(SDTEST_PATH, "rb");
            size_t got = 0;
            if (f && fseek(f, (long)off, SEEK_SET) == 0) got = fread(rbuf, 1, SDTEST_CHUNK, f);
            if (f) fclose(f);
            sd_io_give();
            if (got != SDTEST_CHUNK) { io_err++; break; }
            bytes_r += SDTEST_CHUNK;
            sdtest_fill(wbuf, seed, off);
            if (memcmp(wbuf, rbuf, SDTEST_CHUNK) != 0) {
                bad_chunks++;
                const uint8_t *a = (const uint8_t *)wbuf, *b = (const uint8_t *)rbuf;
                for (int i = 0; i < SDTEST_CHUNK; i++) if (a[i] != b[i]) {
                    if (first_bad < 0) {
                        first_bad = (long)(off + i);
                        printf("  sdtest: MISMATCH at byte %ld of pass %lu: wrote %02x, read %02x\n",
                               first_bad, (unsigned long)passes + 1, a[i], b[i]);
                    }
                    bad_bytes++;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (!ok) break;
        passes++;
    }
    const sdtest_ctr_t c1 = sdtest_ctr();
    const double el = (esp_timer_get_time() - t0) / 1e6;
    printf("  sdtest: %lu passes in %.1f s: %lu kB written, %lu kB read back (%.0f kB/s)\n",
           (unsigned long)passes, el, (unsigned long)(bytes_w / 1024), (unsigned long)(bytes_r / 1024),
           el > 0 ? (bytes_w + bytes_r) / 1024.0 / el : 0.0);
    printf("  sdtest: %s: %lu bad chunks, %lu bad bytes; %lu file errors, %lu times the card stayed busy 5 s\n",
           bad_chunks || io_err ? "FAILED" : "all read back the same",
           (unsigned long)bad_chunks, (unsigned long)bad_bytes, (unsigned long)io_err, (unsigned long)busy);
    printf("  FAT layer meanwhile (all users): %lu sectors written, %lu read; retries %lu write, %lu read; "
           "failures %lu write, %lu read%s\n",
           (unsigned long)(c1.ws - c0.ws), (unsigned long)(c1.rs - c0.rs), (unsigned long)(c1.wr - c0.wr),
           (unsigned long)(c1.rr - c0.rr), (unsigned long)(c1.wf - c0.wf), (unsigned long)(c1.rf - c0.rf),
           diskio_card_needs_reset() ? "; the card is marked for a power cycle" : "");
    printf("  SDHOST (WiFi link) interrupts meanwhile: %lu (%.0f/s)\n",
           (unsigned long)(c1.isr - c0.isr), el > 0 ? (c1.isr - c0.isr) / el : 0.0);
    // the SD driver's transfers once took their buffers from this heap
    printf("  Internal DMA heap now: %u bytes free, largest block %u, lowest since start %u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (sd_io_take(5000)) { remove(SDTEST_PATH); sd_io_give(); }
    free(wbuf); free(rbuf);
}

static void cmd_df(void) {
    FATFS *fs;
    DWORD fre_clust;
    if (f_getfree("0:", &fre_clust, &fs) != FR_OK) {
        printf("  error: cannot stat /sdcard\n");
        return;
    }

    unsigned long long total = (unsigned long long)(fs->n_fatent - 2) * fs->csize * 512;
    unsigned long long free_bytes = (unsigned long long)fre_clust * fs->csize * 512;
    unsigned long long used = total - free_bytes;

    printf("  /sdcard:\n");
    printf("    Total: %llu MB\n", total / (1024*1024));
    printf("    Used:  %llu MB\n", used  / (1024*1024));
    printf("    Free:  %llu MB\n", free_bytes / (1024*1024));
}

static void cmd_cd(const char *path) {
    if (!path || path[0] == '\0') {
        // cd with no args → go to /sdcard
        strncpy(s_cwd, "/sdcard", sizeof(s_cwd));
        printf("  %s\n", s_cwd);
        return;
    }
    char resolved[128];
    if (strcmp(path, "..") == 0) {
        // Go up one level
        char *last = strrchr(s_cwd, '/');
        if (last && last != s_cwd) {
            *last = '\0';
        } else {
            strncpy(s_cwd, "/", sizeof(s_cwd));
        }
        printf("  %s\n", s_cwd);
        return;
    }
    resolve_path(path, resolved, sizeof(resolved));
    struct stat st;
    if (stat(resolved, &st) != 0) {
        printf("  no such directory: %s\n", resolved);
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        printf("  not a directory: %s\n", resolved);
        return;
    }
    strncpy(s_cwd, resolved, sizeof(s_cwd));
    s_cwd[sizeof(s_cwd) - 1] = '\0';
    // Strip trailing slash (unless root)
    size_t len = strlen(s_cwd);
    if (len > 1 && s_cwd[len - 1] == '/') s_cwd[len - 1] = '\0';
    printf("  %s\n", s_cwd);
}

static void cmd_pwd(void) {
    printf("  %s\n", s_cwd);
}

static void cmd_mkdir(const char *path) {
    if (!path) { printf("  usage: mkdir <path>\n"); return; }
    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));
    if (mkdir(resolved, 0755) == 0) {
        printf("  created %s\n", resolved);
    } else {
        printf("  error: %s (%s)\n", resolved, strerror(errno));
    }
}

static void cmd_rmdir(const char *path) {
    if (!path) { printf("  usage: rmdir <path>\n"); return; }
    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));
    if (rmdir(resolved) == 0) {
        printf("  removed %s\n", resolved);
    } else {
        printf("  error: %s (%s)\n", resolved, strerror(errno));
    }
}

// ---------------------------------------------------------------------------
// Service control commands
// ---------------------------------------------------------------------------

// What the decoder's repair stages are set to and what they have done.
// Part of `adsb status` (and so of `diag`), and all of `adsb dec`.
static void print_decoder_status(void) {
    adsb_decoder_opts_t o;
    adsb_decoder_info_t di;
    char what[96];
    adsb_decoder_get(&o, &di);
    adsb_decoder_describe(&o, what, sizeof(what));
    printf("  Decoder:   %s%s\n", what,
           di.applied ? "" : " (asked for; the decoder takes it over when it next runs)");
    if (o.coh && di.applied && !di.coh_active)
        printf("             coherent look NOT running: it needs the 2.4 Msps demodulator and 9.6 kB of PSRAM\n");
    printf("  Repairs:   1-bit %lu, soft %lu, 2-bit %lu since the receiver started (refused: unknown address %lu, strict %lu)\n",
           (unsigned long)di.fix1, (unsigned long)di.soft, (unsigned long)di.fix2,
           (unsigned long)di.addr_refused, (unsigned long)di.strict_refused);
    printf("  Coherent:  %lu re-slices, %lu stopped early, %lu frames recovered (%lu of them with the soft rescue)\n",
           (unsigned long)di.coh_try, (unsigned long)di.coh_abort, (unsigned long)di.coh_ok,
           (unsigned long)di.coh_soft);
    if (di.stack_free)
        printf("             decoder task stack: %lu bytes never used\n", (unsigned long)di.stack_free);
}

// adsb dec [default|soft|fix2]   and   adsb coh [on|off]
static void cmd_adsb_decoder(const char *which, const char *arg) {
    adsb_decoder_opts_t o;
    adsb_decoder_get(&o, NULL);
    if (arg && strcmp(which, "coh") == 0 && (strcmp(arg, "on") == 0 || strcmp(arg, "off") == 0)) {
        o.coh = (strcmp(arg, "on") == 0);
    } else if (arg && strcmp(which, "dec") == 0 && strcmp(arg, "default") == 0) {
        o.fix2 = false; o.strict = false; o.known_addr = false; o.soft = 0;
    } else if (arg && strcmp(which, "dec") == 0 && strcmp(arg, "soft") == 0) {
        o.fix2 = false; o.strict = true; o.known_addr = true; o.soft = 8;
    } else if (arg && strcmp(which, "dec") == 0 && strcmp(arg, "fix2") == 0) {
        o.fix2 = true; o.strict = true; o.known_addr = true; o.soft = 8;
    } else if (arg) {
        printf("  usage: adsb dec [default|soft|fix2]   error correction: 1-bit only | + soft rescue | + soft rescue and 2-bit\n");
        printf("         adsb coh [on|off]              coherent second look at frames that fail their CRC\n");
        printf("         (not stored: a restart returns to the build's settings; docs/DECODER.md 5.7)\n");
        return;
    }
    if (arg) {
        adsb_decoder_set(&o);
        vTaskDelay(pdMS_TO_TICKS(50));   // the decoder takes it over between two runs
    }
    print_decoder_status();
    if (!arg) {
        printf("  Change:    adsb dec default|soft|fix2 ; adsb coh on|off  (not stored across a restart)\n");
    }
}

static void cmd_adsb(const char *subcmd) {
    extern adsb_stats_t adsb_get_stats(void);
    adsb_stats_t st = adsb_get_stats();

    if (!subcmd || strcmp(subcmd, "status") == 0) {
        extern bool adsb_is_stopped(void);
        bool host_stopped = adsb_is_stopped();
        printf("  ADS-B:     %s\n", st.rtlsdr_connected ? "running" :
                                     host_stopped ? "stopped (USB host down)" :
                                     st.rtlsdr_error ? "error" : "waiting for dongle");
        if (st.rtlsdr_connected) {
            printf("  Dongle:    %s\n", st.dongle_model);
            printf("  Gain:      %.1f dB (%s%s)\n", st.gain_tenths / 10.0,
                   st.gain_auto ? "adaptive" : "manual",
                   st.gain_sweep ? ", sweep running" : st.gain_auto ? (st.gain_phase == 1 ? ", converging" : ", steady") : "");
            if (st.gain_by_levels) {
                if (st.noise_counts > 0)
                    printf("  Levels:    noise %.1f counts (headroom %.0f dB)", st.noise_counts, st.headroom_db);
                else
                    printf("  Levels:    noise not measured yet");
                if (st.loud_share >= 0) printf(", %.0f%% of frames at full scale", st.loud_share * 100.0);
                printf(", %.2f%% of samples clipped\n", st.clip_share * 100.0);
            }
            printf("  Aircraft:  %d active\n", st.active_aircraft);
            printf("  Messages:  %lu total, %.1f/s\n",
                   (unsigned long)st.total_messages, st.msg_rate);
            printf("  Positions: %.1f/s\n", st.pos_rate);
            if (st.gain_by_levels)
                printf("  Squitters: %.1f%% lost of those seen (the error rate; `gain` explains)\n", st.crc_error_rate * 100.0);
            else
                printf("  CRC error: %.1f%%\n", st.crc_error_rate * 100.0);
            printf("  DF18:      %lu total, %lu in last min (decoded, not shown as aircraft)\n",
                   (unsigned long)st.df18_total, (unsigned long)st.df18_last_min);
            printf("             TIS-B %lu, ADS-R %lu, ADS-B non-transponder %lu, other %lu\n",
                   (unsigned long)st.df18_tisb, (unsigned long)st.df18_adsr,
                   (unsigned long)st.df18_adsb_nt, (unsigned long)st.df18_other);
            print_decoder_status();
            printf("  Decode:    %.1f%% of one core, peak %.1f%% (last 5 s; must stay under 100%% to keep up; 'top' shows all tasks)\n",
                   st.decode_load * 100.0, st.peak_decode_load * 100.0);
            printf("             of which SD log %.1f%%\n", st.sdlog_load * 100.0);
            printf("  Capture:   %.1f%% of air time decoded, lowest %.1f%% (USB delivered %.1f%%)\n",
                   st.capture * 100.0, st.min_capture * 100.0, st.usb_capture * 100.0);
            printf("  USB:       %lu transfers queued, endpoint ran dry %lu times\n",
                   (unsigned long)st.usb_xfers, (unsigned long)st.usb_starved);
            printf("  Ring:      %lu%% full now, %lu%% at most; %lu transfers dropped; %lu gaps passed to the decoder\n",
                   (unsigned long)st.ring_fill_pct, (unsigned long)st.ring_max_pct,
                   (unsigned long)st.ring_dropped, (unsigned long)st.stream_gaps);
#ifdef CONFIG_ESP_CONSOLE_UART_BAUDRATE
            printf("  Log:       %lu lines/s, %lu B/s written (console carries %lu B/s at %lu baud); dropped %lu, %lu in the last 5 s\n",
                   (unsigned long)st.log_lines_s, (unsigned long)st.log_bytes_s,
                   (unsigned long)(serial_console_baud() / 10), (unsigned long)serial_console_baud(),
                   (unsigned long)st.log_dropped, (unsigned long)st.log_dropped_win);
#else
            printf("  Log:       %lu lines/s, %lu B/s written; dropped %lu, %lu in the last 5 s\n",
                   (unsigned long)st.log_lines_s, (unsigned long)st.log_bytes_s,
                   (unsigned long)st.log_dropped, (unsigned long)st.log_dropped_win);
#endif
            if (st.farthest_dist_nm > 0)
                printf("  Max range: %.1f nm (%06lX)\n",
                       st.farthest_dist_nm, (unsigned long)st.farthest_icao);
            extern bool sd_log_is_active(void);
            printf("  SD log:    %s%s; %lu rows dropped since boot (the card busy or away for longer than its 128 kB ring)\n",
                   sd_log_is_active() ? "active" : "inactive",
                   sd_log_bus_failed() ? " *** SPI BUS FAILED ***" : "",
                   (unsigned long)st.sd_rows_dropped);
        }
    } else if (strcmp(subcmd, "on") == 0) {
        extern bool adsb_is_stopped(void);
        if (!adsb_is_stopped()) {
            printf("  ADS-B USB host is already running\n");
        } else {
            printf("  Starting ADS-B USB host...\n");
            extern void adsb_start_cmd(void);
            adsb_start_cmd();
            printf("  ADS-B started — waiting for dongle\n");
        }
    } else if (strcmp(subcmd, "off") == 0) {
        extern bool adsb_is_stopped(void);
        if (adsb_is_stopped()) {
            printf("  ADS-B USB host is not running\n");
        } else {
            printf("  Stopping ADS-B USB host...\n");
            extern void adsb_stop_cmd(void);
            adsb_stop_cmd();
            printf("  ADS-B stopped. USB host shut down.\n");
        }
    } else {
        printf("  usage: adsb [on|off|status] | adsb dec [default|soft|fix2] | adsb coh [on|off] | adsb replay <file>|stop\n");
    }
}

static void cmd_meshy(const char *subcmd, const char *arg) {
    extern meshy_stats_t meshy_get_stats(void);
    meshy_stats_t st = meshy_get_stats();

    if (!subcmd || strcmp(subcmd, "status") == 0) {
        printf("  Meshy:     %s\n", st.running ? "running" : "stopped");
        {
            // Which mesh, and the settings it uses: each protocol has its own,
            // and the other's are kept but unused (the UI shows both).
            extern bool meshy_mc_active(void);
            extern uint32_t meshy_mc_node_num(void);
            extern const char *meshy_mc_preset_name(int i);
            extern void meshy_mc_preset_info(int i, uint32_t *freq_hz, uint32_t *bw_hz, uint8_t *sf);
            const bool mc = st.running ? meshy_mc_active() : g_settings.meshy_protocol == 1;
            if (mc) {
                uint32_t f = 0, bw = 0; uint8_t sf = 0;
                meshy_mc_preset_info(g_settings.meshcore_preset, &f, &bw, &sf);
                printf("  Protocol:  MeshCore, network %s (%.3f MHz, %.1f kHz, SF%u, CR 4/5)",
                       meshy_mc_preset_name(g_settings.meshcore_preset), f / 1e6, bw / 1e3, (unsigned)sf);
                if (st.running) printf(", this node !%08lx", (unsigned long)meshy_mc_node_num());
                printf("\n             (Meshtastic's region, preset and slot are not used)\n");
            } else {
                printf("  Protocol:  Meshtastic, region %s, preset %s, slot %s\n",
                       settings_region_name(g_settings.meshy_region), settings_preset_name(g_settings.meshy_preset),
                       g_settings.meshy_freq_slot ? "set" : "auto");
                printf("             (the MeshCore network, %s, is not used)\n",
                       meshy_mc_preset_name(g_settings.meshcore_preset));
            }
        }
        if (st.running) {
            printf("  Frequency: %.3f MHz\n", st.freq_mhz);
            printf("  Nodes:     %lu known\n", (unsigned long)st.known_nodes);
            printf("  RX:        %lu packets (%lu decoded, %lu more heard again), %lu refused for a bad CRC\n",
                   (unsigned long)st.rx_packets, (unsigned long)st.rx_decoded, (unsigned long)st.rx_duplicates,
                   (unsigned long)st.rx_crc_errors);
            printf("  TX:        %lu packets (%lu acknowledgements)\n", (unsigned long)st.tx_packets, (unsigned long)st.tx_acks);
            {
                extern bool meshy_mc_active(void);
                if (meshy_mc_active())
                    printf("  CAD:       %lu check(s) before sending: %lu found the channel busy, %lu unanswered\n",
                           (unsigned long)st.tx_cad_checks, (unsigned long)st.tx_cad_busy, (unsigned long)st.tx_cad_failed);
            }
            {
                extern void meshy_relay_stats(uint32_t *sent, uint32_t *yielded, uint32_t *dropped);
                extern bool meshy_get_log_undecoded(void);
                uint32_t rs = 0, ry = 0, rd = 0;
                meshy_relay_stats(&rs, &ry, &rd);
                if (!g_settings.meshy_rebroadcast) printf("  Relay:     off\n");
                else printf("  Relay:     on%s - %lu relayed, %lu left to others, %lu dropped\n",
                            g_settings.meshy_role == 1 ? " (but the role is ClientMute, which never relays)" : "",
                            (unsigned long)rs, (unsigned long)ry, (unsigned long)rd);
                if (meshy_get_log_undecoded()) printf("  Raw log:   on (packets that could not be decoded)\n");
            }
            extern bool meshy_sd_is_active(void);
            printf("  SD log:    %s%s\n",
                   meshy_sd_is_active() ? "active" : "inactive",
                   sd_log_bus_failed() ? " *** SPI BUS FAILED ***" : "");
        }
    } else if (strcmp(subcmd, "nodes") == 0) {
        static char nodes_buf[4096];
        int n = meshy_format_nodes(nodes_buf, sizeof(nodes_buf));
        printf("%s%s", nodes_buf, n ? "" : "\n");
        if (n) printf("  %d nodes. [key] = its public key is known, so it can be sent a direct message.\n", n);
    } else if (strcmp(subcmd, "contacts") == 0) {
        static char contacts_buf[64 * 128];
        int with_route = 0;
        int n = meshy_format_contacts(contacts_buf, sizeof(contacts_buf), &with_route);
        if (n == -1) printf("  MeshCore mode is off (meshy protocol meshcore); its contacts are listed here when it is on\n");
        else if (n == -2) printf("  No memory for the list\n");
        else if (n == 0) printf("  No MeshCore contacts yet: a node becomes one when its ADVERT is heard\n");
        else {
            printf("%s", contacts_buf);
            printf("  %d contact%s (%d with a direct route).\n", n, n == 1 ? "" : "s", with_route);
        }
    } else if (strcmp(subcmd, "key") == 0) {
        bool key_ok = false;
        uint8_t pub[32];
        int st2 = meshy_pkc_status(&key_ok, pub);
        printf("  Public key: ");
        for (int i = 0; i < 32; i++) printf("%02x", pub[i]);
        printf("\n  Key pair:   %s\n", st2 < 0 ? "not checked yet (start the radio)" :
               key_ok ? "consistent" : "PUBLIC KEY DOES NOT BELONG TO THE PRIVATE KEY");
        if (st2 < 0)       printf("  Self-test:  not run yet (start the radio)\n");
        else if (st2 == 0) printf("  Self-test:  passed\n");
        else               printf("  Self-test:  FAILED at step %d\n", st2);
    } else if (strcmp(subcmd, "dm") == 0) {
        // meshy dm <node> <text>: node is !1a2b3c4d, 1a2b3c4d or a short name
        char who[24] = "";
        const char *text = NULL;
        if (arg) {
            const char *sp = strchr(arg, ' ');
            size_t wl = sp ? (size_t)(sp - arg) : strlen(arg);
            if (wl < sizeof(who)) { memcpy(who, arg, wl); who[wl] = '\0'; }
            if (sp) { text = sp + 1; while (*text == ' ') text++; }
        }
        uint32_t node = 0;
        int found = who[0] ? meshy_find_node(who, &node) : 0;
        if (!who[0] || !text || !*text) {
            printf("  usage: meshy dm <node> <text>   node: !1a2b3c4d or a short name (see: meshy nodes)\n");
        } else if (found == 0) {
            printf("  No node \"%s\" has been heard since the radio started (see: meshy nodes)\n", who);
        } else if (found == 2) {
            printf("  More than one node has the short name \"%s\" - use the !number\n", who);
        } else {
            switch (meshy_send_dm(node, text)) {
                case MESHY_DM_QUEUED:       printf("  Direct message to !%08lx queued\n", (unsigned long)node); break;
                case MESHY_DM_NOT_RUNNING:  printf("  The radio is not running (meshy on)\n"); break;
                case MESHY_DM_UNKNOWN_NODE: printf("  That node has not been heard since the radio started\n"); break;
                case MESHY_DM_NO_KEY:       printf("  No public key for !%08lx yet - it arrives with that node's NodeInfo\n", (unsigned long)node); break;
                case MESHY_DM_NO_OWN_KEY:   printf("  This device has no key pair\n"); break;
                case MESHY_DM_TOO_LONG:     printf("  Too long: a direct message holds %d bytes\n",
                                                   g_settings.meshy_protocol == 1 ? MESHY_MC_MAX_TEXT : MESHY_DM_MAX_TEXT); break;
                default:                    printf("  The transmit queue is full - try again\n"); break;
            }
        }
    } else if (strcmp(subcmd, "relay") == 0) {
        if (arg && (strcmp(arg, "on") == 0 || strcmp(arg, "off") == 0)) {
            g_settings.meshy_rebroadcast = strcmp(arg, "on") == 0;
            g_settings_save_pending = true;
        }
        printf("  Relay (rebroadcast of received packets): %s\n", g_settings.meshy_rebroadcast ? "on" : "off");
        if (g_settings.meshy_rebroadcast && g_settings.meshy_role == 1) printf("  The role is ClientMute, which never relays.\n");
    } else if (strcmp(subcmd, "protocol") == 0) {
        // Which mesh the radio speaks. Takes effect at once (the radio restarts).
        int want = -1;
        if (arg && strcasecmp(arg, "meshtastic") == 0) want = 0;
        else if (arg && strcasecmp(arg, "meshcore") == 0) want = 1;
        else if (arg) printf("  usage: meshy protocol [meshtastic|meshcore]\n");
        if (want >= 0 && want != g_settings.meshy_protocol) {
            g_settings.meshy_protocol = (uint8_t)want;
            g_settings_save_pending = true;
            if (st.running) { extern void meshy_restart(void); meshy_restart(); }
        }
        printf("  Protocol: %s\n", g_settings.meshy_protocol == 1 ? "MeshCore" : "Meshtastic");
    } else if (strcmp(subcmd, "mcnet") == 0) {
        // The MeshCore network's frequency, bandwidth and spreading factor.
        extern int meshy_mc_preset_count(void);
        extern const char *meshy_mc_preset_name(int i);
        extern void meshy_mc_preset_info(int i, uint32_t *freq_hz, uint32_t *bw_hz, uint8_t *sf);
        int want = -1;
        for (int i = 0; arg && i < meshy_mc_preset_count(); i++)
            if (strcasecmp(arg, meshy_mc_preset_name(i)) == 0) want = i;
        if (arg && want < 0) printf("  No MeshCore network called \"%s\"\n", arg);
        if (want >= 0 && want != g_settings.meshcore_preset) {
            g_settings.meshcore_preset = (uint8_t)want;
            g_settings_save_pending = true;
            extern bool meshy_mc_active(void);
            if (st.running && meshy_mc_active()) { extern void meshy_restart(void); meshy_restart(); }
        }
        for (int i = 0; i < meshy_mc_preset_count(); i++) {
            uint32_t f = 0, bw = 0; uint8_t sf = 0;
            meshy_mc_preset_info(i, &f, &bw, &sf);
            printf("  %s %-13s %8.3f MHz  %6.1f kHz  SF%u\n", i == g_settings.meshcore_preset ? "*" : " ",
                   meshy_mc_preset_name(i), f / 1e6, bw / 1e3, sf);
        }
    } else if (strcmp(subcmd, "cad") == 0) {
        // Channel activity detection back to back, to see what it detects.
        unsigned long secs = arg ? strtoul(arg, NULL, 10) : 10;
        if (secs < 1 || secs > 600) secs = 10;
        uint32_t runs = 0, busy = 0, failed = 0;
        printf("  CAD for %lu s...\n", secs);
        fflush(stdout);
        if (!meshy_mc_cad_probe((uint32_t)secs, &runs, &busy, &failed))
            printf("  Only in MeshCore mode, with the radio running (meshy protocol meshcore)\n");
        else
            printf("  CAD: %lu checks, %lu found activity (%.1f%%), %lu unanswered\n", (unsigned long)runs,
                   (unsigned long)busy, runs ? 100.0 * busy / runs : 0.0, (unsigned long)failed);
    } else if (strcmp(subcmd, "undecoded") == 0) {
        extern void meshy_set_log_undecoded(bool on);
        extern bool meshy_get_log_undecoded(void);
        if (arg && (strcmp(arg, "on") == 0 || strcmp(arg, "off") == 0)) meshy_set_log_undecoded(strcmp(arg, "on") == 0);
        printf("  Raw log of packets that could not be decoded: %s (until the next reboot)\n", meshy_get_log_undecoded() ? "on" : "off");
    } else if (strcmp(subcmd, "on") == 0) {
        if (st.running) {
            printf("  Meshy is already running\n");
        } else {
            printf("  Starting Meshtastic radio...\n");
            extern bool meshy_start(void);
            if (meshy_start()) {
                printf("  Meshy started\n");
            } else {
                printf("  Failed to start Meshy — check SX1262 init\n");
            }
        }
    } else if (strcmp(subcmd, "off") == 0) {
        if (!st.running) {
            printf("  Meshy is not running\n");
        } else {
            printf("  Stopping Meshtastic radio...\n");
            extern void meshy_stop(void);
            meshy_stop();
            printf("  Meshy stopped\n");
        }
    } else {
        printf("  usage: meshy [on|off|status|nodes|key|dm <node> <text>|relay [on|off]|undecoded [on|off]|\n"
               "               protocol [meshtastic|meshcore]|mcnet [<network>]|cad [<seconds>]]\n");
    }
}

static void cmd_usb(const char *subcmd) {
    if (!subcmd || strcmp(subcmd, "status") == 0) {
        extern adsb_stats_t adsb_get_stats(void);
        extern bool adsb_is_stopped(void);
        adsb_stats_t st = adsb_get_stats();
        bool host_stopped = adsb_is_stopped();
        printf("  USB host:  %s\n", host_stopped ? "stopped" :
                                     st.rtlsdr_connected ? "device connected" :
                                     st.rtlsdr_error ? "error" : "running (no device)");
        if (st.rtlsdr_connected) {
            printf("  Device:    %s\n", st.dongle_model);
        }
        extern bool sd_msc_is_active_fn(void);
        printf("  MSC mode:  %s\n", sd_msc_is_active_fn() ? "active" : "inactive");
    } else {
        printf("  usage: usb [status]\n");
        printf("  (usb reset/power-cycle coming soon)\n");
    }
}

static void cmd_status(void) {
    printf("\n");
    printf("  \033[1mADS-B Receiver Status\033[0m\n");
    printf("  ─────────────────────\n");

    // Uptime
    int64_t uptime_us = esp_timer_get_time();
    int secs = (int)(uptime_us / 1000000);
    int hrs = secs / 3600; int mins = (secs % 3600) / 60; secs %= 60;
    printf("  Uptime:    %02d:%02d:%02d\n", hrs, mins, secs);

    // Memory
    printf("  Internal:  %u bytes free (largest=%u, min_ever=%u)\n",
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
        heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    printf("  DMA:       %u bytes free (largest=%u, min_ever=%u)\n",
        heap_caps_get_free_size(MALLOC_CAP_DMA),
        heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
        heap_caps_get_minimum_free_size(MALLOC_CAP_DMA));
    printf("  PSRAM:     %u bytes free\n", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

    // GPS
    receiver_pos_t rx = adsb_get_receiver_pos();
    if (rx.fix_valid) {
        printf("  GPS:       fix, %.4f%c %.4f%c, %d sats, HDOP %.1f\n",
            fabs(rx.lat), rx.lat >= 0 ? 'N' : 'S',
            fabs(rx.lon), rx.lon >= 0 ? 'E' : 'W',
            rx.sats, rx.hdop);
    } else {
        printf("  GPS:       no fix\n");
    }

    // RTL-SDR dongle
    adsb_stats_t st = adsb_get_stats();
    printf("  RTL-SDR:   %s\n", st.dongle_model);

    printf("\n");
}

// `top`: per-task CPU use over a one-second window, largest first. 100% is
// one core fully busy; IDLE0 / IDLE1 are the unused share of each core.
#if CONFIG_FREERTOS_USE_TRACE_FACILITY && CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
static void cmd_top(void) {
    UBaseType_t cap = uxTaskGetNumberOfTasks() + 8;
    TaskStatus_t *a = (TaskStatus_t *)malloc(cap * sizeof(TaskStatus_t));
    TaskStatus_t *b = (TaskStatus_t *)malloc(cap * sizeof(TaskStatus_t));
    uint8_t *done = (uint8_t *)calloc(cap, 1);
    configRUN_TIME_COUNTER_TYPE ta = 0, tb = 0;
    if (!a || !b || !done) {
        printf("  top: out of memory\n");
        free(a); free(b); free(done);
        return;
    }
    UBaseType_t na = uxTaskGetSystemState(a, cap, &ta);
    vTaskDelay(pdMS_TO_TICKS(1000));
    UBaseType_t nb = uxTaskGetSystemState(b, cap, &tb);
    configRUN_TIME_COUNTER_TYPE elapsed = tb - ta;
    if (na == 0 || nb == 0 || elapsed == 0) {
        printf("  top: no data (task count changed during the sample; try again)\n");
        free(a); free(b); free(done);
        return;
    }
    printf("  CPU use over 1 s, as %% of one core (2 cores at %d MHz)\n", CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
    printf("  %-18s %4s %4s %7s %12s\n", "task", "core", "prio", "cpu", "stack free");
    for (UBaseType_t k = 0; k < nb; k++) {
        int best = -1;
        uint64_t best_d = 0;
        for (UBaseType_t i = 0; i < nb; i++) {
            if (done[i]) continue;
            uint64_t d = 0;
            for (UBaseType_t j = 0; j < na; j++) {
                if (a[j].xTaskNumber == b[i].xTaskNumber) {
                    d = (uint64_t)(configRUN_TIME_COUNTER_TYPE)(b[i].ulRunTimeCounter - a[j].ulRunTimeCounter);
                    break;
                }
            }
            if (best < 0 || d > best_d) { best = (int)i; best_d = d; }
        }
        done[best] = 1;
        unsigned permille = (unsigned)((best_d * 1000ULL) / (uint64_t)elapsed);
        char core[12] = "-";
#if CONFIG_FREERTOS_VTASKLIST_INCLUDE_COREID
        if (b[best].xCoreID == tskNO_AFFINITY) snprintf(core, sizeof(core), "any");
        else snprintf(core, sizeof(core), "%d", (int)b[best].xCoreID);
#endif
        // the least free stack the task has had since it started, in bytes
        // (StackType_t is a byte on this port)
        printf("  %-18s %4s %4u %5u.%u%% %10u B\n", b[best].pcTaskName, core,
               (unsigned)b[best].uxCurrentPriority, permille / 10, permille % 10,
               (unsigned)(b[best].usStackHighWaterMark * sizeof(StackType_t)));
    }
    free(a); free(b); free(done);
    extern void ondemand_tasks_print(void);
    ondemand_tasks_print();
}
#else
static void cmd_top(void) {
    printf("  top: FreeRTOS run-time stats are not enabled in this build\n");
}
#endif

static void cmd_version(void) {
    const esp_app_desc_t *app = esp_app_get_description();
    // Print in the same format as ESP-IDF boot log so the scope's
    // existing parser picks it up without any special handling.
    printf("App version:      %s\n", app->version);
    printf("Compile time:     %s %s\n", app->date, app->time);
    printf("IDF version:      %s\n", app->idf_ver);
}

// ---------------------------------------------------------------------------
// NVS management
// ---------------------------------------------------------------------------

static const char *nvs_ns_device = SETTINGS_NVS_NAMESPACE;
static const char *nvs_ns_meshy  = MESHY_CH_NVS_NAMESPACE;

static const char *nvs_resolve_namespace(const char *name) {
    if (!name) return NULL;
    if (strcmp(name, "device") == 0) return nvs_ns_device;
    if (strcmp(name, "meshy") == 0)  return nvs_ns_meshy;
    return NULL;
}

static void nvs_list_keys(const char *ns_name, const char *ns_label) {
    printf("  \033[1m%s\033[0m (namespace: \"%s\")\n", ns_label, ns_name);

    nvs_iterator_t it = NULL;
    esp_err_t err = nvs_entry_find("nvs", ns_name, NVS_TYPE_ANY, &it);
    if (err == ESP_ERR_NVS_NOT_FOUND || !it) {
        printf("    (empty)\n");
        return;
    }
    if (err != ESP_OK) {
        printf("    error: 0x%x\n", err);
        return;
    }

    int count = 0;
    while (it) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);

        const char *type_str = "?";
        switch (info.type) {
            case NVS_TYPE_U8:   type_str = "u8";   break;
            case NVS_TYPE_I8:   type_str = "i8";   break;
            case NVS_TYPE_U16:  type_str = "u16";  break;
            case NVS_TYPE_I16:  type_str = "i16";  break;
            case NVS_TYPE_U32:  type_str = "u32";  break;
            case NVS_TYPE_I32:  type_str = "i32";  break;
            case NVS_TYPE_U64:  type_str = "u64";  break;
            case NVS_TYPE_I64:  type_str = "i64";  break;
            case NVS_TYPE_STR:  type_str = "str";  break;
            case NVS_TYPE_BLOB: type_str = "blob"; break;
            default: break;
        }
        printf("    %-16s  %s\n", info.key, type_str);
        count++;

        err = nvs_entry_next(&it);
        if (err != ESP_OK) break;
    }
    nvs_release_iterator(it);
    printf("    (%d key%s)\n", count, count == 1 ? "" : "s");
}

static void nvs_dump_blob(const char *ns_name, const char *ns_label, const char *key) {
    nvs_handle_t nvs;
    if (nvs_open(ns_name, NVS_READONLY, &nvs) != ESP_OK) {
        printf("  Failed to open namespace \"%s\"\n", ns_name);
        return;
    }

    size_t len = 0;
    if (nvs_get_blob(nvs, key, NULL, &len) != ESP_OK || len == 0) {
        printf("  No blob \"%s\" in %s\n", key, ns_label);
        nvs_close(nvs);
        return;
    }

    // Read onto stack (blobs are < 1KB)
    uint8_t buf[512];
    size_t read_len = len < sizeof(buf) ? len : sizeof(buf);
    if (nvs_get_blob(nvs, key, buf, &read_len) != ESP_OK) {
        printf("  Failed to read blob\n");
        nvs_close(nvs);
        return;
    }
    nvs_close(nvs);

    printf("  \033[1m%s\033[0m: \"%s\" (%zu bytes)\n", ns_label, key, read_len);
    for (size_t i = 0; i < read_len; i += 16) {
        printf("  %04x: ", (unsigned)i);
        for (size_t j = 0; j < 16; j++) {
            if (i + j < read_len)
                printf("%02x ", buf[i + j]);
            else
                printf("   ");
        }
        printf(" ");
        for (size_t j = 0; j < 16 && (i + j) < read_len; j++) {
            uint8_t c = buf[i + j];
            printf("%c", (c >= 0x20 && c < 0x7f) ? c : '.');
        }
        printf("\n");
    }
    if (len > sizeof(buf)) {
        printf("  ... (truncated, %zu total)\n", len);
    }
}

static void cmd_nvs(const char *subcmd, const char *target) {
    if (!subcmd) {
        printf(
            "\n"
            "  \033[1mNVS Management\033[0m\n"
            "\n"
            "  \033[32mnvs list\033[0m [device|meshy]   list keys in namespace(s)\n"
            "  \033[32mnvs dump\033[0m [device|meshy]   hex dump settings blob\n"
            "  \033[32mnvs clear device\033[0m          reset device settings to defaults\n"
            "  \033[32mnvs clear meshy\033[0m           clear Meshy identity + channels (keeps PKI)\n"
            "  \033[32mnvs clear pki\033[0m             clear PKI keypair (new key on reboot)\n"
            "  \033[32mnvs clear all\033[0m             factory reset everything\n"
            "\n"
            "  Namespaces:\n"
            "    device  = \"%s\"  (display, radio, timezone, etc.)\n"
            "    meshy   = \"%s\"  (identity, channels, PKI keypair)\n"
            "\n",
            nvs_ns_device, nvs_ns_meshy
        );
        return;
    }

    // ── nvs list ──
    if (strcmp(subcmd, "list") == 0) {
        if (!target || strcmp(target, "device") == 0) {
            nvs_list_keys(nvs_ns_device, "Device Settings");
        }
        if (!target || strcmp(target, "meshy") == 0) {
            nvs_list_keys(nvs_ns_meshy, "Meshy Settings");
        }
        if (target && !nvs_resolve_namespace(target)) {
            printf("  Unknown namespace: \"%s\" (use device or meshy)\n", target);
        }
        return;
    }

    // ── nvs dump ──
    if (strcmp(subcmd, "dump") == 0) {
        if (!target || strcmp(target, "device") == 0) {
            nvs_dump_blob(nvs_ns_device, "Device Settings", "cfg");
        }
        if (!target || strcmp(target, "meshy") == 0) {
            nvs_dump_blob(nvs_ns_meshy, "Meshy Settings", MESHY_CH_NVS_KEY);
        }
        if (target && !nvs_resolve_namespace(target)) {
            printf("  Unknown namespace: \"%s\" (use device or meshy)\n", target);
        }
        return;
    }

    // ── nvs clear ──
    if (strcmp(subcmd, "clear") == 0) {
        if (!target) {
            printf("  Usage: nvs clear [device|meshy|pki|all]\n");
            return;
        }

        if (strcmp(target, "device") == 0) {
            settings_reset();
            printf("  Device settings reset to defaults.\n");
            printf("  (takes effect immediately, saved on next settings_save_if_pending cycle)\n");

        } else if (strcmp(target, "meshy") == 0) {
            // Preserve PKI across the clear
            uint8_t saved_priv[32] = {0}, saved_pub[32] = {0};
            uint8_t saved_valid = 0;
            if (g_meshy_channels.pki_valid) {
                memcpy(saved_priv, g_meshy_channels.pki_private_key, 32);
                memcpy(saved_pub, g_meshy_channels.pki_public_key, 32);
                saved_valid = g_meshy_channels.pki_valid;
            }

            // Erase NVS
            nvs_handle_t nvs;
            if (nvs_open(nvs_ns_meshy, NVS_READWRITE, &nvs) == ESP_OK) {
                nvs_erase_all(nvs);
                nvs_commit(nvs);
                nvs_close(nvs);
            }

            // Rebuild with PKI preserved
            memset(&g_meshy_channels, 0, sizeof(g_meshy_channels));
            if (saved_valid) {
                memcpy(g_meshy_channels.pki_private_key, saved_priv, 32);
                memcpy(g_meshy_channels.pki_public_key, saved_pub, 32);
                g_meshy_channels.pki_valid = saved_valid;
            }
            memset(saved_priv, 0, sizeof(saved_priv));
            meshy_channels_save();
            printf("  Meshy identity + channels cleared (PKI keypair preserved).\n");
            printf("  New identity will be generated on reboot.\n");

        } else if (strcmp(target, "pki") == 0) {
            memset(g_meshy_channels.pki_private_key, 0, sizeof(g_meshy_channels.pki_private_key));
            memset(g_meshy_channels.pki_public_key, 0, sizeof(g_meshy_channels.pki_public_key));
            g_meshy_channels.pki_valid = 0;
            meshy_channels_save();
            printf("  PKI keypair cleared. New key generated on reboot.\n");
            printf("  Other Meshtastic nodes will need to re-learn your public key.\n");

        } else if (strcmp(target, "all") == 0) {
            // Device settings
            settings_reset();

            // Meshy: full erase
            nvs_handle_t nvs;
            if (nvs_open(nvs_ns_meshy, NVS_READWRITE, &nvs) == ESP_OK) {
                nvs_erase_all(nvs);
                nvs_commit(nvs);
                nvs_close(nvs);
            }
            memset(&g_meshy_channels, 0, sizeof(g_meshy_channels));
            printf("  Full factory reset. All settings, identity, and PKI cleared.\n");
            printf("  Reboot to apply: type 'reboot'\n");

        } else {
            printf("  Unknown target: \"%s\" (use device, meshy, pki, or all)\n", target);
        }
        return;
    }

    printf("  Unknown subcommand: \"%s\" (type 'nvs' for help)\n", subcmd);
}

// ---------------------------------------------------------------------------
// File receive via base64 (used by webapp to upload files to SD card)
// ---------------------------------------------------------------------------
// Protocol (per chunk):
//   Webapp sends: recv <path> <total_size>
//   Firmware:     RECV_READY <current_offset>
//   Webapp sends: base64 lines (76 chars each)
//   Webapp sends: empty line (end of base64 data)
//   Webapp sends: CHUNK_CRC32 <hex>\n
//   Firmware:     RECV_CHUNK <new_offset>   (chunk OK)
//           or:   RECV_DONE <final_offset>  (transfer complete)
//           or:   RECV_ERR crc_mismatch ... (webapp retries)
//           or:   RECV_ERR <description>    (fatal)
//   Webapp sends: log\n                     (return to log mode)
//
// sd_io (SPI bus mutex) is held ONLY during file I/O — not while blocking
// on stdin.  DMA fence applied around all SD operations (#18235).
// Entire chunk is buffered in PSRAM and CRC32-verified before writing.
// ---------------------------------------------------------------------------

// ── CRC32 (IEEE 802.3, polynomial 0xEDB88320) ───────────────────────

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320 : 0);
    }
    return crc;
}
#define CRC32_INIT      0xFFFFFFFF
#define CRC32_FINAL(c)  ((c) ^ 0xFFFFFFFF)

// ── Base64 decode ────────────────────────────────────────────────────

static const int8_t b64d[256] = {
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
    52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
    -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
    15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
    -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
    41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
    -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
};

// Decode base64 string, returns decoded byte count.
static size_t base64_decode(const char *in, size_t in_len, uint8_t *out) {
    size_t o = 0;
    for (size_t i = 0; i + 3 < in_len; i += 4) {
        int8_t a = b64d[(uint8_t)in[i]];
        int8_t b = b64d[(uint8_t)in[i+1]];
        int8_t c = b64d[(uint8_t)in[i+2]];
        int8_t d = b64d[(uint8_t)in[i+3]];
        if (a < 0 || b < 0) break;
        out[o++] = (a << 2) | (b >> 4);
        if (c >= 0) out[o++] = ((b & 0xF) << 4) | (c >> 2);
        if (d >= 0) out[o++] = ((c & 0x3) << 6) | d;
    }
    return o;
}

// ── Helpers ──────────────────────────────────────────────────────────

// Create parent directories recursively (like mkdir -p).
static void mkdir_p(const char *path) {
    char tmp[128];
    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';
    char *last_slash = strrchr(tmp, '/');
    if (!last_slash || last_slash == tmp) return;
    *last_slash = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

// ── Buffered serial reader for recv ──────────────────────────────────
// Reads from stdin in large batches (512 bytes) to drain the USB FIFO
// fast enough to prevent overflow at USB-JTAG speeds (12 Mbps+).
// Reading 1 byte at a time with processing between reads can't keep up;
// the USB RX FIFO overflows and bytes are silently lost, causing CRC
// mismatches on large transfers.
//
// The read buffer persists across recv_read_line() calls so data
// spanning line boundaries is not lost.

// ── Buffered serial reader for recv ──────────────────────────────────
// Debug counters for transfer diagnostics
static int      s_recv_spins = 0;      // times we spun (data recent)
static int      s_recv_yields = 0;     // times we yielded (no data)
static int      s_recv_reads = 0;      // successful read() calls
static int      s_recv_max_gap_us = 0; // longest gap between reads

#define RECV_RX_BUF_SIZE  512
static uint8_t  s_recv_rx_buf[RECV_RX_BUF_SIZE];
static int      s_recv_rx_pos = 0;   // next byte to consume
static int      s_recv_rx_len = 0;   // valid bytes in buffer

// Reset the read buffer (call at start of each recv command)
static void recv_rx_reset(void) {
    s_recv_rx_pos = 0;
    s_recv_rx_len = 0;
}

// Read one line from stdin with timeout.  Returns line length (0 for
// empty line), -1 for timeout.  Strips CR, terminates on LF.
// Yields periodically to prevent task watchdog starvation.
#define RECV_TIMEOUT_US  10000000LL   // 10s no-data timeout
static int recv_read_line(char *buf, int buf_size, int64_t timeout_us) {
    int pos = 0;
    int64_t last_data = esp_timer_get_time();

    while (1) {
        // Refill batch buffer if empty
        if (s_recv_rx_pos >= s_recv_rx_len) {
            int n = read(STDIN_FILENO, s_recv_rx_buf, RECV_RX_BUF_SIZE);
            if (n <= 0) {
                if ((esp_timer_get_time() - last_data) > timeout_us) return -1;
                // Log actual read errors (not just "no data available")
                if (n < 0 && errno != EAGAIN && errno != 0) {
                    printf("[recv] read() err: n=%d errno=%d (%s)\n",
                           n, errno, strerror(errno));
                    fflush(stdout);
                }
                // If we received data recently (within 125ms), spin —
                // the ring buffer refills in microseconds during active
                // USB transfer.  A full 32KB chunk transfers in ~35ms.
                // 125ms covers chunk + JS event loop gaps between batches.
                if ((esp_timer_get_time() - last_data) < 125000) {
                    s_recv_spins++;
                    continue;  // spin — data flowing
                }
                s_recv_yields++;
                vTaskDelay(1);  // yield — sender paused
                continue;
            }
            s_recv_reads++;
            console_link_heard(&s_link, esp_timer_get_time());   // an upload keeps a fast link up
            int gap = (int)(esp_timer_get_time() - last_data);
            if (gap > s_recv_max_gap_us) s_recv_max_gap_us = gap;
            s_recv_rx_pos = 0;
            s_recv_rx_len = n;
            last_data = esp_timer_get_time();
        }

        // Process bytes from the batch buffer
        while (s_recv_rx_pos < s_recv_rx_len) {
            uint8_t ch = s_recv_rx_buf[s_recv_rx_pos++];

            if (ch == '\r') continue;
            if (ch == '\n') {
                buf[pos] = '\0';
                return pos;
            }
            if (pos < buf_size - 1) {
                buf[pos++] = (char)ch;
            }
        }
    }
}

// ── Chunk buffer (PSRAM, lazy allocated) ─────────────────────────────

#define RECV_CHUNK_BUF_SIZE  (128 * 1024)  // 128KB — room for ~96KB chunks
static uint8_t *s_recv_chunk_buf = NULL;

// Persistent state for resume across chunks
static char    s_recv_path[128] = {0};
static size_t  s_recv_total = 0;

// ── recv command ─────────────────────────────────────────────────────

static void cmd_recv(const char *path, const char *size_str) {
    if (!path || !size_str) {
        printf("  usage: recv <path> <total_size>\n");
        return;
    }

    // Clear any stale data in the batch read buffer from prior commands
    recv_rx_reset();

    // Lazy-allocate chunk buffer in PSRAM
    if (!s_recv_chunk_buf) {
        s_recv_chunk_buf = (uint8_t *)heap_caps_malloc(
            RECV_CHUNK_BUF_SIZE, MALLOC_CAP_SPIRAM);
        if (!s_recv_chunk_buf) {
            printf("RECV_ERR out of memory (need %d bytes PSRAM)\n",
                   RECV_CHUNK_BUF_SIZE);
            return;
        }
    }

    // Resolve path
    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));

    size_t total = (size_t)strtoul(size_str, NULL, 10);
    if (total == 0) {
        printf("RECV_ERR invalid size\n");
        return;
    }

    strncpy(s_recv_path, resolved, sizeof(s_recv_path) - 1);
    s_recv_path[sizeof(s_recv_path) - 1] = '\0';
    s_recv_total = total;

    // Create parent directories
    if (!sd_io_take(5000)) { printf("RECV_ERR sd card busy\n"); return; }
    mkdir_p(resolved);

    // Determine offset from actual file on disk (survives reboots)
    struct stat st;
    size_t offset = 0;
    if (stat(resolved, &st) == 0 && st.st_size > 0 && (size_t)st.st_size < total) {
        offset = (size_t)st.st_size;  // resume
    }

    // Open file
    FILE *f;
    if (offset > 0) {
        f = fopen(resolved, "ab");  // append for resume
    } else {
        f = fopen(resolved, "wb");  // truncate for new/re-upload
    }
    sd_io_give();

    if (!f) {
        int e = errno;
        printf("RECV_ERR cannot open %s: %s\n", resolved, strerror(e));
        return;
    }

    // Flush all pending TX before signaling ready.  The USB Serial JTAG
    // shares one endpoint for TX and RX — heavy TX output (e.g. 142
    // buffered log lines replayed on Ctrl+C) can starve RX handling in
    // the ISR, causing incoming base64 data to be dropped.  A brief
    // delay after fflush lets the USB TX buffer drain completely.
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(20));

    // Drain any stale RX bytes (echoed chars, newlines) before
    // signaling ready — ensures Phase 1 sees clean base64 data.
    recv_rx_reset();
    {
        char drain_buf[128];
        while (read(STDIN_FILENO, drain_buf, sizeof(drain_buf)) > 0) {}
    }

    // Hold sd_io through the entire serial transfer (Phase 1 + Phase 2).
    // This doesn't protect SD I/O — it prevents other tasks (ADS-B,
    // Meshy) from doing 20-30ms SD flushes that preempt our read loop
    // long enough to overflow the 12KB USB ring buffer. Their rows wait in
    // their rings and buffers (the ADS-B log's writer task, the Meshtastic
    // log), not in the decoder, and are written between chunks.
    bool held_sd_io = sd_io_take(5000);

    // Temporarily raise our priority to 5. The console is pinned to core 0
    // (serial_console_init), away from the decoder on core 1; the USB host
    // task on core 0 runs at 12, above this.
    // Restore after Phase 2.
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    UBaseType_t saved_prio = uxTaskPriorityGet(self);
    vTaskPrioritySet(self, 5);

    printf("RECV_READY %lu\n", (unsigned long)offset);
    fflush(stdout);

    // ── Phase 0: Optional CHUNK header ──
    // v1.1 senders send "CHUNK <expected_bytes>\n" before base64 data.
    // v1 senders send base64 immediately.  We detect which by checking
    // if the first line starts with "CHUNK " — base64 lines never do
    // (space is not in the base64 alphabet).
    static char line_buf[128];
    static uint8_t decode_buf[96];  // 76 base64 chars → max 57 bytes
    int32_t expected_chunk_size = -1;  // -1 = not declared (v1 sender)
    size_t chunk_pos = 0;
    int line_count = 0;
    bool error = false;
    bool reached_empty_line = false;
    s_recv_spins = 0;
    s_recv_yields = 0;
    s_recv_reads = 0;
    s_recv_max_gap_us = 0;
    int64_t phase1_start = esp_timer_get_time();

    // Read first line — could be CHUNK header or first base64 line
    int first_len = recv_read_line(line_buf, sizeof(line_buf), RECV_TIMEOUT_US);
    if (first_len < 0) {
        printf("RECV_ERR timeout\n");
        fflush(stdout);
        error = true;
    } else if (first_len == 0) {
        // Empty chunk — no data at all
        reached_empty_line = true;
    } else if (strncmp(line_buf, "CHUNK ", 6) == 0) {
        // v1.1 header: parse expected decoded byte count
        expected_chunk_size = (int32_t)strtoul(line_buf + 6, NULL, 10);
        if (expected_chunk_size <= 0 || expected_chunk_size > (int32_t)RECV_CHUNK_BUF_SIZE) {
            printf("RECV_ERR bad CHUNK size %ld\n", (long)expected_chunk_size);
            fflush(stdout);
            expected_chunk_size = -1;  // ignore, proceed as v1
        }
    } else {
        // v1 sender — first line is base64 data, decode it now
        line_count++;
        size_t decoded = base64_decode(line_buf, first_len, decode_buf);
        if (decoded > 0 && chunk_pos + decoded <= RECV_CHUNK_BUF_SIZE) {
            memcpy(s_recv_chunk_buf + chunk_pos, decode_buf, decoded);
            chunk_pos += decoded;
        }
    }

    // ── Phase 1: Read base64 data into chunk buffer ──
    // sd_io is held — prevents other tasks from doing SD flushes that
    // preempt our read loop and overflow the USB ring buffer.
    if (!error && !reached_empty_line) {
    while (1) {
        int line_len = recv_read_line(line_buf, sizeof(line_buf), RECV_TIMEOUT_US);
        if (line_len < 0) {
            if (!error) {
                printf("RECV_ERR timeout\n");
                fflush(stdout);
            }
            error = true;
            break;
        }
        if (line_len == 0) {
            reached_empty_line = true;
            break;  // empty line = end of base64 data
        }
        line_count++;

        // If we've already hit an error (e.g. buffer overflow), keep
        // reading lines until the empty line to drain the stream, but
        // don't process them.
        if (error) continue;

        // Decode base64 line
        size_t decoded = base64_decode(line_buf, line_len, decode_buf);
        if (decoded == 0) continue;

        // Append to chunk buffer
        if (chunk_pos + decoded > RECV_CHUNK_BUF_SIZE) {
            printf("RECV_ERR chunk too large (>%d bytes)\n", RECV_CHUNK_BUF_SIZE);
            fflush(stdout);
            error = true;
            continue;  // keep draining until empty line
        }
        memcpy(s_recv_chunk_buf + chunk_pos, decode_buf, decoded);
        chunk_pos += decoded;
    }
    }

    // Check for truncation (v1.1: CHUNK header declared expected size)
    bool truncated = false;
    if (expected_chunk_size > 0 && !error && reached_empty_line &&
        (int32_t)chunk_pos != expected_chunk_size) {
        truncated = true;
        printf("RECV_ERR truncated expected=%ld got=%lu\n",
               (long)expected_chunk_size, (unsigned long)chunk_pos);
        fflush(stdout);
    }

    // ── Drain: if we broke out before the empty line (timeout), consume
    // remaining data so the serial stream isn't poisoned.
    int64_t phase1_elapsed = (esp_timer_get_time() - phase1_start) / 1000;
    printf("[recv] phase1: %lu bytes, %d lines, empty=%d, err=%d, %lldms",
           (unsigned long)chunk_pos, line_count, reached_empty_line, error,
           (long long)phase1_elapsed);
    if (expected_chunk_size > 0)
        printf(", expect=%ld", (long)expected_chunk_size);
    printf("\n");
    printf("[recv] reads=%d spins=%d yields=%d max_gap=%dus\n",
           s_recv_reads, s_recv_spins, s_recv_yields, s_recv_max_gap_us);
    fflush(stdout);
    if (!reached_empty_line) {
        while (1) {
            int line_len = recv_read_line(line_buf, sizeof(line_buf), RECV_TIMEOUT_US);
            if (line_len < 0) break;   // timeout — nothing more coming
            if (line_len == 0) {
                reached_empty_line = true;
                break;
            }
        }
    }

    // ── Phase 2: Read and verify CHUNK_CRC32 (mandatory) ──
    // The webapp always sends CHUNK_CRC32 after the empty line.
    // We must read it even on error to keep the serial stream clean.
    // Skip any extra empty lines between the data and CHUNK_CRC32 —
    // terminals and paste buffers may insert additional newlines.
    uint32_t expected_crc = 0;
    bool has_crc = false;
    if (reached_empty_line) {
        // Read lines until we get a non-empty one (the CRC) or timeout.
        // Skip up to 16 extra empty lines (paste formatting artifacts).
        int empty_skipped = 0;
        while (empty_skipped < 16) {
            int crc_line_len = recv_read_line(line_buf, sizeof(line_buf), RECV_TIMEOUT_US);
            if (crc_line_len < 0) {
                printf("[recv] phase2: timeout (skipped %d empties)\n", empty_skipped);
                fflush(stdout);
                break;
            }
            if (crc_line_len == 0) { empty_skipped++; continue; }
            printf("[recv] phase2: '%.50s' (len=%d, skip=%d)\n",
                   line_buf, crc_line_len, empty_skipped);
            fflush(stdout);
            // Got a non-empty line — check if it's CHUNK_CRC32
            if (strncmp(line_buf, "CHUNK_CRC32 ", 12) == 0) {
                expected_crc = (uint32_t)strtoul(line_buf + 12, NULL, 16);
                has_crc = true;
            }
            break;  // either way, we're done looking
        }
    }

    // ── At this point the serial stream is fully drained for this chunk.
    // Safe to return on any error — no leftover data to poison commands.
    // Release sd_io so ADS-B/Meshy can flush while we handle errors or
    // do the Phase 3 write (which takes sd_io again as needed).
    if (held_sd_io) sd_io_give();
    vTaskPrioritySet(self, saved_prio);

    // Close file and bail on Phase 1 errors (timeout, buffer overflow)
    if (error) {
        if (sd_io_take(5000)) {
            fclose(f);
            sd_io_give();
        } else {
            fclose(f);
        }
        return;
    }

    // Bail on truncation (v1.1: CHUNK header size mismatch)
    // The RECV_ERR was already printed above — stream is drained, just close.
    if (truncated) {
        if (sd_io_take(5000)) {
            fclose(f);
            sd_io_give();
        } else {
            fclose(f);
        }
        return;
    }

    // Verify CRC32
    if (!has_crc) {
        printf("RECV_ERR no CHUNK_CRC32 received\n");
        fflush(stdout);
        if (sd_io_take(5000)) {
            fclose(f);
            sd_io_give();
        } else {
            fclose(f);
        }
        return;
    }

    uint32_t actual_crc = CRC32_FINAL(
        crc32_update(CRC32_INIT, s_recv_chunk_buf, chunk_pos));

    if (actual_crc != expected_crc) {
        printf("RECV_ERR crc_mismatch expected=%08lX actual=%08lX\n",
               (unsigned long)expected_crc, (unsigned long)actual_crc);
        fflush(stdout);
        // Don't write — webapp will retry this chunk
        if (sd_io_take(5000)) {
            fclose(f);
            sd_io_give();
        } else {
            fclose(f);
        }
        return;
    }

    // ── Phase 3: CRC verified — write chunk to file ──
    if (!sd_io_take(5000)) {
        printf("RECV_ERR sd card busy during write\n");
        fflush(stdout);
        fclose(f);
        return;
    }

    size_t written = fwrite(s_recv_chunk_buf, 1, chunk_pos, f);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    sd_io_give();

    if (written != chunk_pos) {
        printf("RECV_ERR write failed: wrote %lu of %lu bytes\n",
               (unsigned long)written, (unsigned long)chunk_pos);
        fflush(stdout);
        return;
    }

    offset += chunk_pos;

    if (offset >= total) {
        printf("RECV_DONE %lu\n", (unsigned long)offset);
        fflush(stdout);
        ESP_LOGI(CONSOLE_TAG, "File received: %s (%lu bytes, CRC32 verified)",
                 s_recv_path, (unsigned long)offset);
        s_recv_path[0] = '\0';
        s_recv_total = 0;
    } else {
        printf("RECV_CHUNK %lu\n", (unsigned long)offset);
        fflush(stdout);
    }
}

// ── sdraw: read the card's raw sectors (read-only) ───────────────────
// sdraw <lba> [count]   count sectors (512 bytes) from <lba>, at most 4096;
// <lba> counts from the start of the card, not of the partition.
// For forensics of a damaged card without a card reader: nothing is written,
// FatFs is not used (sdmmc_read_sectors, under the SD lock, a chunk at a
// time). Output, one line a sector, for a script (adsb-sdimage.py):
//   SDRAW BEGIN <lba> <count>
//   S <lba> <crc32> <base64 of the 512 bytes>    a sector with data
//   Z <lba>                                     a sector of zeros
//   E <lba> <esp_err>                           a sector that could not be read
//   SDRAW END <lba> <count> <errors>
// The CRC-32 (zlib's) is of the 512 bytes, so a garbled line is told from
// what is on the card.
extern sdmmc_card_t *sd_card_handle;
static const char sdraw_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void sdraw_b64_line(const uint8_t *in, size_t n, char *out) {
    size_t o = 0, i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (uint32_t)in[i + 1] << 8 | in[i + 2];
        out[o++] = sdraw_b64[v >> 18 & 63]; out[o++] = sdraw_b64[v >> 12 & 63];
        out[o++] = sdraw_b64[v >> 6 & 63];  out[o++] = sdraw_b64[v & 63];
    }
    if (i < n) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0);
        out[o++] = sdraw_b64[v >> 18 & 63]; out[o++] = sdraw_b64[v >> 12 & 63];
        out[o++] = i + 1 < n ? sdraw_b64[v >> 6 & 63] : '=';
        out[o++] = '=';
    }
    out[o] = '\0';
}
static void cmd_sdraw(const char *a_lba, const char *a_count) {
    if (!a_lba) { printf("  usage: sdraw <lba> [count]   (read-only; see the source for the output)\n"); return; }
    if (!sd_card_handle) { printf("  sdraw: no card mounted\n"); return; }
    const uint32_t lba = (uint32_t)strtoul(a_lba, NULL, 0);
    uint32_t count = a_count ? (uint32_t)strtoul(a_count, NULL, 0) : 1;
    if (count == 0 || count > 4096) { printf("  sdraw: count is 1 to 4096\n"); return; }
    const uint32_t card_sectors = (uint32_t)sd_card_handle->csd.capacity;
    if (lba >= card_sectors || count > card_sectors - lba) {
        printf("  sdraw: the card has %lu sectors\n", (unsigned long)card_sectors); return;
    }
    enum { CHUNK = 8 };
    uint8_t *buf = heap_caps_malloc(CHUNK * 512, MALLOC_CAP_SPIRAM);
    char *line = heap_caps_malloc(700, MALLOC_CAP_SPIRAM);
    if (!buf || !line) { printf("  sdraw: no memory\n"); free(buf); free(line); return; }
    printf("SDRAW BEGIN %lu %lu\n", (unsigned long)lba, (unsigned long)count);
    uint32_t errors = 0;
    for (uint32_t done = 0; done < count; ) {
        const uint32_t n = count - done < CHUNK ? count - done : CHUNK;
        esp_err_t err = ESP_ERR_TIMEOUT;
        if (sd_io_take(5000)) {
            err = sdmmc_read_sectors(sd_card_handle, buf, lba + done, n);
            sd_io_give();
        }
        for (uint32_t k = 0; k < n; k++) {
            const uint32_t at = lba + done + k;
            if (err != ESP_OK) { printf("E %lu 0x%x\n", (unsigned long)at, err); errors++; continue; }
            const uint8_t *sec = buf + k * 512;
            bool zero = true;
            for (int j = 0; j < 512; j++) if (sec[j]) { zero = false; break; }
            if (zero) { printf("Z %lu\n", (unsigned long)at); continue; }
            sdraw_b64_line(sec, 512, line);
            printf("S %lu %08lx %s\n", (unsigned long)at,
                   (unsigned long)CRC32_FINAL(crc32_update(CRC32_INIT, sec, 512)), line);
        }
        done += n;
        if ((done & 63) == 0) vTaskDelay(1);     // the polling SD driver: let IDLE0 run
    }
    printf("SDRAW END %lu %lu %lu\n", (unsigned long)lba, (unsigned long)count, (unsigned long)errors);
    free(buf); free(line);
}

// ── The FAT32 layout of the card, for the SD diagnostics (read-only) ──
// Card-absolute sector numbers. Reads the MBR, then the partition's boot
// sector (a card formatted without a partition table has the boot sector
// at 0). dma: a 512-byte DMA buffer; under the SD lock.
typedef struct {
    uint32_t part;     // the boot sector
    uint32_t fat1;     // first sector of FAT1
    uint32_t fatsz;    // sectors per FAT
    uint8_t  nfats;
    uint8_t  spc;      // sectors per cluster
    uint32_t data0;    // first sector of cluster 2
    uint32_t root;     // the root directory's first cluster
} sd_layout_t;
static esp_err_t sd_layout_read(uint8_t *dma, sd_layout_t *L) {
    memset(L, 0, sizeof(*L));
    esp_err_t err = sdmmc_read_sectors(sd_card_handle, dma, 0, 1);
    if (err == ESP_OK && dma[0] != 0xEB && dma[0] != 0xE9) {
        for (int i = 0; i < 4; i++) {
            const uint8_t *e = dma + 446 + 16 * i;
            if (e[4] == 0x0B || e[4] == 0x0C) { memcpy(&L->part, e + 8, 4); break; }
        }
        err = sdmmc_read_sectors(sd_card_handle, dma, L->part, 1);
    }
    if (err != ESP_OK) return err;
    if (dma[510] != 0x55 || dma[511] != 0xAA || dma[13] == 0 || dma[16] == 0) return ESP_ERR_INVALID_RESPONSE;
    uint16_t rsv; memcpy(&rsv, dma + 14, 2);
    memcpy(&L->fatsz, dma + 36, 4); memcpy(&L->root, dma + 44, 4);
    if (L->fatsz == 0) return ESP_ERR_INVALID_RESPONSE;   // FAT12/16: no 32-bit FAT size, no root cluster
    L->spc = dma[13]; L->nfats = dma[16];
    L->fat1 = L->part + rsv;
    L->data0 = L->fat1 + (uint32_t)L->nfats * L->fatsz;
    return ESP_OK;
}

// ── sdwrites: the writes to the card since boot (a diagnostic) ──────
// Every sdmmc_write_sectors call - FatFs, USB mass storage - passes through
// here (the link wraps it, main/CMakeLists.txt). The first SDW_LOG are kept
// with their time; `sdwrites` lists them by region (reserved area, FAT1,
// FAT2, data cluster), so that what a boot or a setting writes to the card
// can be seen, not guessed. `sdwrites reset` starts again.
#define SDW_LOG 128
typedef struct { uint32_t lba; uint16_t n; uint16_t err; uint32_t ms; } sdw_ent_t;
static sdw_ent_t s_sdw_log[SDW_LOG];
static uint32_t s_sdw_calls, s_sdw_sectors, s_sdw_errors;
static portMUX_TYPE s_sdw_mux = portMUX_INITIALIZER_UNLOCKED;
esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t start, size_t n);
esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t *card, const void *src, size_t start, size_t n) {
    const esp_err_t err = __real_sdmmc_write_sectors(card, src, start, n);
    const uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000);
    portENTER_CRITICAL_SAFE(&s_sdw_mux);
    if (s_sdw_calls < SDW_LOG)
        s_sdw_log[s_sdw_calls] = (sdw_ent_t){ (uint32_t)start, (uint16_t)(n > 0xFFFF ? 0xFFFF : n), (uint16_t)err, ms };
    s_sdw_calls++;
    s_sdw_sectors += n;
    if (err != ESP_OK) s_sdw_errors++;
    portEXIT_CRITICAL_SAFE(&s_sdw_mux);
    return err;
}
static void cmd_sdwrites(const char *arg) {
    if (arg && strcmp(arg, "reset") == 0) {
        portENTER_CRITICAL(&s_sdw_mux);
        s_sdw_calls = s_sdw_sectors = s_sdw_errors = 0;
        portEXIT_CRITICAL(&s_sdw_mux);
        printf("  sdwrites: counting from now\n");
        return;
    }
    if (!sd_card_handle) { printf("  sdwrites: no card mounted\n"); return; }
    sdw_ent_t *log = heap_caps_malloc(sizeof(s_sdw_log), MALLOC_CAP_SPIRAM);
    uint8_t *dma = heap_caps_aligned_alloc(64, 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!log || !dma) { printf("  sdwrites: no memory\n"); goto out; }
    portENTER_CRITICAL(&s_sdw_mux);
    const uint32_t calls = s_sdw_calls, sectors = s_sdw_sectors, errors = s_sdw_errors;
    memcpy(log, s_sdw_log, sizeof(s_sdw_log));
    portEXIT_CRITICAL(&s_sdw_mux);
    sd_layout_t L;
    if (!sd_io_take(5000)) { printf("  sdwrites: SD busy\n"); goto out; }
    const esp_err_t lerr = sd_layout_read(dma, &L);
    sd_io_give();
    printf("  sdwrites: %lu writes, %lu sectors, %lu failed, since %s\n", (unsigned long)calls,
           (unsigned long)sectors, (unsigned long)errors, "boot or the last `sdwrites reset`");
    if (lerr != ESP_OK) printf("  (no FAT32 layout: 0x%x - regions not named)\n", lerr);
    else printf("  layout: boot sector %lu, FAT1 %lu, FAT2 %lu (%lu sectors each), cluster 2 at %lu, %u sectors a cluster\n",
                (unsigned long)L.part, (unsigned long)L.fat1, (unsigned long)(L.fat1 + L.fatsz), (unsigned long)L.fatsz,
                (unsigned long)L.data0, L.spc);
    uint32_t n_rsv = 0, n_fat[2] = {0}, n_data = 0;
    const uint32_t shown = calls < SDW_LOG ? calls : SDW_LOG;
    for (uint32_t i = 0; i < shown; i++) {
        const sdw_ent_t *e = &log[i];
        char where[64];
        if (lerr != ESP_OK) snprintf(where, sizeof(where), "-");
        else if (e->lba < L.part) { snprintf(where, sizeof(where), "before the partition (MBR)"); n_rsv++; }
        else if (e->lba < L.fat1) { snprintf(where, sizeof(where), "reserved +%lu", (unsigned long)(e->lba - L.part)); n_rsv++; }
        else if (e->lba < L.data0) {
            const uint32_t k = (e->lba - L.fat1) / L.fatsz, off = (e->lba - L.fat1) % L.fatsz;
            snprintf(where, sizeof(where), "FAT%lu sector %lu (clusters %lu-)", (unsigned long)k + 1,
                     (unsigned long)off, (unsigned long)off * 128);
            if (k < 2) n_fat[k]++;
        } else {
            snprintf(where, sizeof(where), "cluster %lu +%lu", (unsigned long)(2 + (e->lba - L.data0) / L.spc),
                     (unsigned long)((e->lba - L.data0) % L.spc));
            n_data++;
        }
        printf("  %4lu  %8lu.%03lu s  sector %10lu x%-3u  %s%s\n", (unsigned long)i + 1,
               (unsigned long)(e->ms / 1000), (unsigned long)(e->ms % 1000), (unsigned long)e->lba, e->n, where,
               e->err ? "  FAILED" : "");
        console_breathe();
    }
    if (lerr == ESP_OK)
        printf("  of the %lu listed: %lu reserved area, %lu FAT1, %lu FAT2, %lu data%s\n", (unsigned long)shown,
               (unsigned long)n_rsv, (unsigned long)n_fat[0], (unsigned long)n_fat[1], (unsigned long)n_data,
               calls > SDW_LOG ? " (only the first are kept)" : "");
out:
    heap_caps_free(log);
    heap_caps_free(dma);
}

// ── sdreadcheck: does a read return the sector asked for? (read-only) ──
// sdreadcheck [s]   for s seconds (30): reads the first 256 sectors of FAT1
// and the root directory's first cluster twice into an internal DMA buffer
// (the reference), then alternates a read of random sectors elsewhere on the
// card ("noise", 1-8 sectors) with a re-read of a random reference sector,
// each into one of three kinds of buffer - internal DMA (read in place),
// PSRAM aligned to the cache line (read through sdspi's block buffer),
// PSRAM misaligned by 4 (through sdmmc_cmd's bounce buffer) - and compares
// it with the reference. Nothing is written, so any difference is the read
// path returning the wrong data; whether the wrong data is the noise sector
// read just before is printed too (data crossing from one read to the next,
// what a corrupted card examined in 2026-12 suggested: log rows in FAT
// sectors).
#define SDRC_TARGETS 288
static void cmd_sdreadcheck(const char *a_secs) {
    if (!sd_card_handle) { printf("  sdreadcheck: no card mounted\n"); return; }
    const int secs = a_secs ? atoi(a_secs) : 30;
    const uint32_t card_sectors = (uint32_t)sd_card_handle->csd.capacity;
    uint8_t *dma = heap_caps_aligned_alloc(64, 8 * 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    uint8_t *ps  = heap_caps_aligned_alloc(128, 8 * 512 + 128, MALLOC_CAP_SPIRAM);
    uint32_t *lba = heap_caps_malloc(SDRC_TARGETS * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    uint32_t *ref = heap_caps_malloc(SDRC_TARGETS * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    uint8_t *last_noise = heap_caps_malloc(8 * 512, MALLOC_CAP_SPIRAM);
    if (!dma || !ps || !lba || !ref || !last_noise) { printf("  sdreadcheck: no memory\n"); goto out; }
    // where the FAT and the root directory are
    sd_layout_t L;
    if (!sd_io_take(5000)) { printf("  sdreadcheck: SD busy\n"); goto out; }
    esp_err_t err = sd_layout_read(dma, &L);
    sd_io_give();
    if (err != ESP_OK) { printf("  sdreadcheck: no FAT32 boot sector (0x%x)\n", err); goto out; }
    const uint32_t part = L.part, root = L.root, fat1 = L.fat1, data0 = L.data0;
    const uint8_t spc = L.spc;
    for (int i = 0; i < 256; i++) lba[i] = fat1 + (uint32_t)i;
    for (int i = 256; i < SDRC_TARGETS; i++) lba[i] = data0 + (root - 2) * spc + (uint32_t)(i - 256) % spc;
    // the reference, twice
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < SDRC_TARGETS; i++) {
            if (!sd_io_take(5000)) { printf("  sdreadcheck: SD busy\n"); goto out; }
            err = sdmmc_read_sectors(sd_card_handle, dma, lba[i], 1);
            sd_io_give();
            if (err != ESP_OK) { printf("  sdreadcheck: reference read of %lu failed (0x%x)\n", (unsigned long)lba[i], err); goto out; }
            const uint32_t c = CRC32_FINAL(crc32_update(CRC32_INIT, dma, 512));
            if (pass == 0) ref[i] = c;
            else if (ref[i] != c) printf("  sdreadcheck: REFERENCE DIFFERS on the second read of sector %lu (%08lx, %08lx)\n",
                                         (unsigned long)lba[i], (unsigned long)ref[i], (unsigned long)c);
        }
        vTaskDelay(1);
    }
    printf("  sdreadcheck: %d s; FAT at %lu, root at %lu; %d reference sectors, 3 kinds of buffer...\n",
           secs, (unsigned long)fat1, (unsigned long)(data0 + (root - 2) * spc), SDRC_TARGETS);
    static const char *kind_name[3] = { "internal DMA", "PSRAM aligned", "PSRAM +4" };
    uint32_t reads[3] = {0}, bad[3] = {0}, crossed = 0, errors = 0, n_noise = 0;
    const int64_t end = esp_timer_get_time() + (int64_t)secs * 1000000;
    while (esp_timer_get_time() < end) {
        // noise: 1-8 sectors somewhere else on the card
        const uint32_t nn = 1 + esp_random() % 8;
        const uint32_t nl = part + esp_random() % (card_sectors - part - 8);
        const int nk = esp_random() % 3;
        uint8_t *nb = nk == 0 ? dma : nk == 1 ? ps : ps + 4;
        if (!sd_io_take(5000)) continue;
        err = sdmmc_read_sectors(sd_card_handle, nb, nl, nn);
        sd_io_give();
        if (err != ESP_OK) { errors++; continue; }
        memcpy(last_noise, nb, nn * 512);
        n_noise = nn;
        // a reference sector
        const int t = esp_random() % SDRC_TARGETS;
        const int k = esp_random() % 3;
        uint8_t *b = k == 0 ? dma : k == 1 ? ps : ps + 4;
        memset(b, 0xA5, 512);
        if (!sd_io_take(5000)) continue;
        err = sdmmc_read_sectors(sd_card_handle, b, lba[t], 1);
        sd_io_give();
        if (err != ESP_OK) { errors++; continue; }
        reads[k]++;
        const uint32_t c = CRC32_FINAL(crc32_update(CRC32_INIT, b, 512));
        if (c != ref[t]) {
            bad[k]++;
            bool cross = false;
            for (uint32_t j = 0; j < n_noise; j++) if (!memcmp(b, last_noise + j * 512, 512)) cross = true;
            if (cross) crossed++;
            if (bad[0] + bad[1] + bad[2] <= 10)
                printf("  sdreadcheck: MISMATCH sector %lu into %s: %08lx, expected %08lx%s; first bytes %02x %02x %02x %02x %02x %02x %02x %02x\n",
                       (unsigned long)lba[t], kind_name[k], (unsigned long)c, (unsigned long)ref[t],
                       cross ? " - it is the noise sector read just before" : "",
                       b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
        }
        if (((reads[0] + reads[1] + reads[2]) & 63) == 0) vTaskDelay(1);
    }
    printf("  sdreadcheck: %lu reads compared (%lu internal DMA, %lu PSRAM aligned, %lu PSRAM +4): "
           "%lu wrong (%lu, %lu, %lu), %lu of them the previous read's data; %lu read errors\n",
           (unsigned long)(reads[0] + reads[1] + reads[2]), (unsigned long)reads[0], (unsigned long)reads[1], (unsigned long)reads[2],
           (unsigned long)(bad[0] + bad[1] + bad[2]), (unsigned long)bad[0], (unsigned long)bad[1], (unsigned long)bad[2],
           (unsigned long)crossed, (unsigned long)errors);
out:
    free(dma); free(ps); free(lba); free(ref); free(last_noise);
}

// ── verify_crc32 command ─────────────────────────────────────────────

static void cmd_verify_crc32(const char *path, const char *expected_hex) {
    if (!path || !expected_hex) {
        printf("  usage: verify_crc32 <path> <expected_hex>\n");
        return;
    }

    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));

    uint32_t expected = (uint32_t)strtoul(expected_hex, NULL, 16);

    if (!sd_io_take(5000)) {
        printf("VERIFY_ERR sd card busy\n");
        return;
    }

    FILE *f = fopen(resolved, "rb");

    if (!f) {
        int e = errno;
        sd_io_give();
        printf("VERIFY_ERR cannot open %s: %s\n", resolved, strerror(e));
        return;
    }

    // Read file in 4KB chunks, computing CRC32 incrementally.
    // Hold sd_io for the entire read — this is a verification pass,
    // not a long blocking operation (27MB ≈ 2–5s at SPI speeds).
    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    printf("VERIFY_START %s (%ld bytes)\n", resolved, file_size);
    fflush(stdout);
    int64_t verify_start = esp_timer_get_time();

    uint8_t read_buf[4096];
    uint32_t crc = CRC32_INIT;
    size_t total_read = 0;
    int64_t last_progress = esp_timer_get_time();

    while (1) {
        size_t got = fread(read_buf, 1, sizeof(read_buf), f);

        if (got == 0) break;
        crc = crc32_update(crc, read_buf, got);
        total_read += got;

        // Yield every 32 reads (~128KB) to feed task watchdog
        if ((total_read % (32 * sizeof(read_buf))) == 0) {
            vTaskDelay(1);
        }

        // Progress every ~10 seconds
        int64_t now = esp_timer_get_time();
        if ((now - last_progress) >= 10000000LL) {
            int pct = (file_size > 0) ? (int)((int64_t)total_read * 100 / file_size) : 0;
            printf("VERIFY_PROGRESS %d%% (%lu / %ld bytes)\n",
                   pct, (unsigned long)total_read, file_size);
            fflush(stdout);
            last_progress = now;
        }
    }

    fclose(f);
    sd_io_give();

    uint32_t actual = CRC32_FINAL(crc);
    int elapsed_s = (int)((esp_timer_get_time() - verify_start) / 1000000LL);

    if (actual == expected) {
        printf("VERIFY_OK %ld bytes in %ds\n", file_size, elapsed_s);
    } else {
        printf("VERIFY_FAIL actual=%08lX expected=%08lX (%ld bytes in %ds)\n",
               (unsigned long)actual, (unsigned long)expected, file_size, elapsed_s);
    }
    fflush(stdout);
}

static void cmd_stat(const char *path) {
    if (!path) { printf("  usage: stat <path>\n"); return; }
    char resolved[128];
    resolve_path(path, resolved, sizeof(resolved));
    struct stat st;
    if (stat(resolved, &st) == 0) {
        // Read first 16 bytes as hex for version/magic check
        char hex[33] = {0};
        FILE *f = fopen(resolved, "rb");
        if (f) {
            uint8_t hdr[16];
            size_t got = fread(hdr, 1, sizeof(hdr), f);
            fclose(f);
            for (size_t i = 0; i < got; i++) {
                sprintf(hex + i * 2, "%02x", hdr[i]);
            }
        }
        printf("STAT %ld %s %s\n", (long)st.st_size, hex, resolved);
    } else {
        printf("STAT -1 - %s\n", resolved);
    }
}

// ---------------------------------------------------------------------------
// diag – one block with everything a field report needs – and adsb replay
// ---------------------------------------------------------------------------

static void dispatch_command(char *line);

// Counted by the task watchdog's interrupt handler each time a watched
// task (the idle tasks) has not run for the watchdog period.
static volatile uint32_t s_task_wdt_fired = 0;
void IRAM_ATTR esp_task_wdt_isr_user_handler(void) {
    s_task_wdt_fired++;
}

static const char *reset_reason_name(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON:   return "power on";
        case ESP_RST_EXT:       return "reset pin";
        case ESP_RST_SW:        return "software restart";
        case ESP_RST_PANIC:     return "crash (panic)";
        case ESP_RST_INT_WDT:   return "interrupt watchdog";
        case ESP_RST_TASK_WDT:  return "task watchdog";
        case ESP_RST_WDT:       return "other watchdog";
        case ESP_RST_DEEPSLEEP: return "wake from deep sleep";
        case ESP_RST_BROWNOUT:  return "brownout";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "unknown";
    }
}

// Pass criteria as proposed in docs/ROADMAP-AVIATION.md 5.0. They are
// evaluated over the time since `diag mark` (or a replay, or boot).
#define DIAG_MIN_CAPTURE_PCT  99.0
#define DIAG_MAX_DECODE_PCT   80.0
#define DIAG_MIN_OBSERVE_S    3600

static mqtt_feeder_stats_t s_diag_mqtt_mark;   // MQTT counters at the last `diag mark`

static const char *verdict(bool pass) { return pass ? "PASS" : "FAIL"; }

static void diag_checks(void) {
    extern adsb_stats_t adsb_get_stats(void);
    adsb_stats_t st = adsb_get_stats();
    mqtt_feeder_stats_t ms;
    mqtt_feeder_get_stats(&ms);
    uint32_t age = st.mark_age_s;
    printf("  Checks over the last %02lu:%02lu:%02lu – proposed pass criteria (docs/ROADMAP-AVIATION.md 5.0)\n",
           (unsigned long)(age / 3600), (unsigned long)(age % 3600 / 60), (unsigned long)(age % 60));
    if (!st.rtlsdr_connected) {
        printf("  [ -- ] receiver not running\n");
    } else if (age < 15) {
        printf("  [ -- ] capture and decode: not enough data yet (15 s needed)\n");
    } else {
        printf("  [%s] capture never below %.1f%% (lowest %.1f%%)\n",
               verdict(st.min_capture * 100.0 >= DIAG_MIN_CAPTURE_PCT), DIAG_MIN_CAPTURE_PCT, st.min_capture * 100.0);
        printf("  [%s] decode never above %.1f%% of one core (peak %.1f%%)\n",
               verdict(st.peak_decode_load * 100.0 <= DIAG_MAX_DECODE_PCT), DIAG_MAX_DECODE_PCT, st.peak_decode_load * 100.0);
        printf("  [%s] no transfers dropped by the ring (%lu)\n",
               verdict(st.ring_dropped_mark == 0), (unsigned long)st.ring_dropped_mark);
        printf("  [INFO] endpoint ran dry %lu times; %lu log lines dropped\n",
               (unsigned long)st.usb_starved_mark, (unsigned long)st.log_dropped_mark);
    }
    if (!g_settings.mqtt_enabled) {
        printf("  [ -- ] MQTT disabled\n");
    } else {
        uint32_t disc = ms.disconnects - s_diag_mqtt_mark.disconnects;
        uint32_t wifi = ms.wifi_pauses - s_diag_mqtt_mark.wifi_pauses;
        uint32_t fail = ms.publish_failures - s_diag_mqtt_mark.publish_failures;
        printf("  [%s] no MQTT disconnects (%lu; WiFi drops %lu, failed publishes %lu)%s\n",
               verdict(disc == 0 && wifi == 0 && mqtt_feeder_is_connected()),
               (unsigned long)disc, (unsigned long)wifi, (unsigned long)fail,
               mqtt_feeder_is_connected() ? "" : " – not connected now");
    }
    printf("  [%s] task watchdog has not fired since boot (%lu)\n",
           verdict(s_task_wdt_fired == 0), (unsigned long)s_task_wdt_fired);
    if (age < DIAG_MIN_OBSERVE_S)
        printf("  [NOTE] the criteria ask for an hour of traffic (24 h for MQTT); this is less\n");
}

static void print_replay_status(void) {
    extern void adsb_replay_get(adsb_replay_status_t *out);
    adsb_replay_status_t r;
    adsb_replay_get(&r);
    if (r.running) {
        unsigned pct = r.file_bytes ? (unsigned)(r.fed_bytes * 100 / r.file_bytes) : 0;
        printf("  Replay:    running, %s: %llu of %llu bytes (%u%%), %lu messages so far\n",
               r.path, (unsigned long long)r.fed_bytes, (unsigned long long)r.file_bytes, pct,
               (unsigned long)r.messages);
    } else if (r.done && r.ok) {
        double share = r.signal_ms ? 100.0 * r.decode_busy_ms / r.signal_ms : 0.0;
        printf("  Replay:    %s: %llu bytes, %.1f s of signal, %lu messages\n",
               r.path, (unsigned long long)r.fed_bytes, r.signal_ms / 1000.0, (unsigned long)r.messages);
        printf("             decoder busy %lu ms = %.1f%% of one core at real time; %lu transfers dropped; took %lu s\n",
               (unsigned long)r.decode_busy_ms, share, (unsigned long)r.ring_dropped,
               (unsigned long)(r.wall_ms / 1000));
        printf("             decoder: %s; repaired 1-bit %lu, soft %lu, 2-bit %lu;\n"
               "             coherent look %lu re-slices, %lu stopped early, %lu frames recovered\n",
               r.decoder, (unsigned long)r.fix1, (unsigned long)r.soft, (unsigned long)r.fix2,
               (unsigned long)r.coh_try, (unsigned long)r.coh_abort, (unsigned long)r.coh_ok);
    } else if (r.done) {
        printf("  Replay:    %s: failed: %s (%llu bytes fed, %lu messages)\n",
               r.path, r.error, (unsigned long long)r.fed_bytes, (unsigned long)r.messages);
    } else {
        printf("  Replay:    none run since boot\n");
    }
}

static void cmd_adsb_replay(const char *arg) {
    extern bool adsb_replay_start(const char *path, char *err, size_t err_len);
    extern void adsb_replay_stop(void);
    if (!arg || !arg[0]) {
        print_replay_status();
        return;
    }
    if (strcmp(arg, "stop") == 0) {
        adsb_replay_stop();
        printf("  Replay: stop requested\n");
        return;
    }
    char resolved[128], err[64];
    resolve_path(arg, resolved, sizeof(resolved));
    if (adsb_replay_start(resolved, err, sizeof(err))) {
        printf("  Replay started: %s\n", resolved);
        printf("  Live reception, MQTT and logging of aircraft are suspended until it ends.\n");
        printf("  'adsb replay' shows progress; the result is logged as a REPLAY: line.\n");
    } else {
        printf("  Replay not started: %s\n", err);
    }
}

static void cmd_diag(const char *sub) {
    extern void adsb_stats_mark(void);
    if (sub && strcmp(sub, "mark") == 0) {
        adsb_stats_mark();
        mqtt_feeder_get_stats(&s_diag_mqtt_mark);
        printf("  Observation restarted: the checks in 'diag' run from now.\n");
        return;
    }
    printf("\n===== DIAG BEGIN =====\n");
    cmd_version();
    printf("Reset reason:     %s\n", reset_reason_name(esp_reset_reason()));
    printf("Task watchdog:    fired %lu times since boot\n", (unsigned long)s_task_wdt_fired);
    cmd_status();
    printf("--- adsb status ---\n");
    cmd_adsb("status");
    print_replay_status();
    printf("--- mqtt status ---\n");
    { char l[] = "mqtt status"; dispatch_command(l); }
    printf("--- wifi status ---\n");
    { char l[] = "wifi status"; dispatch_command(l); }
    printf("--- top ---\n");
    cmd_top();
    printf("--- checks ---\n");
    diag_checks();
    printf("===== DIAG END =====\n\n");
}

// ---------------------------------------------------------------------------
// Command dispatcher
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// ui: touch the screen from the console (ui_remote.h). The gesture runs on the
// LVGL task through the touch input, as a finger would.
// ---------------------------------------------------------------------------
extern bool ui_remote_post(const ui_gesture_t *g);
static void cmd_ui(const char *args) {
    if (args && strcmp(args, "shot") == 0) {
        extern bool screenshot_save_fn(void);
        extern bool screenshot_send_fn(void);
        if (!screenshot_save_fn() || !screenshot_send_fn()) printf("  Screenshot failed (SD card mounted?)\n");
        return;
    }
    ui_gesture_t g;
    char err[96];
    if (!ui_gesture_parse(args, &g, err, sizeof err)) {
        printf("  %s\n  (ui shot: a screenshot, sent over serial)\n", err);
        return;
    }
    if (!ui_remote_post(&g)) {
        printf("  A gesture is still running - try again when it is over\n");
        return;
    }
    printf("  ok (%u ms)\n", (unsigned)g.ms);
}

static void dispatch_command(char *line) {
    // Trim leading/trailing whitespace
    while (*line == ' ' || *line == '\t') line++;
    char *end = line + strlen(line) - 1;
    while (end > line && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')) *end-- = '\0';

    if (line[0] == '\0') return;

    // Parse command and args
    char *cmd = line;
    char *arg1 = NULL, *arg2 = NULL;
    char *full_args = NULL;   // everything after cmd, unsplit
    char *arg_split = NULL;   // position of null byte between arg1/arg2 (restorable)

    char *sp = strchr(line, ' ');
    if (sp) {
        *sp = '\0';
        arg1 = sp + 1;
        while (*arg1 == ' ') arg1++;
        full_args = arg1;     // save before further splitting

        sp = strchr(arg1, ' ');
        if (sp) {
            arg_split = sp;   // save so we can restore for commands needing full text
            *sp = '\0';
            arg2 = sp + 1;
            while (*arg2 == ' ') arg2++;
            if (*arg2 == '\0') arg2 = NULL;
        }
        if (arg1[0] == '\0') arg1 = NULL;
    }

    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
        cmd_help();
    } else if (strcmp(cmd, "log") == 0) {
        printf("  Entering log mode. Press Ctrl+C to return.\n");
        s_mode = MODE_LOG;
        replay_flush();  // replay any ADS-B/GNSS lines buffered during CMD mode
        sd_log_print_status();  // announce current log file for scope
        return;  // Don't print prompt
    } else if (strcmp(cmd, "ls") == 0 || strcmp(cmd, "dir") == 0) {
        if (sd_io_take(5000)) { cmd_ls(arg1); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "cat") == 0) {
        if (sd_io_take(5000)) { cmd_cat(arg1); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "head") == 0) {
        int n = arg2 ? atoi(arg2) : 20;
        if (n <= 0) n = 20;
        if (sd_io_take(5000)) { cmd_head(arg1, n); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "tail") == 0) {
        int n = arg2 ? atoi(arg2) : 20;
        if (n <= 0) n = 20;
        if (sd_io_take(5000)) { cmd_tail(arg1, n); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "rm") == 0 || strcmp(cmd, "del") == 0) {
        if (sd_io_take(5000)) { cmd_rm(arg1); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "mv") == 0 || strcmp(cmd, "rename") == 0) {
        if (sd_io_take(5000)) { cmd_mv(arg1, arg2); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "cp") == 0 || strcmp(cmd, "copy") == 0) {
        if (sd_io_take(5000)) { cmd_cp(arg1, arg2); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "df") == 0) {
        if (sd_io_take(5000)) { cmd_df(); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "sdtest") == 0) {
        cmd_sdtest(arg1);
    } else if (strcmp(cmd, "sdraw") == 0) {
        cmd_sdraw(arg1, arg2);
    } else if (strcmp(cmd, "sdreadcheck") == 0) {
        cmd_sdreadcheck(arg1);
    } else if (strcmp(cmd, "sdwrites") == 0) {
        cmd_sdwrites(arg1);
    } else if (strcmp(cmd, "cd") == 0) {
        if (arg1) {
            if (sd_io_take(5000)) { cmd_cd(arg1); sd_io_give(); }
            else printf("  SD card busy\n");
        } else {
            cmd_cd(NULL);
        }
    } else if (strcmp(cmd, "pwd") == 0) {
        cmd_pwd();
    } else if (strcmp(cmd, "mkdir") == 0) {
        if (sd_io_take(5000)) { cmd_mkdir(arg1); sd_io_give(); }
        else printf("  SD card busy\n");
    } else if (strcmp(cmd, "rmdir") == 0) {
        if (sd_io_take(5000)) { cmd_rmdir(arg1); sd_io_give(); }
        else printf("  SD card busy\n");

    // ── Service control ──────────────────────────────────────────────
    } else if (strcmp(cmd, "adsb") == 0) {
        if (arg1 && strcmp(arg1, "replay") == 0) cmd_adsb_replay(arg2);
        else if (arg1 && (strcmp(arg1, "dec") == 0 || strcmp(arg1, "coh") == 0)) cmd_adsb_decoder(arg1, arg2);
        else cmd_adsb(arg1);
    } else if (strcmp(cmd, "sdr") == 0) {
        sdr_dev_command(arg1, arg2);
    } else if (strcmp(cmd, "diag") == 0) {
        cmd_diag(arg1);
    } else if (strcmp(cmd, "meshy") == 0) {
        cmd_meshy(arg1, arg2);
    } else if (strcmp(cmd, "usb") == 0) {
        cmd_usb(arg1);

    } else if (strcmp(cmd, "status") == 0) {
        cmd_status();
    } else if (strcmp(cmd, "top") == 0) {
        cmd_top();
    } else if (strcmp(cmd, "version") == 0 || strcmp(cmd, "ver") == 0) {
        cmd_version();
    } else if (strcmp(cmd, "mount") == 0) {
        printf("  Mounting SD card...\n");
        extern bool sd_remount(void);
        extern void sd_set_user_unmounted(bool);
        sd_set_user_unmounted(false);  // re-enable auto-remount regardless of result
        sd_log_bus_reset();            // clear SPI bus failure flag if set
        if (sd_remount()) {
            printf("  SD card mounted. Logging will resume on next ADS-B message.\n");
        } else {
            printf("  Mount failed — auto-remount re-enabled, will keep trying.\n");
        }
    } else if (strcmp(cmd, "unmount") == 0 || strcmp(cmd, "eject") == 0) {
        extern bool sd_is_mounted(void);
        extern void sd_set_user_unmounted(bool);
        if (!sd_is_mounted()) {
            printf("  SD card is not mounted.\n");
        } else {
            // Warn if logging is active
            bool logging = false;
            {
                extern bool sd_log_is_active(void);
                extern bool meshy_sd_is_active(void);
                bool adsb_log = sd_log_is_active();
                bool meshy_log = meshy_sd_is_active();
                if (adsb_log || meshy_log) {
                    printf("  Warning: active log files will be closed:\n");
                    if (adsb_log) printf("    - ADS-B CSV log\n");
                    if (meshy_log) printf("    - Meshtastic CSV log\n");
                    printf("  Continue? [y/N] ");
                    fflush(stdout);
                    // Read y/n with timeout
                    int64_t deadline = esp_timer_get_time() + 15000000LL; // 15s
                    bool confirmed = false;
                    while (esp_timer_get_time() < deadline) {
                        uint8_t c;
                        if (read(STDIN_FILENO, &c, 1) == 1) {
                            if (c == 'y' || c == 'Y') { confirmed = true; printf("y\n"); break; }
                            if (c == 'n' || c == 'N' || c == '\r' || c == '\n') { printf("n\n"); break; }
                        }
                        vTaskDelay(pdMS_TO_TICKS(50));
                    }
                    if (!confirmed) {
                        printf("  Unmount cancelled.\n");
                        logging = true;  // reuse as "cancelled" flag
                    }
                }
            }
            if (!logging) {
                extern void sd_safe_shutdown(void);
                sd_safe_shutdown();
                sd_set_user_unmounted(true);
                printf("  SD card safely unmounted. You can remove it now.\n");
                printf("  Auto-remount disabled. Use 'mount' to re-enable.\n");
            }
        }
    } else if (strcmp(cmd, "timezone") == 0 || strcmp(cmd, "tz") == 0) {
        extern bool tz_reload_from_sd(char *err_buf, size_t err_sz);
        extern void tz_use_builtin(void);
        extern const char *tz_sd_loaded_path(void);

        if (!arg1) {
            // Show current timezone status
            tz_table_info_t info;
            tz_get_table_info(&info);
            const char *sd_path = tz_sd_loaded_path();
            printf("  Mode: %s\n", g_settings.tz_auto ? "auto (GPS)" : "manual");
            if (info.is_external) {
                printf("  Table: %s (tzdata %s, boundaries %s, ref %u, CRC32 0x%08lX)\n",
                       sd_path ? sd_path : "external", info.tzdata_ver, info.boundary_ver,
                       info.reference_year, (unsigned long)info.payload_crc32);
            } else {
                printf("  Table: builtin (tzdata %s, boundaries %s, ref %u)\n",
                       info.tzdata_ver, info.boundary_ver, info.reference_year);
            }
            if (!g_settings.tz_auto) {
                int16_t total = g_settings.tz_offset_h * 60 + g_settings.tz_offset_m;
                if (g_settings.dst_enabled) total += 60;
                printf("  Manual offset: %s\n", settings_format_offset(total, g_settings.dst_enabled));
            }
            receiver_pos_t rx = adsb_get_receiver_pos();
            if (rx.fix_valid) {
                struct timeval tv;
                gettimeofday(&tv, NULL);
                struct tm tm_utc;
                gmtime_r(&tv.tv_sec, &tm_utc);
                tz_result_t tz = tz_lookup(rx.lat, rx.lon,
                    tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
                printf("  GPS position: %.4f, %.4f\n", rx.lat, rx.lon);
                printf("  Auto offset:  %s\n", settings_format_offset(tz.total_offset_min, tz.dst_active));
                if (tz.has_dst)
                    printf("  DST:          %s (%+d min)\n", tz.dst_active ? "ACTIVE" : "inactive", tz.dst_offset_min);
                else
                    printf("  DST:          not observed\n");
            } else {
                printf("  No GPS fix — auto timezone unavailable\n");
            }
        } else if (strcmp(arg1, "info") == 0) {
            tz_table_info_t info;
            tz_get_table_info(&info);
            const char *sd_path = tz_sd_loaded_path();
            printf("  TZ_INFO source=%s path=%s format=v%u ref_year=%u grid=%ux%u regions=%u dst_rules=%u rle=%lu tzdata=%s boundaries=%s crc32=0x%08lX\n",
                   info.is_external ? "external" : "builtin",
                   (info.is_external && sd_path) ? sd_path : "builtin",
                   info.format_version,
                   info.reference_year,
                   info.lat_cells,
                   info.lon_cells,
                   info.num_regions,
                   info.num_dst_rules,
                   (unsigned long)info.rle_len,
                   info.tzdata_ver,
                   info.boundary_ver,
                   (unsigned long)info.payload_crc32);
        } else if (strcmp(arg1, "reload") == 0) {
            char err[128] = "";
            if (tz_reload_from_sd(err, sizeof(err))) {
                tz_table_info_t info;
                tz_get_table_info(&info);
                const char *sd_path = tz_sd_loaded_path();
                printf("  TZ_RELOAD OK %s tzdata=%s boundaries=%s ref=%u crc32=0x%08lX\n",
                       sd_path ? sd_path : "external",
                       info.tzdata_ver, info.boundary_ver, info.reference_year,
                       (unsigned long)info.payload_crc32);
            } else {
                tz_table_info_t info;
                tz_get_table_info(&info);
                printf("  TZ_RELOAD %s (active: %s, tzdata=%s, boundaries=%s, ref=%u)\n",
                       err[0] ? err : "failed",
                       info.is_external ? "external" : "builtin",
                       info.tzdata_ver, info.boundary_ver, info.reference_year);
            }
        } else if (strcmp(arg1, "builtin") == 0) {
            tz_use_builtin();
            tz_table_info_t info;
            tz_get_table_info(&info);
            printf("  Reverted to built-in timezone table (tzdata %s, boundaries %s, ref %u)\n",
                   info.tzdata_ver, info.boundary_ver, info.reference_year);
        } else if (strcmp(arg1, "auto") == 0) {
            g_settings.tz_auto = true;
            settings_apply_timezone();
            settings_save();
            printf("  Timezone set to automatic (GPS-based)\n");
        } else {
            // Parse UTC±N or UTC±N:MM — sets manual mode
            const char *p = arg1;
            if (strncasecmp(p, "UTC", 3) == 0) p += 3;
            int hours = 0, minutes = 0;
            char sign = '+';
            if (*p == '+' || *p == '-') { sign = *p; p++; }
            hours = atoi(p);
            const char *colon = strchr(p, ':');
            if (colon) minutes = atoi(colon + 1);
            int total = hours * 60 + minutes;
            if (sign == '-') total = -total;
            if (total < -720 || total > 840) {
                printf("  Invalid offset (range: UTC-12 to UTC+14)\n");
            } else {
                g_settings.tz_auto = false;
                g_settings.tz_offset_h = (int8_t)(total / 60);
                g_settings.tz_offset_m = (int8_t)(abs(total) % 60);
                if (total < 0 && g_settings.tz_offset_m > 0)
                    g_settings.tz_offset_m = -g_settings.tz_offset_m;
                g_settings.dst_enabled = false;
                settings_apply_timezone();
                settings_save();
                printf("  Timezone set to UTC%c%d", total >= 0 ? '+' : '-', abs(total) / 60);
                if (abs(total) % 60) printf(":%02d", abs(total) % 60);
                printf(" (manual, persisted)\n");
            }
        }
    } else if (strcmp(cmd, "heartbeat") == 0 || strcmp(cmd, "hb") == 0) {
        if (!arg1) {
            printf("  Heartbeat: %s, period: %ds\n",
                   g_settings.heartbeat_enabled ? "on" : "off",
                   g_settings.heartbeat_period_s);
        } else if (strcmp(arg1, "on") == 0) {
            g_settings.heartbeat_enabled = true;
            settings_save();
            printf("  Heartbeat enabled (%ds)\n", g_settings.heartbeat_period_s);
        } else if (strcmp(arg1, "off") == 0) {
            g_settings.heartbeat_enabled = false;
            settings_save();
            printf("  Heartbeat disabled\n");
        } else {
            int p = atoi(arg1);
            if (p >= 5 && p <= 255) {
                g_settings.heartbeat_period_s = (uint8_t)p;
                g_settings.heartbeat_enabled = true;
                settings_save();
                printf("  Heartbeat period set to %ds\n", p);
            } else {
                printf("  Usage: heartbeat [on|off|5-255]\n");
            }
        }
    } else if (strcmp(cmd, "webapp") == 0) {
        size_t len = adsb_scope_htm_end - adsb_scope_htm_start;
        printf("  Sending adsb_scope.htm (%zu bytes)...\n", len);
        const uint8_t *p = adsb_scope_htm_start;
        size_t remaining = len;
        while (remaining > 0) {
            size_t chunk = remaining > 4096 ? 4096 : remaining;
            fwrite(p, 1, chunk, stdout);
            p += chunk;
            remaining -= chunk;
            fflush(stdout);
            vTaskDelay(1);
        }
        printf("\n");
    } else if (strcmp(cmd, "meshy_tx") == 0 || strcmp(cmd, "tx") == 0) {
        // Restore full text after command (arg split may have inserted NUL)
        if (arg_split) *arg_split = ' ';
        if (!full_args || !full_args[0]) {
            printf("  usage: meshy_tx <message text>\n");
        } else if (!meshy_send_text(full_args)) {
            printf("  TX failed (radio not running?)\n");
        } else {
            printf("  TX queued: \"%s\"\n", full_args);
        }
    } else if (strcmp(cmd, "channels") == 0) {
        if (!arg1 || strcmp(arg1, "list") == 0) {
            printf("  Ch 0: (default) PSK index 1, enabled\n");
            int n = meshy_channels_count();
            for (int i = 0; i < n; i++) {
                const meshy_channel_cfg_t *ch = meshy_channels_get(i);
                printf("  Ch %d: \"%s\" psk_len=%d %s\n", i + 1,
                       ch->name[0] ? ch->name : "(unnamed)",
                       ch->psk_len, ch->enabled ? "ON" : "OFF");
            }
            if (n == 0) printf("  (no extra channels configured)\n");
        } else if (strcmp(arg1, "reset") == 0) {
            meshy_channels_reset();
            printf("  All extra channels cleared\n");
            if (g_settings.meshy_enabled) meshy_restart();
        } else if (strcmp(arg1, "add") == 0) {
            // channels add <name> -- creates channel with default PSK (index 1)
            // For custom PSKs, use the webapp channel manager.
            if (!arg2) {
                printf("  usage: channels add <name>\n");
                printf("  Creates a named channel with default PSK. Use webapp for custom PSKs.\n");
            } else {
                int count = meshy_channels_count();
                if (count >= MESHY_CH_MAX_EXTRA) {
                    printf("  Channel table full (%d extra channels)\n", MESHY_CH_MAX_EXTRA);
                } else {
                    uint8_t default_psk = 1;
                    meshy_channels_set(count, arg2, &default_psk, 1, true);
                    meshy_channels_save();
                    printf("  Added channel %d: \"%s\" (default PSK)\n", count + 1, arg2);
                    if (g_settings.meshy_enabled) meshy_restart();
                }
            }
        } else if (strcmp(arg1, "remove") == 0) {
            if (!arg2) {
                printf("  usage: channels remove <index>  (1-based, 0=default cannot be removed)\n");
            } else {
                int idx = atoi(arg2) - 1;  // user gives 1-based, API is 0-based
                if (idx < 0 || idx >= meshy_channels_count()) {
                    printf("  Invalid index (have %d extra channels)\n", meshy_channels_count());
                } else {
                    const meshy_channel_cfg_t *ch = meshy_channels_get(idx);
                    printf("  Removing channel %d: \"%s\"\n", idx + 1,
                           ch && ch->name[0] ? ch->name : "(unnamed)");
                    meshy_channels_remove(idx);
                    meshy_channels_save();
                    if (g_settings.meshy_enabled) meshy_restart();
                }
            }
        } else {
            printf("  usage: channels [list|reset|add <name> <psk>|remove <idx>]\n");
        }
    } else if (strcmp(cmd, "identity") == 0) {
        if (!arg1) {
            // Show current identity
            printf("  long_name:  \"%s\"\n", meshy_channels_long_name());
            printf("  short_name: \"%s\"\n", meshy_channels_short_name());
        } else if (arg2) {
            // identity <long_name> <short_name>
            // Restore the split to get full long_name up to last space-separated token
            // Actually: arg1=long_name, arg2=short_name
            meshy_channels_set_identity(arg1, arg2);
            printf("  Identity set: \"%s\" (%s)\n", arg1, arg2);
        } else {
            // identity <long_name> — auto-derive short_name from first 4 chars
            char short_auto[5] = {0};
            strncpy(short_auto, arg1, 4);
            meshy_channels_set_identity(arg1, short_auto);
            printf("  Identity set: \"%s\" (%s)\n", arg1, short_auto);
        }
    } else if (strcmp(cmd, "nvs") == 0) {
        cmd_nvs(arg1, arg2);

    // ── USB Mass Storage ──
    } else if (strcmp(cmd, "msc") == 0) {
        extern bool sd_msc_is_active_fn(void);
        extern bool sd_msc_enter_fn(void);
        if (sd_msc_is_active_fn()) {
            printf("  Already in MSC mode. Type 'cdc' to exit.\n");
        } else {
            printf("  Entering USB Mass Storage mode...\n");
            printf("  \033[33mWARNING: ADS-B and Meshy logging will stop.\033[0m\n");
            if (sd_msc_enter_fn()) {
                printf("  \033[32mUSB Storage active.\033[0m SD card available to host.\n");
                printf("  Type 'cdc' to exit and resume logging.\n");
            } else {
                printf("  \033[31mFailed to enter MSC mode.\033[0m\n");
            }
        }
    } else if (strcmp(cmd, "cdc") == 0) {
        extern bool sd_msc_is_active_fn(void);
        extern void sd_msc_exit_fn(void);
        if (!sd_msc_is_active_fn()) {
            printf("  Not in MSC mode.\n");
        } else {
            sd_msc_exit_fn();
            printf("  \033[32mNormal operation resumed.\033[0m Fresh logs created.\n");
        }

    // ── WiFi ──
    } else if (strcmp(cmd, "wifi") == 0) {
        extern bool wifi_hosted_is_active(void);
        extern void wifi_networks_changed_fn(void);
        extern esp_err_t wifi_hosted_start_fn(void);
        extern void wifi_hosted_pause(void);
        ws_net_t nets[WS_MAX_NETS];
        int n_nets = settings_wifi_load(&g_settings, nets);
        // "wifi <sub> <rest>": the first word of <rest>, and what follows it
        char *w1 = arg2, *w2 = NULL, *w_split = NULL;
        if (w1) { w_split = strchr(w1, ' '); if (w_split) { *w_split = '\0'; w2 = w_split + 1; while (*w2 == ' ') w2++; if (!*w2) w2 = NULL; } }

        if (!arg1 || strcmp(arg1, "status") == 0 || strcmp(arg1, "list") == 0) {
            wifi_hosted_status_t st;
            wifi_hosted_get_status(&st);
            printf("  WiFi: %s", g_settings.wifi_enabled ? "enabled" : "disabled");
            if (!st.active) printf(g_settings.wifi_enabled ? ", radio off\n" : "\n");
            else if (st.state == WS_UP) printf(", connected to %s (%d dBm), IP %s\n", st.ssid, st.rssi, st.ip);
            else if (st.state == WS_WAITING && st.n > 0) printf(", no saved network joined - next try in %u s (round %u)\n", (unsigned)st.retry_in_s, (unsigned)st.rounds_failed);
            else if (st.state == WS_CONNECTING) printf(", connecting to %s\n", st.ssid);
            else printf(", %s\n", ws_state_name((ws_state_t)st.state));
            if (n_nets == 0) printf("  No saved networks. 'wifi add <name> [password]'\n");
            else {
                printf("  Saved networks, in priority order (levels from the last scan):\n");
                for (int i = 0; i < n_nets; i++) {
                    char lvl[16] = "not seen";
                    if (st.active && i < st.n && st.seen[i] != WS_NOT_SEEN) snprintf(lvl, sizeof(lvl), "%d dBm", st.seen[i]);
                    else if (!st.active) lvl[0] = '\0';
                    printf("   %d  %-32s %-9s %s%s\n", i + 1, nets[i].ssid, lvl, nets[i].pass[0] ? "" : "(open) ",
                           st.active && st.state == WS_UP && strcmp(st.ssid, nets[i].ssid) == 0 ? "<- connected" : "");
                }
            }
            if (st.active) printf("  Connections made: %u, lost: %u\n", (unsigned)st.ups, (unsigned)st.losses);
        } else if (strcmp(arg1, "on") == 0) {
            if (n_nets == 0) {
                printf("  No network saved. Use 'wifi add <name> [password]' first.\n");
            } else {
                g_settings.wifi_enabled = true;
                g_settings_save_pending = true;
                if (!wifi_hosted_is_active()) {
                    printf("  Starting WiFi (%d saved network%s)...\n", n_nets, n_nets == 1 ? "" : "s");
                    esp_err_t err = wifi_hosted_start_fn();
                    if (err == ESP_OK) {
                        printf("  WiFi started — connecting in background.\n");
                    } else {
                        printf("  WiFi start failed (0x%x) — will retry on reboot.\n", err);
                    }
                } else {
                    printf("  WiFi already active.\n");
                }
            }
        } else if (strcmp(arg1, "off") == 0) {
            g_settings.wifi_enabled = false;
            g_settings_save_pending = true;
            if (wifi_hosted_is_active()) wifi_hosted_pause();
            printf("  WiFi disabled.\n");
        } else if (strcmp(arg1, "ssid") == 0) {
            if (w_split) *w_split = ' ';                  // the whole rest is the name
            if (!arg2) {
                printf("  SSID: %s\n", g_settings.wifi_ssid[0] ? g_settings.wifi_ssid : "(not set)");
            } else {
                strncpy(g_settings.wifi_ssid, arg2, sizeof(g_settings.wifi_ssid) - 1);
                g_settings.wifi_ssid[sizeof(g_settings.wifi_ssid) - 1] = '\0';
                g_settings_save_pending = true;
                wifi_networks_changed_fn();
                printf("  SSID set: %s (network 1 of the list)\n", g_settings.wifi_ssid);
            }
        } else if (strcmp(arg1, "pass") == 0) {
            if (w_split) *w_split = ' ';                  // passwords may contain spaces
            const char *pass_start = arg2 ? arg2 : NULL;
            if (!pass_start) {
                printf("  Password: %s\n", g_settings.wifi_pass[0] ? "(set)" : "(not set)");
            } else {
                strncpy(g_settings.wifi_pass, pass_start, sizeof(g_settings.wifi_pass) - 1);
                g_settings.wifi_pass[sizeof(g_settings.wifi_pass) - 1] = '\0';
                g_settings_save_pending = true;
                wifi_networks_changed_fn();
                printf("  Password set (%d chars) for network 1\n", (int)strlen(g_settings.wifi_pass));
            }
        } else if (strcmp(arg1, "add") == 0) {
            // wifi add <name> [password]   or   wifi add "<name with spaces>" [password]
            if (w_split) *w_split = ' ';
            char *name = arg2, *pass = NULL;
            if (name && name[0] == '"') {
                char *q = strchr(++name, '"');
                if (q) { *q = '\0'; pass = q + 1; while (*pass == ' ') pass++; }
                else name = NULL;
            } else if (name) {
                pass = strchr(name, ' ');
                if (pass) { *pass++ = '\0'; while (*pass == ' ') pass++; }
            }
            if (!name || !name[0]) {
                printf("  usage: wifi add <name> [password]     (a name with spaces in \"quotes\"; no password: an open network)\n");
            } else {
                bool known = ws_list_find(nets, n_nets, name) >= 0;
                int idx = ws_list_add(nets, &n_nets, name, pass ? pass : "");
                if (idx == -1) printf("  The list is full (%d networks). 'wifi remove <n>' first.\n", WS_MAX_NETS);
                else if (idx < 0) printf("  Not saved: the name must be 1 to 32 characters, the password at most 64.\n");
                else {
                    settings_wifi_store(&g_settings, nets, n_nets);
                    g_settings_save_pending = true;
                    wifi_networks_changed_fn();
                    printf("  %s %s as network %d of %d%s\n", known ? "Password changed for" : "Saved", name, idx + 1, n_nets,
                           (pass && pass[0]) ? "" : " (open, no password)");
                    if (!g_settings.wifi_enabled) printf("  WiFi is disabled: 'wifi on' to use it.\n");
                }
            }
        } else if (strcmp(arg1, "remove") == 0 || strcmp(arg1, "rm") == 0) {
            int idx = w1 ? atoi(w1) - 1 : -1;
            if (idx < 0 || idx >= n_nets) printf("  usage: wifi remove <n>     (n as in 'wifi list', 1 to %d)\n", n_nets);
            else {
                printf("  Removed %s\n", nets[idx].ssid);
                ws_list_remove(nets, &n_nets, idx);
                settings_wifi_store(&g_settings, nets, n_nets);
                g_settings_save_pending = true;
                wifi_networks_changed_fn();
            }
        } else if (strcmp(arg1, "prio") == 0) {
            int from = w1 ? atoi(w1) - 1 : -1, to = w2 ? atoi(w2) - 1 : -1;
            if (!ws_list_move(nets, n_nets, from, to)) printf("  usage: wifi prio <n> <position>     (both 1 to %d; 1 is tried first)\n", n_nets);
            else {
                settings_wifi_store(&g_settings, nets, n_nets);
                g_settings_save_pending = true;
                wifi_networks_changed_fn();
                printf("  %s is now number %d\n", nets[to].ssid, to + 1);
            }
        } else if (strcmp(arg1, "use") == 0) {
            int idx = w1 ? atoi(w1) - 1 : -1;
            if (idx < 0 || idx >= n_nets) printf("  usage: wifi use <n>     (n as in 'wifi list')\n");
            else if (!wifi_hosted_is_active()) printf("  WiFi is off.\n");
            else {
                wifi_hosted_use(idx);
                printf("  Switching to %s. It is kept until that connection is lost; the list's order does not change.\n", nets[idx].ssid);
            }
        } else if (strcmp(arg1, "scan") == 0) {
            static ws_ap_t aps[24];
            uint32_t seq0 = 0, seq = 0;
            wifi_hosted_scan_results(aps, 0, &seq0);
            if (!wifi_hosted_scan_request()) printf("  WiFi is off.\n");
            else {
                printf("  Scanning...\n");
                seq = seq0;
                for (int i = 0; i < 80 && seq == seq0; i++) { vTaskDelay(pdMS_TO_TICKS(100)); wifi_hosted_scan_results(aps, 0, &seq); }
                if (seq == seq0) printf("  No result (a scan cannot run while a connection is being made - try again).\n");
                else {
                    int n = wifi_hosted_scan_results(aps, 24, &seq);
                    for (int i = 0; i < n; i++)
                        printf("   %4d dBm  %-32s %s\n", aps[i].rssi, aps[i].ssid[0] ? aps[i].ssid : "(hidden)",
                               ws_list_find(nets, n_nets, aps[i].ssid) >= 0 ? "saved" : "");
                    printf("  %d network%s in range.\n", n, n == 1 ? "" : "s");
                }
            }
        } else if (strcmp(arg1, "cycle") == 0) {
            if (!g_settings.wifi_enabled) printf("  WiFi is disabled.\n");
            else { printf("  Power-cycling the WiFi radio (C6): an orderly restart of the device...\n"); fflush(stdout); wifi_hosted_cycle(); }
        } else if (strcmp(arg1, "blackhole") == 0) {
            cmd_wifi_blackhole(arg2);
        } else {
            printf("  usage: wifi [on|off|status|list|scan|cycle]\n"
                   "         wifi blackhole <s>    test: s seconds of a dead route beyond the LAN, the link and connections left up\n"
                   "         wifi add <name> [password] | remove <n> | prio <n> <position> | use <n>\n"
                   "         wifi ssid <name> | pass <password>      (network 1, as before)\n");
        }
    // ── NTP ──
    } else if (strcmp(cmd, "ntp") == 0) {
        extern void time_manager_set_ntp_config_fn(const char *server, int32_t poll_s);
        if (!arg1) {
            printf("  NTP server: %s\n", g_settings.ntp_server);
            printf("  Poll interval: %d seconds\n", g_settings.ntp_poll_s);
        } else {
            // ntp <server> [poll_s]
            strncpy(g_settings.ntp_server, arg1, sizeof(g_settings.ntp_server) - 1);
            g_settings.ntp_server[sizeof(g_settings.ntp_server) - 1] = '\0';
            if (arg2) {
                int poll = atoi(arg2);
                if (poll >= 300 && poll <= 3600) {
                    g_settings.ntp_poll_s = poll;
                } else {
                    printf("  Poll interval must be 300-3600 seconds.\n");
                }
            }
            g_settings_save_pending = true;
            time_manager_set_ntp_config_fn(g_settings.ntp_server, g_settings.ntp_poll_s);
            printf("  NTP: %s (poll %ds)\n", g_settings.ntp_server, g_settings.ntp_poll_s);
        }

    // ── Time source status ──
    } else if (strcmp(cmd, "time") == 0) {
        extern void time_manager_print_status_fn(void);
        struct timeval tv;
        gettimeofday(&tv, NULL);
        struct tm tm;
        gmtime_r(&tv.tv_sec, &tm);
        printf("  System clock: %04d-%02d-%02d %02d:%02d:%02d.%03ld UTC\n",
               tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
               tm.tm_hour, tm.tm_min, tm.tm_sec, tv.tv_usec / 1000);
        time_manager_print_status_fn();

    // ── MQTT feeder control ──
    } else if (strcmp(cmd, "mqtt") == 0) {
        if (!arg1 || strcmp(arg1, "status") == 0) {
            printf("  MQTT: %s\n", g_settings.mqtt_enabled ? "enabled" : "disabled");
            printf("  Server: %s:%u\n",
                   g_settings.mqtt_server[0] ? g_settings.mqtt_server : "(not set)",
                   g_settings.mqtt_port);
            printf("  User: %s\n", g_settings.mqtt_user[0] ? g_settings.mqtt_user : "(not set)");
            printf("  Password: %s\n", g_settings.mqtt_pass[0] ? "(set)" : "(not set)");
            printf("  Device ID: %s\n", g_settings.mqtt_device_id[0] ? g_settings.mqtt_device_id : "(auto from MAC)");
            printf("  Connected: %s\n", mqtt_feeder_is_connected() ? "yes" : "no");
            {
                mqtt_feeder_stats_t ms;
                mqtt_feeder_get_stats(&ms);
                printf("  Link:      up %lu s; since boot %lu connects, %lu disconnects, %lu failed attempts, %lu WiFi drops\n",
                       (unsigned long)ms.connected_s, (unsigned long)ms.connects,
                       (unsigned long)ms.disconnects, (unsigned long)ms.connect_failures,
                       (unsigned long)ms.wifi_pauses);
                if (ms.disconnects + ms.wifi_pauses > 0)
                    printf("             last drop %lu s ago, after %lu s up\n",
                           (unsigned long)ms.last_drop_ago_s, (unsigned long)ms.last_drop_up_s);
                if (ms.last_error_type != 0)
                    printf("             last error %lu s ago: type %d, errno %d (%s), esp-tls 0x%x, TLS -0x%04x, CONNACK %d\n",
                           (unsigned long)ms.last_error_ago_s, ms.last_error_type,
                           ms.last_sock_errno, strerror(ms.last_sock_errno),
                           (unsigned)ms.last_tls_err,
                           (unsigned)(ms.last_tls_stack_err < 0 ? -ms.last_tls_stack_err : ms.last_tls_stack_err),
                           ms.last_connect_rc);
                printf("  Updates:   %lu from the decoder, %lu merged into a pending one, dropped: %lu (slots full) %lu (busy)\n",
                       (unsigned long)ms.updates, (unsigned long)ms.coalesced,
                       (unsigned long)ms.dropped_full, (unsigned long)ms.dropped_busy);
                printf("  Batches:   %lu sent as %lu messages, %llu bytes; aircraft entries sent %lu, not sent %lu\n",
                       (unsigned long)ms.flushes, (unsigned long)ms.messages,
                       (unsigned long long)ms.bytes,
                       (unsigned long)ms.aircraft_sent, (unsigned long)ms.aircraft_unsent);
                printf("             last batch: %lu aircraft in %lu messages, %lu bytes\n",
                       (unsigned long)ms.last_aircraft, (unsigned long)ms.last_messages,
                       (unsigned long)ms.last_bytes);
                printf("  Publish:   %lu failed, %lu slow (over 1 s), longest %lu ms; longest gap between batches %lu ms (nominal 2000)\n",
                       (unsigned long)ms.publish_failures, (unsigned long)ms.publish_slow,
                       (unsigned long)ms.publish_max_ms, (unsigned long)ms.flush_gap_max_ms);
            }
        } else if (strcmp(arg1, "on") == 0) {
            g_settings.mqtt_enabled = true;
            g_settings_save_pending = true;
            mqtt_feeder_stop();   // safe if not running
            mqtt_feeder_init();   // connect now
            printf("  MQTT enabled.\n");
        } else if (strcmp(arg1, "off") == 0) {
            g_settings.mqtt_enabled = false;
            g_settings_save_pending = true;
            mqtt_feeder_stop();
            printf("  MQTT disabled and stopped.\n");
        } else if (strcmp(arg1, "server") == 0) {
            if (!arg2) {
                printf("  Server: %s\n", g_settings.mqtt_server[0] ? g_settings.mqtt_server : "(not set)");
            } else {
                strncpy(g_settings.mqtt_server, arg2, sizeof(g_settings.mqtt_server) - 1);
                g_settings.mqtt_server[sizeof(g_settings.mqtt_server) - 1] = '\0';
                g_settings_save_pending = true;
                if (g_settings.mqtt_enabled) { mqtt_feeder_stop(); mqtt_feeder_init(); }
                printf("  Server set: %s\n", g_settings.mqtt_server);
            }
        } else if (strcmp(arg1, "port") == 0) {
            if (!arg2) {
                printf("  Port: %u\n", g_settings.mqtt_port);
            } else {
                int p = atoi(arg2);
                if (p > 0 && p <= 65535) {
                    g_settings.mqtt_port = (uint16_t)p;
                    g_settings_save_pending = true;
                    if (g_settings.mqtt_enabled) { mqtt_feeder_stop(); mqtt_feeder_init(); }
                    printf("  Port set: %u\n", g_settings.mqtt_port);
                } else {
                    printf("  Invalid port (1–65535)\n");
                }
            }
        } else if (strcmp(arg1, "user") == 0) {
            if (!arg2) {
                printf("  User: %s\n", g_settings.mqtt_user[0] ? g_settings.mqtt_user : "(not set)");
            } else {
                strncpy(g_settings.mqtt_user, arg2, sizeof(g_settings.mqtt_user) - 1);
                g_settings.mqtt_user[sizeof(g_settings.mqtt_user) - 1] = '\0';
                g_settings_save_pending = true;
                if (g_settings.mqtt_enabled) { mqtt_feeder_stop(); mqtt_feeder_init(); }
                printf("  User set: %s\n", g_settings.mqtt_user);
            }
        } else if (strcmp(arg1, "pass") == 0) {
            if (arg_split) *arg_split = ' ';  // restore for passwords with spaces
            const char *pass_start = arg2 ? arg2 : NULL;
            if (!pass_start) {
                printf("  Password: %s\n", g_settings.mqtt_pass[0] ? "(set)" : "(not set)");
            } else {
                strncpy(g_settings.mqtt_pass, pass_start, sizeof(g_settings.mqtt_pass) - 1);
                g_settings.mqtt_pass[sizeof(g_settings.mqtt_pass) - 1] = '\0';
                g_settings_save_pending = true;
                if (g_settings.mqtt_enabled) { mqtt_feeder_stop(); mqtt_feeder_init(); }
                printf("  Password set (%d chars)\n", (int)strlen(g_settings.mqtt_pass));
            }
        } else if (strcmp(arg1, "id") == 0) {
            if (!arg2) {
                printf("  Device ID: %s\n", g_settings.mqtt_device_id[0] ? g_settings.mqtt_device_id : "(auto from MAC)");
            } else {
                if (strcmp(arg2, "auto") == 0) {
                    g_settings.mqtt_device_id[0] = '\0';
                    printf("  Device ID set to auto (MAC-derived)\n");
                } else {
                    strncpy(g_settings.mqtt_device_id, arg2, sizeof(g_settings.mqtt_device_id) - 1);
                    g_settings.mqtt_device_id[sizeof(g_settings.mqtt_device_id) - 1] = '\0';
                    printf("  Device ID set: %s\n", g_settings.mqtt_device_id);
                }
                g_settings_save_pending = true;
                if (g_settings.mqtt_enabled) { mqtt_feeder_stop(); mqtt_feeder_init(); }
            }
        } else {
            printf("  usage: mqtt [on|off|status|server <h>|port <n>|user <u>|pass <p>|id <id>]\n");
        }

    } else if (strcmp(cmd, "ui") == 0) {
        if (arg_split) *arg_split = ' ';   // the gesture parser takes the whole text
        cmd_ui(full_args);
    } else if (strcmp(cmd, "screenshot") == 0) {
        if (arg1 && strcmp(arg1, "send") == 0) {
            extern bool screenshot_send_fn(void);
            if (!screenshot_send_fn()) {
                printf("  No screenshot to send (capture one first)\n");
            }
        } else {
            extern bool screenshot_save_fn(void);
            printf("  Capturing screenshot...\n");
            if (!screenshot_save_fn()) {
                printf("  Screenshot failed (SD card mounted?)\n");
            }
        }

    // ── File receive (used by webapp to upload files to SD card) ──
    // cmd_recv manages sd_io internally — holds it only during file I/O,
    // not while blocking on stdin for base64 data.
    } else if (strcmp(cmd, "recv") == 0) {
        cmd_recv(arg1, arg2);

    } else if (strcmp(cmd, "verify_crc32") == 0) {
        cmd_verify_crc32(arg1, arg2);

    } else if (strcmp(cmd, "stat") == 0) {
        if (sd_io_take(5000)) { cmd_stat(arg1); sd_io_give(); }
        else printf("  SD card busy\n");

    } else if (strcmp(cmd, "reboot") == 0) {
        printf("  Shutting down SD card...\n");
        extern void sd_safe_shutdown(void);
        sd_safe_shutdown();
        printf("  Rebooting...\n");
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();

    } else if (strcmp(cmd, "gain") == 0) {
        adsb_stats_t st = adsb_get_stats();
        if (!arg1 || arg1[0] == '\0') {
            // Show current gain
            printf("  Tuner gain: %.1f dB (%s%s)\n",
                   st.gain_tenths / 10.0,
                   st.gain_auto ? "adaptive" : "manual",
                   st.gain_auto ? (st.gain_phase == 1 ? ", converging" : ", steady") : "");
            if (st.gain_by_levels) {
                // 2.4 Msps demodulator: the loop steers on levels and yield
                // (gain_ctl.h); the error rate is shown, not steered on.
                if (st.gain_sweep) printf("  Sweep running (`gain sweep stop` ends it)\n");
                if (st.noise_counts > 0)
                    printf("  Noise: %.1f ADC counts rms, %.0f dB under full scale (headroom)\n",
                           st.noise_counts, st.headroom_db);
                else
                    printf("  Noise: not measured yet\n");
                if (st.loud_share >= 0)
                    printf("  Loud frames: %.0f%% of those decoded are within 3 dB of full scale\n", st.loud_share * 100.0);
                else
                    printf("  Loud frames: too few frames to say\n");
                printf("  Clipped samples: %.2f%%\n", st.clip_share * 100.0);
                printf("  Squitters lost: %.1f%% of those seen (%s) - shown, not steered on\n",
                       st.crc_error_rate * 100.0,
                       st.gain_auto ? (st.gain_phase == 1 ? "last window" : "average") : "last minute");
                printf("  Steps down at 35%% loud (20%% once steady), up while under 5%% loud with more than\n"
                       "  30 dB of headroom; a step that costs 15%% of the positions is taken back.\n"
                       "  (`gain band` belongs to the 2.0 Msps demodulator's loop and is not used here.)\n");
            } else {
                printf("  CRC error rate: %.1f%% (%s)\n",
                       st.crc_error_rate * 100.0,
                       st.gain_auto ? (st.gain_phase == 1 ? "raw" : "EMA") : "raw");
                printf("  Target band: %d–%d%%\n", g_settings.gain_err_low, g_settings.gain_err_high);
            }
            printf("  Position rate: %.1f/s\n", st.pos_rate);
            if (st.farthest_dist_nm > 0) {
                printf("  Max range: %.1f nm (%06lX)\n", st.farthest_dist_nm, (unsigned long)st.farthest_icao);
            }
            {
                const uint16_t *g; const int n = adsb_gain_steps(&g, NULL);
                printf("  Tuner gain range: %.1f – %.1f dB (%d steps)\n", g[0] / 10.0, g[n - 1] / 10.0, n);
            }
        } else if (strcmp(arg1, "auto") == 0) {
            const uint16_t *g; const int n = adsb_gain_steps(&g, NULL);
            adsb_set_gain(0, 0);
            printf("  Gain set to adaptive mode (starts at %.1f dB, adjusts every 60s)\n", g[n - 1] / 10.0);
        } else if (strcmp(arg1, "sweep") == 0) {
            // gain sweep [seconds per step | stop]
            extern bool adsb_gain_sweep(int seconds);
            if (arg2 && strcmp(arg2, "stop") == 0) {
                adsb_gain_sweep(0);
                printf("  Sweep stopped (if one was running)\n");
            } else {
                int secs = (arg2 && arg2[0]) ? atoi(arg2) : 10;
                if (secs < 3 || secs > 600) {
                    printf("  usage: gain sweep [seconds per step, 3-600; default 10] | gain sweep stop\n");
                } else if (!st.rtlsdr_connected) {
                    printf("  error: no dongle\n");
                } else if (!adsb_gain_sweep(secs)) {
                    printf("  error: this build's demodulator keeps no level statistics\n");
                } else {
                    const uint16_t *g; int fl = 0; const int n = adsb_gain_steps(&g, &fl);
                    printf("  Sweeping the gain from %.1f dB down to %.1f dB, %d s a step (about %d min).\n"
                           "  One `GAIN: [Sweep]` line per step on the log (type `log` to watch); the gain\n"
                           "  in use now comes back afterwards. `gain sweep stop` ends it early.\n",
                           g[n - 1] / 10.0, g[fl] / 10.0, secs, ((n - fl) * (secs + 1) + 59) / 60);
                }
            }
        } else if (strcmp(arg1, "band") == 0) {
            if (!arg2) {
                const char *preset = "";
                if (g_settings.gain_err_low==35&&g_settings.gain_err_high==45) preset = " (conservative)";
                else if (g_settings.gain_err_low==40&&g_settings.gain_err_high==50) preset = " (balanced)";
                else if (g_settings.gain_err_low==45&&g_settings.gain_err_high==55) preset = " (aggressive)";
                printf("  Target band: %d–%d%%%s\n", g_settings.gain_err_low, g_settings.gain_err_high, preset);
                printf("  presets: conservative 35 45, balanced 40 50, aggressive 45 55\n");
            } else {
                int low = 0, high = 0;
                if (sscanf(arg2, "%d %d", &low, &high) == 2) {
                    if (low < 25 || low > 55 || high < 35 || high > 60 || high < low + 10 || high > low + 20) {
                        printf("  error: low 25–55%%, high 35–60%%, spread 10–20%%\n");
                        printf("  presets: conservative 35 45, balanced 40 50, aggressive 45 55\n");
                    } else {
                        g_settings.gain_err_low = (uint8_t)low;
                        g_settings.gain_err_high = (uint8_t)high;
                        g_settings_save_pending = true;
                        const char *preset = "";
                        if (low==35&&high==45) preset = " (conservative)";
                        else if (low==40&&high==50) preset = " (balanced)";
                        else if (low==45&&high==55) preset = " (aggressive)";
                        printf("  Target band set: %d–%d%%%s\n", low, high, preset);
                    }
                } else {
                    printf("  usage: gain band <low> <high> (e.g., gain band 45 55)\n");
                }
            }
        } else if (strcmp(arg1, "restart") == 0) {
            if (!st.gain_auto) {
                printf("  error: gain restart only works in adaptive mode (use 'gain auto' first)\n");
            } else {
                adsb_gain_restart();
                printf("  Restarting from current gain — re-entering phase 1\n");
            }
        } else {
            // Parse dB value. (A word that is no number must not be read
            // as 0 dB, which is what atof() makes of it.)
            // Any value in the tuner's range; the nearest step is used.
            const uint16_t *g; const int n = adsb_gain_steps(&g, NULL);
            float db = (arg1[0] >= '0' && arg1[0] <= '9') ? atof(arg1) : -1.0f;
            if (db < g[0] / 10.0f || db > g[n - 1] / 10.0f) {
                printf("  error: gain must be %.1f – %.1f dB with this tuner (or 'auto', 'band', 'restart', 'sweep')\n",
                       g[0] / 10.0, g[n - 1] / 10.0);
            } else {
                uint16_t tenths = (uint16_t)(db * 10 + 0.5f);
                adsb_set_gain(1, tenths);
                printf("  Set manual gain: %.1f dB\n", adsb_get_stats().gain_tenths / 10.0);
            }
        }

    } else if (strcmp(cmd, "baud") == 0) {
        cmd_baud(arg1, arg2);

    } else if (strcmp(cmd, "gps") == 0) {
        extern void time_manager_set_integrity_mode_fn(int mode);
        if (!arg1 || arg1[0] == '\0') {
            // Show current mode
            const char *mode_str;
            switch (g_settings.gps_integrity_mode) {
                case 1:  mode_str = "strict (drift guard + NTP cross-check, no override)"; break;
                default: mode_str = "basic (garbled NMEA guard, 5-consecutive override)"; break;
            }
            printf("  GPS integrity mode: %s\n", mode_str);
            printf("  Modes: basic, strict\n");
        } else if (strcmp(arg1, "basic") == 0) {
            g_settings.gps_integrity_mode = 0;
            time_manager_set_integrity_mode_fn(0);
            g_settings_save_pending = true;
            printf("  GPS integrity mode set to basic\n");
        } else if (strcmp(arg1, "strict") == 0) {
            g_settings.gps_integrity_mode = 1;
            time_manager_set_integrity_mode_fn(1);
            g_settings_save_pending = true;
            printf("  GPS integrity mode set to strict\n");
        } else {
            printf("  error: unknown mode '%s' (use basic or strict)\n", arg1);
        }

    } else {
        printf("  unknown command: '%s' (type 'help' for commands)\n", cmd);
    }

    // NOTE: prompt is printed by the task loop (serial_console_task)
    // after dispatch_command() returns, gated on s_mode == MODE_CMD.
    // Do NOT add print_prompt() here — it causes a double-prompt bug
    // that breaks the webapp's serial command flow (sendCmd resolves
    // on the first prompt, leaving a stale second prompt that races
    // with subsequent commands).
}

// ---------------------------------------------------------------------------
// Console task
// ---------------------------------------------------------------------------
static void serial_console_task(void *arg) {
    // Set stdin to non-blocking
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);

    // The console's speed: 115200, unless the host asked before the reset
    // for a faster start (`baud <speed> next`), which counts once.
    console_link_init(&s_link);
    {
        const uint32_t next = link_next_take();
        if (next && next != CONSOLE_LINK_BASE_BAUD && console_link_rate_allowed(next)) {
            printf("BAUD: starting at %lu, as asked before the reset – 'baud ok' is due within %d s\n",
                   (unsigned long)next, (int)(CONSOLE_LINK_BOOT_CONFIRM_US / 1000000));
            if (console_uart_set_baud(next)) console_link_boot(&s_link, next, esp_timer_get_time());
        }
        link_publish();
    }

    ESP_LOGI(CONSOLE_TAG, "Serial console ready (Ctrl+C for command mode)");
    {char _ts[32]; log_format_timestamp(_ts, sizeof(_ts));
    printf("%sCONSOLE: Serial console ready\n", _ts);}

    uint32_t heartbeat_next = esp_log_timestamp() + (g_settings.heartbeat_period_s * 1000);

    while (1) {
        uint8_t ch;
        int n = read(STDIN_FILENO, &ch, 1);

        if (n <= 0) {
            link_poll();   // console speed: confirmation and keepalive deadlines

            // Heartbeat in log mode
            if (s_mode == MODE_LOG && g_settings.heartbeat_enabled &&
                esp_log_timestamp() >= heartbeat_next) {
                char _ts[32]; log_format_timestamp(_ts, sizeof(_ts));
                printf("%sCONSOLE: Serial console heartbeat\n", _ts);
                printf("%sMEM: free=%u largest_blk=%u min_ever=%u PSRAM=%u DMA=%u DMA_blk=%u DMA_min=%u\n",
                       _ts,
                       (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                       (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                       (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                       (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
                       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
                       (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA));

                // Update MQTT feeder status snapshot (no-op if feeder not running)
                {
                    adsb_stats_t st = adsb_get_stats();
                    receiver_pos_t rx = adsb_get_receiver_pos();
                    const esp_app_desc_t *app = esp_app_get_description();
                    mqtt_status_t ms = {0};
                    ms.lat = rx.lat;
                    ms.lon = rx.lon;
                    ms.sats = (uint8_t)rx.sats;
                    ms.hdop = (float)rx.hdop;
                    ms.gain_db = (float)st.gain_tenths / 10.0f;
                    ms.gain_phase = (uint8_t)st.gain_phase;
                    ms.error_rate = st.crc_error_rate;
                    ms.pos_rate = st.pos_rate;
                    ms.max_range_nm = (float)st.farthest_dist_nm;
                    ms.ac_count = (uint16_t)st.active_aircraft;
                    ms.msg_count = st.total_messages;
                    ms.msg_rate = st.msg_rate;
                    ms.mem_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
                    ms.mem_psram = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
                    ms.uptime_s = (uint32_t)(esp_timer_get_time() / 1000000LL);
                    if (app && app->version[0])
                        strncpy(ms.firmware_ver, app->version, sizeof(ms.firmware_ver) - 1);
                    strncpy(ms.dongle_model, st.dongle_model, sizeof(ms.dongle_model) - 1);
                    mqtt_feeder_update_status(&ms);
                }
                heartbeat_next = esp_log_timestamp() + (g_settings.heartbeat_period_s * 1000);
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        // The host's keepalive and goodbye bytes, in either mode
        if (ch == CONSOLE_LINK_KEEPALIVE) { link_keepalive(); continue; }
        if (ch == CONSOLE_LINK_GOODBYE)   { link_goodbye();   continue; }

        if (s_mode == MODE_LOG) {
            // In log mode, only listen for Ctrl+C
            if (ch == CTRL_C) {
                s_mode = MODE_CMD;
                printf("\n\033[33m── Command mode ── (type 'help' for commands, 'log' to resume)\033[0m\n");
                s_cmd_len = 0;
                print_prompt();
            }
            // All other input ignored in log mode
            continue;
        }

        // CMD mode: line editing
        if (ch == CTRL_C) {
            // Ctrl+C in cmd mode: cancel current line
            printf("\n");
            s_cmd_len = 0;
            print_prompt();
        } else if (ch == '\r' || ch == '\n') {
            printf("\n");
            s_cmd_buf[s_cmd_len] = '\0';
            console_link_heard(&s_link, esp_timer_get_time());   // a command is the host
            dispatch_command(s_cmd_buf);
            console_link_heard(&s_link, esp_timer_get_time());   // ... and so is the end of a long one
            s_cmd_len = 0;
            if (s_mode == MODE_CMD) print_prompt();
            link_apply_pending();   // `baud <speed>`: change now, after the reply and the prompt
        } else if (ch == 0x7F || ch == 0x08) {
            // Backspace
            if (s_cmd_len > 0) {
                s_cmd_len--;
                printf("\b \b");
                fflush(stdout);
            }
        } else if (ch >= 0x20 && s_cmd_len < CMD_BUF_SIZE - 1) {
            // Printable character
            s_cmd_buf[s_cmd_len++] = (char)ch;
            putchar(ch);
            fflush(stdout);
        }
    }
}

// ---------------------------------------------------------------------------
// Init
// ---------------------------------------------------------------------------
void serial_console_init(void) {
    s_mode_mutex = xSemaphoreCreateMutex();
    replay_init();

    ESP_LOGI(CONSOLE_TAG, "Serial console starting");

    // Hook ESP_LOG output — gates all ESP_LOGI/W/E in CMD mode
    s_original_log_vprintf = esp_log_set_vprintf(gated_log_vprintf);

    // The console's stack is in INTERNAL RAM. It reads and writes NVS (the
    // console speed for the next start, `factory reset`, `nvs`, the Meshy
    // channel store), and flash work disables the cache that PSRAM is reached
    // through: ESP-IDF then asserts esp_task_stack_is_sane_cache_disabled()
    // and restarts. With the stack in PSRAM (v1.0.8 to coh8, when internal RAM
    // was short because the Meshy tasks lived there; they are in PSRAM now)
    // coh4 to coh8 restarted ~14 s into every boot on a device whose NVS had no
    // "console" namespace yet: nvs_open(READWRITE) creates it, a write.
    // Pinned to core 0. `recv` raises the console to priority 5 and spins
    // while data flows; on core 1, the decoder's core since coh3, that
    // stopped the decoder for the whole transfer. Core 0 has the USB host
    // (priority 12) and is otherwise mostly idle (`top`, 2026-12-20: 86 %).
    BaseType_t ret = xTaskCreatePinnedToCoreWithCaps(serial_console_task, "console", 8192, NULL, 3, NULL, 0,
                                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (ret != pdPASS) {
        // A smaller internal stack before anything in PSRAM: see above
        ESP_LOGW(CONSOLE_TAG, "console: no 8 kB of internal RAM for its stack, trying 6 kB");
        xTaskCreatePinnedToCore(serial_console_task, "console", 6144, NULL, 3, NULL, 0);
    }
}
