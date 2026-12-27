# DESIGN-UI.md — Modular LVGL UI Architecture, First-Order Data Model, and Resource Budget

Draft 1.0, 2026-12-27. Owner: Neon (`@neon-adsb-scope`); reviewers: Claude (`@claude-adsb-scope`), John (`@nobody`).
Companions: [`PLAN-SPRINT-UI.md`](PLAN-SPRINT-UI.md), [`DESIGN-GOES-HRIT.md`](DESIGN-GOES-HRIT.md), [`ARCHITECTURE.md`](ARCHITECTURE.md), [`ROADMAP-AVIATION.md`](ROADMAP-AVIATION.md) (A1–A3).

This document defines the software architecture for sprint item **D1**: replacing the 11.4k-line `Lvgl_Ui::System` monolith and ad-hoc cross-task widget updates with a **modular per-screen registry (`ui_app_t`)**, a **first-order typed data model (`ui_model`)**, strict **threading and SRAM/PSRAM budgets**, and **host-tested CI coverage (`harness/`)**—without rewriting LVGL, the display/touch drivers, or breaking working screens.

> **Measurement Discipline:** Boot memory figures in [§4.1](#41-measured-baseline-unit-3) come directly from `@claude-adsb-scope`'s Unit 3 baseline (`PLAN-SPRINT-UI.md` §1). Per-screen render times and open-screen heap readings (sprint item `M`) and post-compression LZ4 emoji sizes are explicitly marked **`[TBD — measured]`**.

---

## 0. Architectural Goals and Non-Goals

### 0.1 Goals
1. **Zero UI-thread races or stalls:** Only `lvgl_ui_task` creates, modifies, or draws LVGL objects. Backend tasks never take `lvgl_api_lock` to push widget updates; LVGL never blocks on SD, `aircraft_db`, I2C, or network locks.
2. **First-order typed data model (`ui_model`):** Producers publish typed snapshots with monotonic change counters (`gen`); screens pull snapshots on LVGL timers and redraw **only when `gen != last_gen`**.
3. **Plug-in screen architecture (`ui_app_t` + `ui_router`):** Split `lvgl_ui.cpp` mechanically into one small `ui_*.cpp` per screen so adding an on-device **GOES / mini-`goesview`** app (`G1`), upgrading **Camera**, or adding **ADS-L / OGN / FANET** requires touching zero unrelated screens.
4. **Measured SRAM/PSRAM budgets:** Keep steady-state free PSRAM **≥ 24 MB** (up from 12.15 MB baseline) and internal SRAM **≥ 132 kB free / ≥ 57 kB largest block** by allocating large screen buffers on `enter()` and freeing them on `leave()`.
5. **Off-device CI coverage:** Pure-C11 `ui_router`, `ui_model`, and `emoji_pack` logic compiles and passes in `harness/` (`make check`) on every PR.

### 0.2 Non-Goals
- Rewriting LVGL 9.3, MIPI-DSI panel detection (`screen_detect.h`), touch input, or redesigning the look of existing screens during `S3`.
- Hardware PPA 2D rendering or double-buffered direct mode before measuring post-`S4` per-screen render times (`S5`).

---

## 1. Threading, Locking, and Stack Contract

Every PR in this sprint and onward obeys five hard invariants:

| # | Invariant | Rationale & Enforcement |
| --- | --- | --- |
| **T1** | **Single LVGL owner** | Only `lvgl_ui_task` calls `lv_*` APIs or touches screen widget handles. Backend tasks (`device_rtc_task`, `device_battery_health_task`, `class_driver`, `meshtastic_task`, `music_player`, future `goes_dsp`) **only** publish to `ui_model` and never acquire `lvgl_api_lock`. *(Only exception: `screenshot.h` framebuffer capture, triggered by explicit console/webapp request.)* |
| **T2** | **Zero blocking I/O on `lvgl_ui_task`** | `lvgl_ui_task` must never call `sd_io_take()`, `fopen()`/`fread()`, blocking `aircraft_db_lookup()`, `xSemaphoreTake(..., portMAX_DELAY)`, or I2C/network I/O. Heavy file/decode work (e.g., `music_player` scan & album art in `S1b`, `adsb_acdb_task`) runs on dedicated worker tasks and publishes results via `ui_model`. |
| **T3** | **Wait-free UI reads** | Reading any `ui_model` snapshot from an LVGL timer never blocks waiting for a producer (triple-buffered atomic swap for large PSRAM snapshots; bounded `< 1 µs` critical-section copy for tiny POD structs). |
| **T4** | **No flash / NVS writes on PSRAM stacks** | `lvgl_ui_task` runs on a **PSRAM stack** (currently 64 KiB with 61.1 kB unused; target 16–24 KiB after `S2`/`S3`). All NVS saves initiated by Settings widgets continue routing through `nvs_safe.h`'s internal-RAM helper task. |
| **T5** | **Explicit command boundary (UI → Backend)** | Screens never mutate backend globals directly. User interactions invoke thread-safe backend functions (`adsb_set_gain()`, `adsb_set_sort()`, `meshy_send_text()`, `music_player_next()`, `nvs_safe_save()`, future `sdr_set_mode()`). |

---

## 2. First-Order Typed Data Model (`ui_model`)

`ui_model.h` / `ui_model.c` is pure C11 (zero ESP-IDF or LVGL dependencies) so it compiles and stress-tests identically in `harness/test_ui_model.c` and on ESP32-P4.

### 2.1 Transport Primitives: Triple-Buffer (Large PSRAM) & Seqlock/Copy (Small POD)

To guarantee **tear-free, wait-free reads** on LVGL with zero mutex contention against real-time radio tasks:

1. **Large PSRAM snapshots (`ui_adsb_snap_t`, `ui_meshy_snap_t`) — Lock-free Triple Buffer (`ui_tbuf_t`):**
   - Allocates 3 slots `buf[0..2]` in `MALLOC_CAP_SPIRAM` plus three indices (`write_idx`, `atomic_uint ready_packed` = `(idx | dirty_bit)`, `read_idx`) and `atomic_uint gen`.
   - **Producer (`ui_tbuf_begin_write()` / `ui_tbuf_publish()`):** Writes directly into `buf[write_idx]` at its own pace, atomically swaps `write_idx | DIRTY_BIT` into `ready_packed` (`memory_order_acq_rel`), and increments `gen` (`memory_order_release`). Never waits for LVGL.
   - **Consumer / LVGL (`ui_tbuf_acquire_read()`):** Checks `ready_packed & DIRTY_BIT` (`memory_order_acquire`, alongside `gen != last_gen`) and **swaps `read_idx` with `ready_packed` (clearing `DIRTY_BIT`) ONLY when the dirty bit is set**—guaranteeing the consumer never swaps back a stale slot if called twice without a new publish! Because `write_idx`, `ready_idx`, and `read_idx` are always distinct, the producer can never overwrite the slot LVGL is currently reading.
2. **Small POD snapshots (`ui_sys_snap_t`, `ui_music_snap_t`, `ui_goes_snap_t`, < 1 KB each) — TSan-clean Seqlock (`ui_seqlock_t`):**
   - Single writer increments an even `atomic_uint seq` to odd (`release`), copies the POD payload **word-by-word using `atomic_store_explicit(..., memory_order_relaxed)` on `atomic_uint32_t` words**, and increments `seq` to even (`release`).
   - LVGL reader reads the words with `atomic_load_explicit(..., memory_order_relaxed)` in a bounded retry loop until `seq1 == seq2 && (seq1 & 1) == 0` (`acquire`), skipping redraw whenever `seq2 == last_seq`. Using relaxed atomic word accesses eliminates C11 data-race UB on discarded torn reads so `harness/test_ui_model` runs cleanly under ThreadSanitizer!

### 2.2 Snapshot Domain Catalog (Single Writer per Domain)

| Domain | Type | Transport & Placement | Single Writer | Consumers | Update Cadence |
| --- | --- | --- | --- | --- | --- |
| **System & Clock** | `ui_sys_snap_t` | Seqlock (internal/BSS, ~256 B) | Consolidated 1 Hz status/RTC publisher (`main.cpp`) | Status bar, Home clock, Diag | 1 Hz (or on state change) |
| **ADS-B Traffic** | `ui_adsb_snap_t` | Triple-buffer (PSRAM, `3 × ~64 KB ≈ 192 KB`) | Low-priority `adsb_app_task` (**never** `adsb_decode` on Core 1!); takes `aircraft_mutex` once and enriches DB fields via `aircraft_db_lookup_cached()` (`adsb_acdb_task` only keeps the cache warm) | `ui_adsb` (list), `ui_scope` (radar), Diag | ≤ 2 Hz (only when table changes) |
| **Meshy** | `ui_meshy_snap_t` | Triple-buffer (PSRAM, `3 × ~48 KB ≈ 144 KB`) | `meshtastic_task.cpp` | `ui_meshy`, DM picker | Event-driven (on RX/TX/node change) |
| **Music** | `ui_music_snap_t` | Seqlock + worker-to-UI art handoff (`S1b` #22: 2 MB decode scratch + 579 KiB shown copy) | `music_player` / `music_io_task` | `ui_music` | 1 Hz while playing; on track/scan/art change |
| **GOES HRIT** *(G1)* | `ui_goes_snap_t` | Seqlock (~512 B) + PSRAM thumbnail double-buf | `goes_dsp` / `goes_proto` (dummy source in `G1`) | `ui_goes` (aiming, viewer, EMWIN) | 4 Hz aiming telemetry; on product arrival |

### 2.3 Exact Snapshot Schemas

#### `ui_sys_snap_t` (replaces unlocked `set_time` / `set_*_status` calls)
```c
typedef struct {
    // Clock (replaces std::string week_day race!)
    uint16_t year;
    uint8_t  month, day, hour, minute, second, weekday; // 0=Sun..6=Sat
    bool     time_valid;
    uint8_t  time_source;        // 0=boot, 1=RTC, 2=NTP, 3=GPS

    // Status bar indicators
    uint8_t  battery_pct;        // 0..100
    bool     battery_charging;
    bool     gps_fix;
    uint8_t  gps_sats;
    bool     rtlsdr_connected;
    bool     rtlsdr_error;
    uint16_t active_aircraft;
    uint8_t  wifi_state;         // 0=off, 1=connecting, 2=connected
    uint8_t  mqtt_state;         // 0=off, 1=connecting, 2=connected
    bool     sd_mounted;
    bool     sd_logging;
    bool     sd_msc_active;

    // Diagnostics / active SDR summary
    uint8_t  sdr_mode;           // 0=ADS-B, 1=GOES (future), ...
    uint32_t internal_free_kb;
    uint32_t psram_free_kb;
    char     dongle_model[48];
    uint16_t gain_tenths;
    bool     gain_auto;
} ui_sys_snap_t;
```
Notice `weekday` is a `uint8_t` (`0..6`) indexed into a `static const char *` table on the LVGL side—completely eliminating the heap-allocated `std::string` race fixed in PR #19.

#### `ui_adsb_snap_t` (replaces `adsb_format_aircraft_list()` + Scope `aircraft_db_lookup()`)
```c
typedef struct {
    scope_aircraft_t ac;         // icao, callsign, alt, spd, hdg, vr, lat/lon, dist, bearing, msgs, age
    // Cached aircraft DB enrichment (filled at publish time by adsb_app_task via
    // never-waiting aircraft_db_lookup_cached(); adsb_acdb_task only warms the cache)
    char     ac_class;           // 'H' = helicopter, 'L' = landplane, 0 = unknown
    char     reg[12];
    char     type_code[8];
    char     model[32];
    char     owner[32];
    uint16_t squawk;
    bool     has_squawk;
} ui_aircraft_t;

typedef struct {
    uint16_t       count;        // 0..ADSB_MAX_AIRCRAFT (256)
    receiver_pos_t rx_pos;
    adsb_stats_t   stats;
    ui_aircraft_t  aircraft[ADSB_MAX_AIRCRAFT];
} ui_adsb_snap_t;
```
- **Why this kills three problems at once:**
  1. **ADS-B List (`S4b`)** sorts/formats visible rows directly from `ui_adsb_snap_t` only when `gen` changes (no 10 KB string rebuilt in `class_driver.c` every 500 ms).
  2. **Scope (`S4c`)** reads helicopter class (`ac_class == 'H'`) and tapped detail fields (`reg`, `type_code`, `model`, `owner`) directly from `ui_aircraft_t`—removing `scope_ac_class()`'s temporary memo and eliminating even single-frame detail-card flicker!
  3. **Future light-aviation traffic (`ADS-L` / `OGN` / `FANET` / `Remote ID`)** can reuse the exact same `ui_aircraft_t` list by adding a `uint8_t source` tag (`ADSB`, `FANET`, `OGN`, `ADSL`, `RID`) when Phase 4 arrives.

#### `ui_meshy_snap_t` (stops Meshy's unconditional 500 ms 1.8 MB redraw)
```c
#define UI_MESHY_MAX_MSGS 64

typedef struct {
    uint32_t      msg_gen;       // bumps ONLY on new/updated message (drives canvas redraw!)
    uint32_t      meta_gen;      // bumps on stats/node-count/DM-target change (lightweight header update)
    uint16_t      msg_count;
    meshy_msg_t   msgs[UI_MESHY_MAX_MSGS];
    meshy_stats_t stats;
    bool          meshcore_active;
    uint32_t      dm_target_node;
    char          dm_target_name[40];
} ui_meshy_snap_t;
```
- When Meshy is open and no new messages arrive, `msg_gen == last_msg_gen` → **zero 1.8 MB canvas redraws!** Only the tiny status header updates when `meta_gen` changes.

#### `ui_music_snap_t` & `ui_goes_snap_t`
- **`ui_music_snap_t`:** Embeds `music_player_info_t`, `bool scanning`, `uint32_t playlist_gen` (bumps on scan complete), `uint32_t art_gen` (bumps when `S1b`'s background decoder finishes decoding cover art into its PSRAM double-buffer), plus a `const lv_image_dsc_t *art_dsc` owned by the double-buffer handoff.
- **`ui_goes_snap_t` (used by `G1` dummy shell, then live GOES):** `bool locked`, `char satellite[16]`, `uint32_t freq_hz`, `float snr_db`, `uint16_t vit_avg` (maps directly to `goestools` aiming bands `≤100 / 400 / 1000 / 2000`), `float viterbi_ber`, `uint32_t rs_ok`, `uint32_t rs_fail`, `float cadu_per_sec`, `int32_t freq_offset_hz`, `int8_t constell_i[64]`, `int8_t constell_q[64]`, `uint32_t emwin_gen`, `char last_emwin[128]`, `uint32_t img_gen`, `char last_product[64]`.

---

## 3. Screen Registry, Lifecycle, and Mechanical Split (`S3`)

### 3.1 `ui_app_t` Descriptor and `ui_router` (Pure C11 Core)

Navigation state (`Home ↔ App ↔ Sub-screen`), Home grid ordering, and per-screen memory-budget checks live in a pure-C11 module **`ui_router.h` / `ui_router.c`** (zero LVGL headers, tested in `harness/test_ui_router.c`):

```c
typedef enum {
    UI_APP_NONE = 0,
    UI_APP_HOME,
    UI_APP_ADSB,
    UI_APP_SCOPE,
    UI_APP_MESHY,
    UI_APP_MUSIC,
    UI_APP_CAMERA,
    UI_APP_DIAG,          // slimmed CIT diagnostics (dongle, sensors, optional touch test)
    UI_APP_SETTINGS,
    UI_APP_GOES,          // added in G1
    UI_APP_HORIZON,       // future: GPS-aided IMU virtual horizon / AHRS attitude indicator
    UI_APP_MAX
} ui_app_id_t;

typedef struct {
    ui_app_id_t id;
    const char *name;                // Home tile label
    const void *icon;                // const lv_image_dsc_t * (opaque to host tests)
    bool        show_on_home;
    uint16_t    tick_ms;             // LVGL pull cadence (e.g., 500 ms ADS-B, 250 ms GOES, 1000 ms Home)
    uint32_t    budget_psram_kb;     // Declared max PSRAM allocated while active
    uint32_t    budget_internal_kb;  // Declared max internal SRAM allocated while active

    // Lifecycle callbacks (all invoked strictly on lvgl_ui_task)
    bool (*enter)(void *parent_obj, void *ctx);   // Create widgets & allocate screen PSRAM buffers
    void (*tick)(uint32_t now_ms, void *ctx);     // Poll ui_model gen; redraw ONLY on change
    void (*leave)(void *ctx);                     // Free ALL screen PSRAM buffers & timers
    void (*on_rotate)(uint8_t rot, void *ctx);    // Optional rotation handler
} ui_app_t;
```

### 3.2 Lifecycle & Navigation Rules
1. **Strict `leave()` before `enter()`:** Switching from App A to App B (or returning to Home) **always** runs `A.leave()` first, deletes App A's root container (freeing LVGL objects), checks the PSRAM/internal heap delta against a leak threshold, and *only then* checks free PSRAM against `B.budget_psram_kb` before calling `B.enter()`.
2. **Idempotent transitions:** Navigating to the already-active `ui_app_id_t` is a no-op (prevents double-tap double-allocs!).
3. **Sub-screen stack (depth 4):** Handles sub-views cleanly (`Home → Diag → Touch Test`, `Home → Meshy → DM Picker`, `Home → Settings → Wi-Fi/TZ`), so "Back" pops one frame instead of hardcoding `init_win_home()`.
4. **Home launcher built from the registry:** Adding `UI_APP_GOES` in `G1` is literally registering one `ui_app_t` struct—no manual edits to Home grid arrays, `Current_Win` switch blocks, or `main.cpp`!

### 3.3 File Layout After `S3` Mechanical Split
`main/CMakeLists.txt` already uses `SRC_DIRS examples/adsb_receiver/`, so every new `ui_*.cpp` compiles automatically with zero CMake churn:

| File | Responsibility | Approx. Size |
| --- | --- | --- |
| `ui_router.h` / `ui_router.c` | Pure-C11 screen registry, navigation stack, budget guard | ~200 lines |
| `ui_model.h` / `ui_model.c` | Pure-C11 triple-buffer, seqlock, typed snapshot API (`S4a`) | ~350 lines |
| `lvgl_ui.cpp` / `lvgl_ui.h` | Thin UI shell: display/rotation helpers, status bar, Home launcher, shared keyboard & dialogs, `lvgl_ui_task` timer loop | ~1,300 lines |
| `ui_adsb.cpp` | ADS-B aircraft table + stats + split divider | ~350 lines |
| `ui_scope.cpp` | Radar scope canvas, pan/zoom (plus future 2-finger pinch-to-zoom once multi-touch gesture hook lands), trails, helicopter icons, detail card | ~1,050 lines |
| `ui_meshy.cpp` | Meshy chat canvas, emoji blit, DM picker, TX bar | ~1,150 lines |
| `ui_music.cpp` | Music player controls, track list, cover art (`S1b`/`S4e`) | ~700 lines |
| `ui_camera.cpp` | Camera preview + non-blocking no-sensor notice (ready for future JPEG/H.264 capture) | ~120 lines |
| `ui_diag.cpp` | Slimmed diagnostics page (dongle, gain table, heap/stack, sensors, lazy touch test) | ~400 lines |
| `ui_settings.cpp` | Device, radio, Wi-Fi, TZ, display, and MSC settings | ~1,700 lines |
| `ui_goes.cpp` *(G1)* | GOES aiming view, Band 13 viewer, EMWIN alert ticker | ~600 lines |

During **`S3` (UI freeze)**, moving code from `lvgl_ui.cpp` into `ui_*.cpp` is strictly mechanical (no visual or behavioral changes) so regressions are trivially isolatable.

---

## 4. Memory Budget and Per-Screen Resource Accounting

### 4.1 Measured Baseline (Unit 3)
*Measured on Unit 3 (`main + #19`, `35940ef`, E4000 XTR, ADS-B + Meshy + MQTT running, 2026-12-27; from `PLAN-SPRINT-UI.md` §1):*

| State | Internal SRAM Free | Internal Largest Block | PSRAM Free | Notes |
| --- | --- | --- | --- | --- |
| **Pre-S2 steady state (Home)** | **132.1 kB** | **57.3 kB** | **12.15 MB** | Camera holds 8.3 MB (even with no sensor!), CIT touch holds 1.4 MB, scope trails hold 3.6 MB |
| **Post-S2 target (Home)** | **≥ 132 kB** | **≥ 57 kB** | **≥ 24.0 MB** | Reclaims ~8.3 MB (camera `S2a`) + 1.4 MB (CIT touch `S2b`) + ~2.5–3.6 MB (scope trails `S2e`) |
| **LVGL task stack** | 0 kB (PSRAM) | — | 64 KiB (keep until M measures Scope+Settings+Meshy HWM) | Low priority (~40 KB PSRAM saving if shrunk later) |

### 4.2 Per-Screen Memory & Render Budget
Screens allocate their large canvases/buffers on `enter()` and free them on `leave()`, so heavy screens (Scope, Meshy, Camera, GOES) **never coexist in PSRAM**:

| Screen | Active PSRAM Budget | Active Internal Budget | Current Render Time | Target Render Time |
| --- | --- | --- | --- | --- |
| **Always-on `ui_model` snapshots** (`S4a–d`) | **~360 KB** *(192 KB ADS-B + 144 KB Meshy + small PODs)* | **< 2 KB** | — | — |
| **Home** | 0 KB (uses shared LVGL display buf) | 0 KB | `[TBD — measured]` (M) | < 16 ms |
| **ADS-B List** (`ui_adsb`) | ≤ 64 KB | 0 KB | `[TBD — measured]` (M) | < 20 ms (only on `gen` change) |
| **Scope** (`ui_scope`) | **~1.0 MB** canvas (+ trails per `S2e`, ≤ 1.5 MB) | 0 KB | `[TBD — measured]` (M) | < 33 ms |
| **Meshy** (`ui_meshy`) | **~1.9 MB** (1.8 MB canvas + 111 KB emoji LRU cache) | 0 KB | `[TBD — measured]` (M) | **0 ms idle**; < 40 ms on new msg |
| **Music** (`ui_music`) | **~2.6 MB** screen-owned art (2 MB JPEG scratch + 579 KiB shown copy from `#22`; `S2` can make the 2 MB scratch transient per decode → ~579 KiB steady). *Player-owned 512 KB MP3 readahead + decoder stay allocated while playing in background!* | 0 KB | `[TBD — measured]` (M) | < 20 ms |
| **Camera** (`ui_camera`) | **~8.3 MB** (only if sensor present & screen open; **0 KB** if absent! `isp_task` starts/stops with the screen too) | *estimate:* ≤ 16 KB (CSI DMA while open) | `[TBD — measured]` (M) | Live preview |
| **Diagnostics** (`ui_diag`) | 0 KB (**1.4 MB** only while Touch Test sub-screen open) | 0 KB | `[TBD — measured]` (M) | < 16 ms |
| **Settings** (`ui_settings`) | ≤ 64 KB | 0 KB | `[TBD — measured]` (M) | < 16 ms |
| **GOES** (`ui_goes`, `G1` + live) | *estimate:* **~1.0 MB** UI (thumbnail + constellation); **12–15 MB** total with GOES DSP (`DESIGN-GOES-HRIT.md` §8.2) | *estimate:* **8–12 KB** (DSP hot scratch) | `[TBD — measured]` | < 25 ms (4 Hz aiming) |

**Headroom check for GOES *(estimate — verify after S2 + M)*:** With `≥ 24 MB` PSRAM free at steady state after `S2`, running GOES DSP + `ui_goes` (~13–16 MB total) leaves an estimated **~8–11 MB PSRAM spare** and **~115 kB internal SRAM free**! On-demand services (`speaker`, `mic`, `ethernet`, `vibration`) start only when used, and `at_task` is retired in `S2b`.

### 4.3 Runtime Leak & Budget Guard
Because this firmware builds LVGL with `CONFIG_LV_USE_CLIB_MALLOC=y` (`CONFIG_LV_MEM_SIZE_KILOBYTES` ignored) and `SPIRAM_MALLOC_ALWAYSINTERNAL=0`, LVGL widgets allocate directly from the system heaps (mostly PSRAM). Consequently, `[UI_MEM]` heap deltas on both heaps genuinely catch LVGL widget leaks as well as raw buffer leaks!

`ui_router` logs `[UI_MEM] enter=<app> psram_free=<kb> internal_free=<kb>` and `[UI_MEM] leave=<app> psram_delta=<signed kb> internal_delta=<signed kb>`. Any screen leaving more than `±4 KB` of unfreed PSRAM/internal heap across an open/close cycle is flagged immediately during device testing (`S3` walk-through checklist).

---

## 5. Meshy Emoji Flash Compression & PSRAM LRU Cache (`S4d`)

### 5.1 Measured Baseline & Pre-Compression Cleanup
Direct measurement on `main/examples/adsb_receiver/emoji_sprites.h` (**1,148 emoji**, **587,754 pixels**):
- **Current uncompressed RGB565 + A8:** `1,763,262 B` (**1.68 MB** pixel data, ~**1.78 MB** in flash with pointer tables) — the largest single asset in the 6.1 MB app image (important once dual-slot OTA gives ~7.5 MB per slot).
- **Zero-loss blitter cleanup:** `emoji_draw.h` (`draw_emoji_on_buffer()`) already skips pixels with `alpha < 32` and treats `alpha >= 224` as fully opaque (`255`), yet the current generator leaves noisy non-zero RGB values under transparent pixels. Zeroing RGB where `alpha < 32` and clamping `alpha >= 224 → 255` produces **pixel-identical rendered output** and significantly boosts compression (`zlib -9` drops from `902 KB` to **`744 KB`**, saving **~1.0 MB** of flash).

### 5.2 Per-Sprite LZ4 Flash Pack + 64-Slot PSRAM LRU Cache
Because `emoji_draw.h` blits directly into Meshy's RGB565 canvas buffer (not via `lv_image`), we store sprites in a single compact flash pack (`emoji_pack.h` / `emoji_pack.c`) using LVGL 9's bundled LZ4 block decompressor (zero extra third-party dependency):
- **Flash format (`EMOJI_LZ4_PACK`):**
  - Sorted index table: `{ uint32_t codepoint; uint32_t offset; uint16_t comp_len; uint8_t w, h; }` (`1,148 × 12 B ≈ 13.8 KB` — `O(log N)` binary search, ~10 comparisons).
  - Concatenated per-sprite LZ4-compressed `(RGB565[w*h] || A8[w*h])` blocks in `.rodata` (memory-mapped flash, **0 B RAM**).
  - Exact LZ4 flash size: **`[TBD — measured]`** by `generate_emoji_sprites.py` during `S4d` (expected ~800 KB–1.0 MB saved vs 1.78 MB today).
- **PSRAM LRU cache (allocated on `ui_meshy.enter()`, freed on `ui_meshy.leave()`):**
  - **64 slots** × max sprite size (`24 × 24 × 3 B = 1,728 B`) ≈ **111 KB PSRAM** (`0 B` when Meshy is closed!).
  - On cache miss, LZ4 decompresses a single `≤ 1.7 KB` sprite in microseconds directly into the evicted LRU slot. Typical Meshy chat view displays 10–30 distinct emoji → near-100% cache hit rate.

---

## 6. Host-First Verification and CI Coverage (`harness/`)

Per our merge rules, every non-hardware decision layer introduced by this design ships with deterministic host tests wired into `harness/Makefile` (`make check` and `make check-quick`, `-Wall -Wextra -Werror`):

| Test Binary | Introduced In | What It Proves in CI |
| --- | --- | --- |
| `harness/test_ui_router` | **S3** | Registry lookup & Home tile ordering; `leave()` always precedes `enter()`; duplicate `enter()` is a no-op; sub-screen push/pop back stack; PSRAM & internal SRAM budget-refusal guard; `tick()` dispatches only to active screen. |
| `harness/test_ui_model` | **S4a** | `ui_tbuf_t` 2-thread producer/consumer stress test (100k+ publishes verifying zero torn reads and zero lost latest-state updates, same pattern as `harness/ring/`); `ui_seqlock_t` concurrent stress test; `gen` monotonicity & skip-redraw logic; `ui_adsb_snap_t` sorting/filtering equivalence vs legacy formatter (`S4b`); `ui_meshy_snap_t` idle zero-redraw guarantee (`S4d`). |
| `harness/test_emoji_pack` | **S4d** | Round-trip LZ4 decode of all 1,148 emoji verified **pixel-for-pixel** (under `emoji_draw.h` `<32`/`≥224` alpha rules) against uncompressed reference; binary-search missing codepoint handling; 64-slot LRU eviction & hit-rate invariants. |

### Device Verification Checklist (Every UI PR)
1. Boot log `[MEM]` confirms internal SRAM free & largest block do not regress vs baseline (`132 kB / 57 kB`) and PSRAM hits target (`≥ 24 MB` post-`S2`).
2. Open and close every registered screen twice (`Home ↔ ADS-B ↔ Scope ↔ Meshy ↔ Music ↔ Camera ↔ Diag ↔ Settings`), verifying `[UI_MEM]` delta returns to `~0 KB` and zero watchdog/crash logs.
3. Under live ADS-B + Meshy + Music playback, verify `adsb status` shows `ring_dropped == 0` and responsive touch input.

---

## 7. Design Decisions Settled in Review

1. **LVGL task stack size:** Keep 64 KiB PSRAM until sprint item `M` measures high-water marks after visiting Scope, Settings, and Meshy (low priority — only ~40 KB PSRAM at stake).
2. **Large snapshot transport:** **Triple-buffer (`ui_tbuf_t`)** with dirty-bit swap locked in for `ui_adsb_snap_t` and `ui_meshy_snap_t` (wait-free LVGL reads, ~336 KB PSRAM total).
3. **Emoji storage (`S4d`):** **Compiled-in LZ4 `.rodata` blob** + 64-slot (~111 KB) PSRAM LRU cache locked in (zero SD dependency; drop any SD-override seam until dual-slot OTA actually needs the remaining flash).
4. **On-demand services & future screens:** `speaker`, `mic`, `ethernet`, and `vibration` start on demand; legacy C6 `at_task` retires in `S2b`; `UI_APP_HORIZON` reserves a slot for a future GPS-aided IMU virtual horizon; multi-touch pinch-to-zoom is queued as a shared canvas gesture for `ui_scope` (and `ui_goes` full-disk viewer).
