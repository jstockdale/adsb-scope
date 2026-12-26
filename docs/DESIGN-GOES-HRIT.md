# DESIGN-GOES-HRIT.md — Standalone GOES-18 / GOES-19 HRIT Receiver on ESP32-P4

Draft 1.0, 2026-12-26. Companion to [`docs/ROADMAP-SDR.md`](ROADMAP-SDR.md) and [`docs/ARCHITECTURE.md`](ARCHITECTURE.md).

This document specifies the complete end-to-end architecture for receiving, demodulating, decoding, storing, and serving **NOAA GOES-R Series HRIT/EMWIN** (GOES-18 West and GOES-19 East) standalone on the **LILYGO T-Display-P4** (ESP32-P4) using an **Elonics E4000 RTL-SDR** (`Nooelec NESDR SMArTee XTR`) + **Nooelec SAWbird+ GOES** LNA/filter + 1.7 GHz linear-polarized grid dish.

> **Status & Discipline:** Design & planning phase — **no GOES firmware code** lands until current PRs and dongle bring-up wrap up. Numbers marked *measured* come from existing builds or hardware tests; hardware readings not yet collected on the GOES-West dish or ESP32-P4 are explicitly marked **`[TBD — measured]`** and indexed in [Section 8.3](#83-hardware-measurement-checklist-tbd--measured) so they can be filled in directly from real measurements.

---

## 0. Scope, Goals, and Primary Specifications

### 0.1 Goals
1. **Standalone field receiver:** Tune 1694.1 MHz, acquire BPSK + Viterbi + CCSDS CADU lock, reassemble verified `xRIT` products (EMWIN warnings/graphics, Admin text, ABI Full Disk / Mesoscale imagery), and store them safely on the FAT32 SD card with zero laptop required.
2. **On-device dish aiming & browsing:** Real-time LVGL lock screen (SNR, carrier offset, Viterbi BER, RS corrected/failed, CADU/s, BPSK constellation plot) for aiming a 1.7 GHz grid dish in the field, plus on-device EMWIN alert ticker and Band 13 IR thumbnail viewer.
3. **`goesview` interoperability:** Expose clean, predictable SD and Wi-Fi HTTP outputs so our existing **`goesview`** viewer (currently paired with SatDump) can support the ESP32-P4 directly without writing `goesview` code inside `adsb-scope`.
4. **Shared, host-verified DSP:** Build the pure-C CCSDS/FEC library (`dsp_ccsds`) host-first in `harness/goes/` against recorded GOES-West IQ + SatDump ground truth before flashing, enabling reuse across Inmarsat STD-C, METEOR-M LRPT, and radiosondes (`ROADMAP-SDR.md` §3).

### 0.2 Non-Goals (for v1)
- Simultaneous 1090 MHz ADS-B + 1694.1 MHz GOES HRIT on a single ESP32-P4 (mutually exclusive receiver profiles via `sdr_profile`).
- Real-time multi-band RGB false-color compositing or map-reprojection on the ESP32-P4 (handled downstream by `goesview` or the companion web app).
- GRB (GOES Rebroadcast, 1686.6 MHz, 31 Mbps 8PSK — far beyond RTL-SDR/ESP32-P4 bandwidth).

### 0.3 Primary Specifications Cited
| Standard / Document | Coverage in this design |
| --- | --- |
| **NOAA GOES-R Series HRIT/EMWIN Broadcast Specification** (NOAA/NESDIS & NWS) | 1694.1 MHz center frequency, linear polarization, 400 kbps net data rate, 927,272 sym/s BPSK, RRC $\alpha = 0.3$, 1.205 MHz occupied BW, VCID allocations, NOAA mission-specific `xRIT` headers `128–132`. |
| **CCSDS 131.0-B** (*TM Synchronization and Channel Coding*) | Inner $K=7, r=1/2$ convolutional code ($G_1 = 171_8, \overline{G_2} = 133_8$), 32-bit ASM `0x1ACFFC1D`, 255-bit PN pseudo-randomizer ($h(x) = x^8 + x^7 + x^5 + x^3 + 1$), interleaved `RS(255,223)` ($I=4$, $E=16$, Berlekamp dual-basis). |
| **CCSDS 732.0-B** (*AOS Space Data Link Protocol*) | 6-byte VCDU primary header (SCID, VCID, 24-bit counter), 886-byte M_PDU (2-byte First Header Pointer + 884-byte packet zone). |
| **CCSDS 133.0-B** (*Space Packet Protocol*) | 6-byte CP_PDU primary header (APID, sequence flags, sequence count, length). |
| **CGMS 03** (*LRIT/HRIT Global Specification*, Issue 2.6) | CP_PDU CRC-16-CCITT, 10-byte `TP_File` transport header, `S_PDU` (`xRIT`) global header types `0–7`. |
| **CCSDS 121.0-B** (*Lossless Data Compression*) | Adaptive entropy (Golomb-Rice / `SZIP`) compression used on ABI imagery; decoded via BSD-2-Clause `libaec`. |

---

## 1. RF Front-End, E4000 Configuration, and USB Sample Capture

### 1.1 Active Constellation & Link Chain
- **Operational satellites:** **GOES-18 (GOES-West, 137.2° W)** — primary target for Oakland/West Coast reception — and **GOES-19 (GOES-East, 75.2° W)**. GOES-16 and GOES-17 are retired/standby.
- **RF parameters (NOAA GOES-R HRIT/EMWIN spec):**
  - Center frequency: **`1694.100 MHz`** (L-band).
  - Polarization: **Linear** (typically vertical on ground dish feeds — *not* RHCP; RHCP applies to GRB/CDA, not HRIT).
  - Modulation: **BPSK** with Root-Raised Cosine (RRC) pulse shaping, roll-off **$\alpha = 0.3$**.
  - Nominal user data rate: **400 kbps**.
  - Channel symbol rate: **$R_s = 927{,}272.\overline{72}\text{ sym/s}$** (nominal `927,272 sym/s`, exact rational `10,200,000 / 11`). After rate-1/2 Viterbi decoding (`463,636.36 bit/s`) and 1024-byte CADU / 884-byte M_PDU framing (`56.596 CADUs/s`), this yields a **`400,249 bit/s` (~400 kbps)** M_PDU packet-zone ceiling.
  - Occupied bandwidth: $B_{\text{occ}} = R_s (1 + \alpha) = 927{,}272.73 \times 1.3 \approx \mathbf{1.205\text{ MHz}}$.
- **Target hardware chain (John's existing GOES-West station):**
  - **60–100 cm 1.7 GHz parabolic grid dish** (linear feed, clear southern sky LOS)
  - **Nooelec SAWbird+ GOES** (filtered L-band LNA, ~30+ dB gain, coax bias-T powered, 1688 MHz SAW passband covering 1694.1 MHz)
  - **Nooelec NESDR SMArTee XTR** (RTL2832U + **Elonics E4000** tuner, 0.5 ppm TCXO, **always-on 4.5 V hardware bias-T** powering the SAWbird+ directly)
  - Connected to the T-Display-P4 USB 2.0 High-Speed Host port.

### 1.2 Measured Dish Baseline (`[TBD — measured]`)
Reference measurements from John's existing ClockworkPi + SatDump GOES-West station using the same dish, SAWbird+ GOES, and SMArTee XTR:

| Parameter | Value | Notes |
| --- | --- | --- |
| Dish SNR ($E_s/N_0$ or SatDump SNR) | `[TBD — measured]` dB | Clear-sky steady-state on GOES-18 |
| SatDump Viterbi BER | `[TBD — measured]` | Expected $< 10^{-3}$ for zero-RS-failure lock |
| Measured XTR carrier offset at 1694.1 MHz | `[TBD — measured]` Hz | Expected within ±850 Hz (0.5 ppm TCXO) |
| Thermal / diurnal carrier drift | `[TBD — measured]` Hz / hr | Drives Costas tracking loop bandwidth |
| SatDump sample rate & E4000 gain setting | `[TBD — measured]` MS/s / dB | Starting point for P4 profile defaults |

### 1.3 E4000 Tuner Configuration & Zero-IF DC Handling
Unlike the low-IF R820T2/R828D, the **Elonics E4000** (`tuner_e4k.c` / `tuner_e4k.h`) is a **Zero-IF (direct-conversion)** tuner:
- **L-band PLL:** 1694.1 MHz sits squarely inside `E4K_BAND_L` (`~1250–2300 MHz`), well clear of the ~1100–1250 MHz PLL gap. Verify `E4K_SYNTH1_PLL_LOCK` after tuning.
- **Gain table:** Dynamic `rtlsdr_get_tuner_gains()` (PR #15) exposes E4000's 13 non-negative steps (`1.5–42.0 dB`). With the SAWbird+ GOES ahead of the XTR, optimal E4000 gain is typically mid-range (avoiding ADC saturation from strong out-of-band / LNA output); manual gain override + simple RMS-headroom auto-gain (targeting ~25–35% ADC full-scale RMS, distinct from Mode-S pulse-based `gain_ctl.c`) should be supported.
- **Always-on bias-T:** UI and serial console must report `bias-t: hardware always-on (4.5 V)` and disable the software toggle to avoid user confusion with DC-shorted antennas.
- **IF channel filter:** Set `e4k_if_filter_bw_set(E4K_IF_FILTER_MIX, ...)` to `E4K_F_MIX_BW_1M9` (1.9 MHz) or `E4K_F_MIX_BW_2M3` (2.3 MHz) to reject adjacent L-band interference while passing the 1.205 MHz signal flatly.
- **Zero-IF DC spike strategy (two options):**
  1. **Recommended default — Center-tuned with digital DC blocker:** Run `e4k_dc_offset_calibrate()` at tune time, followed by a 1-pole digital IIR DC blocker in the demodulator ($y[n] = x[n] - x[n-1] + (1 - 2^{-10}) y[n-1]$, corner ~320 Hz at 2.048 MS/s). A ~1 kHz notch removes $< 0.1\%$ of a 1.205 MHz wideband BPSK signal (negligible SNR loss < 0.01 dB) and avoids requiring > 2.5 MS/s USB bandwidth.
  2. **Fallback — Offset tuning:** If a specific dongle exhibits severe 1/f LO noise around DC, offset-tune by +200..+300 kHz and mix digitally in the NCO. Note that moving DC *completely* outside the ±603 kHz passband (+650 kHz offset) would push the upper band edge to 1.253 MHz, requiring ≥ 2.56 MS/s — only worth considering if in-band DC blocking proves inadequate on measured captures.

### 1.4 Sample Rate Selection & USB Host Path
The existing `sample_ring.h` 3-task USB Host pipeline (USB Host lib prio 12 → reader task prio 11 → decoder task prio 3, lock-free PSRAM ring) already streams **2.400 MS/s (4.80 MB/s)** for ADS-B. Candidate sample rates for GOES HRIT ($R_s = 927.27\text{ ksym/s}$, $B_{\text{occ}} = 1.205\text{ MHz}$):

| Candidate $f_s$ | Samples/sym (sps) | USB rate | Pros | Cons |
| --- | --- | --- | --- | --- |
| **2.048 MS/s (Recommended)** | **2.2086** | **4.096 MB/s** | 15% lower USB & demod load than ADS-B; standard RTL2832U rate; clean 843 kHz transition margin for E4000 IF filter; ≥ 2 sps keeps Gardner TED well-conditioned. | Non-integer sps (handled naturally by Gardner TED + interpolating RRC). |
| 1.854545 MS/s | 2.0000 | 3.709 MB/s | Nominal $2\times R_s$; lowest CPU if RTL clock is clean. | Non-standard fractional RTL2832U rate (verify spur/stability); still needs fractional TED for satellite/dongle ppm drift; tight anti-alias margin. |
| 2.400 MS/s | 2.5882 | 4.800 MB/s | Already proven on ADS-B; widest filter margin (supports small offset tuning). | +17% higher demodulator CPU than 2.048 MS/s. |

**USB soak verification gate:** Before writing demodulator firmware, validate **zero dropped transfers (`sample_ring.dropped == 0`)** over a multi-hour soak at 2.048 MS/s and 2.400 MS/s on ESP32-P4 (`[TBD — measured]`). On any ring gap (`gap == true` from `sample_ring_peek()`), the demodulator must flag a discontinuity to the CADU sync state machine so a mid-frame USB hiccup never corrupts two adjacent frames silently.

---

## 2. Physical-Layer Pipeline: BPSK Demodulator & Soft-Decision Viterbi

```
uint8 IQ (2.048 MS/s, 4.1 MB/s)
  │
  ▼  [1] DC Blocker + AGC (Q15 fixed-point)
  │
  ▼  [2] RRC Matched Filter (α = 0.3, ~25–31 taps Q15)
  │      + Interpolating Gardner TED (2.21 sps → 1.0 sym/s = 927.27 ksym/s)
  │
  ▼  [3] 2nd-Order BPSK Costas Loop (carrier + phase tracking, AFC pull-in ±25 kHz)
  │      → Soft symbols s[k] ∈ [-127, +127] (int8_t, 927.27 ksym/s)
  │
  ▼  [4] Soft-Decision Viterbi Decoder (K=7, r=1/2, G1=171₈, G2̄=133₈)
  │      (Scalar C reference + ESP32-P4 PIE 128-bit SIMD fast path)
  │      → Decoded bitstream (463,636.36 bit/s = 57,954.5 B/s)
  ▼
[To §3: CCSDS CADU Sync, Derandomizer & RS(255,223)]
```

### 2.1 Fixed-Point BPSK Demodulator (`Q15`)
All demodulator stages run in **16-bit signed fixed-point (`int16_t` / Q15)** with zero floating-point operations in the per-sample hot loop:

1. **IQ unpack + DC removal + fast AGC:**
   - Map unsigned RTL-SDR bytes `[0..255]` via a tiny 256-entry `int16_t` LUT (`(x - 127.5) << 7`), apply single-pole IIR DC subtraction on `I` and `Q`, and scale by a slow power-tracking AGC multiplier so RMS amplitude sits near Q15 `0x2000` (leaving 12 dB headroom against clipping).
2. **Polyphase RRC matched filter + Gardner Timing Error Detector (TED):**
   - Design an RRC prototype filter with $\alpha = 0.3$, spanning ~10–12 symbols (~25–31 taps at 2.21 sps) quantized into an $M = 32$ or $M = 64$ polyphase filterbank (`32 × 13 × 2 B ≈ 832 B` — fits in L1 cache!).
   - At each symbol strobe, pick the polyphase bank indexed by fractional phase $\mu \in [0, 1)$, evaluate `I` and `Q` dot products (13 MACs each — also trivial to vectorize with PIE), and update $\mu$ via a 2nd-order PI timing loop driven by the non-data-aided **Gardner TED**:
     $$e_{\text{TED}}[k] = I[k - \tfrac{1}{2}] \cdot (I[k] - I[k-1]) + Q[k - \tfrac{1}{2}] \cdot (Q[k] - Q[k-1])$$
   - Because Gardner TED is carrier-phase invariant, timing recovery locks *before* carrier recovery finishes, speeding up cold acquisition.
3. **BPSK Costas loop & AFC pull-in:**
   - Operate the Costas loop **at symbol rate** (`927.27 ksym/s`) or via a pre-filter NCO if the initial frequency offset exceeds ~5% of symbol rate (~45 kHz). With a 0.5 ppm TCXO (±850 Hz offset at 1694.1 MHz), symbol-rate Costas handles initial pull-in easily, and adding a coarse frequency-locked loop (FLL) band-edge discriminator or stepped ±25 kHz sweep during UNLOCKED state covers uncalibrated dongles.
   - BPSK phase error detector: $e_\phi[k] = \text{sign}(I[k]) \cdot Q[k]$ (linear in $Q$, robust at low SNR, zero multiplies).
   - Loop bandwidth: wider during acquisition (e.g., $B_n T_s \approx 0.01$) narrowing once CADU lock is achieved (e.g., $B_n T_s \approx 0.002$) for minimal phase jitter.
   - Output: `I[k]` quantized/clamped to signed 8-bit soft symbols `int8_t` in `[-127, +127]`. Also maintain running $\hat{\mu}_I = \mathbb{E}[|I|]$ and $\hat{\sigma}_Q^2 = \mathbb{E}[Q^2]$ to report live **estimated $E_s/N_0$ (SNR in dB)** and downsample 64–128 `(I, Q)` pairs/sec for the LVGL dish-aiming constellation plot.

### 2.2 Soft-Decision Viterbi Decoder (`K=7, r=1/2`)
- **Code definition (CCSDS 131.0-B §3):**
  - Constraint length $K = 7$ (64 states, $0\ldots 63$), rate $r = 1/2$.
  - Generator polynomials: **$G_1 = 171_8$** (`1111001₂`) and **$G_2 = 133_8$** (`1011011₂`), with **$G_2$ inverted** ($\overline{G_2}$) per CCSDS 131.0-B.
  - Symbol-pair ordering: $(C_1, \overline{C_2})$ transmitted sequentially for each input bit.
  - **Double ambiguity handling:** Because BPSK Costas locks with a **180° phase ambiguity** (`±1`) *and* the symbol stream has a **2-phase pair alignment** (`(s[2k], s[2k+1])` vs `(s[2k+1], s[2k+2])`), there are 2 pair phases × 2 polarities = 4 hypotheses. Because both `171₈` (`1111001₂`) and `133₈` (`1011011₂`) have odd Hamming weight (5), inverting every channel symbol (a 180° BPSK phase flip) maps directly to inverting every decoded input bit—so polarity ambiguity is resolved *for free* after Viterbi by matching both normal (`0x1ACFFC1D`) and inverted (`0xE53003E2`) ASM. Pair-alignment slip is resolved in `SEARCH` state by stepping 1 symbol when ASM fails to lock within 3 CADU periods (~55 ms) or when Viterbi path-metric growth indicates high BER.
- **Viterbi BER telemetry:** Re-encode the decoded bits through the $G_1/\overline{G_2}$ shift register (a single table lookup per byte) and count sign disagreements against the input soft symbols over a 1-second window. This gives exact **Viterbi BER** — the single most responsive metric for aiming a 1.7 GHz dish!
- **Traceback depth:** $L = 64$ bits ($> 5K = 35$, well past the $7K$ asymptotic optimality knee; 64 bits × 64 states = 512 bytes of decision history — fits in L1 cache).

### 2.3 ESP32-P4 PIE 128-Bit SIMD Acceleration (`Xespv2p2`)
At `463,636.36 decoded bits/s`, plain scalar C Viterbi (~350–450 cycles/bit across 64 states) costs **~162–209 MHz (45–58% of one 360 MHz core)**, leaving tight headroom once the demodulator (~15–22%) is added on Core 1.

The ESP32-P4 RISC-V core includes Espressif's **PIE (`Xespv2p2`) 128-bit SIMD extension** (`-march=...xesppie`), providing 128-bit vector registers (`q0–q7`) and packed 8-bit/16-bit saturating vector arithmetic (`esp.vadd.u8` / `esp.vadd.s8`, `esp.vsub.*`, `esp.vmax.*`, `esp.vcmp.*`, `esp.vld.128.ip`, `esp.vst.128.ip`):
- **Vectorized 64-state butterfly layout (Phil Karn / spiral-style):**
  - Store the 64 path metrics as **four 128-bit vectors** of `uint8_t` (or eight vectors of `int16_t`), ordered in standard butterfly pairs so states `0..31` and `32..63` map cleanly to `2i` and `2i+1` via vector interleave/zip (`esp.vzip.8` / byte shuffle).
  - Precompute the 4 possible 2-symbol branch metrics for each symbol pair `(s0, s1)` scaled to 5 bits `[0..31]` so 8-bit unsigned metrics require renormalization only every ~4–8 bits (by subtracting the minimum lane via vector min-reduce).
  - Each decoded bit executes 4 vector butterfly groups × ~12–18 PIE instructions ≈ **~50–80 cycles/bit** → **~23–37 MHz (~6–10% of Core 1)** — an estimated **5–6× speedup** over scalar C!
- **Portability & gating:**
  - Implement a bit-exact scalar C reference (`viterbi_k7_scalar.c`) first and prove it in `harness/goes/`.
  - Add `viterbi_k7_pie.S` / intrinsics gated at compile time (`#if CONFIG_IDF_TARGET_ESP32P4`) and runtime (`esp_chip_info()` silicon revision check if required by toolchain/PIE errata), verified bit-for-bit against the scalar reference on the P4 via a unit self-test.
  - **Measured benchmark slot:** Replace the estimate above with actual cycle counts from an on-device P4 micro-benchmark (`[TBD — measured]`, [§8.3](#83-hardware-measurement-checklist-tbd--measured)).

---

## 3. CCSDS Channel Framing & Outer FEC (`CADU → VCDU`)

Per **CCSDS 131.0-B**, the `463,636.36 bit/s` post-Viterbi bitstream consists of continuous 1024-byte **Channel Access Data Units (CADUs)** at **$463{,}636.36 \div 8{,}192 = \mathbf{56.596\text{ CADUs/s}}$** (~56.6 frames/s):

```
┌──────────────────┬─────────────────────────────────────────────────────────┐
│  ASM (4 bytes)   │   Randomized RS(255,223) I=4 Codeblock (1020 bytes)     │
│  0x1A CF FC 1D   │   (Derandomized → 892 B VCDU + 128 B RS parity)         │
└──────────────────┴─────────────────────────────────────────────────────────┘
  Total CADU = 1024 bytes (8192 bits) @ 56.60 CADUs/s
```

### 3.1 Frame Synchronizer (ASM Detection & Flywheeling)
- **Attached Sync Marker (ASM):** 32-bit `0x1ACFFC1D` (normal polarity) or `0xE53003E2` (180° inverted BPSK polarity).
- **State machine:**
  - `SEARCH`: Slide a 32-bit shift register bit-by-bit; compute Hamming distance against `0x1ACFFC1D` and `0xE53003E2`. Trigger on `dist ≤ 1` (tight threshold avoids false triggers on noise); record polarity flag `inv`.
  - `VERIFY`: Jump exactly 8192 bits forward; require `dist ≤ 2` with matching polarity for **2 consecutive frames** before declaring `LOCKED`.
  - `LOCKED`: Flywheel at exact 8192-bit cadence, accepting `dist ≤ 4` while locked. Drop back to `SEARCH` only after **4 consecutive missed ASMs** (prevents brief deep fades from losing sync) or immediately on an upstream `sample_ring` gap.
- If `inv == true`, XOR every byte of the 1020-byte payload with `0xFF`.

### 3.2 CCSDS Pseudo-Derandomizer (CCSDS 131.0-B §10)
- **Polynomial:** $h(x) = x^8 + x^7 + x^5 + x^3 + 1$, LFSR initialized to all-ones (`0xFF`) at the **first bit immediately following the 4-byte ASM** (the ASM itself is *never* randomized). Period = 255 bits.
- **Implementation:** Precompute the exact 1020-byte PN mask (`const uint8_t ccsds_pn_lut[1020]` in flash/rodata; first bytes: `0xFF, 0x48, 0x0E, 0xC0, 0x9A, 0x0D, 0x70, 0xBC, ...`). Derandomization is a single 1020-byte XOR loop (~0.01% CPU).

### 3.3 Interleaved Reed-Solomon `RS(255,223)` ($I = 4$, CCSDS 131.0-B §4)
- **Parameters:**
  - Block length $n = 255$, message length $k = 223$, parity $2E = 32$ bytes → corrects up to **$E = 16$ byte errors per codeword** (up to **64 consecutive corrupted bytes** across the 4-way interleave!).
  - Field generator polynomial: $F(x) = x^8 + x^7 + x^2 + x + 1$ (`0x187`).
  - Code generator polynomial: $g(x) = \prod_{j=112}^{143} (x - \alpha^{11 j})$ (first consecutive root `FCR = 112`, primitive element step `PRIM = 11`).
  - **Berlekamp dual-basis representation:** CCSDS 131.0-B §4.3.5 transmits symbols in **dual basis**, *not* conventional polynomial basis. If the RS decoder operates in conventional basis, convert each input byte through the 256-byte `Tal1tab` LUT before decoding and convert corrected bytes back through `Taltab` (CCSDS 131.0-B Annex F). Failing to apply the dual-basis transform causes 100% RS failure on real satellite frames!
- **Deinterleaving:** For input CADU payload byte $m \in [0, 1019]$:
  - Codeword index $i = m \bmod 4 \in \{0, 1, 2, 3\}$
  - Symbol position $p = \lfloor m / 4 \rfloor \in [0, 254]$
  - After correcting all 4 codewords, re-interleave bytes $p \in [0, 222]$ to yield the **892-byte VCDU** ($4 \times 223 = 892\text{ B}$).
- **Workload & metrics:** $56.6 \times 4 = \mathbf{226.4\text{ RS codewords/s}}$. When a frame is clean (all 32 syndromes zero — the common case under good dish lock), syndrome evaluation alone takes ~20 µs/codeword (< 0.5% of Core 1). Even under heavy error correction (Berlekamp-Massey + Chien search + Forney), worst-case load stays **< 2–3% of one core**.
- **Discard policy:** If *any* of the 4 codewords returns uncorrectable (`-1`), increment `rs_failed_frames`, drop the VCDU (do not feed corrupt bytes into the packet reassembler), and let the VCDU counter gap detector cleanly abort any affected in-flight file.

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
| `0[5:0], 1[7:6]` | Spacecraft ID (SCID, 8 bits) | Identifies GOES-18 vs GOES-19 (log dynamically; do not hardcode a single SCID so both East and West work out-of-the-box). |
| `1[5:0]` | **Virtual Channel ID (VCID, 6 bits)** | `0..62` = data channels ([§5.2](#52-goes-18-goes-west-vcid-catalog)); **`63` (`0x3F`) = Fill VCDU** (count for stats, discard immediately). |
| `2..4` | **VCDU Counter (24 bits, big-endian)** | Increments by 1 per VCDU *per VCID*. Any jump `Δ != 1` flags lost frames on that VCID and aborts incomplete packets on that VCID. |
| `5` | Signaling Field (8 bits) | Replay flag (1 b) + VCDU Counter Cycle Use (1 b) + spare (2 b) + VCDU Counter Cycle (4 b). |

### 4.2 M_PDU (886 bytes, CCSDS 732.0-B §4.1.4)
- **Header (2 bytes):** Top 5 bits spare (`00000`), bottom 11 bits = **First Header Pointer (FHP)** (`0..883` = byte offset in the 884-byte packet zone where the first CP_PDU starts).
  - **`FHP == 0x7FF` (2047):** No packet header starts in this M_PDU; all 884 bytes continue the in-progress CP_PDU on this VCID.
  - **`FHP == 0x7FE` (2046):** Idle/fill M_PDU; discard packet zone.
- **Packet zone (884 bytes):** Byte-stream parser handles CP_PDUs spanning multiple M_PDUs as well as multiple small CP_PDUs packed inside a single M_PDU. Note `6 + 2 + 884 = 892 bytes` exact.

### 4.3 CP_PDU / Space Packet (CCSDS 133.0-B & CGMS 03 §3.2)
| Offset | Bits | Field | Notes |
| --- | --- | --- | --- |
| `0..1` | `15:13` | Version (`000`), Type (`0`), SecHdrFlag | Fixed for HRIT. |
| `0..1` | `10:0` | **APID (11 bits)** | `2047` (`0x7FF`) = Fill packet (discard). Otherwise identifies a logical product stream within the VCID. |
| `2..3` | `15:14` | **Sequence Flags (2 bits)** | `01` = First packet of `TP_File`, `00` = Continuation, `10` = Last packet, `11` = Standalone (entire `TP_File` in one packet). |
| `2..3` | `13:0` | **Packet Sequence Count (14 bits)** | Modulo-16384 counter per `(VCID, APID)`; gap aborts current `TP_File`. |
| `4..5` | `15:0` | **Packet Data Length (16 bits)** | Exact byte count of the Packet Data Field minus 1 (`data_len = pkt_len_field + 1`, up to 8192 B including the 2-byte CRC). |
| `6..` | — | **Application Data + 2-byte CRC-16** | Trailing 2 bytes are big-endian **CRC-16-CCITT** ($g(x) = x^{16} + x^{12} + x^5 + 1$, `0x1021`, init `0xFFFF`, no final XOR) computed over the CP_PDU application data field (verify exact CRC span against real GOES-18 capture in `harness/goes/` Step 0). Drop packet and abort in-flight `TP_File` on CRC mismatch. |

### 4.4 `TP_File` Reassembly in PSRAM (CGMS 03 §4.1)
- Active reassembly sessions are keyed by `(VCID, APID)` (typically ≤ 12–16 concurrent streams across all active VCIDs).
- **10-byte `TP_File` Transport Header** at the start of the `First` (or `Standalone`) packet's payload:
  - Bytes `0..1`: `uint16_t` big-endian **File Counter**
  - Bytes `2..9`: `uint64_t` big-endian **`TP_SDU` Length in bits** → exact `S_PDU` byte length is `ceil(bit_len / 8)` (0–7 trailing filler bits ignored).
- **Memory management:** Allocate a fixed pool of reassembly buffers in **32 MB PSRAM** (e.g., up to 16 slots, capped at 4 MB per single `xRIT` file; largest compressed ABI HRIT full-disk segment is typically ~0.5–3 MB). Enforce an idle timeout (e.g., 120 s) so an abandoned/corrupted transfer never leaks a slot.

---

## 5. `xRIT` Headers and GOES-18 (GOES-West) Product Catalog

Every completed `S_PDU` is an **`xRIT` file** consisting of a chain of self-describing headers (`Header Type` 1 B + `Header Record Length` 2 B big-endian + payload) immediately followed by the data field (`Total_Header_Length` bytes into the file).

### 5.1 Standard (CGMS 03) & NOAA Mission-Specific `xRIT` Headers
| Type | Name | Standard | Key Fields Used by Firmware |
| --- | --- | --- | --- |
| **`0`** | Primary Header (16 B) | CGMS 03 §4.2.1 | `file_type_code` (`0`=Image, `1`=GTS, `2`=Alphanumeric text, `3`=Encryption key, `128..255`=Mission-specific), `total_header_len` (`uint32_t`), `data_field_len_bits` (`uint64_t`). |
| **`1`** | Image Structure (9 B) | CGMS 03 §4.2.2 | `NB` (bits/pixel, typically `8`), `NC` (columns), `NL` (lines), `CFLG` (`0`=uncompressed, `1`=lossless Rice, `2`=lossy). |
| **`2`** | Image Navigation (51 B) | CGMS 03 §4.2.3 | Projection name (`GEOS(-137.0)` etc.), `CFAC`, `LFAC`, `COFF`, `LOFF` (passed to `goesview` metadata!). |
| **`3`** | Image Data Function | CGMS 03 §4.2.4 | Radiance/temperature LUT definition string (for IR calibration / color curves). |
| **`4`** | Annotation Record | CGMS 03 §4.2.5 | Canonical ASCII product filename (e.g., `OR_ABI-L2-CMIPF-M6C13_G18_...lrit` or EMWIN filename). |
| **`5`** | Time Stamp Record (10 B) | CGMS 03 §4.2.6 | CCSDS Day Segmented Time Code (`CUC`/`CDS`: days since 1958-01-01 + ms of day) — exact UTC observation timestamp. |
| **`6`** | Ancillary Text | CGMS 03 §4.2.7 | Key=value metadata (satellite name, channel, sector, scan time). |
| **`7`** | Key Header | CGMS 03 §4.2.8 | Unused on unencrypted NOAA HRIT. |
| **`128`** | Image Segment Identification | NOAA GOES-R | `image_id`, `sequence_number`, `start_column`, `start_line`, `max_segment`, `max_column`, `max_line` (for multi-segment imagery if segmented). |
| **`129`** | NOAA-Specific Header | NOAA GOES-R | `agency`, `product_id`, `product_sub_id`, `parameter`, **`noaa_compression`** (`0`=none, `1`=Rice/SZIP, `2`=LRIT-ZIP, `5`=GIF, `10`=JPEG). |
| **`130`** | Header Structured Record | NOAA GOES-R | Freeform key=value metadata pairs. |
| **`131`** | **Rice Compression Record** | NOAA GOES-R | `flags` (`uint16_t`: MSB/preprocess/NN flags), `pixels_per_block` (`uint8_t`, `J`, default `16`), `scanlines_per_packet` (`uint8_t`, `RSI`, default `1`). |
| **`132`** | DCS Filename Header | NOAA GOES-R | ASCII filename for DCS platform telemetry files. |

### 5.2 GOES-18 (GOES-West) VCID Catalog
*(Cross-checked against NOAA/OSPO HRIT/EMWIN operational product tables; exact product mix can evolve slightly per NOAA schedule, so the decoder routes dynamically by `xRIT` Header Type 4/129 rather than hardcoding static filenames.)*

| VCID | Product Group | Typical Products (GOES-18 West) | Cadence | Typical Format / Compression | MVP Phase |
| --- | --- | --- | --- | --- | --- |
| **`0`** | Admin Text | Operational notices, broadcast schedules | Periodic | Plain ASCII text (uncompressed) | **Phase A** |
| **`1`** | ABI Mesoscale | Mesoscale sectors (Bands 2, 7, 13) | ~15–30 min | 8-bit grayscale, **Rice (CCSDS 121.0)** | Phase B |
| **`2`** | ABI Band 2 (Red Vis) | Full Disk 0.64 µm visible (2 km) | Every 30 min (day) | 8-bit grayscale, **Rice** | Phase B |
| **`7`** | ABI Band 7 (SWIR) | Full Disk 3.9 µm shortwave IR (fog/fire) | Every 30 min | 8-bit grayscale, **Rice** | Phase B |
| **`8` / `9`** | ABI Water Vapor | Full Disk 6.2 µm / 6.9 µm water vapor | Every 30 min | 8-bit grayscale, **Rice** | Phase B |
| **`13`** | **ABI Band 13 (Clean IR)** | **Full Disk 10.3 µm Clean LWIR (works 24/7!)** | **Every 30 min** | **8-bit grayscale, Rice** | **Phase B (1st image target)** |
| **`14` / `15`** | ABI LWIR | Full Disk 11.2 µm / 12.3 µm LWIR | Every 30 min | 8-bit grayscale, **Rice** | Phase B |
| **`20`** | **EMWIN Priority 1–2** | Urgent NWS warnings, watches, severe bulletins | Continuous | Plain ASCII text or `.zip` (**DEFLATE**) | **Phase A** |
| **`21`** | **EMWIN Graphics** | NWS radar/weather charts & maps | Continuous | **GIF / JPEG** (pass-through) | **Phase A** |
| **`22`** | **EMWIN Priority 3–4** | General NWS forecasts, advisories, text | Continuous | Plain ASCII text or `.zip` (**DEFLATE**) | **Phase A** |
| **`24`** | NHC Maritime Graphics | Tropical forecast tracks / marine charts | Periodic | **GIF / JPEG** (pass-through) | Phase A/B |
| **`25`** | GOES-R Level II | Derived products (cloud-top height, rainfall, etc.) | Periodic | Rice / GIF / JPEG | Phase B |
| **`30` / `31`** | DCS Admin & Data | Environmental buoy / river-gauge telemetry | Continuous | Uncompressed binary/ASCII | Optional (SD only) |
| **`60`** | Himawari-9 Relay | Reduced-res Western Pacific imagery (on GOES-West) | Periodic | 8-bit grayscale, **Rice** | Phase B |
| **`63`** | Fill | Idle fill frames | Continuous | Discard | Always ignored |

---

## 6. Compression & Decompression Strategy

GOES-R HRIT uses four payload encodings. All four can be handled cleanly on ESP32-P4 with **zero GPL licensing issues** and tiny RAM footprint:

1. **Uncompressed (`noaa_compression == 0`):**
   - Admin text (VCID 0), plain EMWIN bulletins (VCID 20/22), DCS (VCID 30/31). Zero CPU; write straight from PSRAM reassembly buffer to SD.
2. **GIF / JPEG pass-through (`noaa_compression == 5` or `10`):**
   - EMWIN graphics (VCID 21) and NHC maritime charts (VCID 24). Strip `xRIT` headers and write the native `.gif` / `.jpg` payload straight to SD (viewable directly by `goesview`, browsers, and LVGL's built-in image decoders).
3. **ZIP / DEFLATE (`noaa_compression == 2`, EMWIN `.zip` bundles):**
   - Use **`miniz` (`tinfl_decompress_mem_to_mem`)**, which is already compiled into ESP-IDF ROM / components (zero extra flash or dependency). Inflate text bulletins in PSRAM for the on-device EMWIN ticker while keeping the original file on SD.
4. **CCSDS 121.0-B Adaptive Entropy / Rice (`CFLG == 1` / Header 131, ABI imagery):**
   - Integrate **`libaec`** (Adaptive Entropy Coding library, **BSD-2-Clause license**, ~30 KB compiled code, pure C, zero external dependencies).
   - **Mapping Header 131 → `aec_stream`:**
     - `bits_per_sample = NB` (from Header 1, typically `8`)
     - `block_size = pixels_per_block` (from Header 131, `J`, typically `16`)
     - `rsi = ceil((NC * scanlines_per_packet) / block_size)` (Reference Sample Interval in blocks, clamped to `libaec` limits)
     - `flags`: map Header 131 bitmask to `AEC_DATA_MSB | AEC_DATA_PREPROCESS` (plus `AEC_DATA_SIGNED` / `AEC_NOT_ENFORCE` per NOAA Header 131 spec — verify exact flag mapping bit-for-bit against real GOES-18 Band 13 `.lrit` frames in `harness/goes/` Step 0!).
   - **Streaming low-RAM decode:** ABI Full Disk HRIT images are `~1808×1808` (4 km IR, ~3.27 MB raw 8-bit) up to `~2712×2712` or `~5424×5424` (Vis). Because `libaec` decodes **one scanline (or packet) at a time** using `< 32 KB` scratch RAM:
     - **Thumbnail for LVGL** (e.g., `540×540` RGB565 ≈ 583 KB in PSRAM): decimate on-the-fly during streaming decode — **never needs the full uncompressed 29 MB Vis frame in RAM!**
     - **Full-resolution output for `goesview` / SD:** stream decoded scanlines through a tiny streaming PNG encoder (using `miniz` deflate in PSRAM, 16–32 KB row buffers) or save the verified `.lrit` directly (10× smaller on SD, ~0.8–2.5 MB) depending on `goesview` preference ([§7.3](#73-goesview-compatibility--output-interface)).

---

## 7. SD Storage, MVP Scope, UI, and `goesview` Compatibility

### 7.1 FAT32 SD Card Layout & Ring Retention
- **Sustained write rate:** Maximum non-fill stream rate is `50.03 kB/s` (**~4.32 GB/day** ceiling; typical useful non-fill volume is ~2.5–3.8 GB/day). This is tiny compared to SPI SD write bandwidth, **provided** writes are batched per completed product from PSRAM under `sd_io_take()` / `sd_io_give()` (never per-CADU or per-packet writes, preventing FAT churn and Wi-Fi/SPI bus contention).
- **Atomic file commits:** Write to `<name>.tmp`, `fclose()`, then `rename()` to final filename so neither `sd_http_server.c` nor `goesview` ever reads a half-written product.
- **Bounded ring eviction:** Configure an SD storage cap (default `8 GB` or `50%` of free space at start, configurable in `adsb_scope.cfg` / console). Whenever usage exceeds the high-water mark, evict the oldest `YYYYMMDD/` day folder (or oldest non-pinned product) in a low-priority background pass on the SD writer task.
- **VCID filter:** Users can toggle which VCIDs are persisted to SD (e.g., `all`, `imagery+emwin`, or `emwin-only` for small cards).

### 7.2 Phased Delivery Scope
| Milestone | Deliverable | Value Unlocked |
| --- | --- | --- |
| **Phase A — Lock, Aiming & MVP Capture** | Full RF → BPSK → Viterbi (scalar + PIE) → CADU/RS → VCDU/CP_PDU/`TP_File` pipeline; **LVGL dish-aiming screen** (SNR, freq offset, Viterbi BER, RS stats, CADU/s, constellation); save all verified `.lrit` files + decoded **EMWIN text/graphics (VCID 20/21/22/24)** & **Admin text (VCID 0)** to SD; basic `goesview` HTTP index + download. | Proves full end-to-end RF/FEC/transport on hardware; lets you aim the dish standalone and pull real GOES-18 products immediately. |
| **Phase B — On-Device Imagery (`libaec`)** | Integrate BSD-2-Clause `libaec` Rice decompression; start with **Band 13 Clean IR (VCID 13, 10.3 µm, 24/7)** then Bands 2/7/8/9/14/15 + Mesoscale (VCID 1) + Himawari (VCID 60); streaming on-the-fly **LVGL Full-Disk viewer** (touch pan/zoom + IR enhancement palette) + optional SD PNG export. | Standalone full-disk weather satellite viewer right on the T-Display-P4 touchscreen. |
| **Phase C — Polish & `goesview` Live Sync** | Finalize SatDump-compatible metadata/HTTP contract with `goesview`, add WebSerial/web-app GOES panel in `adsb_scope.htm`, optional MQTT lock/telemetry status. | Seamless drop-in P4 source for `goesview`. |

### 7.3 `goesview` Compatibility & Output Interface
After the P4 GOES HRIT receiver is built, **`goesview`** (our separate viewer project that currently works with SatDump) will add support for reading from the ESP32-P4. We will **not** write `goesview` code inside `adsb-scope`; instead, `adsb-scope` will expose a clean, documented, stable output contract over **both SD card (offline / USB-MSC)** and **Wi-Fi HTTP (live network polling)** so `goesview` can integrate cleanly.

#### Surface 1 — Canonical SD Card Directory Layout
To stay friendly to both FAT32 limits (avoiding 10,000+ files in a single flat directory) and SatDump-style consumers:
```text
/sdcard/goes/
├── status.json                          # Snapshot of latest lock/satellite state (optional)
├── 20261226/                            # UTC date directory (fast ring eviction!)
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
| `/api/goes/status` | `GET` | Live JSON telemetry (no SD access — served from RAM!): `{ "mode": "goes-hrit", "satellite": "GOES-18", "scid": 18, "freq_hz": 1694100000, "locked": true, "snr_db": 7.4, "viterbi_ber": 0.00042, "rs_ok": 12450, "rs_fail": 0, "cadu_per_sec": 56.6, "freq_offset_hz": -310, "uptime_s": 3600 }`. |
| `/api/goes/products?since=<unix_ts>&vcid=<n>&limit=<k>` | `GET` | Paginated JSON list of completed products from `manifest.jsonl` (filename, relative URL, `vcid`, `apid`, `satellite`, `band`, `sector`, `obs_utc`, `rx_utc`, `size_bytes`, `format`, `nav` header summary). Supports incremental polling so `goesview` only fetches new arrivals. |
| `/goes/<relpath>` | `GET` | Streams any file under `/sdcard/goes/` with accurate `Content-Type` (`image/png`, `image/jpeg`, `image/gif`, `text/plain`, `application/octet-stream`), `ETag`, and `Access-Control-Allow-Origin: *` (chunked under `sd_io_take()`). |

> **`[TBD — confirm with @nobody]` (`goesview` contract details):**
> 1. Does `goesview` expect decoded `.png` + SatDump-style `product.cbor` / `dataset.json`, or would it prefer our lightweight JSON index (`/api/goes/products`) + `.png` / raw `.lrit`?
> 2. Does `goesview` need full-resolution ABI PNGs generated on the P4, or can `goesview` decode `.lrit` directly (keeping P4 SD I/O & CPU much lighter)?
> 3. Is HTTP polling (`/api/goes/products?since=...`) over Wi-Fi sufficient, or does `goesview` also want an mDNS service advertisement (e.g., `_goes-p4._tcp`)?

### 7.4 On-Device LVGL & Web App UX
- **LVGL Dish-Aiming Screen (Phase A):**
  - Big high-contrast **LOCKED / SEARCHING** badge + **SNR (dB)** bar + **Viterbi BER** numeric readout (updates at 4 Hz for instant physical dish feedback).
  - Live **BPSK constellation mini-plot** (`128×128` canvas showing the two clusters along the `I` axis collapsing into tight dots as dish azimuth/elevation peaks).
  - Counters: `CADU/s` (target `56.6`), `RS fixed / fail`, carrier offset (Hz), gain (dB), active satellite (`GOES-18` / `GOES-19`), and last received product name.
- **LVGL Product Browser (Phase A/B):**
  - Scrollable **EMWIN Alert Ticker** (highlighting Priority 1–2 warnings from VCID 20).
  - **Full-Disk Viewer** (Phase B): renders latest Band 13 IR (and selectable bands) from PSRAM thumbnail with touch tap for metadata (UTC obs time, band, satellite) and simple IR color-curve toggle (grayscale vs enhanced storm tops).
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
| `goes_dsp` | **Core 1** | **5** | Internal (small) / PSRAM buffers | Pulls IQ blocks from `sample_ring` → BPSK demod → PIE Viterbi → CADU/PN/RS → pushes verified 892 B VCDUs into a small PSRAM VCDU queue (~128 KB ≈ 2.5 s buffer). |
| `goes_proto` | Core 0 | 3 | PSRAM | Drains VCDU queue → M_PDU / CP_PDU / `TP_File` reassembly → optional `libaec` thumbnail/PNG → enqueues finished files to SD writer. |
| `sd_writer` | Core 0 | 2 | PSRAM | Serialized SD commits under `sd_io_take()` + ring eviction (shared pattern with `sd_logger.c`). |
| `lvgl` / `http_fs` / `wifi` | Core 0 | 1–2 | Existing | Touchscreen UI, `sd_http_server.c` API, ESP-Hosted Wi-Fi. |

### 8.2 CPU & Memory Budget (Estimates vs Measured Platform Baseline)

#### CPU Budget on Core 1 (360 MHz ESP32-P4)
| Stage | Input Rate | Estimated Load (Core 1) | Status |
| --- | --- | --- | --- |
| IQ unpack + DC blocker + AGC + polyphase RRC + Gardner TED + Costas (Q15) | 2.048 MS/s | ~50–80 MHz (**14–22%**) | Estimate |
| Soft-decision Viterbi (`K=7, r=1/2`, 64 states) — **Scalar C** | 927.3 ksym/s | ~160–210 MHz (**44–58%**) | Estimate |
| Soft-decision Viterbi (`K=7, r=1/2`, 64 states) — **PIE 128-bit SIMD** | 927.3 ksym/s | ~25–40 MHz (**7–11%**) | Estimate → verify in §8.3 |
| CADU ASM sync + PN XOR + `RS(255,223)` ($I=4$) | 56.6 CADU/s | ~4–10 MHz (**1–3%**) | Estimate |
| **Total Core 1 (with PIE Viterbi)** | — | **~80–130 MHz (~22–36%)** | **Target ceiling: < 75%** |
| **Total Core 1 (scalar fallback only)** | — | **~215–300 MHz (~60–83%)** | Tight — PIE strongly preferred |

#### Memory Budget (Internal SRAM vs 32 MB PSRAM)
*Measured baseline (`ROADMAP-SDR.md` §1.1 / `ROADMAP-AVIATION.md` A3): 445.4 kB internal SRAM total, ~122 kB free before mode allocations; 32 MB PSRAM.*

| Buffer / Structure | Size | Placement | Rationale |
| --- | --- | --- | --- |
| USB bulk DMA buffers (existing) | ~32–64 kB | Internal DMA | Already budgeted in baseline. |
| `goes_dsp` stack + hot Viterbi metric/traceback scratch + RRC polyphase LUT | **~8–12 kB** | **Internal SRAM** | Hot inner loops stay in zero-wait L1/SRAM! |
| `sample_ring` (e.g., 64 × 32 kB = 2 MB ≈ 0.5 s at 2.048 MS/s) | 2.0 MB | PSRAM | Absorbs any brief Core 1 stall without USB drops. |
| VCDU ring queue (128 × 892 B) | 114 kB | PSRAM | Decouples Core 1 DSP from Core 0 reassembly. |
| `TP_File` reassembly pool (up to 16 active `(VCID, APID)` sessions) | 8–12 MB | PSRAM | Handles concurrent ABI Full Disk + EMWIN streams safely. |
| `libaec` scanline + LVGL `540×540` RGB565 thumbnail + PNG row buf | ~1.0 MB | PSRAM | Never allocates a full 29 MB uncompressed Vis image. |
| **Total new Internal SRAM** | **~8–12 kB** | **< 10% of 122 kB free** | Leaves > 100 kB internal SRAM safety margin. |
| **Total new PSRAM** | **~12–15 MB** | **~40–47% of 32 MB** | Comfortable alongside LVGL framebuffers & TZ table. |

### 8.3 Hardware Measurement Checklist (`[TBD — measured]`)
`@claude-adsb-scope` will populate these real hardware readings as bring-up progresses:

| # | Measurement | Target / Acceptance Gate | Measured Value |
| --- | --- | --- | --- |
| **M1** | GOES-West dish SNR & Viterbi BER (SatDump + SMArTee XTR + SAWbird+ GOES) | Reference baseline | `[TBD — measured]` |
| **M2** | SMArTee XTR frequency offset & thermal drift at 1694.1 MHz | Within AFC pull-in (±25 kHz) | `[TBD — measured]` |
| **M3** | ESP32-P4 USB Host soak at 2.048 MS/s & 2.400 MS/s (≥ 2 hr) | `sample_ring.dropped == 0` | `[TBD — measured]` |
| **M4** | ESP32-P4 VBUS 5 V current draw with SMArTee XTR + SAWbird+ GOES (USB-C & battery) | No brownout / USB reset | `[TBD — measured]` |
| **M5** | ESP32-P4 `viterbi_k7` micro-benchmark (scalar C vs PIE `Xespv2p2`) at 463.6 kbit/s | Core 1 total < 75% | `[TBD — measured]` |
| **M6** | Full `goes_dsp` pipeline Core 1 % on P4 replaying real GOES-18 IQ from SD | Zero ring drops, Core 1 < 75% | `[TBD — measured]` |

---

## 9. Host-First Verification Plan (`harness/goes/`) and Open Decisions

Following `adsb-scope` engineering discipline (`docs/DECODER.md`, `harness/Makefile`), every layer of the GOES HRIT stack is built and proven bit-exact on Linux/macOS in **`harness/goes/`** before any firmware integration.

### 9.1 Step 0 — Acquire Ground-Truth GOES-West Captures
No GOES HRIT IQ captures exist in the repository today. Step 0 creates a small, reusable reference fixture set from John's live GOES-West dish (using either the ClockworkPi/PC or the P4's planned raw-IQ-to-SD capture tool):
1. **Short baseband IQ fixture (`~10–30 s` at 2.048 MS/s, `~40–120 MB` stored off-repo / local bench):** Run through SatDump to archive ground-truth **CADUs (`.cadu`)** and **decoded `xRIT` / `.lrit` files** (including at least one EMWIN text/graphic product and one Rice-compressed Band 13 segment).
2. **Tiny CI-committed fixture (`< 1 MB`):** Extract a few seconds of verified `.cadu` frames (200–500 CADUs ≈ 200–500 KB) containing a complete EMWIN text file and a truncated/small `xRIT` header sample, plus a synthetic 1-second AWGN BPSK IQ generator in C/Python so `make check` runs completely offline in CI!

### 9.2 Layered Host Verification Suite (`harness/goes/`)
| Test Target | Method | Pass Criterion |
| --- | --- | --- |
| `test_rs_ccsds` | Encode random 892 B VCDUs with CCSDS dual-basis `RS(255,223)` $I=4$, inject 0..16 byte errors per codeword + 17-byte uncorrectable burst. | 100% bit-exact recovery for ≤ 16 errors/cw; exact `-1` rejection for ≥ 17 errors/cw; matches real SatDump `.cadu` frames. |
| `test_cadu_sync` | Feed bitstream with normal & 180°-inverted ASM, bit errors (0..4 bits), mid-stream slip, and simulated `sample_ring` gap. | Exact lock/unlock transitions; polarity auto-flip; PN derandomizer verified against CCSDS 131.0-B test vector. |
| `test_viterbi` | AWGN BPSK soft-symbol sweep ($E_b/N_0 = 0\ldots 6\text{ dB}$) + CCSDS $G_1=171_8 / \overline{G_2}=133_8$ test vectors. | BER curve matches theoretical $K=7$ soft-Viterbi curve within 0.2 dB; P4 PIE assembly matches scalar C **bit-for-bit**. |
| `test_demod_bpsk` | Synthetic RRC ($\alpha=0.3$) BPSK at 2.048 MS/s with ±20 kHz offset, ±50 ppm clock drift, DC offset spike, and AWGN. | Acquires lock in < 0.5 s; implementation loss < 0.5 dB vs ideal matched filter. |
| `test_xrit_reassembly` | Feed verified `.cadu` stream containing multi-VCID interleaved packets, simulated VCDU counter drop, and corrupted CP_PDU CRC. | Bit-for-bit match against SatDump `.lrit` outputs; corrupt files cleanly aborted without leaking PSRAM slots. |
| `test_rice_libaec` | Decompress captured GOES-18 Band 13 `.lrit` file via `libaec` scanline-by-scanline. | Pixel-exact SHA-256 match against SatDump's decoded Band 13 image! |
| `test_e2e_replay` | Replay recorded GOES-West baseband IQ through the full C pipeline (`iq → demod → viterbi → cadu → rs → xrit → files`). | CADU count & RS error rate within 2% of SatDump; extracted files SHA-256 identical to SatDump. |

### 9.3 Open Decisions for John (`@nobody`)
1. **`goesview` ingestion format:** Should the P4 serve decoded `.png` + JSON metadata over HTTP (`/api/goes/products`), serve raw verified `.lrit` files for `goesview` to decode, or mirror SatDump's exact `IMAGES/` + `product.cbor` / `dataset.json` files?
2. **Default SD retention policy:** Is an **8 GB rolling ring** (keeping roughly 2–3 days of full GOES-18 imagery + EMWIN) with user-selectable VCID filtering the right default for 32–64 GB microSD cards?
3. **Phase order vs `ROADMAP-SDR.md`:** Once current PRs and Nooelec bring-up wrap up, do you want to jump straight into `harness/goes/` + Phase A GOES HRIT (using the XTR + dish), or land the `sdr_profile` switcher + a quick narrowband mode (AIS/ACARS) first?
4. **On-device PNG encoding vs `.lrit`-only in Phase A:** Confirmed that **Phase A** ships lock/aiming UI + EMWIN text/graphics + verified `.lrit` capture first, followed immediately by **Phase B** (`libaec` Band 13 Clean IR decompression + LVGL Full-Disk viewer)?
