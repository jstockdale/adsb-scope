/*
 * Host unit tests for tz_lookup() and GTZ1 runtime binary table loading.
 * Runs against main/examples/adsb_receiver/tz_lookup.{h,c} and timezone_data.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tz_lookup.h"

static int checks, failed;
static volatile double zero = 0.0;

static void ck(const char *what, int cond)
{
    checks++;
    if (!cond) {
        failed++;
        printf("FAIL %s\n", what);
    }
}

static void expect(const char *what, double lat, double lon, int y, int m, int d,
                   int total, int has_dst, int dst_active)
{
    tz_result_t r = tz_lookup(lat, lon, y, m, d);
    checks++;
    if (r.total_offset_min != total || r.has_dst != (has_dst != 0) || r.dst_active != (dst_active != 0) ||
        r.total_offset_min != r.std_offset_min + r.dst_offset_min) {
        failed++;
        printf("FAIL %-34s %04d-%02d-%02d: total %d (want %d), has_dst %d (%d), dst_active %d (%d)\n",
               what, y, m, d, r.total_offset_min, total, r.has_dst, has_dst, r.dst_active, dst_active);
    }
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t test_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

int main(void)
{
    /* Built-in 2027 / tzdata 2026f lookups */
    expect("Oakland winter",            37.80, -122.27, 2027, 1, 15, -480, 1, 0);
    expect("Oakland summer",            37.80, -122.27, 2027, 7, 15, -420, 1, 1);
    expect("London winter",             51.51,   -0.13, 2027, 1, 15,    0, 1, 0);
    expect("London summer",             51.51,   -0.13, 2027, 7, 15,   60, 1, 1);
    expect("Vancouver permanent -7",    49.28, -123.12, 2027, 1, 15, -420, 0, 0);
    expect("Vancouver permanent -7",    49.28, -123.12, 2027, 7, 15, -420, 0, 0);
    expect("Edmonton permanent -6",     53.54, -113.49, 2027, 1, 15, -360, 0, 0);
    expect("Winnipeg permanent -5",     49.90,  -97.14, 2027, 1, 15, -300, 0, 0);
    expect("Casablanca permanent +0",   33.57,   -7.59, 2027, 7, 15,    0, 0, 0);
    expect("Sydney summer",            -33.87,  151.21, 2027, 1, 15,  660, 1, 1);
    expect("Sydney winter",            -33.87,  151.21, 2027, 7, 15,  600, 1, 0);
    expect("Kathmandu +5:45",           27.72,   85.32, 2027, 1, 15,  345, 0, 0);
    expect("NaN lat",               0.0 / zero,  10.00, 2027, 7, 15,    0, 0, 0);

    tz_table_info_t info;
    tz_get_table_info(&info);
    ck("builtin info !is_external", !info.is_external);
    ck("builtin info ref_year==2027", info.reference_year == 2027);
    ck("builtin info tzdata==2026f", strcmp(info.tzdata_ver, "2026f") == 0);

    /* Synthetic 2x2 GTZ1 binary table test */
    uint8_t syn[64 + 16 + 4 + 8 + 9];
    memset(syn, 0, sizeof(syn));
    memcpy(syn, "GTZ1", 4);
    put_le16(syn + 4, 1);
    put_le16(syn + 6, 2030);
    put_le16(syn + 8, 2);
    put_le16(syn + 10, 2);
    put_le16(syn + 12, 2);
    put_le16(syn + 14, 2);
    put_le32(syn + 16, 9);
    memcpy(syn + 24, "2030a", 5);
    memcpy(syn + 40, "test-bnd", 8);

    uint8_t *p = syn + 64 + 8;
    p[0] = 3; p[1] = 2; p[2] = 0; p[3] = 11; p[4] = 1; p[5] = 0; p[6] = 4; p[7] = 0;
    p += 8;
    p[0] = 0; p[1] = 0; p[2] = 22; p[3] = 1;
    p += 4;
    put_le32(p, 0); put_le32(p + 4, 3);
    p += 8;
    p[0] = 0; put_le16(p + 1, 2);
    p[3] = 0; put_le16(p + 4, 1);
    p[6] = 1; put_le16(p + 7, 1);

    uint32_t crc = test_crc32(syn + 64, sizeof(syn) - 64);
    put_le32(syn + 20, crc);

    ck("reject NULL", !tz_load_table(NULL, 0));
    ck("reject truncated", !tz_load_table(syn, sizeof(syn) - 1));
    syn[sizeof(syn) - 1] ^= 0xFF;
    ck("reject bad CRC32", !tz_load_table(syn, sizeof(syn)));
    syn[sizeof(syn) - 1] ^= 0xFF;
    ck("load valid GTZ1", tz_load_table(syn, sizeof(syn)));

    tz_get_table_info(&info);
    ck("ext info is_external", info.is_external);
    ck("ext info tzdata==2030a", strcmp(info.tzdata_ver, "2030a") == 0);
    ck("ext info crc32 matches", info.payload_crc32 == crc);
    expect("ext NE winter", 45.0, 90.0, 2030, 1, 15, 330, 1, 0);
    expect("ext NE summer", 45.0, 90.0, 2030, 7, 15, 390, 1, 1);

    tz_reset_table();
    tz_get_table_info(&info);
    ck("reset restores builtin", !info.is_external);
    expect("builtin Oakland after reset", 37.80, -122.27, 2027, 7, 15, -420, 1, 1);

    printf("test_tz: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
