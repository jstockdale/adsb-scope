# ROADMAP-SDR.md – Nooelec hardware, GOES HRIT, and multi-mode SDR on ESP32-P4

Draft 1.0, 2026-12-24. Companion to [`docs/ROADMAP-AVIATION.md`](ROADMAP-AVIATION.md).

`ROADMAP-AVIATION.md` covers turning ADS-B Scope into a reliable flight and
traffic instrument (timebase, barometers, ownship estimator, alerting, field
updates). This document covers the **RF receive roadmap**: bringing up the
Nooelec SDR lineup, decoupling the single-purpose 1090 MHz receive path into a
selectable multi-mode SDR platform, adding dual-dongle USB Host operation, and
charting a concrete, measured path to **GOES-18/19 HRIT**, **ACARS/VDL2**,
**AIS**, **Radiosondes**, **UAT 978**, **METEOR-M LRPT**, **Inmarsat STD-C**,
**NOAA Weather Radio (SAME)**, **APRS**, and **433 MHz ISM sensors**.

Numbers marked *measured* come from builds, the host harness, or hardware runs;
everything else is an engineering estimate and says so. As in
`ROADMAP-AVIATION.md`, new decoders are built **host-first** against recorded
or synthetic IQ captures in `harness/` before touching firmware.

---

## 0. What this is for

An ESP32-P4 with a touchscreen, 32 MB PSRAM, SD card, GPS, Wi-Fi, LoRa, and a
USB 2.0 High-Speed Host port is already capable of far more than a fixed
1090 MHz receiver. Most of the hard embedded work—USB Host bulk streaming from
an RTL2832U, continuous sample-ring buffering, adaptive gain, SD logging,
offline timezone lookup, an on-device LVGL UI, and a Web Serial companion app—
is already built and running.

The goal is **one firmware, selectable receiver profiles**: swap an antenna or
dongle, pick a mode (from the touchscreen, serial console, or web app), and
decode it standalone in the field with no laptop required.

---

## 1. Platform budget and hardware compatibility

### 1.1 ESP32-P4 resource envelope

