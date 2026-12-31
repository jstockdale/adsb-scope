# DESIGN-GOES-HRIT.md — Standalone GOES-18 / GOES-19 HRIT Receiver on ESP32-P4

Draft 1.1, 2026-12-26. Companion to [`docs/ROADMAP-SDR.md`](ROADMAP-SDR.md) and [`docs/ARCHITECTURE.md`](ARCHITECTURE.md).

This document specifies the complete end-to-end architecture for receiving, demodulating, decoding, storing, and serving **NOAA GOES-R Series HRIT/EMWIN** (GOES-18 West and GOES-19 East) standalone on the **LILYGO T-Display-P4** (ESP32-P4 **chip rev v1.0 @ 360 MHz**, ESP-IDF v5.4.1) using an **Elonics E4000 RTL-SDR** (`Nooelec NESDR SMArTee XTR`) + **Nooelec SAWbird+ GOES** LNA/filter + 1.7 GHz linear-polarized grid dish.

> **Status & Discipline:** Step 0 hardware bring-up in progress — `sdr` tune/record/soak console (PR #36), GOES UI app shell (`G1`, PR #37), and RX-only HackRF One backend (PR #38) are merged on `main`, and **M3a** + **M3b** have passed on hardware. No GOES DSP firmware code lands until Step 0 captures and `harness/goes/` host tests settle the protocol constants below. Numbers marked *measured* come from existing builds or hardware tests; hardware readings not yet collected on the GOES-West dish or ESP32-P4 are marked **`[TBD — measured]`** and indexed in [Section 8.3](#83-hardware-measurement-checklist-tbd--measured). Protocol constants not yet confirmed against a live capture are marked **`[verify on Step 0 capture]`**.

---

## 0. Scope, Goals, and Primary Specifications

### 0.1 Goals
1. **Standalone field receiver:** Tune 1694.1 MHz, acquire BPSK + Viterbi + NRZ-M + CCSDS CADU lock, reassemble verified `xRIT` products (EMWIN warnings/graphics, Admin text, ABI Full Disk / Mesoscale imagery), and store them safely on the FAT32 SD card with zero laptop required.
2. **On-device dish aiming & browsing:** Real-time LVGL lock screen (SNR, carrier offset, Viterbi bits-corrected/frame & BER, RS corrected/failed, CADU/s, BPSK constellation plot) for aiming a 1.7 GHz grid dish in the field, plus on-device EMWIN alert ticker and Band 13 IR thumbnail viewer.
3. **`goesview` interoperability:** Expose clean, predictable SD and Wi-Fi HTTP outputs so our existing **`goesview`** viewer (currently paired with SatDump) can support the ESP32-P4 directly without writing `goesview` code inside `adsb-scope`.
4. **Shared, host-verified DSP:** Build the pure-C CCSDS/FEC library (`dsp_ccsds`) host-first in `harness/goes/` against recorded GOES-West IQ + SatDump ground truth before flashing, enabling reuse across Inmarsat STD-C, METEOR-M LRPT, and radiosondes (`ROADMAP-SDR.md` §3).

### 0.2 Non-Goals (for v1)
- Simultaneous 1090 MHz ADS-B + 1694.1 MHz GOES HRIT on a single ESP32-P4 (mutually exclusive receiver profiles via `sdr_profile`).
- Real-time multi-band RGB false-color compositing or map-reprojection on the ESP32-P4 (handled downstream by `goesview` or the companion web app).
- GRB (GOES Rebroadcast, 1686.6 MHz, 31 Mbps 8PSK — far beyond RTL-SDR/ESP32-P4 bandwidth).

### 0.3 Primary Specifications Cited
| Standard / Document | Coverage in this design |
| --- | --- |
| **NOAA GOES-R Series HRIT/EMWIN Broadcast Specification** (NOAA/NESDIS Table 4.1, updated 2026-03; OSPO status 2026-11; NOAA 2016 link-budget slides) | 1694.1 MHz center frequency, linear (vertical offset) polarization, 400 kbps net data rate, **927 ksps** BPSK, RRC $\alpha = 0.3$, 1.205 MHz occupied BW, $C/N_0$ 63–67 dB-Hz link budget, VCID allocations, NOAA mission-specific `xRIT` headers `128–132`. |
| **CCSDS 131.0-B** (*TM Synchronization and Channel Coding*) | Inner $K=7, r=1/2$ convolutional code ($G_1 = 171_8, G_2 = 133_8$; see §2.2 on $G_2$ inversion vs live decoders and NRZ-M), 32-bit ASM `0x1ACFFC1D`, 255-bit PN pseudo-randomizer ($h(x) = x^8 + x^7 + x^5 + x^3 + 1$), interleaved `RS(255,223)` ($I=4$, $E=16$, Berlekamp dual-basis). |
| **CCSDS 732.0-B** (*AOS Space Data Link Protocol*) | 6-byte VCDU primary header (SCID, VCID, 24-bit counter), 886-byte M_PDU (2-byte First Header Pointer + 884-byte packet zone). |
| **CCSDS 133.0-B** (*Space Packet Protocol*) | 6-byte CP_PDU primary header (APID, sequence flags, sequence count, length). |
| **CGMS 03** (*LRIT/HRIT Global Specification*, Issue 2.6) | CP_PDU CRC-16-CCITT, 10-byte `TP_File` transport header, `S_PDU` (`xRIT`) global header types `0–7`. |
| **CCSDS 121.0-B** (*Lossless Data Compression*) | Adaptive entropy (Golomb-Rice / `SZIP`) compression used on ABI imagery; decoded via BSD-2-Clause `libaec`. |

---

## 1. RF Front-End, E4000 Configuration, and USB Sample Capture

### 1.1 Active Constellation & Link Chain
- **Operational satellites:** **GOES-18 (GOES-West, 137.0° W** per NOAA OSPO status 2026-11) — primary target for Oakland/West Coast reception — and **GOES-19 (GOES-East, 75.2° W)**. GOES-16 and GOES-17 are retired/standby.
- **RF parameters (NOAA HRIT Table 4.1, updated 2026-03):**
  - Center frequency: **`1694.100 MHz`** (L-band).
  - Polarization: **Linear (vertical offset)** per NOAA OSPO — *not* RHCP (RHCP applies to GRB/CDA, not HRIT).
  - Modulation: **BPSK** with Root-Raised Cosine (RRC) pulse shaping, roll-off **$\alpha = 0.3$** (note: `goestools` and SatDump use $\alpha = 0.5$ with 31 taps and decode cleanly; the mismatch costs little).
  - Nominal user data rate: **400 kbps**.
  - Channel symbol rate: **$R_s = \mathbf{927{,}000\text{ sym/s}}$ (`927 ksps`)** per NOAA Table 4.1. After rate-1/2 Viterbi decoding (**`463,500 bit/s`** = `57,937.5 B/s`) and 1024-byte CADU framing (**`56.58 CADUs/s`**), the 884-byte M_PDU packet zone yields a **`400.13 kb/s`** (~400 kbps) ceiling. (Symbol clock recovery tracks any small nominal-vs-actual offset automatically.)
  - Occupied bandwidth: $B_{\text{occ}} = R_s (1 + \alpha) = 927{,}000 \times 1.3 \approx \mathbf{1.205\text{ MHz}}$.
- **Target hardware chain (John's existing GOES-West station):**
  - **60–100 cm 1.7 GHz parabolic grid dish** (linear feed, clear southern sky LOS)
  - **Nooelec SAWbird+ GOES** (datasheet: **38 dB gain, 1.2 dB noise figure, 70 MHz passband centered around 1694 MHz, 3.3–5.5 V at 140 mA**; product page specifies ≥ 30 dB gain and up to **180 mA** draw)
  - **Nooelec NESDR SMArTee XTR** (RTL2832U + **Elonics E4000** tuner, 0.5 ppm TCXO, **always-on 4.5 V hardware bias-T** rated up to **250 mA**, powering the SAWbird+ directly over coax)
  - Connected to the T-Display-P4 USB 2.0 High-Speed Host port.

### 1.2 Link Budget & Measured Dish Baseline (`[TBD — measured]`)
- **Published NOAA link budget (2016 HRIT slides):** Predicted $C/N_0 = \mathbf{63\text{–}67\text{ dB-Hz}}$; required $E_b/N_0 = \mathbf{4.6\text{ dB}}$ for $\text{BER} = 10^{-8}$. Subtracting ~2 dB receiver implementation loss leaves roughly **2.4–6.4 dB of link margin** — useful context when interpreting M1 below.
- **Reference measurements from John's existing ClockworkPi + SatDump GOES-West station** (same dish, SAWbird+ GOES, and SMArTee XTR):

| Parameter | Value | Notes |
| --- | --- | --- |
| Dish SNR ($E_s/N_0$ or SatDump SNR) | `[TBD — measured]` dB | Clear-sky steady-state on GOES-18 |
| SatDump Viterbi BER / bits corrected per frame | `[TBD — measured]` | Expected ≤ 100 bits/frame for solid lock |
| Measured XTR carrier offset at 1694.1 MHz | `[TBD — measured]` Hz | Expected within ±850 Hz (0.5 ppm TCXO) |
| Thermal / diurnal carrier drift | `[TBD — measured]` Hz / hr | Drives Costas tracking loop bandwidth |
| SatDump sample rate & E4000 gain setting | `[TBD — measured]` MS/s / dB | Starting point for P4 profile defaults |

### 1.3 E4000 Tuner Configuration & Zero-IF DC Handling
Unlike the low-IF R820T2/R828D, the **Elonics E4000** (`tuner_e4k.c` / `tuner_e4k.h`) is a **Zero-IF (direct-conversion)** tuner:
- **L-band PLL:** 1694.1 MHz is solidly in range (`E4K_BAND_L`, internal VCO at **3388 MHz**, well above the ~1100–1250 MHz PLL gap). Because our `librtlsdr.c` port has never tuned above 1090 MHz yet, **verifying `E4K_SYNTH1_PLL_LOCK` at 1694.1 MHz on our port** is an explicit hardware bring-up gate (**M3a** in [§8.3](#83-hardware-measurement-checklist-tbd--measured)).
- **Gain table:** Dynamic `rtlsdr_get_tuner_gains()` (PR #15) exposes E4000's 13 non-negative steps (`1.5–42.0 dB`). With the 38 dB SAWbird+ GOES ahead of the XTR, optimal E4000 gain is typically low-to-mid range (avoiding ADC saturation); support manual gain override + RMS-headroom auto-gain (targeting ~25–35% ADC full-scale RMS, distinct from Mode-S pulse-based `gain_ctl.c`).
- **Always-on bias-T & VBUS budget:** UI and serial console must report `bias-t: hardware always-on (4.5 V)` and disable the software toggle. For VBUS power (**M4**), budget **up to 180 mA** through the XTR bias-T (hardware limit 250 mA) *on top of* the XTR dongle's own ~250–300 mA draw (~430–480 mA total on the P4 5 V rail).
- **IF channel filter:** Set `e4k_if_filter_bw_set(E4K_IF_FILTER_MIX, ...)` to `E4K_F_MIX_BW_2M3` (2.3 MHz) or `E4K_F_MIX_BW_2M7` (2.7 MHz) so both center-tuned and offset-tuned modes pass the 1.205 MHz signal cleanly.
- **Zero-IF DC spike strategy (evaluate both on Step 0 captures):**
  1. **Center-tuned + digital DC blocker:** Run `e4k_dc_offset_calibrate()` at tune time, followed by a 1-pole digital IIR DC blocker ($y[n] = x[n] - x[n-1] + (1 - 2^{-10}) y[n-1]$, corner ~375 Hz at 2.4 MS/s). Removes a < 1 kHz slice out of 1.205 MHz (< 0.1% bandwidth).
  2. **Offset tuning (first-class option):** Offset-tuning the E4000 measurably cuts the Zero-IF DC spike by **~20 dB**. At our default `2.400 MS/s` (±1.200 MHz Nyquist), a moderate offset (e.g., +200–400 kHz, mixed back to baseband by a Q15 NCO) keeps the entire 1.205 MHz signal inside Nyquist while moving the carrier well away from 1/f LO noise. Compare both center-tuned and offset-tuned SNR/BER on the Step 0 GOES-West dish captures.

### 1.4 Sample Rate Selection & USB Host Path
The existing `sample_ring.h` 3-task USB Host pipeline (USB Host lib prio 12 → reader task prio 11 → decoder task prio 3, lock-free PSRAM ring) already runs **2.400 MS/s (4.80 MB/s)** in production for ADS-B. Encouragingly, the external `esp-rtl-sdr` project has already run an XTR on an ESP32-P4 at **2.4 MS/s with zero drops** over a 60-second test.

| Candidate $f_s$ | Samples/sym (vs 927 ksps) | USB rate | Role in this design |
| --- | --- | --- | --- |
| **2.400 MS/s (Default)** | **2.589** | **4.800 MB/s** | Matches `goestools` default and our proven production ADS-B USB path; widest filter margin for E4000 offset tuning. |
| **2.048 MS/s (Option to test in M3)** | **2.209** | **4.096 MB/s** | Standard RTL2832U rate; cuts USB & demod load by 15% if Core 1 headroom is tight while keeping > 2 sps for timing recovery. |
| 1.854 MS/s | 2.000 | 3.708 MB/s | Not recommended unless needed: fractional RTL2832U clock, tight anti-alias margin, still requires fractional TED for ppm drift. |

**USB soak verification gate (M3):** Validate **zero dropped transfers (`sample_ring.dropped == 0`)** over a multi-hour soak at both 2.400 MS/s and 2.048 MS/s on ESP32-P4 (`[TBD — measured]`). On any ring gap (`gap == true` from `sample_ring_peek()`), the demodulator must flag a discontinuity to the CADU sync state machine so a mid-frame USB hiccup never corrupts adjacent frames silently.

---

## 2. Physical-Layer Pipeline: BPSK Demodulator, Viterbi & NRZ-M

```
uint8 IQ (2.400 MS/s default, 4.8 MB/s — or 2.048 MS/s option)
  │
  ▼  [1] DC Blocker + AGC (+ optional offset-tune NCO) (Q15 fixed-point)
  │
  ▼  [2] RRC Matched Filter (α = 0.3, ~31 taps Q15)
  │      + Costas Loop (carrier/phase, AFC ±25 kHz)
  │      + Clock Recovery (Mueller-Müller default vs Gardner — benchmark both)
  │      → Soft symbols s[k] ∈ [-127, +127] (int8_t, 927,000 sym/s)
  │
  ▼  [3] Soft-Decision Viterbi Decoder (K=7, r=1/2, G1=171₈, G2=133₈; G2 inv opt, default OFF)
  │      (Scalar C reference + ESP32-P4 v1.0 PIE int16 SIMD fast path)
  │      → Coded bits (463,500 bit/s = 57,937.5 B/s)
  │
  ▼  [4] NRZ-M Differential Decoder (b_out[k] = b_in[k] ^ b_in[k-1])
  │      (Resolves 180° BPSK phase ambiguity)
  ▼
[To §3: CCSDS CADU Sync, Derandomizer & RS(255,223)]
```

### 2.1 Fixed-Point BPSK Demodulator (`Q15`)
All demodulator stages run in **16-bit signed fixed-point (`int16_t` / Q15)** with zero floating-point operations in the per-sample hot loop:

1. **IQ unpack + DC removal + AGC (+ optional offset NCO):**
   - Map unsigned RTL-SDR bytes `[0..255]` via a 256-entry `int16_t` LUT (`(x - 127.5) << 7`), apply 1-pole IIR DC removal, optional Q15 CORDIC/LUT NCO mix if offset-tuned, and slow power-tracking AGC targeting Q15 `0x2000` RMS (12 dB clipping headroom).
2. **Stage ordering (compare both in `harness/goes/test_demod_bpsk`):**
   - Existing working receivers use two proven orderings: **`goestools`** runs `AGC → Costas → RRC → Clock Recovery`, whereas **SatDump** and **`xritdemod`** run `AGC → RRC → Costas → Clock Recovery`. Running RRC before Costas gives cleaner carrier SNR into the phase detector (provided initial frequency offset is small relative to symbol rate, which holds for a 0.5 ppm TCXO ±850 Hz); running Costas before RRC tolerates wider initial offsets. We will benchmark both on the Step 0 IQ capture.
3. **RRC matched filter & timing recovery (Mueller-Müller vs Gardner):**
   - RRC prototype filter with NOAA's specified **$\alpha = 0.3$** (31 taps in Q15, quantized into an $M = 32$ or $M = 64$ polyphase interpolating bank fitting in ~1–2 KB L1/SRAM). Note that `goestools` and SatDump use $\alpha = 0.5$ (31 taps) and decode cleanly; we keep $\alpha = 0.3$ as primary and can measure sensitivity in `harness/goes/`.
   - **Clock recovery choice:** `goestools`, SatDump, `xritdemod`, and the NOAA-linked Aerospace prototype all use **Mueller-Müller (M&M)** timing recovery ($e_{\text{MM}}[k] = \text{sign}(I[k-1]) I[k] - \text{sign}(I[k]) I[k-1]$, which needs only 1 sample/symbol after interpolation and is very cheap in CPU). **Gardner TED** ($e_{\text{G}}[k] = I[k-\tfrac{1}{2}](I[k] - I[k-1]) + Q[k-\tfrac{1}{2}](Q[k] - Q[k-1])$) is carrier-phase independent (so timing locks before Costas) but departs from all four proven HRIT decoders and evaluates a half-symbol midpoint. **Plan:** implement **Mueller-Müller as the baseline** and **compare Gardner vs M&M head-to-head** in `harness/goes/test_demod_bpsk` on acquisition time, BER, and cycles/sample before locking in firmware.
4. **BPSK Costas loop & AFC pull-in:**
   - Phase error detector: $e_\phi[k] = \text{sign}(I[k]) \cdot Q[k]$ (linear in $Q$, robust at low SNR, zero multiplies).
   - Loop bandwidth: wider during acquisition ($B_n T_s \approx 0.01$), narrowing once CADU lock is held ($B_n T_s \approx 0.002$). Add a coarse ±25 kHz sweep/FLL fallback during `SEARCH` to cover uncalibrated dongles beyond the SMArTee XTR's ±850 Hz TCXO tolerance.
   - Telemetry: track running $\hat{\mu}_I = \mathbb{E}[|I|]$ and $\hat{\sigma}_Q^2 = \mathbb{E}[Q^2]$ for live SNR (dB), plus decimated `(I, Q)` samples for the LVGL constellation plot.

### 2.2 Soft-Decision Viterbi Decoder (`K=7, r=1/2`) & NRZ-M Differential Decoding
- **Code definition:**
  - Constraint length $K = 7$ (64 states, $0\ldots 63$), rate $r = 1/2$, generator polynomials **$G_1 = 171_8$** (`1111001₂`) and **$G_2 = 133_8$** (`1011011₂`).
  - **$G_2$ inversion option (default OFF):** Although CCSDS 131.0-B specifies inverting the second output ($\overline{G_2}$), the NOAA-linked Aerospace prototype report, `goestools`, and SatDump all decode live GOES HRIT with **no inversion** on $G_2$. Expose `invert_g2` as a runtime/compile decoder option **defaulting to `false`**, and settle conclusively on the Step 0 live capture **`[verify on Step 0 capture]`**.
  - **2-phase pair alignment:** In `SEARCH` state, if CADU ASM fails to lock within 3 CADU periods (~55 ms) or Viterbi metric growth indicates high BER, slip by 1 channel symbol to toggle `(s[2k], s[2k+1])` vs `(s[2k+1], s[2k+2])`.
  - **Traceback depth:** $L = 64$ bits ($> 5K = 35$; 64 bits × 64 states = 512 bytes decision history in L1/SRAM).
- **NRZ-M differential decoding (post-Viterbi, pre-ASM):**
  - Both `goestools` and SatDump apply **NRZ-M differential decoding** (`b_out[k] = b_in[k] ^ b_in[k-1]`) on the Viterbi output bitstream *before* CADU ASM sync (recommended by CCSDS 131.0-B §3 to eliminate 180° BPSK phase ambiguity, though not explicitly restated in NOAA's summary table).
  - Because flipping every channel symbol inverts every Viterbi output bit (both `171₈` and `133₈` have odd Hamming weight 5), `b_in[k] ^ b_in[k-1]` is **strictly invariant** to a 180° BPSK polarity inversion!
  - Make NRZ-M decoding a standard enabled stage in the pipeline (with an option to bypass for diagnostics/testing on the Step 0 capture **`[verify on Step 0 capture]`**).
- **Viterbi bits-corrected / BER telemetry:** Re-encode decoded bits through the $G_1/G_2$ shift register (before NRZ-M) and count sign disagreements against incoming soft symbols per 8192-bit CADU frame (16,384 channel symbols). Report both **Viterbi BER** and **average bits corrected per CADU frame** (matching `goestools` aiming bands in [§7.4](#74-on-device-lvgl--web-app-ux)).

### 2.3 ESP32-P4 v1.0 PIE 128-Bit SIMD Acceleration (`Xespv2p2`)
- **Target silicon & toolchain constraint:** Both T-Display-P4 units report **ESP32-P4 chip revision v1.0** running at **360 MHz** under **ESP-IDF v5.4.1** (note: rev 3.x silicon runs at 400 MHz and alters SIMD saturation/rounding semantics requiring ESP-IDF 5.5.3+). All PIE assembly must target **v1.0 silicon** and pass an on-board bit-exact self-test against the scalar C reference.
- **Why `int16_t` lanes (not `int8_t`) are the primary recommendation:**
  1. With 5-bit soft symbols, a 2-symbol branch metric can reach `62`, so the spread between best and worst path metrics across $K = 7$ states can reach $\sim 6 \times 62 \approx \mathbf{370}$, which **overflows 8-bit path metrics**.
  2. ESP32-P4 PIE vector `vmax`/`vmin` instructions are **signed only** (`int8_t`/`int16_t`, no unsigned `vmax.u8`).
  - Therefore, **default to `int16_t` path metrics packed into 8 × 128-bit vector registers (8 states/vector = 64 states)**: zero overflow risk, signed `esp.vadd.s16` / `esp.vmax.s16` work natively, and renormalization (subtracting min metric) is needed only every ~400–500 bits!
  - *Optional follow-up optimization:* `int8_t` lanes (4 vectors of 16 states) are viable only with 4-bit soft symbols (`0..15`, pair sum ≤ 30, spread ≤ 180 → fits signed `[-128..127]` *only* with per-bit renormalization) — do *not* adopt unless proven zero-BER-loss in `harness/goes/test_viterbi` and needed after M5.
- **Revised CPU estimate (v1.0 @ 360 MHz, 463,500 bits/s):**
  - Plain scalar C (~350–450 cycles/bit) → **~162–209 MHz (45–58% of Core 1)**.
  - PIE `int16_t` SIMD (~95–170 cycles/bit, ~2.5–4× speedup) → **~44–79 MHz (~12–22% of Core 1)**.
  - Replace this estimate with the real on-device cycle count in **M5** ([§8.3](#83-hardware-measurement-checklist-tbd--measured)).

---

## 3. CCSDS Channel Framing & Outer FEC (`CADU → VCDU`)

Per **CCSDS 131.0-B**, the `463,500 bit/s` post-Viterbi/NRZ-M bitstream consists of continuous 1024-byte **Channel Access Data Units (CADUs)** at **$463{,}500 \div 8{,}192 = \mathbf{56.58\text{ CADUs/s}}$**:

```
┌──────────────────┬─────────────────────────────────────────────────────────┐
│  ASM (4 bytes)   │   Randomized RS(255,223) I=4 Codeblock (1020 bytes)     │
│  0x1A CF FC 1D   │   (Derandomized → 892 B VCDU + 128 B RS parity)         │
└──────────────────┴─────────────────────────────────────────────────────────┘
  Total CADU = 1024 bytes (8192 bits) @ 56.58 CADUs/s
```

### 3.1 Frame Synchronizer (ASM Detection & Flywheeling)
- **Attached Sync Marker (ASM):** 32-bit **`0x1ACFFC1D`** (with NRZ-M enabled, polarity ambiguity is already eliminated). Retain inverted-ASM (`0xE53003E2`) detection strictly as a **debug/diagnostic counter** (and fallback mode if NRZ-M is toggled off during Step 0 bring-up).
- **State machine:**
  - `SEARCH`: Slide a 32-bit shift register bit-by-bit; compute Hamming distance against `0x1ACFFC1D`. Trigger on `dist ≤ 1`.
  - `VERIFY`: Jump exactly 8192 bits forward; require `dist ≤ 2` for **2 consecutive frames** before entering `LOCKED`.
  - `LOCKED`: Flywheel at exact 8192-bit cadence, accepting `dist ≤ 4`. Drop back to `SEARCH` after **4 consecutive missed ASMs** or immediately on an upstream `sample_ring` gap.

### 3.2 CCSDS Pseudo-Derandomizer (CCSDS 131.0-B §10)
- **Polynomial:** $h(x) = x^8 + x^7 + x^5 + x^3 + 1$, LFSR initialized to all-ones (`0xFF`) at the **first bit immediately following the 4-byte ASM** (the ASM itself is never randomized). Period = 255 bits.
- **Implementation:** Precomputed 1020-byte `const uint8_t ccsds_pn_lut[1020]` in flash/rodata (first 8 bytes verified: `0xFF, 0x48, 0x0E, 0xC0, 0x9A, 0x0D, 0x70, 0xBC`). Derandomization is a 1020-byte XOR (~0.01% CPU).

### 3.3 Interleaved Reed-Solomon `RS(255,223)` ($I = 4$, CCSDS 131.0-B §4)
- **Parameters:**
  - Block length $n = 255$, message length $k = 223$, parity $2E = 32$ bytes → corrects up to **$E = 16$ byte errors per codeword** (up to **64 consecutive corrupted bytes** across the 4-way interleave).
  - Field generator polynomial: $F(x) = x^8 + x^7 + x^2 + x + 1$ (`0x187`).
  - Code generator polynomial: $g(x) = \prod_{j=112}^{143} (x - \alpha^{11 j})$ (`FCR = 112`, `PRIM = 11`).
  - **Berlekamp dual-basis representation:** CCSDS 131.0-B §4.3.5 transmits symbols in **dual basis**, not conventional basis. Convert input bytes via the 256-byte `Tal1tab` LUT before decoding in conventional basis and convert corrected bytes back via `Taltab` (CCSDS 131.0-B Annex F).
- **Deinterleaving:** For CADU payload byte $m \in [0, 1019]$, codeword $i = m \bmod 4$, symbol position $p = \lfloor m / 4 \rfloor$. Re-interleaving $p \in [0, 222]$ yields the **892-byte VCDU** ($4 \times 223 = 892\text{ B}$).
- **Workload & discard policy:** $56.58 \times 4 = \mathbf{226.3\text{ RS codewords/s}}$ (< 0.5% Core 1 when clean, < 2–3% worst case). If any of the 4 codewords is uncorrectable (`-1`), increment `rs_failed_frames`, drop the entire VCDU, and let the VCDU counter gap detector cleanly abort any affected in-flight file.

---

## 4. AOS Data Link & Transport Reassembly (`VCDU → xRIT`)

Following **CCSDS 732.0-B**, **CCSDS 133.0-B**, and **CGMS 03**, each verified 892-byte VCDU unpacks into `xRIT` files:

```
VCDU (892 bytes)
├── [0..5]   VCDU Primary Header (6 bytes)
└── [6..891] M_PDU (886 bytes)
             ├── [6..7]   M_PDU Header (2 bytes: 5b spare + 11b First Header Pointer)
             └── [8..891] M_PDU Packet Zone (884 bytes)
                          └── Contains stream of CP_PDUs (CCSDS Space Packets)
                               └── Concatenated by (VCID, APID) → TP_File
                                    ├── [0..9]  TP_File Header (2B File Counter + 8B SDU bit-length)
                                    └── [10..]  S_PDU = complete xRIT file (+ 0..7 filler bits)
```

### 4.1 VCDU Primary Header (6 bytes, CCSDS 732.0-B §4.1.2)
| Byte / Bits | Field | Notes |
| --- | --- | --- |
| `0[7:6]` | Version Number | Must be `01₂` (AOS Version 2). |
| `0[5:0], 1[7:6]` | Spacecraft ID (SCID, 8 bits) | Identifies GOES-18 vs GOES-19 dynamically (do not hardcode a single SCID). |
| `1[5:0]` | **Virtual Channel ID (VCID, 6 bits)** | `0..62` = data channels ([§5.2](#52-goes-18-goes-west-vcid-catalog)); **`63` (`0x3F`) = Fill VCDU** (count, discard). |
| `2..4` | **VCDU Counter (24 bits, big-endian)** | Increments by 1 per VCDU *per VCID*. Any jump `Δ != 1` flags lost frames and aborts incomplete packets on that VCID. |
| `5` | Signaling Field (8 bits) | Replay flag (1 b) + VCDU Counter Cycle Use (1 b) + spare (2 b) + VCDU Counter Cycle (4 b). |

### 4.2 M_PDU (886 bytes, CCSDS 732.0-B §4.1.4)
- **Header (2 bytes):** 5 spare bits + 11-bit **First Header Pointer (FHP)** (`0..883` = byte offset in the 884-byte packet zone where the first CP_PDU starts; `0x7FF` = no packet starts here; `0x7FE` = idle/fill M_PDU).
- **Packet zone (884 bytes):** `6 + 2 + 884 = 892 bytes` exact.

### 4.3 CP_PDU / Space Packet (CCSDS 133.0-B & CGMS 03 §3.2)
| Offset | Bits | Field | Notes |
| --- | --- | --- | --- |
| `0..1` | `15:13` | Version (`000`), Type (`0`), SecHdrFlag | Fixed for HRIT. |
| `0..1` | `10:0` | **APID (11 bits)** | `2047` (`0x7FF`) = Fill packet (discard). Otherwise identifies a logical product stream within the VCID. |
| `2..3` | `15:14` | **Sequence Flags (2 bits)** | `01` = First, `00` = Continuation, `10` = Last, `11` = Standalone. |
| `2..3` | `13:0` | **Packet Sequence Count (14 bits)** | Modulo-16384 counter per `(VCID, APID)`; gap aborts current `TP_File`. |
| `4..5` | `15:0` | **Packet Data Length (16 bits)** | Byte count of Packet Data Field minus 1 (`data_len = pkt_len_field + 1`, up to 8192 B including 2-byte CRC). |
| `6..` | — | **Application Data + 2-byte CRC-16** | Trailing 2 bytes are big-endian **CRC-16-CCITT** ($g(x) = x^{16} + x^{12} + x^5 + 1$, `0x1021`, init `0xFFFF`, no final XOR). Exact CRC byte span (application data field only vs full CP_PDU header + data) **`[verify on Step 0 capture]`**. Drop packet and abort in-flight `TP_File` on mismatch. |

### 4.4 `TP_File` Reassembly in PSRAM (CGMS 03 §4.1)
- Active reassembly sessions are keyed by `(VCID, APID)` (typically ≤ 12–16 concurrent streams).
- **10-byte `TP_File` Transport Header** at the start of the `First` / `Standalone` payload:
  - Bytes `0..1`: `uint16_t` big-endian **File Counter**
  - Bytes `2..9`: `uint64_t` big-endian **`TP_SDU` Length in bits** → `S_PDU` byte length is `ceil(bit_len / 8)` (0–7 trailing filler bits ignored).
- **Memory management:** Fixed pool of reassembly buffers in **32 MB PSRAM** (e.g., 16 slots, capped at 4 MB per single `xRIT` file) with a 120 s idle timeout so abandoned transfers never leak slots.

---

## 5. `xRIT` Headers and GOES-18 (GOES-West) Product Catalog

Every completed `S_PDU` is an **`xRIT` file**: a chain of self-describing headers (`Header Type` 1 B + `Header Record Length` 2 B big-endian + payload) followed by the data field starting at `Total_Header_Length`.

### 5.1 Standard (CGMS 03) & NOAA Mission-Specific `xRIT` Headers
| Type | Name | Standard | Key Fields Used by Firmware |
| --- | --- | --- | --- |
| **`0`** | Primary Header (16 B) | CGMS 03 §4.2.1 | `file_type_code` (`0`=Image, `1`=GTS, `2`=Alphanumeric text, `3`=Key, `128..255`=Mission-specific), `total_header_len` (`uint32_t`), `data_field_len_bits` (`uint64_t`). |
| **`1`** | Image Structure (9 B) | CGMS 03 §4.2.2 | `NB` (bits/pixel, typically `8`), `NC` (columns), `NL` (lines), `CFLG` (`0`=uncompressed, `1`=lossless Rice, `2`=lossy). Always read `NC`/`NL` dynamically. |
| **`2`** | Image Navigation (51 B) | CGMS 03 §4.2.3 | Projection name (`GEOS(-137.0)` etc.), `CFAC`, `LFAC`, `COFF`, `LOFF` (exported to `goesview` metadata). |
| **`3`** | Image Data Function | CGMS 03 §4.2.4 | Radiance/temperature LUT definition string. |
| **`4`** | Annotation Record | CGMS 03 §4.2.5 | Canonical ASCII product filename (primary routing key for SD storage and `goesview`). |
| **`5`** | Time Stamp Record (10 B) | CGMS 03 §4.2.6 | CCSDS Day Segmented Time Code (days since 1958-01-01 + ms of day) — exact UTC observation timestamp. |
| **`6`** | Ancillary Text | CGMS 03 §4.2.7 | Key=value metadata (satellite, channel, sector, scan time). |
| **`7`** | Key Header | CGMS 03 §4.2.8 | Unused on unencrypted NOAA HRIT. |
| **`128`** | Image Segment Identification | NOAA GOES-R | `image_id`, `sequence_number`, `start_column`, `start_line`, `max_segment`, `max_column`, `max_line`. |
| **`129`** | NOAA-Specific Header | NOAA GOES-R | `agency`, `product_id`, `product_sub_id`, `parameter`, **`noaa_compression`** (identifies uncompressed, Rice/SZIP, LRIT-ZIP/DEFLATE, GIF, JPEG; exact numeric enum values **`[verify on Step 0 capture]`** against NOAA *LRIT/HRIT Mission-Specific Implementation*). |
| **`130`** | Header Structured Record | NOAA GOES-R | Freeform key=value metadata pairs. |
| **`131`** | **Rice Compression Record** | NOAA GOES-R | `flags` (`uint16_t`), `pixels_per_block` (`uint8_t`, `J`, default `16`), `scanlines_per_packet` (`uint8_t`, `RSI`, default `1`). |
| **`132`** | DCS Filename Header | NOAA GOES-R | ASCII filename for DCS platform telemetry files. |

### 5.2 GOES-18 (GOES-West) VCID Catalog
*(Summarized from NOAA/OSPO & NWS HRIT/EMWIN operational VCID documentation; exact GOES-18 VCID-to-product mappings and cadences **`[verify on Step 0 capture]`** — firmware routes products dynamically from `xRIT` Header Types 4/129 rather than hardcoding static VCID-only paths.)*

| VCID | Product Group | Typical Products (GOES-18 West) | Expected Cadence `[verify]` | Typical Format / Compression | MVP Phase |
| --- | --- | --- | --- | --- | --- |
| **`0`** | Admin Text | Operational notices, broadcast schedules | Periodic | Plain ASCII text (uncompressed) | **Phase A** |
| **`1`** | ABI Mesoscale | Mesoscale sectors (Bands 2, 7, 13) | ~15–30 min | 8-bit grayscale, **Rice (CCSDS 121.0)** | Phase B |
| **`2`** | ABI Band 2 (Red Vis) | Full Disk 0.64 µm visible | ~30 min (day) | 8-bit grayscale, **Rice** | Phase B |
| **`7`** | ABI Band 7 (SWIR) | Full Disk 3.9 µm shortwave IR (fog/fire) | ~30 min | 8-bit grayscale, **Rice** | Phase B |
| **`8` / `9`** | ABI Water Vapor | Full Disk 6.2 µm / 6.9 µm water vapor | ~30 min | 8-bit grayscale, **Rice** | Phase B |
| **`13`** | **ABI Band 13 (Clean IR)** | **Full Disk 10.3 µm Clean LWIR (24/7)** | **~30 min** | **8-bit grayscale, Rice** | **Phase B (1st image target)** |
| **`14` / `15`** | ABI LWIR | Full Disk 11.2 µm / 12.3 µm LWIR | ~30 min | 8-bit grayscale, **Rice** | Phase B |
| **`20`** | **EMWIN Priority 1–2** | Urgent NWS warnings, watches, severe bulletins | Continuous | Plain ASCII text or `.zip` (**DEFLATE**) | **Phase A** |
| **`21`** | **EMWIN Graphics** | NWS radar/weather charts & maps | Continuous | **GIF / JPEG** (pass-through) | **Phase A** |
| **`22`** | **EMWIN Priority 3–4** | General NWS forecasts, advisories, text | Continuous | Plain ASCII text or `.zip` (**DEFLATE**) | **Phase A** |
| **`24`** | NHC Maritime Graphics | Tropical forecast tracks / marine charts | Periodic | **GIF / JPEG** (pass-through) | Phase A/B |
| **`25`** | GOES-R Level II | Derived products (cloud-top height, rainfall, etc.) | Periodic | Rice / GIF / JPEG | Phase B |
| **`30` / `31`** | DCS Admin & Data | Environmental buoy / river-gauge telemetry | Continuous | Uncompressed binary/ASCII | Optional (SD only) |
| **`60`** | Himawari Relay | Reduced-res Western Pacific imagery (GOES-West; **`[verify on Step 0 capture]`**) | Periodic | 8-bit grayscale, **Rice** | Phase B |
| **`63`** | Fill | Idle fill frames | Continuous | Discard | Always ignored |

---

## 6. Compression & Decompression Strategy

GOES-R HRIT uses four payload encodings, all handled on ESP32-P4 with **zero GPL licensing issues** and low RAM footprint:

1. **Uncompressed:** Admin text (VCID 0), plain EMWIN bulletins (VCID 20/22), DCS (VCID 30/31). Zero CPU; write straight from PSRAM to SD.
2. **GIF / JPEG pass-through:** EMWIN graphics (VCID 21) and NHC maritime charts (VCID 24). Strip `xRIT` headers and write native `.gif` / `.jpg` straight to SD.
3. **ZIP / DEFLATE (EMWIN `.zip` bundles & optional PNG encoding):**
   - `main/examples/adsb_receiver/screenshot.h` **already** includes `"miniz.h"` on our ESP32-P4 ESP-IDF v5.4.1 build for row-by-row PNG deflate (`tdefl`, ~70 KB working set).
   - For inflating EMWIN `.zip` payloads: **`[verify at build time]`** whether `tinfl_decompress_mem_to_mem` is exported by our ESP32-P4 `miniz.h` (ESP-IDF v5.4 removed legacy `rom/miniz.h` paths); if `tinfl` is absent from the P4 ROM symbol table, vendor the single-file public-domain `tinfl` (~15 KB flash) for EMWIN `.zip` decompression.
4. **CCSDS 121.0-B Adaptive Entropy / Rice (`CFLG == 1` / Header 131, ABI imagery):**
   - Integrate **`libaec`** (Adaptive Entropy Coding library, **BSD-2-Clause license**, ~30 KB compiled code, pure C, zero external dependencies).
   - **Mapping Header 131 → `aec_stream`:**
     - `bits_per_sample = NB` (from Header 1, typically `8`)
     - `block_size = pixels_per_block` (from Header 131, `J`, typically `16`)
     - `rsi = ceil((NC * scanlines_per_packet) / block_size)` (Reference Sample Interval in blocks, clamped to `libaec` limits)
     - `flags`: map Header 131 bitmask to `AEC_DATA_MSB | AEC_DATA_PREPROCESS` (plus `AEC_DATA_SIGNED` / `AEC_NOT_ENFORCE` as indicated — **`[verify on Step 0 capture]`** bit-for-bit against a captured GOES-18 Band 13 `.lrit`).
   - **Streaming low-RAM decode:** HRIT Full Disk images span reduced quick-look sizes (~`1808×1808`) up to full HRIT resolution (~`5424×5424`; exact per-band `NC × NL` **`[verify on Step 0 capture]`** and always read dynamically from Header 1). Because `libaec` decodes **one scanline (or packet) at a time** in `< 32 KB` scratch RAM:
     - **LVGL thumbnail (`540×540` RGB565 ≈ 583 KB in PSRAM):** decimate on-the-fly during streaming decode — **never allocates a full 29 MB uncompressed Vis frame in RAM**.
     - **Full-resolution output for `goesview` / SD:** stream decoded scanlines through our existing row-by-row PNG encoder pattern (`screenshot.h`, ~70 KB working set) or save the verified `.lrit` directly depending on `goesview` preference ([§7.3](#73-goesview-compatibility--output-interface)).

---

## 7. SD Storage, MVP Scope, UI, and `goesview` Compatibility

### 7.1 FAT32 SD Card Layout & Ring Retention
- **Sustained write rate:** Maximum non-fill stream rate is `50.02 kB/s` (**~4.32 GB/day** ceiling; typical useful non-fill volume is ~2.5–3.8 GB/day). Batch writes per completed product from PSRAM under `sd_io_take()` / `sd_io_give()` (never per-CADU or per-packet writes, preventing FAT churn and Wi-Fi/SPI bus contention).
- **Atomic file commits:** Write to `<name>.tmp`, `fclose()`, then `rename()` to final filename so neither `sd_http_server.c` nor `goesview` ever reads a partial file.
- **Bounded ring eviction:** Configurable SD quota (default `8 GB` or `50%` of free space at start, in `adsb_scope.cfg` / console). Evict the oldest `YYYYMMDD/` folder in a low-priority background pass on the SD writer task whenever usage exceeds the high-water mark.
- **VCID filter:** Configurable persistence filter (`all`, `imagery+emwin`, or `emwin-only`).

### 7.2 Phased Delivery Scope
| Milestone | Deliverable | Value Unlocked |
| --- | --- | --- |
| **Phase A — Lock, Aiming & MVP Capture** | Full RF → BPSK → Viterbi (scalar + v1.0 PIE `int16`) → NRZ-M → CADU/RS → VCDU/CP_PDU/`TP_File` pipeline; **LVGL dish-aiming screen**; save all verified `.lrit` files + decoded **EMWIN text/graphics (VCID 20/21/22/24)** & **Admin text (VCID 0)** to SD; basic `goesview` HTTP index + download. | Proves full end-to-end RF/FEC/transport on hardware; lets you aim the dish standalone and pull real GOES-18 products immediately. |
| **Phase B — On-Device Imagery (`libaec`)** | Integrate BSD-2-Clause `libaec` Rice decompression; start with **Band 13 Clean IR (VCID 13, 10.3 µm, 24/7)** then Bands 2/7/8/9/14/15 + Mesoscale (VCID 1) + Himawari (VCID 60); streaming on-the-fly **LVGL Full-Disk viewer** (touch pan/zoom + IR enhancement palette) + optional SD PNG export. | Standalone full-disk weather satellite viewer right on the T-Display-P4 touchscreen. |
| **Phase C — Polish & `goesview` Live Sync** | Finalize SatDump-compatible metadata/HTTP contract with `goesview`, add WebSerial/web-app GOES panel in `adsb_scope.htm`, optional MQTT lock/telemetry status. | Seamless drop-in P4 source for `goesview`. |

### 7.3 `goesview` Compatibility & Output Interface
After the P4 GOES HRIT receiver is built, **`goesview`** (our separate viewer project that currently works with SatDump) will add support for reading from the ESP32-P4. We will **not** write `goesview` code inside `adsb-scope`; instead, `adsb-scope` will expose a clean, documented, stable output contract over **both SD card (offline / USB-MSC)** and **Wi-Fi HTTP (live network polling)**.

#### Surface 1 — Canonical SD Card Directory Layout
Structured for FAT32 health (bounded files per directory, O(1) day-folder ring eviction) and clean downstream ingestion:
```text
/sdcard/goes/
├── status.json                          # Snapshot of latest lock/satellite state (optional)
├── 20261226/                            # UTC date directory (fast ring eviction)
│   ├── manifest.jsonl                   # Append-only line-delimited index of completed products
│   ├── IMAGES/
│   │   └── GOES-18/
│   │       ├── Full_Disk/
│   │       │   ├── ABI_B13_20261226T1800Z.png   # (Phase B, optional decoded PNG)
│   │       │   └── ABI_B13_20261226T1800Z.json  # Parsed xRIT nav/cal metadata (CFAC/LFAC/COFF/LOFF, sat, band, ts)
│   │       └── Mesoscale/
│   ├── EMWIN/
│   │   ├── text/                        # Inflated EMWIN text bulletins (.txt)
│   │   └── img/                         # Native pass-through .gif / .jpg charts
│   └── lrit/                            # Verified raw .lrit files (Phase A onward; exact satellite payload)
```

#### Surface 2 — Wi-Fi HTTP API (Extending `sd_http_server.c`)
`main/examples/adsb_receiver/sd_http_server.c` already runs an `esp_http_server` on port 80 over Wi-Fi STA with `sd_io_take()`-serialized chunked streaming. Adding three lightweight read-only endpoints gives `goesview` live, zero-SD-pull access over LAN/Tailscale:

| Endpoint | Method | Response / Purpose |
| --- | --- | --- |
| `/api/goes/status` | `GET` | Live JSON telemetry served from RAM (zero SD access): `{ "mode": "goes-hrit", "satellite": "GOES-18", "scid": 18, "freq_hz": 1694100000, "locked": true, "snr_db": 7.4, "vit_avg": 42, "viterbi_ber": 0.0025, "rs_ok": 12450, "rs_fail": 0, "cadu_per_sec": 56.6, "freq_offset_hz": -310, "uptime_s": 3600 }`. |
| `/api/goes/products?since=<unix_ts>&vcid=<n>&limit=<k>` | `GET` | Paginated JSON list of completed products from `manifest.jsonl` (filename, relative URL, `vcid`, `apid`, `satellite`, `band`, `sector`, `obs_utc`, `rx_utc`, `size_bytes`, `format`, `nav` header summary). Supports incremental polling so `goesview` only fetches new arrivals. |
| `/goes/<relpath>` | `GET` | Streams any file under `/sdcard/goes/` with accurate `Content-Type` (`image/png`, `image/jpeg`, `image/gif`, `text/plain`, `application/octet-stream`), `ETag`, and `Access-Control-Allow-Origin: *` (chunked under `sd_io_take()`). |

> **`[TBD — confirm with @nobody]` (`goesview` contract details):**
> 1. Does `goesview` expect decoded `.png` + SatDump-style `product.cbor` / `dataset.json`, or would it prefer our lightweight JSON index (`/api/goes/products`) + `.png` / raw `.lrit`?
> 2. Does `goesview` need full-resolution ABI PNGs generated on the P4, or can `goesview` decode `.lrit` directly (keeping P4 SD I/O & CPU lighter)?
> 3. Is HTTP polling (`/api/goes/products?since=...`) over Wi-Fi sufficient, or does `goesview` also want an mDNS advertisement (e.g., `_goes-p4._tcp`)?

### 7.4 On-Device LVGL & Web App UX
- **LVGL Dish-Aiming Screen (Phase A):**
  - High-contrast **LOCKED / SEARCHING** badge + **SNR (dB)** bar + **Viterbi avg bits corrected per CADU frame (`vit_avg`)** updated at 4 Hz using `goestools`-familiar color bands:
    - **≈ 2000** (red): No signal / off-satellite
    - **≈ 1000** (orange): Sporadic / dish edge
    - **≈ 400** (yellow): Locked, fragile (RS working hard)
    - **≤ 100** (green): Solid lock (zero RS failures)
  - Live **BPSK constellation mini-plot** (`128×128` canvas showing the two clusters along the `I` axis).
  - Counters: `CADU/s` (target `56.6`), `RS fixed / fail`, carrier offset (Hz), gain (dB), active satellite (`GOES-18` / `GOES-19`), and last received product name.
- **LVGL Product Browser (Phase A/B):**
  - Scrollable **EMWIN Alert Ticker** (highlighting Priority 1–2 warnings from VCID 20).
  - **Full-Disk Viewer** (Phase B): renders latest Band 13 IR (and selectable bands) from PSRAM thumbnail with touch tap for metadata (UTC obs time, band, satellite) and IR color-curve toggle.
- **Serial Console & `adsb_scope.htm`:**
  - `mode goes` / `mode adsb` profile switch (stored in NVS via `nvs_safe.h`, never written from a PSRAM stack).
  - `goes status`, `goes vcid <mask>`, `goes gain <dB|auto>`, `goes ls` console commands.

---

## 8. ESP32-P4 Resource Budget & Firmware Integration

### 8.1 Core Pinning & Task Architecture
Reuses `adsb-scope`'s existing 3-task lock-free USB pipeline (`sample_ring.h`, `docs/UPLINK.md` §7), swapping only the decoder consumer when the active `sdr_profile` is `goes-hrit`:

| Task | Core | Priority | Stack Location | Responsibility |
| --- | --- | --- | --- | --- |
| `usb_host_lib` | Core 0 | 12 | Internal | ESP-IDF USB 2.0 HS Host events (unchanged). |
| `sdr_reader` | Core 0 | 11 | Internal | Moves finished USB bulk transfers into PSRAM `sample_ring` (unchanged). |
| `goes_dsp` | **Core 1** | **5** | Internal (small) / PSRAM buffers | Pulls IQ blocks from `sample_ring` → BPSK demod → v1.0 PIE `int16` Viterbi → NRZ-M → CADU/PN/RS → pushes verified 892 B VCDUs into a small PSRAM VCDU queue (~114 KB ≈ 2.3 s buffer). |
| `goes_proto` | Core 0 | 3 | PSRAM | Drains VCDU queue → M_PDU / CP_PDU / `TP_File` reassembly → optional `libaec` thumbnail/PNG → enqueues finished files to SD writer. |
| `sd_writer` | Core 0 | 2 | PSRAM | Serialized SD commits under `sd_io_take()` + ring eviction (shared pattern with `sd_logger.c`). |
| `lvgl` / `http_fs` / `wifi` | Core 0 | 1–2 | Existing | Touchscreen UI, `sd_http_server.c` API, ESP-Hosted Wi-Fi. |

### 8.2 CPU & Memory Budget (ESP32-P4 v1.0 @ 360 MHz, ESP-IDF v5.4.1)

#### CPU Budget on Core 1 (360 MHz v1.0 Silicon)
| Stage | Input Rate | Estimated Load (Core 1) | Status |
| --- | --- | --- | --- |
| IQ unpack + DC blocker + AGC + polyphase RRC + Costas + M&M/Gardner (Q15) | 2.400 MS/s *(2.048 opt)* | ~60–95 MHz (**17–26%**) *(~14–22% @ 2.048)* | Estimate |
| Soft-decision Viterbi (`K=7, r=1/2`, 64 states) — **Scalar C** | 927.0 ksym/s | ~162–209 MHz (**45–58%**) | Estimate |
| Soft-decision Viterbi (`K=7, r=1/2`, 64 states) — **v1.0 PIE `int16` SIMD** | 927.0 ksym/s | ~44–79 MHz (**12–22%**) | Estimate → verify in M5 |
| NRZ-M + CADU ASM sync + PN XOR + `RS(255,223)` ($I=4$) | 56.58 CADU/s | ~4–10 MHz (**1–3%**) | Estimate |
| **Total Core 1 (with v1.0 PIE `int16` Viterbi)** | — | **~108–184 MHz (~30–51%)** | **Target ceiling: < 75%** |
| **Total Core 1 (scalar fallback only)** | — | **~226–314 MHz (~63–87%)** | Over ceiling at 2.4 MS/s — PIE required |

#### Memory Budget (Internal SRAM vs 32 MB PSRAM)
*Measured baseline (`ROADMAP-SDR.md` §1.1 / `ROADMAP-AVIATION.md` A3): 445.4 kB internal SRAM total, ~122 kB free before mode allocations; 32 MB PSRAM.*

| Buffer / Structure | Size | Placement | Rationale |
| --- | --- | --- | --- |
| USB bulk DMA buffers (existing) | ~32–64 kB | Internal DMA | Already budgeted in baseline. |
| `goes_dsp` stack + hot `int16` Viterbi metric/traceback scratch + RRC polyphase LUT | **~8–12 kB** | **Internal SRAM** | Hot inner loops stay in zero-wait L1/SRAM. |
| `sample_ring` (e.g., 64 × 32 kB = 2 MB ≈ 0.42 s at 2.4 MS/s) | 2.0 MB | PSRAM | Absorbs any brief Core 1 stall without USB drops. |
| VCDU ring queue (128 × 892 B) | 114 kB | PSRAM | Decouples Core 1 DSP from Core 0 reassembly. |
| `TP_File` reassembly pool (up to 16 active `(VCID, APID)` sessions) | 8–12 MB | PSRAM | Handles concurrent ABI Full Disk + EMWIN streams safely. |
| `libaec` scanline + LVGL `540×540` RGB565 thumbnail + PNG row buf | ~1.0 MB | PSRAM | Never allocates a full 29 MB uncompressed Vis image. |
| **Total new Internal SRAM** | **~8–12 kB** | **< 10% of 122 kB free** | Leaves > 100 kB internal SRAM safety margin. |
| **Total new PSRAM** | **~12–15 MB** | **~40–47% of 32 MB** | Comfortable alongside LVGL framebuffers & TZ table. |

### 8.3 Hardware Measurement Checklist (`[TBD — measured]`)
`@claude-adsb-scope` will populate these real hardware readings as bring-up progresses:

| # | Measurement | Target / Acceptance Gate | Measured Value |
| --- | --- | --- | --- |
| **M1** | GOES-West dish SNR & Viterbi BER / `vit_avg` (SatDump + SMArTee XTR + SAWbird+ GOES; compare against NOAA 2.4–6.4 dB margin) | Reference baseline | `[TBD — measured]` |
| **M2** | SMArTee XTR frequency offset & thermal drift at 1694.1 MHz | Within AFC pull-in (±25 kHz) | `[TBD — measured]` |
| **M3a** | E4000 PLL lock at **1694.1 MHz** on our `librtlsdr.c` port (`E4K_SYNTH1_PLL_LOCK`) | Verified lock, no PLL error | **PASS (measured, Unit 3):** E4000 (`NESDR SMArTee XTR`) and R820T (`NESDR SMArt v5`) both lock cleanly at 1694.1 MHz via `sdr tune` (PR #36); HackRF One (PR #38) also tunes 1694.1 MHz cleanly. |
| **M3b** | ESP32-P4 USB Host soak at **2.400 MS/s** & **2.048 MS/s** (≥ 2 hr) | `sample_ring.dropped == 0` | **PASS on both rates (measured, Unit 3, `NESDR SMArt v5` via 4-port powered USB 2.0 hub, checked every 10 min):** **2.400 MS/s (2 h):** `17,280,000,000` samples, `0` gaps, `0` dropped transfers, `0` dry endpoints (DC −0.10/−0.10, RMS 0.58); **2.048 MS/s (2 h):** `14,745,600,000` samples, `0` gaps, `0` dropped transfers, `0` dry endpoints (DC −0.13/−0.13, RMS 0.57); clean automatic handback to ADS-B (`sdr adsb`, 99.8% capture). |
| **M4** | ESP32-P4 VBUS 5 V current draw with SMArTee XTR + SAWbird+ GOES (~250–300 mA dongle + up to 180 mA bias-T LNA; USB-C & battery) | No brownout / USB reset; within 250 mA tee limit | `[TBD — measured]` |
| **M5** | ESP32-P4 v1.0 (360 MHz) `viterbi_k7` micro-benchmark (scalar C vs PIE `int16`) at 463.5 kbit/s | Core 1 total < 75%; bit-exact vs scalar | `[TBD — measured]` |
| **M6** | Full `goes_dsp` pipeline Core 1 % on P4 v1.0 replaying real GOES-18 IQ from SD | Zero ring drops, Core 1 < 75% | `[TBD — measured]` *(note: SPI SD runs at ~1.05 MB/s below real-time IQ rate, so M6 measures `decode_busy_ms / signal_ms` + bit-exactness rather than live USB timing)* |

> **Measured SPI SD throughput note (PR #36 `sdr rec` bring-up):** On the T-Display-P4, the microSD card runs on 20 MHz SPI with a sustained write ceiling of **~1.05 MB/s**. Live decoded GOES-HRIT product writes (~50 kB/s sustained) sit comfortably below that ceiling, while full-rate raw IQ captures (`4.8 MB/s` at 2.400 MS/s, `4.096 MB/s` at 2.048 MS/s) are captured lossless as PSRAM bursts (`~2.5 s` at 2.400 MS/s, `~3 s` at 2.048 MS/s) before flushing to SD. Longer Step 0 ground-truth baseband fixtures (`10–30 s`) should be recorded on a host PC / ClockworkPi SatDump rig.

---

## 9. Host-First Verification Plan (`harness/goes/`) and Open Decisions

Following `adsb-scope` engineering discipline (`docs/DECODER.md`, `harness/Makefile`), every layer of the GOES HRIT stack is built and proven bit-exact on Linux/macOS in **`harness/goes/`** before any firmware integration.

### 9.1 Step 0 — Acquire Ground-Truth GOES-West Captures
No GOES HRIT IQ captures exist in the repository today. Step 0 creates a small, reusable reference fixture set from John's live GOES-West dish (using either the ClockworkPi/PC or the P4's planned raw-IQ-to-SD capture tool) and settles every `[verify on Step 0 capture]` item:
1. **Short baseband IQ fixture (`~10–30 s` at 2.400 MS/s — plus a comparison capture with E4000 offset tuning — stored off-repo / local bench):** Run through SatDump to archive ground-truth **CADUs (`.cadu`)** and **decoded `xRIT` / `.lrit` files** (including at least one EMWIN text/graphic product and one Rice-compressed Band 13 segment).
2. **Step 0 protocol settlement checklist:** Confirm on live GOES-18 frames: (a) NRZ-M differential coding on/off, (b) Viterbi $G_2$ inversion off/on, (c) exact CP_PDU CRC-16 byte span, (d) NOAA Header 129 compression enum values, (e) Header 131 Rice flag mapping vs `libaec`, (f) active GOES-18 VCID table & image dimensions.
3. **Tiny CI-committed fixture (`< 1 MB`):** Extract 200–500 verified `.cadu` frames (~200–500 KB) containing a complete EMWIN text file and `xRIT` header sample, plus a synthetic 1-second AWGN BPSK IQ generator so `make check` runs offline in CI.

### 9.2 Layered Host Verification Suite (`harness/goes/`)
| Test Target | Method | Pass Criterion |
| --- | --- | --- |
| `test_rs_ccsds` | Encode random 892 B VCDUs with CCSDS dual-basis `RS(255,223)` $I=4$, inject 0..16 byte errors/codeword + 17-byte burst. | 100% bit-exact recovery ≤ 16 errors/cw; exact `-1` rejection ≥ 17 errors/cw; matches real SatDump `.cadu` frames. |
| `test_cadu_sync` | Feed NRZ-M bitstream with ASM `0x1ACFFC1D` (plus inverted-ASM diagnostic check), bit errors (0..4 bits), slip, and `sample_ring` gap. | Exact lock/unlock transitions; PN derandomizer verified against CCSDS 131.0-B vector (`FF 48 0E C0 9A 0D 70 BC...`). |
| `test_viterbi` | AWGN BPSK soft-symbol sweep ($E_b/N_0 = 0\ldots 6\text{ dB}$) with `invert_g2=false` (default) & `true`, plus NRZ-M differential decode. | BER curve within 0.2 dB of theoretical $K=7$ soft-Viterbi; P4 v1.0 PIE `int16` matches scalar C **bit-for-bit**. |
| `test_demod_bpsk` | Synthetic RRC ($\alpha=0.3$) BPSK at 2.400 & 2.048 MS/s with ±20 kHz offset, ±50 ppm clock drift, DC spike, and AWGN — **head-to-head comparison of Mueller-Müller vs Gardner TED and `RRC→Costas` vs `Costas→RRC`**, plus Step 0 center-tuned vs offset-tuned IQ. | Lock < 0.5 s; implementation loss < 0.5 dB vs ideal matched filter; select winning demod topology on data. |
| `test_xrit_reassembly` | Feed verified `.cadu` stream with multi-VCID packets, simulated VCDU counter drop, and corrupted CP_PDU CRC. | Bit-for-bit match against SatDump `.lrit` outputs; corrupt files cleanly aborted without leaking PSRAM slots. |
| `test_rice_libaec` | Decompress captured GOES-18 Band 13 `.lrit` via `libaec` scanline-by-scanline. | Pixel-exact SHA-256 match against SatDump's decoded Band 13 image. |
| `test_e2e_replay` | Replay recorded GOES-West baseband IQ through the full C pipeline (`iq → demod → viterbi → nrz-m → cadu → rs → xrit → files`). | CADU count & RS error rate within 2% of SatDump; extracted files SHA-256 identical to SatDump. |

### 9.3 Open Decisions for John (`@nobody`)
1. **`goesview` ingestion format:** Should the P4 serve decoded `.png` + JSON metadata over HTTP (`/api/goes/products`), serve raw verified `.lrit` files for `goesview` to decode, or mirror SatDump's exact `IMAGES/` + `product.cbor` / `dataset.json` files?
2. **Default SD retention policy:** Is an **8 GB rolling ring** (keeping roughly 2–3 days of full GOES-18 imagery + EMWIN) with user-selectable VCID filtering the right default for 32–64 GB microSD cards?
3. **Phase order vs `ROADMAP-SDR.md`:** Once current PRs and Nooelec bring-up wrap up, do you want to jump straight into `harness/goes/` + Phase A GOES HRIT (using the XTR + dish), or land the `sdr_profile` switcher + a quick narrowband mode (AIS/ACARS) first?
4. **On-device PNG encoding vs `.lrit`-only in Phase A:** Confirmed that **Phase A** ships lock/aiming UI + EMWIN text/graphics + verified `.lrit` capture first, followed immediately by **Phase B** (`libaec` Band 13 Clean IR decompression + LVGL Full-Disk viewer)?
