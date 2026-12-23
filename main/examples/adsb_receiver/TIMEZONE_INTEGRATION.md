# GPS-Based Timezone Lookup Integration Guide

## Files
1. **`tz_lookup.h`** — Public API header (lookup + `GTZ1` runtime binary table API)
2. **`tz_lookup.c`** — Lookup & `GTZ1` validator implementation (zero heap, zero FS)
3. **`timezone_data.h`** — Compiled-in fallback grid (`tzdata 2026f`, 2027 rules, `2026-10-31` boundaries)
4. **`generate_tz_data.py`** — Offline generator producing both `timezone_data.h` and `tzdata.bin`

## Updating Timezone Data Without Reflashing Firmware
Units automatically check `/sdcard/data/tzdata.bin` (and `/sdcard/tzdata.bin`) at boot and load it into PSRAM after validating the `GTZ1` header, exact payload size, IEEE CRC-32, DST rule bounds, and every RLE row. If absent or invalid, the device transparently falls back to the compiled-in `timezone_data.h`.

### Ways to update a unit
1. **Web App (recommended):** Connect over USB serial -> open Firmware/Updates modal -> click **Update TZ Data** -> download latest `tzdata.bin` or choose a local `.bin` file. The web app validates `GTZ1` + CRC-32 in-browser, uploads to `/sdcard/data/tzdata.bin` (~173 KB, ~2-3s), and runs `tz reload` immediately (no reboot required).
2. **SD card copy:** Copy `tzdata.bin` to `/sdcard/data/tzdata.bin` or `/sdcard/tzdata.bin`, then run `tz reload` in the serial console (or reboot).
3. **Serial console inspection:**
   - `tz` — shows mode, active table metadata, GPS position, and offset
   - `tz info` — prints full active table metadata (`source`, `tzdata`, `boundaries`, `ref_year`, `crc32`)
   - `tz reload` — loads/reloads `tzdata.bin` from SD into PSRAM without rebooting
   - `tz builtin` — reverts to the compiled-in `timezone_data.h` table

## Regenerating `timezone_data.h` and `tzdata.bin`
```bash
pip install shapely numpy requests
python3 main/examples/adsb_receiver/generate_tz_data.py --year 2027 \
    --out main/examples/adsb_receiver/timezone_data.h \
    --bin-out tzdata.bin
```
Typical runtime is ~4 seconds using vectorized Shapely 2.x containment checks.

## Memory & Performance
- **Flash:** ~178 KB (`.rodata` fallback table in `timezone_data.h`)
- **PSRAM (when `tzdata.bin` loaded):** ~173 KB
- **Lookup time:** <20 µs (O(runs_per_row), typically 20–50 iterations)
