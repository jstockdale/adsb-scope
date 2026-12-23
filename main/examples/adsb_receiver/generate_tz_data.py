#!/usr/bin/env python3
"""
generate_tz_data.py — Generate timezone lookup data for embedded firmware.

Downloads (or reads a local) timezone-boundary-builder GeoJSON, rasterizes it
to a 0.1° grid using vectorized Shapely containment tests, extracts steady-state
UTC offsets and DST rules from Python's zoneinfo, RLE-compresses each row, and
outputs:
  1. A C header (timezone_data.h) for compiling directly into firmware.
  2. Optionally a compact binary table (tzdata.bin, "GTZ1" format with IEEE
     CRC-32) for runtime loading from SD card / flash without reflashing.

Requirements:
    pip install shapely numpy requests

Usage:
    python3 tools/generate_tz_data.py --year 2027 \\
        --out data/timezone_data.h --bin-out data/tzdata.bin

Resolution: 0.1° (~11km at equator)
Typical output size: ~165-175 KB compressed
"""

import argparse
import calendar
import json
import math
import os
import re
import struct
import sys
import tempfile
import time
import zipfile
import zlib
from datetime import datetime, timezone
from zoneinfo import ZoneInfo

try:
    import numpy as np
    import shapely
    from shapely.geometry import shape
except ImportError:
    print("Missing dependencies. Install with:")
    print("  pip install shapely numpy requests")
    sys.exit(1)

# --- Configuration ---
RESOLUTION = 0.1   # degrees per cell
LAT_CELLS = int(round(180.0 / RESOLUTION))   # 1800
LON_CELLS = int(round(360.0 / RESOLUTION))   # 3600
DEFAULT_REFERENCE_YEAR = 2027
SHAPEFILE_URL = (
    "https://github.com/evansiroky/timezone-boundary-builder/releases/latest/"
    "download/timezones-with-oceans.geojson.zip"
)
GTZ_MAGIC = b"GTZ1"
GTZ_FORMAT_VERSION = 1
GTZ_HEADER_SIZE = 64


def detect_tzdata_version():
    """Best-effort detection of the host IANA tzdata version (e.g. '2026f')."""
    for path in (
        "/usr/share/zoneinfo/tzdata.zi",
        "/usr/share/zoneinfo/tzdata.zi.gz",
    ):
        if os.path.isfile(path) and path.endswith(".zi"):
            try:
                with open(path, "r", encoding="utf-8", errors="ignore") as f:
                    first = f.readline().strip()
                m = re.match(r"#\s*version\s+(\S+)", first)
                if m:
                    return m.group(1)
            except OSError:
                pass
    try:
        import importlib.metadata
        return importlib.metadata.version("tzdata")
    except Exception:
        pass
    return "unknown"


def detect_boundary_version(geojson_path):
    """Best-effort boundary release date from file mtime if not passed explicitly."""
    try:
        ts = os.path.getmtime(geojson_path)
        return datetime.fromtimestamp(ts, tz=timezone.utc).strftime("%Y-%m-%d")
    except OSError:
        return "unknown"


def download_tz_data(cache_dir):
    """Download timezone boundary GeoJSON if not cached."""
    import requests

    zip_path = os.path.join(cache_dir, "tz_boundaries.zip")
    geojson_path = os.path.join(cache_dir, "combined-with-oceans.json")

    if os.path.exists(geojson_path):
        print(f"Using cached GeoJSON: {geojson_path}")
        return geojson_path

    print("Downloading timezone boundaries...")
    print(f"  URL: {SHAPEFILE_URL}")
    resp = requests.get(SHAPEFILE_URL, stream=True, timeout=120)
    resp.raise_for_status()

    total = int(resp.headers.get("content-length", 0))
    downloaded = 0
    with open(zip_path, "wb") as f:
        for chunk in resp.iter_content(chunk_size=65536):
            f.write(chunk)
            downloaded += len(chunk)
            if total:
                pct = downloaded * 100 // total
                print(
                    f"\r  Downloaded: {downloaded // 1024}KB / {total // 1024}KB ({pct}%)",
                    end="",
                )
    print()

    print("Extracting...")
    with zipfile.ZipFile(zip_path) as zf:
        geojson_names = [
            n for n in zf.namelist() if n.endswith(".json") or n.endswith(".geojson")
        ]
        if not geojson_names:
            print(f"  ZIP contents: {zf.namelist()}")
            raise RuntimeError("No GeoJSON found in downloaded archive")
        extracted = zf.extract(geojson_names[0], cache_dir)
        if extracted != geojson_path:
            os.rename(extracted, geojson_path)

    return geojson_path


