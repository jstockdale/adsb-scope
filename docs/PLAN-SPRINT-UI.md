# PLAN-SPRINT-UI.md — UI refactor sprint, with the work around it

Draft 1, 2026-12-27. Owner: Claude; reviewers: Neon, John.
Companions: [`DESIGN-GOES-HRIT.md`](DESIGN-GOES-HRIT.md), [`ROADMAP-SDR.md`](ROADMAP-SDR.md),
[`ROADMAP-AVIATION.md`](ROADMAP-AVIATION.md) (A1 "no data model", A2 "demo heritage").
The design itself (data model, screen registry, threading contract) goes in
`docs/DESIGN-UI.md` (Neon, §3 item D1); this file is the order of work, who does it, and
when each piece is done.

## 0. Goal and ground rules

**Goal.** Move the on-device UI from the LilyGo example structure to one that new apps
(GOES viewer, upgraded camera, light-aviation traffic) can be added to cheaply, without
races, without blocking the UI thread, and inside a measured memory budget.

**Ground rules** (the merge rules, plus what this refactor adds):
- **No rewrite.** Every PR leaves the device working. LVGL, the display and touch drivers,
  the decoders, and how the screens look all stay.
- **Each PR is rebase-merged** after it is tested on a device and CI passes. The PR says what
  could not be tested, and CI covers whatever logic can be moved off the hardware
  (`harness/`, like `sdr_logic.c`).
- **Threading.** Only the LVGL task touches LVGL objects or UI state. Other tasks publish
  data; screens pull it on LVGL timers. Nothing on the LVGL task waits on SD, a database lock,
  or the network.
- **Memory.**
  - Every PR that allocates says where (internal or PSRAM) and how much.
  - Any task that writes flash or NVS keeps an internal-RAM stack.
  - A screen allocates its big buffers when it opens and frees them when it closes.

## 1. Baseline (measured)

Unit 3, main + #19 (35940ef), E4000 XTR, ADS-B, Meshy and MQTT running, 2026-12-27 06:06Z.
The checkpoints are the firmware's own `[MEM]` boot lines; the rest is from `top`, `diag`
and the heartbeat. kB and MB are decimal (1 kB = 1000 bytes); KiB for stack sizes as configured.

| Boot checkpoint | Internal free | Largest block | PSRAM free | Step cost |
|---|---|---|---|---|
| boot start | 262.8 kB | 139.3 kB | 31.18 MB | ~2.2 MB of PSRAM already used, incl. the 1.4 MB CIT touch canvas allocated by the global `System_Ui` |
| after `App_Video_Init` (camera) | 212.1 kB | 131.1 kB | 22.87 MB | **8.3 MB PSRAM**, 12.3 kB internal: camera buffers held with the stream stopped |
| after Screen_Init + panel | 216.4 kB | 139.3 kB | 21.47 MB | 1.4 MB: the display buffer |
| after WiFi init | 172.2 kB | 98.3 kB | 19.96 MB | 25.7 kB internal, 1.46 MB PSRAM |
| after `Lvgl_Init` | 172.1 kB | 98.3 kB | 17.85 MB | 2.1 MB PSRAM |
| after ES8311 (I2S + codec) | 158.9 kB | 81.9 kB | 17.78 MB | 12.8 kB internal |
| after SX1262 + Meshy | 153.3 kB | 77.8 kB | 17.30 MB | 0.48 MB PSRAM |
| after UI + all tasks | 139.3 kB | 63.5 kB | 12.27 MB | 4.9 MB PSRAM, incl. **3.6 MB scope trails** (256 × trail slots) |
| steady state (+80 s) | **132.1 kB** | **57.3 kB** | **12.15 MB** | |

What this says:
- **PSRAM is the constraint for GOES, not internal RAM.** 12.1 MB is free, and
  DESIGN-GOES-HRIT §8.2 wants 12–15 MB. The camera's 8.3 MB, the CIT canvas's 1.4 MB and the
  scope trails' 3.6 MB together are 13.3 MB that need not be held while those screens are
  closed.
- **Internal RAM is adequate but not roomy:** 132 kB free, 57 kB largest block. Watch it
  on every PR (USB transfers and the ADS-B ring already sit in it).
- **CPU.** `adsb_decode` takes 43 % of core 1, and `lvgl_ui_task` 5.5 % (idle UI, home
  screen). The LVGL task's 64 KiB PSRAM stack has 61.1 kB unused; 16 KiB would do.
- **Wasted stacks.** Tasks that do nothing in this product:
  - `scope_app_task` (a stub that suspends itself, 16 KiB stack);
  - `device_speaker_task` (32 KiB stack);
  - `device_ethernet`, `at_task`, `vibration_task`, `device_micropho`, `isp_task`.
  Each needs a decision: keep, start on demand, or drop.

