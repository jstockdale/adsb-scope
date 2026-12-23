/*
 * tz_lookup.h — GPS-based timezone lookup with DST support
 *
 * Given a latitude/longitude and UTC date, returns the local UTC offset
 * in minutes, including DST if applicable.
 *
 * Data is generated offline by generate_tz_data.py from the
 * timezone-boundary-builder dataset and stored as a RLE-compressed
 * 0.1° grid in timezone_data.h (~165KB in flash), and can optionally be
 * overridden at runtime from a validated GTZ1 binary table (tzdata.bin)
 * without reflashing firmware.
 *
 * License: BSD 3-Clause (Off by One / John Stockdale)
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TZ_GTZ1_MAGIC       "GTZ1"
#define TZ_GTZ1_VERSION     1
#define TZ_GTZ1_HEADER_SIZE 64

// Result of a timezone lookup
typedef struct {
    int16_t total_offset_min;   // Total UTC offset in minutes (std + DST if active)
    int16_t std_offset_min;     // Standard (non-DST) offset in minutes
    int16_t dst_offset_min;     // DST offset (0 if DST not active or not applicable)
    bool    has_dst;            // true if this region observes DST
    bool    dst_active;         // true if DST is currently in effect
} tz_result_t;

// Metadata describing the currently active timezone table (built-in or external)
typedef struct {
    bool     is_external;       // true if loaded via tz_load_table(), false if built-in
    uint16_t format_version;    // 1 for GTZ1 external table, 0 for built-in
    uint16_t reference_year;    // Reference year used to extract DST rules (e.g. 2027)
    uint16_t lat_cells;         // Grid latitude rows (e.g. 1800)
    uint16_t lon_cells;         // Grid longitude columns (e.g. 3600)
    uint16_t num_regions;       // Number of unique regions (1..255)
    uint16_t num_dst_rules;     // Number of DST rules including rule 0 = no DST
    uint32_t rle_len;           // Byte length of RLE grid payload
    uint32_t payload_crc32;     // IEEE CRC-32 of external payload (0 for built-in)
    char     tzdata_ver[16];    // IANA tzdata version (e.g. "2026f")
    char     boundary_ver[24];  // Boundary dataset version/date (e.g. "2026-10-31")
} tz_table_info_t;

/**
 * Look up the timezone for a given position and UTC date.
 *
 * @param lat       Latitude in degrees (-90 to +90)
 * @param lon       Longitude in degrees (-180 to +180)
 * @param utc_year  UTC year (e.g. 2027)
 * @param utc_month UTC month (1-12)
 * @param utc_day   UTC day (1-31)
 * @return          Timezone result with offsets in minutes
 */
tz_result_t tz_lookup(double lat, double lon, int utc_year, int utc_month, int utc_day);

/**
 * Convenience: get total UTC offset in minutes for a position and date.
 * Equivalent to tz_lookup(...).total_offset_min.
 */
int16_t tz_get_offset_minutes(double lat, double lon, int utc_year, int utc_month, int utc_day);

/**
 * Manual timezone override. When set, tz_lookup() returns this offset
 * instead of computing from GPS position.
 *
 * @param offset_min  UTC offset in minutes (e.g. -480 for UTC-8)
 */
void tz_set_manual_offset(int16_t offset_min);

/**
 * Clear manual override and return to GPS-based automatic timezone.
 */
void tz_set_auto(void);

/**
 * Check if manual timezone override is active.
 */
bool tz_is_manual(void);

/**
 * Load an external GTZ1 binary timezone table (e.g. read from SD card or flash
 * into RAM/PSRAM).
 *
 * Validates the 64-byte header, exact payload size, IEEE CRC-32, DST rules,
 * region indices, and every RLE row before switching the active table. If
 * validation fails, the currently active table is left untouched and false
 * is returned.
 *
 * Zero-copy / zero-heap: the caller MUST keep `buf` valid and unmodified until
 * tz_reset_table() or a subsequent successful tz_load_table() replaces it.
 *
 * @param buf  Pointer to GTZ1 binary image
 * @param len  Byte length of `buf`
 * @return     true on success, false if invalid
 */
bool tz_load_table(const uint8_t *buf, size_t len);

/**
 * Revert to the compiled-in timezone_data.h table.
 */
void tz_reset_table(void);

/**
 * Fill `info` with metadata for the currently active table.
 */
void tz_get_table_info(tz_table_info_t *info);

#ifdef __cplusplus
}
#endif