def date_to_weekday_rule(year, month, day):
    """Convert a date to 'Nth weekday of month' rule (week 5 = last)."""
    dt = datetime(year, month, day)
    dow = dt.isoweekday() % 7  # Sunday=0, Monday=1, ..., Saturday=6
    week_num = (day - 1) // 7 + 1
    days_in_month = calendar.monthrange(year, month)[1]
    if day + 7 > days_in_month:
        week_num = 5  # Convention: 5 = "last"
    return {"week": week_num, "dow": dow}


def find_transitions(tz, year):
    """Find UTC-noon offset transitions by scanning the year day-by-day."""
    transitions = []
    prev_off = datetime(year, 1, 1, 12, 0, tzinfo=timezone.utc).astimezone(tz).utcoffset()

    for month in range(1, 13):
        days = calendar.monthrange(year, month)[1]
        for day in range(1, days + 1):
            dt = datetime(year, month, day, 12, 0, tzinfo=timezone.utc)
            off = dt.astimezone(tz).utcoffset()
            if off != prev_off:
                rule = date_to_weekday_rule(year, month, day)
                transitions.append({
                    "month": month,
                    "day": day,
                    "week": rule["week"],
                    "dow": rule["dow"],
                    "direction": "spring" if off > prev_off else "fall",
                    "prev_min": int(prev_off.total_seconds() // 60),
                    "new_min": int(off.total_seconds() // 60),
                })
                prev_off = off

    return transitions


def get_tz_info(tz_name, ref_year):
    """Extract standard offset and DST transitions for a timezone."""
    try:
        tz = ZoneInfo(tz_name)
    except Exception:
        if tz_name.startswith("Etc/GMT"):
            sign_part = tz_name[7:]
            if sign_part == "" or sign_part == "0":
                return {"std_offset_min": 0, "has_dst": False}
            # Etc/GMT zones have INVERTED signs (Etc/GMT+5 = UTC-5)
            offset_h = -int(sign_part)
            return {"std_offset_min": offset_h * 60, "has_dst": False}
        print(f"  Warning: unknown timezone '{tz_name}', defaulting to UTC")
        return {"std_offset_min": 0, "has_dst": False}

    transitions = find_transitions(tz, ref_year)

    if len(transitions) == 0:
        jan_off = int(
            datetime(ref_year, 1, 15, 12, 0, tzinfo=timezone.utc)
            .astimezone(tz)
            .utcoffset()
            .total_seconds()
            // 60
        )
        return {"std_offset_min": jan_off, "has_dst": False}

    if len(transitions) == 1:
        # Either a one-time permanent change (e.g. abolishing DST mid-year) or a
        # temporary single-year anomaly (e.g. Cuba skipping one winter fallback).
        # Inspect ref_year + 1: if regular repeating DST resumes, use that steady-state
        # rule; otherwise adopt the post-transition (Dec 31) permanent offset.
        next_transitions = find_transitions(tz, ref_year + 1)
        next_spring = [t for t in next_transitions if t["direction"] == "spring"]
        next_fall = [t for t in next_transitions if t["direction"] == "fall"]
        if len(next_transitions) >= 2 and next_spring and next_fall:
            s = next_spring[0]
            f = next_fall[0]
            std_offset = min(s["prev_min"], f["new_min"])
            dst_total = max(s["new_min"], f["prev_min"])
            return {
                "std_offset_min": std_offset,
                "has_dst": True,
                "dst_offset_min": dst_total - std_offset,
                "southern": s["month"] > f["month"],
                "transitions": next_transitions,
            }

        dec_off = int(
            datetime(ref_year, 12, 31, 12, 0, tzinfo=timezone.utc)
            .astimezone(tz)
            .utcoffset()
            .total_seconds()
            // 60
        )
        return {"std_offset_min": dec_off, "has_dst": False}

    spring = [t for t in transitions if t["direction"] == "spring"]
    fall = [t for t in transitions if t["direction"] == "fall"]
    if not spring or not fall:
        dec_off = int(
            datetime(ref_year, 12, 31, 12, 0, tzinfo=timezone.utc)
            .astimezone(tz)
            .utcoffset()
            .total_seconds()
            // 60
        )
        return {"std_offset_min": dec_off, "has_dst": False}

    s = spring[0]
    f = fall[0]
    std_offset = min(s["prev_min"], f["new_min"])
    dst_total = max(s["new_min"], f["prev_min"])
    dst_offset = dst_total - std_offset
    southern = s["month"] > f["month"]

    return {
        "std_offset_min": std_offset,
        "has_dst": True,
        "dst_offset_min": dst_offset,
        "southern": southern,
        "transitions": transitions,
    }


def build_dst_rule_table(tz_infos):
    """Build a deduplicated table of DST rules. Returns (rules_list, tz_to_rule_id)."""
    rules = [None]  # Index 0 = no DST
    rule_map = {}
    tz_rule_ids = {}

    for tz_name in sorted(tz_infos.keys()):
        info = tz_infos[tz_name]
        if not info["has_dst"] or not info.get("transitions"):
            tz_rule_ids[tz_name] = 0
            continue

        trans = info["transitions"]
        spring = [t for t in trans if t["direction"] == "spring"]
        fall = [t for t in trans if t["direction"] == "fall"]
        if not spring or not fall:
            tz_rule_ids[tz_name] = 0
            continue

        s = spring[0]
        f = fall[0]
        southern = 1 if info.get("southern", False) else 0
        dst_off_qh = info["dst_offset_min"] // 15

        key = (
            s["month"],
            s["week"],
            s["dow"],
            f["month"],
            f["week"],
            f["dow"],
            dst_off_qh,
            southern,
        )

        if key not in rule_map:
            rule_id = len(rules)
            rule_map[key] = rule_id
            rules.append({
                "start_month": s["month"],
                "start_week": s["week"],
                "start_dow": s["dow"],
                "end_month": f["month"],
                "end_week": f["week"],
                "end_dow": f["dow"],
                "dst_offset_qh": dst_off_qh,
                "southern": southern,
            })

        tz_rule_ids[tz_name] = rule_map[key]

    return rules, tz_rule_ids


def build_region_table(tz_infos, tz_rule_ids):
    """Build deduplicated region table with region 0 guaranteed to be UTC+0 no-DST."""
    regions = [{"base_offset_qh": 0, "dst_rule_id": 0}]
    region_map = {(0, 0): 0}
    tz_region_ids = {}

    for tz_name in sorted(tz_infos.keys()):
        info = tz_infos[tz_name]
        std_off_qh = info["std_offset_min"] // 15
        rule_id = tz_rule_ids.get(tz_name, 0)
        key = (std_off_qh, rule_id)

        if key not in region_map:
            region_id = len(regions)
            region_map[key] = region_id
            regions.append({
                "base_offset_qh": std_off_qh,
                "dst_rule_id": rule_id,
            })

        tz_region_ids[tz_name] = region_map[key]

    return regions, tz_region_ids


def rasterize_grid(features, tz_region_ids, default_region_id=0):
    """Rasterize timezone polygons to a 0.1° grid using vectorized Shapely 2.x."""
    print(f"Rasterizing {LAT_CELLS}x{LON_CELLS} grid ({LAT_CELLS * LON_CELLS:,} cells)...")
    t0 = time.monotonic()

    grid = np.full((LAT_CELLS, LON_CELLS), default_region_id, dtype=np.uint8)
    all_lats = -90.0 + (np.arange(LAT_CELLS, dtype=np.float64) + 0.5) * RESOLUTION
    all_lons = -180.0 + (np.arange(LON_CELLS, dtype=np.float64) + 0.5) * RESOLUTION

    # Paint ocean (Etc/GMT*) polygons first so land polygons always win on coastal edges.
    ordered = sorted(
        features,
        key=lambda feat: (
            0 if feat["properties"]["tzid"].startswith("Etc/GMT") else 1,
            feat["properties"]["tzid"],
        ),
    )

    total = len(ordered)
    for idx, feat in enumerate(ordered):
        if idx % 25 == 0 or idx == total - 1:
            pct = (idx + 1) * 100 // total
            print(f"\r  Polygon {idx + 1}/{total} ({pct}%)", end="", flush=True)

        tz_name = feat["properties"]["tzid"]
        rid = tz_region_ids.get(tz_name, default_region_id)
        geom = shape(feat["geometry"])
        if geom.is_empty:
            continue

        shapely.prepare(geom)
        minx, miny, maxx, maxy = geom.bounds

        lat_start = max(0, int(math.floor((miny + 90.0) / RESOLUTION)))
        lat_end = min(LAT_CELLS, int(math.ceil((maxy + 90.0) / RESOLUTION)) + 1)
        lon_start = max(0, int(math.floor((minx + 180.0) / RESOLUTION)))
        lon_end = min(LON_CELLS, int(math.ceil((maxx + 180.0) / RESOLUTION)) + 1)

        if lat_start >= lat_end or lon_start >= lon_end:
            continue

        sub_lons = all_lons[lon_start:lon_end]
        sub_lats = all_lats[lat_start:lat_end]
        xs, ys = np.meshgrid(sub_lons, sub_lats)
        mask = shapely.contains_xy(geom, xs, ys)
        if np.any(mask):
            grid[lat_start:lat_end, lon_start:lon_end][mask] = rid

    elapsed = time.monotonic() - t0
    print(f"\r  Rasterized {total} polygons in {elapsed:.1f}s          ")
    return grid


def rle_compress(grid):
    """RLE compress each row. Returns (row_offsets, rle_data)."""
    print("RLE compressing...")
    row_offsets = []
    rle_bytes = bytearray()

    for lat_idx in range(LAT_CELLS):
        row_offsets.append(len(rle_bytes))
        row = grid[lat_idx]

        # Vectorized run-length encoding per row
        change_idx = np.flatnonzero(row[1:] != row[:-1]) + 1
        starts = np.concatenate(([0], change_idx))
        ends = np.concatenate((change_idx, [LON_CELLS]))
        lengths = ends - starts
        vals = row[starts]

        for val, length in zip(vals.tolist(), lengths.tolist()):
            remaining = length
            while remaining > 0:
                chunk = min(remaining, 65535)
                rle_bytes.append(val)
                rle_bytes.extend(struct.pack("<H", chunk))
                remaining -= chunk

    total_runs = len(rle_bytes) // 3
    print(f"  {total_runs:,} runs, {len(rle_bytes):,} bytes ({len(rle_bytes) / 1024:.1f} KB)")
    print(f"  Compression ratio: {grid.nbytes / len(rle_bytes):.1f}x")

    return row_offsets, bytes(rle_bytes)


def pack_gtz1_binary(
    regions, dst_rules, row_offsets, rle_data, ref_year, tzdata_ver, boundary_ver
):
    """Pack timezone tables into the versioned GTZ1 binary format with IEEE CRC-32."""
    payload = bytearray()

    # 1. dst_rules (8 bytes each)
    for rule in dst_rules:
        if rule is None:
            payload.extend(b"\x00" * 8)
        else:
            payload.extend(
                struct.pack(
                    "<BBBBBBbB",
                    rule["start_month"],
                    rule["start_week"],
                    rule["start_dow"],
                    rule["end_month"],
                    rule["end_week"],
                    rule["end_dow"],
                    rule["dst_offset_qh"],
                    rule["southern"],
                )
            )

    # 2. regions (2 bytes each)
    for region in regions:
        payload.extend(
            struct.pack("<bB", region["base_offset_qh"], region["dst_rule_id"])
        )

    # 3. 4-byte alignment padding before uint32_t row_offsets
    pad = (4 - (len(payload) % 4)) % 4
    if pad:
        payload.extend(b"\x00" * pad)

    # 4. row_offsets (uint32_t LE each)
    for off in row_offsets:
        payload.extend(struct.pack("<I", off))

    # 5. rle_data
    payload.extend(rle_data)

    crc32 = zlib.crc32(payload) & 0xFFFFFFFF

    tz_bytes = tzdata_ver.encode("ascii", errors="replace")[:15].ljust(16, b"\x00")
    bnd_bytes = boundary_ver.encode("ascii", errors="replace")[:23].ljust(24, b"\x00")

    header = struct.pack(
        "<4sHHHHHHII16s24s",
        GTZ_MAGIC,
        GTZ_FORMAT_VERSION,
        ref_year,
        LAT_CELLS,
        LON_CELLS,
        len(regions),
        len(dst_rules),
        len(rle_data),
        crc32,
        tz_bytes,
        bnd_bytes,
    )
    assert len(header) == GTZ_HEADER_SIZE
    return bytes(header) + bytes(payload), crc32


def generate_c_header(
    out_path, regions, dst_rules, row_offsets, rle_data, ref_year, tzdata_ver, boundary_ver
):
    """Generate the C header file."""
    print(f"Generating {out_path}...")

    lines = []
    lines.append("// Auto-generated by generate_tz_data.py — do not edit manually")
    lines.append(f"// Resolution: {RESOLUTION}° ({RESOLUTION * 111:.0f}km at equator)")
    lines.append(f"// Reference year for DST rules: {ref_year}")
    lines.append(f"// IANA tzdata: {tzdata_ver}  |  Boundaries: {boundary_ver}")
    lines.append(f"// Regions: {len(regions)}, DST rules: {len(dst_rules)}")
    lines.append(f"// RLE data: {len(rle_data)} bytes ({len(rle_data) / 1024:.1f} KB)")
    lines.append(f"// Grid: {LAT_CELLS} rows x {LON_CELLS} columns")
    lines.append("")
    lines.append("#pragma once")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append(f"#define TZ_RESOLUTION       {RESOLUTION}")
    lines.append(f"#define TZ_LAT_CELLS        {LAT_CELLS}")
    lines.append(f"#define TZ_LON_CELLS        {LON_CELLS}")
    lines.append(f"#define TZ_NUM_REGIONS      {len(regions)}")
    lines.append(f"#define TZ_NUM_DST_RULES    {len(dst_rules)}")
    lines.append(f"#define TZ_REFERENCE_YEAR   {ref_year}")
    lines.append(f'#define TZ_TZDATA_VERSION   "{tzdata_ver}"')
    lines.append(f'#define TZ_BOUNDARY_VERSION "{boundary_ver}"')
    lines.append("")

    # DST rule struct and table
    lines.append("typedef struct {")
    lines.append("    uint8_t start_month;     // 1-12")
    lines.append("    uint8_t start_week;      // 1-4=Nth, 5=last")
    lines.append("    uint8_t start_dow;       // 0=Sun, 1=Mon, ..., 6=Sat")
    lines.append("    uint8_t end_month;")
    lines.append("    uint8_t end_week;")
    lines.append("    uint8_t end_dow;")
    lines.append("    int8_t  dst_offset_qh;   // DST offset in quarter-hours (usually +4)")
    lines.append("    uint8_t southern;        // 1 if start_month > end_month")
    lines.append("} tz_dst_rule_t;")
    lines.append("")

    lines.append("typedef struct {")
    lines.append("    int8_t  base_offset_qh;  // Standard UTC offset in quarter-hours")
    lines.append("    uint8_t dst_rule_id;     // Index into tz_dst_rules (0=no DST)")
    lines.append("} tz_region_t;")
    lines.append("")

    # DST rules table
    lines.append(f"static const tz_dst_rule_t tz_dst_rules[{len(dst_rules)}] = {{")
    for i, rule in enumerate(dst_rules):
        if rule is None:
            lines.append("    {0, 0, 0, 0, 0, 0, 0, 0},  // 0: no DST")
        else:
            lines.append(
                f"    {{{rule['start_month']}, {rule['start_week']}, {rule['start_dow']}, "
                f"{rule['end_month']}, {rule['end_week']}, {rule['end_dow']}, "
                f"{rule['dst_offset_qh']}, {rule['southern']}}},  // {i}"
            )
    lines.append("};")
    lines.append("")

    # Region table
    lines.append(f"static const tz_region_t tz_regions[{len(regions)}] = {{")
    for i, region in enumerate(regions):
        off_h = region["base_offset_qh"] / 4.0
        sign = "+" if off_h >= 0 else ""
        lines.append(
            f"    {{{region['base_offset_qh']}, {region['dst_rule_id']}}},  "
            f"// {i}: UTC{sign}{off_h:g}"
            + (f" +DST rule {region['dst_rule_id']}" if region["dst_rule_id"] else "")
        )
    lines.append("};")
    lines.append("")

    # Row offset table
    lines.append(f"static const uint32_t tz_row_offsets[{LAT_CELLS}] = {{")
    for i in range(0, LAT_CELLS, 10):
        chunk = row_offsets[i : i + 10]
        lines.append("    " + ", ".join(str(x) for x in chunk) + ",")
    lines.append("};")
    lines.append("")

    # RLE data — output as hex bytes, 20 per line
    lines.append(f"static const uint8_t tz_rle_data[{len(rle_data)}] = {{")
    for i in range(0, len(rle_data), 20):
        chunk = rle_data[i : i + 20]
        hex_str = ", ".join(f"0x{b:02x}" for b in chunk)
        lines.append(f"    {hex_str},")
    lines.append("};")
    lines.append("")

    out_dir = os.path.dirname(os.path.abspath(out_path))
    os.makedirs(out_dir, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))

    file_size = os.path.getsize(out_path)
    print(f"  Written: {out_path} ({file_size / 1024:.1f} KB)")


def parse_args():
    p = argparse.ArgumentParser(
        description="Generate geotz-embedded C header and/or GTZ1 binary table."
    )
    p.add_argument(
        "--year",
        type=int,
        default=DEFAULT_REFERENCE_YEAR,
        help=f"Reference year for DST rule extraction (default: {DEFAULT_REFERENCE_YEAR})",
    )
    p.add_argument(
        "--geojson",
        default=None,
        help="Path to local combined-with-oceans.json (skips download)",
    )
    p.add_argument(
        "--out",
        default="timezone_data.h",
        help="Output C header path (default: timezone_data.h)",
    )
    p.add_argument(
        "--bin-out",
        default=None,
        help="Optional output path for GTZ1 binary table (e.g. data/tzdata.bin)",
    )
    p.add_argument(
        "--tzdata-ver",
        default=None,
        help="IANA tzdata version tag embedded in metadata (auto-detected if omitted)",
    )
    p.add_argument(
        "--boundary-ver",
        default=None,
        help="Boundary dataset version/date tag embedded in metadata",
    )
    return p.parse_args()


def main():
    args = parse_args()

    print("=== Timezone Data Generator for Embedded Firmware ===")
    print(f"Grid: {LON_CELLS}x{LAT_CELLS} ({RESOLUTION}° resolution), reference year: {args.year}")
    print()

    if args.geojson:
        geojson_path = args.geojson
        if not os.path.isfile(geojson_path):
            print(f"GeoJSON not found: {geojson_path}", file=sys.stderr)
            sys.exit(1)
    else:
        cache_dir = os.path.join(tempfile.gettempdir(), "tz_gen_cache")
        os.makedirs(cache_dir, exist_ok=True)
        geojson_path = download_tz_data(cache_dir)

    tzdata_ver = args.tzdata_ver or detect_tzdata_version()
    boundary_ver = args.boundary_ver or detect_boundary_version(geojson_path)
    print(f"Metadata: tzdata={tzdata_ver}, boundaries={boundary_ver}")

    print(f"Loading GeoJSON: {geojson_path} ...")
    with open(geojson_path, "r", encoding="utf-8") as f:
        fc = json.load(f)
    features = fc["features"]
    tz_names = sorted({feat["properties"]["tzid"] for feat in features})
    print(f"  {len(features)} features, {len(tz_names)} unique timezones loaded")

    print("Extracting timezone offsets and DST rules...")
    tz_infos = {}
    for tz_name in tz_names:
        tz_infos[tz_name] = get_tz_info(tz_name, args.year)

    dst_count = sum(1 for v in tz_infos.values() if v["has_dst"])
    print(f"  {dst_count} zones with DST, {len(tz_names) - dst_count} without")

    dst_rules, tz_rule_ids = build_dst_rule_table(tz_infos)
    print(f"  {len(dst_rules)} unique DST rules (including 'no DST')")

    regions, tz_region_ids = build_region_table(tz_infos, tz_rule_ids)
    print(f"  {len(regions)} unique regions")

    if len(regions) > 255:
        print(f"  ERROR: {len(regions)} regions exceeds uint8_t max (255)")
        sys.exit(1)

    grid = rasterize_grid(features, tz_region_ids)
    row_offsets, rle_data = rle_compress(grid)

    if args.out:
        generate_c_header(
            args.out,
            regions,
            dst_rules,
            row_offsets,
            rle_data,
            args.year,
            tzdata_ver,
            boundary_ver,
        )

    if args.bin_out:
        blob, crc32 = pack_gtz1_binary(
            regions,
            dst_rules,
            row_offsets,
            rle_data,
            args.year,
            tzdata_ver,
            boundary_ver,
        )
        bin_dir = os.path.dirname(os.path.abspath(args.bin_out))
        os.makedirs(bin_dir, exist_ok=True)
        with open(args.bin_out, "wb") as f:
            f.write(blob)
        print(
            f"  Written: {args.bin_out} ({len(blob):,} bytes / {len(blob) / 1024:.1f} KB, "
            f"CRC32=0x{crc32:08X})"
        )

    print("\nDone!")


if __name__ == "__main__":
    main()