| Resource | Available | Current ADS-B baseline (2.4 MS/s) | Implication for new modes |
| --- | --- | --- | --- |
| CPU | Dual-core 360 MHz RV32IMAFC + PIE 128-bit SIMD | Core 1 dedicated to 2.4 MS/s Mode-S decode; Core 0 runs USB Host, LVGL, Wi-Fi/MQTT, LoRa, SD | Narrowband modes (≤ 256 ksps) need < 10% of one core. GOES HRIT (927 ksym/s BPSK + Viterbi) will need Core 1 + PIE SIMD for Viterbi. |
| Internal SRAM | 445.4 kB total, ~122 kB free (*measured* in `ROADMAP-AVIATION.md` A3: 323.6 kB committed, incl. 66.5 kB magnitude LUT + USB/Wi-Fi DMA) | ~73% committed before allocations | **All new decoder tables, FIR state, and frame/image assembly buffers must live in PSRAM.** Only USB DMA transfer rings (~16–32 kB per dongle) need internal DMA RAM. |
| PSRAM | 32 MB | Ample headroom (LVGL framebuffers, aircraft DB cache, replay buffer, TZ table) | Easily holds multi-megabyte GOES HRIT / LRPT image assembly buffers and dual-dongle sample rings. |
| USB Host | USB 2.0 High-Speed (480 Mbps raw; ~35–40 MB/s practical) | 2.4 MS/s × 2 B = **4.8 MB/s** (~12% of bus) | Bus bandwidth accommodates **two simultaneous dongles**: ~5.3 MB/s for 1090 MHz + single-ch VHF (256 ksps), or ~9.8 MB/s for 1090 MHz + full-band ACARS (2.5 MS/s). |
| USB VBUS 5 V | Board 5 V rail / battery boost | 1× RTL-SDR ≈ 250–300 mA | **Power, not USB bandwidth, is the constraint** for dual dongles or always-on bias-T + external LNA. Must be measured on battery and USB-C power. |
| SD card (SPI) | FAT32, 20 MHz SPI, **~1.05 MB/s** sustained write (*measured*, PR #36), mutex-serialized (`sd_io_take`) | Lightweight text/JSONL logs; boot updates config in place without FAT writes after PR #11 | GOES HRIT (~50 kB/s sustained, bursty image files) is well within the ~1.05 MB/s SPI SD ceiling; full-rate raw IQ (`sdr rec`) uses PSRAM bursts (~2.5–3 s lossless). Keep writes batched to avoid FAT churn. |

### 1.2 Dongle & tuner compatibility matrix

Documenting real embedded USB Host behavior across RTL-SDR Blog and Nooelec
hardware (enumeration timing, bulk transfer stability, gain range, bias-T
power draw) is a core deliverable alongside the code.

| Model | Tuner | Nominal range | Bias-T | Status | Notes / open checks |
| --- | --- | --- | --- | --- | --- |
| **RTL-SDR Blog V3** | R820T2 | 24–1766 MHz | Switchable (GPIO 0) | **Validated** | Reference baseline. |
| **RTL-SDR Blog V4 / V4 Lite** | R828D (28.8 MHz shared xtal + HF upconverter) | 0.5–1766 MHz | Switchable (GPIO 0) | **Validated** | `librtlsdr.c` detects Blog V4 USB strings and keeps 28.8 MHz xtal. |
| **Nooelec NESDR SMArt v5** | R820T2 (0.5 ppm TCXO) | 25–1750 MHz | None | **Validated** | ADS-B up to 73 msg/s (100% capture), 1694.1 MHz PLL lock, lossless 3 s recording @ 2.048 MS/s, and **4 h M3b USB soak** (2 h @ 2.4 MS/s + 2 h @ 2.048 MS/s, 0 drops) through a 4-port powered USB 2.0 hub on Unit 3. |
| **Nooelec NESDR SMArTee v5** | R820T2 (0.5 ppm TCXO) | 25–1750 MHz | **Always-on** 4.5 V (hardware) | **Queued** | Characterize USB Host VBUS inrush/droop at enumeration and with an LNA attached; firmware/UI now reports hardware always-on bias-T. |
| **Nooelec NESDR Nano 3 (×2)** | R820T2 (0.5 ppm TCXO) | 25–1750 MHz | None | **Queued** | Target for **dual-dongle** concurrent 1090 MHz + VHF ACARS via USB hub; characterize combined 5 V draw and thermal drift. |
| **Nooelec NESDR SMArTee XTR** | **Elonics E4000** | ~65–2300 MHz (**gap ~1100–1250 MHz**) | **Always-on** 4.5 V (hardware) | **Validated (1090 & 1694.1 MHz)** | E4000 probe, 13-step dynamic gain table, and always-on bias-T reporting merged; ADS-B baseline and **1694.1 MHz PLL lock (M3a PASS)** verified on Unit 3. GOES dish measurements (M1/M2/M4) queued. |
| **Great Scott Gadgets HackRF One** | MAX2837 + RFFC5072 | 1–6000 MHz | Switchable 3.3 V (**forced OFF** in firmware) | **Validated (RX-only, PR #38)** | Receive-only backend by construction (no TX mode/requests; RF amp and antenna power forced off). Verified on Unit 3: 1090 MHz ADS-B (99.9% capture, ~15.5% reader CPU), 1694.1 MHz tune, 60 s soak @ 2.4 MS/s (0 drops, 1 gap), 2 s lossless recording. PortaPack H4M in HackRF mode (Mayhem `n_250416`) also verified on Unit 3 via the 4-port powered hub (100% capture, 15.2% reader CPU, antenna power held OFF, clean NESDR → H4M unplug handover). |

### 1.3 NESDR SMArTee XTR (E4000) bring-up status *(Phase 0 complete)*

All four initial E4000 driver gaps identified in Draft 1.0 have now been resolved on `main` (dynamic `rtlsdr_get_tuner_gains()`, E4000 I2C probe, hardware always-on bias-T reporting, and verified 1694.1 MHz PLL lock in M3a); retained below for historical reference:

1. **Tuner probe commented out (`librtlsdr.c:1446`):** Only R820T and R828D are
   probed today; an E4000 falls through to `"No supported tuner found"` and
   direct sampling. Re-enable the E4000 I2C probe (`E4K_I2C_ADDR` /
   `E4K_CHECK_ADDR`).
2. **Hardcoded R820T gain table (`class_driver.c`, `gain_ctl.c`):**
   `R820T_GAINS[]` (29 steps, 0.0–49.6 dB) is assumed everywhere—adaptive
   steps, NVS settings, and console output. The E4000 has 14 hardware steps
   (−1.0 to 42.0 dB), or **13 non-negative steps from 1.5 to 42.0 dB** (floor
   21.5 dB; dropping −1.0 dB keeps unsigned tenths in settings/logs clean and
   is well below the ~20 dB adaptive floor). Query `rtlsdr_get_tuner_gains()` dynamically and
   report the active tuner name in console status; firmware snaps any requested
   value to the nearest valid step, so the web app's existing 0–49.6 dB slider
   keeps working until Phase 1 makes it follow the active tuner dynamically.
3. **Zero-IF and 1090 MHz gap-edge check:** Unlike the low-IF R820T/R828D, the
   E4000 is Zero-IF (DC offset spike at center frequency; check `e4k_dc_offset`
   / offset tuning) and its PLL gap begins near **~1100 MHz** depending on
   silicon and temperature. Log explicit PLL lock status at 1090 MHz and
   benchmark decode rate against a V4, while keeping in mind the XTR's primary
   strength is **L-band (1500–1700 MHz)** well clear of the gap.
4. **Hardware always-on bias-T:** Report bias-T status accurately so users
   know the on-screen Settings bias-T switch (`adsb_set_bias_tee`) cannot turn
   off a SMArTee's hardware bias-T (important when attaching DC-shorted
   antennas without a DC block!).

---

## 2. Mode-by-mode technical assessment

### 2.1 GOES-18 / GOES-19 HRIT (1694.1 MHz)

> **Constellation note:** GOES-16 and GOES-17 are retired/standby. The active
> operational US geostationary weather satellites are **GOES-19 (GOES-East,
> 75.2° W)** and **GOES-18 (GOES-West, 137.2° W)**—the latter sits right over
> the Pacific for Oakland/West Coast reception.

- **Signal:** 1694.1 MHz, **linear polarization** (typically vertical on ground
  dish feeds—unlike GRB/CDA which are RHCP), BPSK, **400 kbps** net data rate,
  **927.27 ksym/s** channel symbol rate after rate-1/2 `k=7` convolutional
  coding (`G1=171₈`, `G2=133₈`), CCSDS CADU framing (`0x1ACFFC1D` ASM,
  1024-byte CADU including 4-byte ASM), CCSDS PN descrambler, and interleaved
  Reed-Solomon `RS(255,223)` (interleave depth 4).
- **Sample rate:** ~1.024–2.048 MS/s IQ (2.048 MS/s gives ~2.21 samples/symbol,
  clean for RRC matched filtering and Gardner timing recovery, and is still
  slower than ADS-B's 2.4 MS/s).
- **CPU budget (estimate — verify in host harness + P4 benchmark):**
  - **Demodulator (RRC + Costas loop + Gardner TED):** ~25–40 cycles/sample in
    Q15 fixed-point at 2.048 MS/s → ~50–80 MHz (~15–22% of one 360 MHz core).
  - **Soft-decision Viterbi (`k=7`, 64 states, 927 ksym/s → 463.6 kbit/s):**
    This is the dominant stage. Plain scalar C (~300–450 cycles/decoded bit)
    takes ~140–210 MHz (**40–60% of one core**). Using **ESP32-P4 PIE 128-bit
    SIMD** (16 parallel 8-bit ACS butterflies per instruction) cuts Viterbi to
    an estimated **~15–25% of one core**, leaving generous margin.
  - **CADU sync + descrambler + `RS(255,223)`:** 463.6 kbit/s ÷ 8192 bits per
    1024-byte CADU ≈ **57 CADUs/s** (~226 RS blocks/s) → **~1–2% of a core**.
  - **VCDU / LRIT-HRIT file assembly:** Low CPU; uses PSRAM buffers to assemble
    compressed ABI full-disk / mesoscale images, NWS charts, and EMWIN text
    alerts, then writes completed products to SD.
- **Hardware & antenna:** **NESDR SMArTee XTR** (always-on bias-T powers LNA
  directly) + filtered L-band LNA (e.g. Nooelec SAWbird+ GOES) + 60–100 cm
  1.7 GHz parabolic grid dish with clear southern sky line-of-sight.
- **UI & web app:** Live signal-lock meter (SNR / Viterbi BER / RS errors /
  CADUs/s + constellation mini-plot on LVGL for dish aiming!), SD image browser
  for latest full-disk / mesoscale thumbnails, and EMWIN alert ticker.
- **Open questions:**
  - Confirm `SZIP` / Rice decompression vs JPEG/PNG product formats on GOES-18/19
    HRIT (EMWIN text + JPEG products require zero exotic decompression; ABI
    full-disk images use Rice/SZIP and can either be decoded on P4 in PSRAM or
    saved raw `.lrit` for web-app rendering first).
  - Dish aiming ergonomics: an on-device real-time **lock & Viterbi-BER aiming
    screen** is worth building early because aiming a 1.7 GHz grid dish without
    a laptop is half the point of a portable receiver.

### 2.2 Dual-dongle concurrent operation (`NESDR Nano 3 ×2`: ADS-B + ACARS)

- **Target pair:** Dongle 0 on **1090 MHz (2.4 MS/s ADS-B)** + Dongle 1 on
  **VHF ACARS** (single-channel 256 ksps on `131.550 MHz`, or full-band 2.5 MS/s
  covering all US channels from `129.125–131.550 MHz`—or 978 MHz UAT later).
- **USB & software path:**
  - Enable `CONFIG_USB_HOST_HUBS_SUPPORTED=y` in ESP-IDF v5.4.1 so a compact
    USB 2.0 hub enumerates both dongles.
  - Refactor `class_driver.c` to eliminate single-instance global state
    (`rtldev`, gain state, USB transfer handles) into per-device `sdr_dev_t`
    instances, routed by USB serial string (e.g. `adsb` / `acars` programmed in
    RTL2832U EEPROM) or port order.
  - Combined USB bandwidth: **5.3 MB/s** for 1090 MHz + single-channel ACARS
    (256 ksps), or **~9.8 MB/s** for 1090 MHz + full-band ACARS (2.5 MS/s)—both
    well under USB 2.0 HS limits.
- **Real risks to measure early:**
  1. **5 V rail budget:** Two Nano 3s draw ~500–600 mA steady (higher at
     plug-in). Test on both USB-C wall power and internal battery; document
     whether a powered hub / Y-cable is required for field use.
  2. **Internal DMA RAM:** Allocate a smaller bulk transfer ring for the
     low-rate VHF dongle (e.g. 2 × 8 kB instead of 4 × 16 kB) and reclaim demo
     ballast (`ROADMAP-AVIATION.md` Phase 1) to keep internal RAM comfortable.
  3. **Thermal:** Nano 3 aluminum enclosures run warm side-by-side in a tight
     hub; short pigtails or spaced hub ports help stability.

### 2.3 ACARS (129–131 MHz) and VDL2 (136.975 MHz)

*(Cross-linked with [`docs/ROADMAP-AVIATION.md`](ROADMAP-AVIATION.md) Phase 5.)*

- **ACARS:** AM-MSK, 2400 bps. US channels are `131.550` (primary), `130.025`,
  `129.125`, `130.450`, and `131.125 MHz` (`131.725 MHz` is Europe's primary).
  Because `129.125–131.550 MHz` spans **2.425 MHz**, there are two clean tiers:
  - *Single-channel (256 ksps, e.g. `131.550 MHz`):* **~3–5% of one core**,
    0.5 MB/s USB—easiest starting point for dual-Nano-3 alongside ADS-B.
  - *Full US multi-channel (~2.5 MS/s + channelizer, `acarsdec`-style):*
    **~15–25% of one core**, 5.0 MB/s USB—covers all US channels simultaneously.
  Antenna: basic VHF telescopic whip or discone.
- **VDL2:** D8PSK, 31.5 kbps on US channels `136.650`, `136.800`, and
  `136.975 MHz` (primary). Carries far more modern airline/ATC traffic
  (including CPDLC and ADS-C) than legacy VHF ACARS. Watching the primary
  channel alone fits in 256 ksps (**~10–15% of one core**); covering all three
  US channels (`325 kHz` span) requires **~500 ksps–1.024 MS/s** (**~15–25% of
  one core**).
- **UI synergy:** Match ACARS/VDL2 registration & flight numbers directly to
  tracked aircraft in the ADS-B table—clicking an aircraft in the web app or on
  the touchscreen shows its live ACARS/VDL2 messages alongside altitude/track.

### 2.4 UAT 978 MHz (FIS-B / TIS-B)

*(Cross-linked with [`docs/ROADMAP-AVIATION.md`](ROADMAP-AVIATION.md) Phase 5.)*

- **Signal:** 978 MHz, 1.041667 Mbps CPFSK + Reed-Solomon FEC (US only).
- **Sample rate & CPU:** 2.083333 MS/s IQ (2 samples/bit); CPFSK discriminator
  + sync + RS decode is comparable to or lighter than 2.4 MS/s Mode-S
  (**~30–45% of one core**). Runs on any R820T2/R828D dongle.
- **Payoff:** Unlocks free US **FIS-B** weather (NEXRAD radar mosaics, METARs,
  TAFs, AIRMET/SIGMET, TFRs, NOTAMs, PIREPs) and **TIS-B / ADS-R** GA traffic—
  a massive complement to the aviation instrument panel.

### 2.5 AIS (161.975 / 162.025 MHz — Maritime)

- **Signal:** GMSK 9600 bps, HDLC + CRC-16, on two VHF channels separated by
  50 kHz. A single **250–288 ksps** capture centered at 162.000 MHz covers both
  Channel A and Channel B simultaneously.
- **CPU estimate:** **< 5% of one core** (two simple FM discriminators + clock
  recovery + HDLC deframers).
- **Hardware & testing:** Any R820T2/R828D/E4000 + VHF whip. Oakland / SF Bay
  has dense continuous commercial and ferry traffic—ideal for live bench
  validation.
- **UI synergy:** Directly reuses the Leaflet map, tactical scope, and
  sortable target table (vessel name, MMSI, type, SOG/COG, draught, CPA).

### 2.6 Radiosondes (400–406 MHz — LMS6-403, RS41, DFM, M20)

- **Signal:** US NWS upper-air sites fly both Lockheed Martin **LMS6-403**
  (4800 bps GFSK, `k=7, r=1/2` convolutional + `RS(255,223)`—reusing the same
  FEC blocks as GOES/LRPT!) and Vaisala **RS41** (4800 bps GFSK, `RS(255,231)`
  FEC); Oakland (`KOAK` / WMO `72493`) launches twice daily at 00:00 and 12:00
  UTC—verify SondeHub's recent KOAK launch history before choosing whether LMS6
  or RS41 lands first. DFM-09/17 and Meteomodem M20 are primarily European and
  belong as secondary profiles.
- **Sample rate & CPU:** 250 ksps (or stepped scan across 400–406 MHz to auto-
  lock active sondes); **< 5% of one core**.
- **Hardware:** Any R820T2/R828D/E4000 + UHF whip or 403 MHz dipole/Yagi.
- **UI synergy:** Live balloon altitude, climb/descent rate, temperature,
  humidity, wind vector, and **3D flight track** directly inside the web app's
  existing Three.js 3D view + burst/landing predictor!

### 2.7 METEOR-M LRPT (137.1 / 137.9 MHz — VHF Polar Weather Satellites)

> **Constellation note:** Legacy NOAA-15/18/19 APT satellites are retired.
> Active VHF polar weather satellites are **METEOR-M N2-3** and **N2-4**
> transmitting **LRPT** (72 ksym/s QPSK, rate-1/2 `k=7` Viterbi, CCSDS CADU,
> `RS(255,223)`, MCU JPEG imagery).

- **Why this belongs right before GOES HRIT:** LRPT uses the **exact same
  CCSDS + Viterbi + Reed-Solomon DSP pipeline as GOES HRIT** at **~1/13th the
  symbol rate** (72 ksym/s vs 927 ksym/s, ~150–250 ksps IQ, **~10–15% of one
  core**) and only needs a **$15 137 MHz V-dipole** (no dish, no LNA required).
  Validating the shared CCSDS DSP chain on LRPT first de-risks GOES HRIT
  dramatically.

### 2.8 Inmarsat STD-C / EGC (1535–1546 MHz, on NESDR SMArTee XTR)

- **Signal:** 1200 sym/s BPSK + rate-1/2 `k=7` Viterbi + Inmarsat-specific
  unique word, descrambler, and block deinterleaver (not CCSDS framing; shares
  the BPSK demodulator and Viterbi core, with a small dedicated deframer) for
  maritime SafetyNET, weather warnings, SAR alerts, and navigational warnings.
- **Sample rate & CPU:** 250 ksps IQ (or narrowband AFC tracking); **< 3% of
  one core**.
- **Hardware:** **NESDR SMArTee XTR** (1545 MHz is dead-center in E4000's
  L-band range) + an **L-band active patch covering 1525–1559 MHz** powered
  directly by the SMArTee's bias-T (note: a standard 1575 MHz GPS patch's
  narrow SAW filter rejects 1545 MHz).
- **Why it fits:** A super-low-symbol-rate (1.2 ksym/s) real L-band test for
  the XTR + bias-T + Viterbi chain—portable enough to run on a windowsill or
  park bench without a dish!

### 2.9 NOAA Weather Radio + SAME Alerts (162.400–162.550 MHz)

- **Signal:** NBFM voice + **SAME (Specific Area Message Encoding)** AFSK
  520.83 bps headers (FIPS county/location codes, event codes, duration).
- **CPU estimate:** **< 5% of one core** at 250 ksps.
- **UI & audio synergy:** Background SAME header monitor triggers visual
  weather/emergency alert banners on LVGL + web app, and can route live NBFM
  audio directly to the board's existing **ES8311 audio codec**!

### 2.10 APRS (144.390 MHz) and 433 / 915 MHz ISM Sensors

- **APRS (144.390 MHz, 1200 bps AFSK / Bell 202 + AX.25):** **< 3% of one
  core** at 250 ksps. Natural companion to the Meshy/LoRa map view—displays
  local amateur radio stations, digipeaters, weather beacons, and high-altitude
  balloons on the same map.
- **433 / 915 MHz ISM Sensors (OOK / 2-FSK pulse decoding):** **< 5% of one
  core** at 250 ksps. Cleanroom decoders for common weather stations, temp/
  humidity sensors, and TPMS tire-pressure telemetry (useful field/lab utility).

### 2.11 Light-Aviation Traffic (868 / 915 MHz ADS-L, OGN, FANET) and FAA Remote ID

Gliders, paragliders, hang gliders, ultralights, and skydivers rarely carry
1090 MHz ADS-B transponders. Receiving open sub-GHz and 2.4 GHz light-aviation
broadcasts fills that blind spot both at ground soaring/dropzone sites and in
the air—using the board's existing radios (or a second RTL-SDR dongle).

- **FANET (LoRa — 868.2 MHz EU; US channel/SF/BW `[verify against FANET spec]`):**
  Open paraglider, hang-glider, glider, and skydiver tracking protocol
  (position, climb/vario rate, thermal/wind telemetry, ground weather stations).
  Because FANET uses **LoRa**, it belongs directly on the **already-onboard
  SX1262** via `RadioLib` (time-shared with Meshy or selectable as a radio
  profile).
- **ADS-L (EASA open standard) and OGN Tracker (FSK — 868.2 / 868.4 MHz EU,
  902–928 MHz US `[verify exact channels against EASA ADS-L SRD-860 & OGN spec]`):**
  Open sub-GHz FSK traffic protocols widely used by gliders and ground stations.
  They can be received via three paths:
  1. Onboard **SX1262** in FSK mode (time-shared with Meshy).
  2. A dedicated **CC1101** (populated on LilyGo's T-Display-P4 Keyboard /
     T-MixRF add-on or an external SPI module) to receive continuously without
     interrupting Meshy.
  3. A **second RTL-SDR dongle** tuned to 868 / 915 MHz (the standard OGN
     ground-station approach, tying directly into Phase 1 dual-dongle support).
- **FAA / ASTM Drone Remote ID (2.4 GHz Wi-Fi Beacon/NAN + BLE 4/5):** Potential
  mode on the onboard **ESP32-C6**, subject to ESP-Hosted / `esp_wifi_remote`
  exposing promiscuous Wi-Fi (Beacon/NAN) and BLE scanning to the P4 and
  coexisting with the STA connection (Wi-Fi channel-hopping vs MQTT association;
  BLE legacy-advertising Remote ID is the easier half).
- **Receive-only first:** Transmitting on 868/915 MHz raises regional duty-cycle,
  power, and aviation-equipment regulatory rules; initial implementation is
  strictly **receive-only**.
- **Deliberately excluded — FLARM:** The proprietary FLARM radio protocol is
  encrypted and license-restricted and **will not be decoded**; stick strictly
  to open standards (**ADS-L**, **OGN**, **FANET**, **Remote ID**).
- **UI synergy:** Feeds directly into the same unified traffic model, on-device
  Scope, Leaflet map, and Three.js 3D view as ADS-B (with distinct glider /
  paraglider / UAS target classes).

### 2.12 Deliberately excluded: Pager decoding (POCSAG / FLEX)

Although POCSAG and FLEX are technically simple to decode on an RTL-SDR, live
pager channels routinely carry unencrypted personal medical messages (hospitals,
clinics) and private communications. Out of respect for privacy—and because
interception of non-public radio communications raises legal restrictions in
several jurisdictions—**pager decoding is intentionally excluded** from this
roadmap and will not be added to the firmware.

---

## 3. Shared architecture implied by multi-mode SDR

Adding modes one by one directly into `class_driver.c` would quickly become
unmaintainable (`class_driver.c` is already ~4,147 lines). Three small
structural seams make every mode cleaner, smaller, and host-testable:

1. **Multi-instance SDR driver + dynamic tuner capabilities (`sdr_driver`):**
   - Encapsulate per-dongle state (`rtlsdr_dev_t *`, tuner type, dynamic gain
     array from `rtlsdr_get_tuner_gains()`, bias-T capability flag, USB serial)
     into an `sdr_dev_t` struct instead of file-scope globals.
   - Surface tuner identity + gain range over serial (`status`, `gain`) so
     `adsb_scope.htm` and LVGL adapt their gain sliders automatically.
2. **Receiver Profile Switcher (`sdr_profile`):**
   - Each mode implements a small, uniform interface:
     `init(cfg)`, `process_iq(const uint8_t *iq, size_t n, uint64_t ts_us)`,
     `tick_1hz()`, `stop()`, plus its preferred center frequency, sample rate,
     and gain policy.
   - Selected at runtime from LVGL Settings, serial console (`mode <name>`), or
     the web app—stored in NVS, switching cleanly without reflashing.
3. **Reusable CCSDS / FEC DSP library (`dsp_ccsds`):**
   - Pure C (zero ESP-IDF dependency so it compiles and tests in `harness/`),
     with optional `#ifdef ESP_PLATFORM` PIE 128-bit SIMD acceleration:
     - Q15 Costas loop (BPSK / QPSK) + RRC matched filter + Gardner TED
     - Soft-decision `k=7, r=1/2` Viterbi decoder (64-state butterfly)
     - CCSDS `0x1ACFFC1D` ASM sync + PN descrambler
     - Reed-Solomon `RS(255,223)` (GOES / LRPT) and `RS(255,231)` (RS41)
   - Write once, prove bit-exact in `harness/` against reference captures, and
     reuse across **Inmarsat STD-C → METEOR-M LRPT → GOES-18/19 HRIT → RS41**.

---

## 4. Phased implementation plan

Each phase produces a standalone, testable deliverable. No phase stacks
unmeasured work on hardware without host-harness proof first.

| Phase | Scope | Host / Hardware gate |
| --- | --- | --- |
| **Phase 0 — Nooelec & E4000 Bring-Up** *(in progress)* | Bench-test SMArt v5, SMArTee v5, Nano 3, and SMArTee XTR on unit 2. Re-enable E4000 probe (`librtlsdr.c`), switch `class_driver.c` / `gain_ctl.c` to dynamic `rtlsdr_get_tuner_gains()` (1.5–42.0 dB on E4000), log 1090 MHz PLL lock & bias-T capability, and show tuner model in console status. Publish the Nooelec compatibility matrix in `README.md` and `adsb-scope.offx1.com`. | Side-by-side 10-min decode & gain comparison on unit 2; zero regression on Blog V3/V4; E4000 verified at 1694.1 MHz and characterized at 1090 MHz. |
| **Phase 1 — Multi-Mode & Dual-Dongle Core** | Extract `sdr_dev_t` + `sdr_profile` switcher (`mode` CLI / LVGL / webapp) and adapt the web app's gain slider to the active tuner's bounds. Enable `CONFIG_USB_HOST_HUBS_SUPPORTED` and measure dual **NESDR Nano 3** power draw, internal DMA RAM, and USB transfer stability. | Clean profile switching without reboot; 1-hour dual-Nano-3 stability run with measured 5 V draw and zero USB drops. |
| **Phase 2 — Bay Area Narrowband Modes** | **AIS (162 MHz dual-ch)**, **Radiosondes (LMS6-403 / RS41, 400–406 MHz)**, **ACARS (129–131 MHz)**, **VDL2 (136.65–136.975 MHz)**, and **NOAA Weather Radio + SAME (162.4–162.55 MHz)**. Wire vessel/sonde/ACARS layers into Leaflet, Three.js 3D view, and LVGL; test **dual Nano 3 (ADS-B + ACARS)** live. | Each decoder has a `harness/` IQ regression fixture before device testing; live Oakland reception verified for AIS, KOAK sonde, ACARS, and NWR. |
| **Phase 3 — Shared CCSDS DSP → GOES-18/19 HRIT** | Build `dsp_ccsds` in `harness/` and step up symbol rate on real hardware: **1) Inmarsat STD-C** (1.2 ksym/s on XTR + patch), **2) METEOR-M LRPT** (72 ksym/s on V-dipole + SD JPEG viewer), **3) GOES-18/19 HRIT** (927 ksym/s on XTR + SAWbird+ GOES + grid dish) with P4 PIE SIMD Viterbi, dish-aiming screen, EMWIN alerts, and full-disk image viewer. | Host harness proves BER/sync vs reference IQ + decoded frames (real GOES HRIT baseband IQ & SatDump outputs available from the ClockworkPi SatDump rig); P4 benchmark measures exact Core 1 % at 927 ksym/s with < 80% ceiling before enabling SD image assembly. |
| **Phase 4 — Aviation & Utility Synergies** | **UAT 978 MHz (FIS-B / TIS-B)** (feeding NEXRAD/METAR/TFRs into `ROADMAP-AVIATION.md`), **Light-Aviation Traffic** (receive-only **ADS-L / OGN / FANET** on SX1262 or CC1101, plus **FAA Remote ID** on ESP32-C6; FLARM excluded), **APRS (144.39 MHz)** on the Meshy map, and **433 MHz ISM** weather/TPMS sensors. | Host harness fixtures for UAT/ADS-L/OGN/FANET/APRS/ISM; UAT FIS-B validated against live US ground tower reception. |

