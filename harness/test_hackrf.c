// test_hackrf.c - host tests for hackrf_proto (the HackRF receive backend's
// pure part): IDs, receive-only modes, payloads, rate and filter, gains,
// and the sample conversion.
#include "hackrf_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void test_ids_and_modes(void)
{
    CHECK(strcmp(hackrf_board_name(0x1d50, 0x6089), "HackRF One") == 0);
    CHECK(hackrf_board_name(0x1d50, 0x604b) != NULL);
    CHECK(hackrf_board_name(0x1d50, 0xcc15) != NULL);
    CHECK(hackrf_board_name(0x1d50, 0x6088) == NULL);
    CHECK(hackrf_board_name(0x0bda, 0x2838) == NULL);   // an RTL-SDR

    CHECK(hackrf_mode_allowed(HACKRF_MODE_OFF));
    CHECK(hackrf_mode_allowed(HACKRF_MODE_RECEIVE));
    for (int m = -1; m < 300; m++)                     // transmit (2) and every other value
        if (m != HACKRF_MODE_OFF && m != HACKRF_MODE_RECEIVE)
            CHECK(!hackrf_mode_allowed(m));
}

static void test_payloads(void)
{
    uint8_t b[8];
    hackrf_pack_freq(1694100000ULL, b);
    // 1694 MHz + 100000 Hz, little-endian
    CHECK(b[0] == (1694 & 0xff) && b[1] == (1694 >> 8) && b[2] == 0 && b[3] == 0);
    CHECK(b[4] == (100000 & 0xff) && b[5] == ((100000 >> 8) & 0xff) && b[6] == ((100000 >> 16) & 0xff) && b[7] == 0);
    hackrf_pack_freq(5800000000ULL, b);   // above 4.29 GHz fits: MHz and Hz are separate
    CHECK(b[0] == (5800 & 0xff) && b[1] == (5800 >> 8) && b[4] == 0);

    uint32_t f, d;
    CHECK(hackrf_rate_params(2400000, &f, &d) && f == 2400000 && d == 1);
    CHECK(hackrf_rate_params(2048000, &f, &d) && f == 2048000 && d == 1);
    CHECK(hackrf_rate_params(20000000, &f, &d));
    CHECK(!hackrf_rate_params(1999999, &f, &d));
    CHECK(!hackrf_rate_params(20000001, &f, &d));
    hackrf_pack_rate(2400000, 1, b);
    CHECK(b[0] == 0x00 && b[1] == 0x9f && b[2] == 0x24 && b[3] == 0x00);   // 2400000 = 0x249F00
    CHECK(b[4] == 1 && b[5] == 0 && b[6] == 0 && b[7] == 0);
}

static void test_filter(void)
{
    CHECK(hackrf_baseband_bw(1750000) == 1750000);
    CHECK(hackrf_baseband_bw(1000000) == 1750000);     // below the narrowest: the narrowest
    CHECK(hackrf_baseband_bw(1800000) == 1750000);     // between: the narrower one
    CHECK(hackrf_baseband_bw(2500000) == 2500000);
    CHECK(hackrf_baseband_bw(7500000) == 7000000);
    CHECK(hackrf_baseband_bw(28000000) == 28000000);
    CHECK(hackrf_baseband_bw(40000000) == 28000000);   // above the widest: the widest
    CHECK(hackrf_baseband_bw_for_rate(2400000) == 1750000);   // 3/4 = 1.8 MHz
    CHECK(hackrf_baseband_bw_for_rate(2048000) == 1750000);
    CHECK(hackrf_baseband_bw_for_rate(10000000) == 7000000);  // 7.5 MHz
    CHECK(hackrf_baseband_bw_for_rate(20000000) == 15000000);
}

static void test_gains(void)
{
    int tab[40];
    int n = hackrf_gain_table(tab, 40);
    CHECK(n == 26 && n <= 32);
    CHECK(tab[0] == 0 && tab[1] == 40 && tab[25] == 1000);
    for (int i = 1; i < n; i++) CHECK(tab[i] > tab[i - 1]);
    CHECK(hackrf_gain_table(NULL, 0) == 26);

    // Every table step splits exactly, within the chips' limits and steps.
    for (int i = 0; i < n; i++) {
        int l, v, s;
        hackrf_gain_split(tab[i], &l, &v, &s);
        CHECK(s == tab[i]);
        CHECK(l >= 0 && l <= 40 && l % 8 == 0);
        CHECK(v >= 0 && v <= 62 && v % 2 == 0);
        CHECK(l == 40 || v < 8);                        // LNA first
    }
    int l, v, s;
    hackrf_gain_split(496, &l, &v, &s);                 // 49.6 dB: nearest step 48
    CHECK(s == 480 && l == 40 && v == 8);
    hackrf_gain_split(-10, &l, &v, &s);
    CHECK(s == 0 && l == 0 && v == 0);
    hackrf_gain_split(2000, &l, &v, &s);
    CHECK(s == 1000 && l == 40 && v == 60);
    hackrf_gain_split(20, &l, &v, &s);                  // 2 dB rounds to 4
    CHECK(s == 40 && l == 0 && v == 4);
}

static void test_convert(void)
{
    uint8_t buf[37];
    for (int i = 0; i < 37; i++) buf[i] = (uint8_t)(int8_t)(i * 7 - 128);
    uint8_t ref[37];
    for (int i = 0; i < 37; i++) ref[i] = (uint8_t)((int)(int8_t)buf[i] + 128);
    // at every alignment
    for (int off = 0; off < 4; off++) {
        uint8_t b[37];
        memcpy(b, buf, sizeof b);
        hackrf_iq_to_u8(b + off, sizeof b - (size_t)off);
        int ok = 1;
        for (int i = 0; i < off; i++) ok &= b[i] == buf[i];
        for (int i = off; i < 37; i++) ok &= b[i] == ref[i];
        CHECK(ok);
    }
    // -128 -> 0, 0 -> 128, 127 -> 255
    uint8_t e[3] = {0x80, 0x00, 0x7f};
    hackrf_iq_to_u8(e, 3);
    CHECK(e[0] == 0 && e[1] == 128 && e[2] == 255);
    hackrf_iq_to_u8(e, 0);
    uint8_t src[37], dst[37];
    memcpy(src, buf, sizeof src);
    hackrf_iq_copy_u8(dst, src, sizeof src);
    CHECK(memcmp(dst, ref, sizeof ref) == 0 && memcmp(src, buf, sizeof buf) == 0);
}

int main(void)
{
    test_ids_and_modes();
    test_payloads();
    test_filter();
    test_gains();
    test_convert();
    printf("test_hackrf: %d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