Still to measure (item M below): LVGL render time per screen (scope, Meshy, music) under
traffic, and the heap with the scope and Meshy screens open.

## 2. Decisions already made (chat, 2026-12-27)

| Area | Decision |
|---|---|
| Music player | **Keep: a first-class feature** (README). Move its SD scan and album-art decode off the LVGL task. |
| Camera | **Keep and improve** (photos/video in an emergency). Allocate its buffers when the camera screen opens, not at boot. The "camera init fail" box at boot becomes a non-blocking notice. |
| CIT (factory self-test) | Keep a slim diagnostics page (dongle status, sensors); drop the rest. The touch-test canvas is allocated only while that test is open. |
| RF demo screens (CC1101 / NRF24 / SX1262 raw chat) | Drop: unreachable from Home, ~2.6k lines. |
| NFC (ST25R3916) | Keyboard board variant only, not in our build. ST's demo code is not a driver we keep. Tap-to-provision is a later item. |
| CC1101 | Keyboard/T-MixRF only. Its use is 868/915 MHz light-aviation traffic (ADS-L, OGN). That can also run on the SX1262; roadmap item, not this sprint. |
| NRF24L01 | Drop: no aviation use that the C6's BLE/Wi-Fi does not cover. |
| Speaker, mic, Ethernet, vibration tasks | **Start on demand** (John, 2026-12-27): all used or planned; their tasks and stacks exist only while needed. |
| `at_task` | Drop with S2b. It was LilyGo's AT test for a C6 running ESP-AT; we flash ESP-Hosted, so it only feeds the CIT "ADS-B status" page, which becomes the diagnostics page. |
| `isp_task` | The camera's image signal processor (started by the camera driver), not the IMU: starts and stops with the camera screen (S2a). |
| IMU (ICM-20948) | **Keep and make instrument-grade**: a virtual horizon for pilots (AHRS fusion at 100–200 Hz, calibration, temperature compensation, mounting alignment, GPS-aided acceleration correction, labelled "not certified"). A screen after G1; roadmap item. |
| Emoji (Meshy) | Keep. LZ4-compressed in flash, decoded on first draw into a small PSRAM cache (LVGL 9's built-in LZ4). |
| GOES app on the device | Yes, once screens are modular and the model core exists (G1, after S4a). |

## 3. Work items, in order

Owner: **C** = Claude, **N** = Neon, **J** = John. "Done" always includes the ground rules
in §0.

### Stability first (small PRs, no design needed)

| # | Item | Owner | Depends on | Done when |
|---|---|---|---|---|
| S1 | UI-thread fixes: scope uses cache-only DB lookups; clock and status fields set under the LVGL lock (**PR #19**) | C | — | Merged; John has opened Scope and tapped an aircraft (detail and helicopter icon OK) |
| S1b | Music: SD scan and album-art decode on a worker task, art handed to the UI through a double buffer | C | S1 | Music screen opens with no SD access on the LVGL task (traced); tracks and art still appear; host test for the handoff state |
| S1c | Boot hang on a stuck I2C bus (seen once on unit 3: `main` spun in `s_i2c_send_commands`); bounded timeouts, bus recovery, boot continues | C | — | Fix merged with a reproduction attempt in the test plan (the proposed session) |

### Trim and lazy allocation

| # | Item | Owner | Depends on | Done when |
|---|---|---|---|---|
| S2a | Camera buffers allocated on entering the camera screen and freed on leaving; the boot box becomes a notice. Correction (S2a work): unit 3 *has* a sensor, an OV2710 (the probes at 0x3C and 0x30 fail, the OV2710's succeeds). The 8.3 MB are two 1920×1080 frame buffers of a MIPI-DSI panel the stock code created only to use them as capture buffers, for 1280×720 frames; that panel was also why the camera had to start before the screen | C | S1 | No sensor: no camera buffers at all. With a sensor: buffers only while the camera screen is open. PSRAM free at steady state up by ~8 MB; camera still works (J checks a preview) |
| S2b | CIT trimmed to a diagnostics page; touch-test canvas allocated in that test only | C | S1 | +1.4 MB PSRAM; diagnostics still show dongle status |
| S2c | Drop the RF demo screens, the `scope_app_task` stub and `at_task`; start the speaker, mic, Ethernet and vibration tasks on demand (§2) | C | S1 | Lines and stacks gone; nothing reachable is lost; each on-demand task starts when used and is gone after |
| S2d | `esp_netif_init()` and the default event loop moved out of `Ethernet_Init()`; Ethernet made optional (Kconfig) | C | S1 | Wi-Fi and MQTT work with Ethernet off |
| S2e | Scope trails: 3.6 MB for 256 aircraft. Size to the traffic actually seen, or allocate while the scope is open | C | S1 | Measured saving; trails still drawn |

Target after S2: **PSRAM free ≥ 24 MB** at steady state (from 12.1). Internal free and
largest block no worse than the baseline.

### Design, then the split

| # | Item | Owner | Depends on | Done when |
|---|---|---|---|---|
| D1 | `docs/DESIGN-UI.md`: the data model (typed snapshots with a change counter per producer: ADS-B, Meshy, GPS/time, system status, music; GOES later), ownership (single writer each), the screen registry and lifecycle (`create`, `enter`, `leave`, `tick`, memory declared per screen), the threading contract, and the memory budget from §1 and S2 | N (C reviews) | §1 | Reviewed by C and J; harness tests named for the model and the router |
| S3 | Mechanical split: one `ui_*.cpp` per screen, `lvgl_ui.cpp` keeps the shell (status bar, router, shared dialogs), Home built from the registry. No behaviour change. **UI freeze**: no other PR touches `lvgl_ui.*` while it is open. | N | S1, S1b, S2a–c, D1 | Every screen opens and works as before on unit 3 (J's walk-through checklist in the PR); `harness/test_ui_router` (registry, lifecycle, per-screen memory guards) in CI; CI green |

### Data model, screen by screen

| # | Item | Owner | Depends on | Done when |
|---|---|---|---|---|
| S4a | Model core and the status bar and Home on it; device tasks stop taking the LVGL lock for these | C | S3, D1 | Host tests for the snapshot/change-counter logic; status bar and clock on the model |
| S4b | ADS-B list: typed aircraft snapshot instead of one formatted string | N | S4a | List matches today's; less CPU per update (measured) |
| S4c | Scope on the model; redraw only on change or animation; trails allocated per S2e | C | S4a | Render time per frame measured before and after |
| S4d | Meshy on the model: redraw on change only (today a 1.8 MB canvas every 500 ms). Emoji LZ4-compressed in flash, decoded straight into a small PSRAM cache (Meshy blits them into its own canvas, not through `lv_image`); the generator zeroes colour where alpha < 32 and rounds alpha ≥ 224 to opaque, which compresses better (Neon's estimate: ~1 MB saved, to be measured) | N | S4a | Idle Meshy screen does no redraws; host test: pixel-exact decode of every emoji; flash saving measured |
| S4e | Music on the model (builds on S1b) | C | S4a, S1b | Music screen reads only its snapshot; playback, track list and album art unchanged on the device |

### Then

| # | Item | Owner | Depends on | Done when |
|---|---|---|---|---|
| S5 | Rendering: double buffers or direct mode, the P4's PPA/2D unit, dirty regions in the scope, perf monitor off in release | C | S4c, measurements | Measured gains only |
| G1 | GOES app shell (aiming view, image viewer, EMWIN ticker) on the registry, with dummy data | N | S4a | Opens and closes inside its declared memory budget |

## 4. Work alongside the sprint (not UI)

| # | Item | Owner | Notes |
|---|---|---|---|
| M | Measurements for §1's open slots: render time per screen, heap with each screen open | C | Before S3, so D1's budget is measured |
| G-M1 | SatDump readings from the GOES-West dish (SNR, Viterbi BER, offset, sample rate) | J | DESIGN-GOES-HRIT §1.2 |
| G-M3 | USB soak test at 2.048 and 2.4 MS/s, ≥ 2 h, zero drops | C | Needs the IQ capture tool |
| G-M3a | E4000 PLL lock at 1694.1 MHz on our librtlsdr port | C | Needs the XTR on the dish, or a tune-only test |
| G-T | IQ capture tool: tune to any frequency, record raw samples to SD | C | Bring-up step for GOES and the soak |
| R1 | Roadmap entry: 868/915 MHz light-aviation traffic (ADS-L + OGN receive; FANET on the SX1262; FLARM not decoded) | N | Docs only |
| H1 | Nano 3 rerun with the MCX adapter reseated or replaced (5 min) | J | Optional; for the compatibility matrix |

## 5. Not in this sprint

GOES decoding (it follows DESIGN-GOES-HRIT once bring-up is done), ADS-L/OGN reception,
NFC, camera video recording, OTA dual slots. The memory budget leaves room for them.

## 6. Order at a glance

```
S1 (#19) ─┬─ S1b music ─┐
          ├─ S2a–e trim ┼─ S3 split (freeze) ─ S4a model core ─┬─ S4b ADS-B
D1 design ┴─────────────┘                                     ├─ S4c scope ── S5 render
S1c I2C hang (any time)                                       ├─ S4d Meshy + emoji
M measurements (before S3)                                    ├─ S4e music
                                                              └─ G1 GOES app shell (on the model core)
```