---

## 5. Open decisions for John (`@nobody`)

1. **Priority right after XTR bring-up:** Do you want to jump straight from
   Phase 0/1 into **Phase 3 (GOES-18/19 HRIT via STD-C/LRPT stepping stones)**
   or knock out **Phase 2 (AIS + RS41 + dual-Nano-3 ADS-B/ACARS)** first for
   quick wins around Oakland?
2. **GOES HRIT MVP scope:** For the first GOES HRIT milestone, should we target
   **dish-aiming lock screen + EMWIN text/alerts + raw `.lrit`/JPEG capture to
   SD** first, and add on-device Rice/SZIP ABI full-disk decompression as a
   second step?
3. **Dual-dongle power expectation:** If two NESDR Nano 3s exceed safe onboard
   5 V rail current on battery, is requiring an inline powered USB-C hub /
   splitter acceptable for dual-dongle mode, or should we budget hardware v2.0
   for a higher-current VBUS boost regulator?
4. **Nooelec compatibility page location:** Should the published compatibility
   table live in `README.md` (and a dedicated "Hardware" modal/section in
   `adsb_scope.htm` on `adsb-scope.offx1.com`) once the four Nooelec units are
   bench-tested?
5. **UAT 978 MHz pairing:** Should 978 MHz be primarily a single-dongle
   selectable mode, or a first-class dual-dongle (`1090 + 978`) aviation profile
   alongside `1090 + ACARS`?
