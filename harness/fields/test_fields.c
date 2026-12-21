/*
 * test_fields - what the decoder makes of a frame: the fields, not only the
 * bits. mode_s_decode() and adsb_cpr.c (the firmware's own files) against
 * published examples and against frames built here with a valid CRC.
 *
 * Published examples: Junzi Sun, "The 1090 Megahertz Riddle" (2nd ed.),
 * identification, airborne position (global and local CPR) and airborne
 * velocity (subtypes 1 and 3).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mode-s.h"
#include "adsb_cpr.h"

static int checks, failed;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failed++; \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void unhex(const char *s, unsigned char *out)
{
    for (int i = 0; s[2 * i] && s[2 * i + 1]; i++) {
        unsigned v;
        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (unsigned char)v;
    }
}

static void decode_hex(mode_s_t *st, const char *hex, struct mode_s_msg *mm)
{
    unsigned char msg[MODE_S_LONG_MSG_BYTES] = {0};
    unhex(hex, msg);
    mode_s_decode(st, mm, msg);
}

/* A 112-bit frame with this first byte, address and 7-byte ME field, and
 * the parity it needs. */
static void build(unsigned char df_ca, unsigned addr, const unsigned char me[7], unsigned char out[14])
{
    out[0] = df_ca;
    out[1] = (unsigned char)(addr >> 16);
    out[2] = (unsigned char)(addr >> 8);
    out[3] = (unsigned char)addr;
    memcpy(out + 4, me, 7);
    uint32_t crc = mode_s_checksum(out, 112);
    out[11] = (unsigned char)(crc >> 16);
    out[12] = (unsigned char)(crc >> 8);
    out[13] = (unsigned char)crc;
}

/* ME of an airborne velocity message, subtype 1 or 2, with raw component values. */
static void velocity_me(int sub, int ew_dir, int ew_raw, int ns_dir, int ns_raw, unsigned char me[7])
{
    unsigned long long v = 0;   /* 56 bits, MSB first */
    v |= 19ULL << 51;           /* type code */
    v |= (unsigned long long)sub << 48;
    v |= (unsigned long long)ew_dir << 42;
    v |= (unsigned long long)ew_raw << 32;
    v |= (unsigned long long)ns_dir << 31;
    v |= (unsigned long long)ns_raw << 21;
    for (int i = 0; i < 7; i++)
        me[i] = (unsigned char)(v >> (48 - 8 * i));
}

static double nl_formula(double lat)
{
    double a = 1 - cos(M_PI / 30.0), c = cos(M_PI / 180.0 * lat);
    double x = 1 - a / (c * c);
    if (x < -1) return 1;            /* above 87 deg the formula has no zone boundary left */
    return floor(2 * M_PI / acos(x));
}

int main(void)
{
    static mode_s_t st;
    struct mode_s_msg mm;
    mode_s_init(&st);

    /* ---- identification ---- */
    decode_hex(&st, "8D4840D6202CC371C32CE0576098", &mm);
    CHECK(mm.crcok && mm.msgtype == 17 && mm.metype == 4, "ident: DF17 TC4 crc ok");
    CHECK(strcmp(mm.flight, "KLM1023 ") == 0, "ident: callsign '%s'", mm.flight);

    /* ---- airborne velocity, subtype 1 (ground speed) ---- */
    decode_hex(&st, "8D485020994409940838175B284F", &mm);
    CHECK(mm.crcok && mm.metype == 19 && mm.mesub == 1, "velocity st1: DF17 TC19 sub1");
    CHECK(mm.velocity == 159, "velocity st1: %d kt, want 159 (159.20)", mm.velocity);
    CHECK(mm.heading == 183, "velocity st1: track %d, want 183 (182.88)", mm.heading);
    CHECK(mm.vert_rate_sign == 1 && (mm.vert_rate - 1) * 64 == 832, "velocity st1: vertical rate");

    /* ---- airborne velocity, subtype 3 (airspeed and heading) ---- */
    decode_hex(&st, "8DA05F219B06B6AF189400CBC33F", &mm);
    CHECK(mm.crcok && mm.metype == 19 && mm.mesub == 3, "velocity st3: DF17 TC19 sub3");
    CHECK(mm.heading_is_valid && mm.heading == 244, "velocity st3: heading %d, want 244 (243.98)", mm.heading);

    /* ---- built frames: speed + 1 encoding, supersonic, missing component ---- */
    {
        unsigned char me[7], f[14];
        velocity_me(1, 0, 101, 0, 1, me);            /* 100 kt east, 0 kt north */
        build(0x8D, 0xABCDEF, me, f);
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && mm.velocity == 100 && mm.heading == 90, "built st1: %d kt %d deg, want 100 kt 90", mm.velocity, mm.heading);

        velocity_me(1, 1, 1, 1, 301, me);            /* 0 kt west, 300 kt south */
        build(0x8D, 0xABCDEF, me, f);
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && mm.velocity == 300 && mm.heading == 180, "built st1 south: %d kt %d deg", mm.velocity, mm.heading);

        velocity_me(1, 0, 1, 0, 101, me);            /* due north: track 0 */
        build(0x8D, 0xABCDEF, me, f);
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && mm.velocity == 100 && mm.heading == 0 && mm.heading_is_valid, "built st1 north: %d kt %d deg", mm.velocity, mm.heading);

        velocity_me(2, 0, 101, 0, 1, me);            /* supersonic: 4 kt steps -> 400 kt */
        build(0x8D, 0xABCDEF, me, f);
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && mm.velocity == 400, "built st2: %d kt, want 400", mm.velocity);

        velocity_me(1, 0, 0, 0, 201, me);            /* east-west not available */
        build(0x8D, 0xABCDEF, me, f);
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && mm.velocity == 0, "built st1, a component missing: velocity %d, want 0 (unknown)", mm.velocity);
    }

    /* ---- airborne position: altitude, CPR flags, global and local decode ---- */
    struct mode_s_msg ev, od;
    decode_hex(&st, "8D40621D58C382D690C8AC2863A7", &ev);   /* even, the newer */
    decode_hex(&st, "8D40621D58C386435CC412692AD6", &od);   /* odd */
    CHECK(ev.crcok && od.crcok && ev.metype == 11, "position: DF17 TC11 crc ok");
    CHECK(!ev.fflag && od.fflag, "position: even/odd flags");
    CHECK(ev.altitude == 38000, "position: altitude %d, want 38000", ev.altitude);
    {
        double lat, lon;
        int ok = adsb_cpr_global(ev.raw_latitude, ev.raw_longitude, od.raw_latitude, od.raw_longitude, 0, &lat, &lon);
        CHECK(ok && fabs(lat - 52.25720214843750) < 1e-9 && fabs(lon - 3.91937255859375) < 1e-9,
              "global CPR: %.10f %.10f", lat, lon);
        ok = adsb_cpr_local(52.258, 3.918, ev.raw_latitude, ev.raw_longitude, 0, 50.0, &lat, &lon);
        CHECK(ok && fabs(lat - 52.25720214843750) < 1e-9 && fabs(lon - 3.91937255859375) < 1e-9,
              "local CPR: %.10f %.10f", lat, lon);
        ok = adsb_cpr_local(53.5, 3.918, ev.raw_latitude, ev.raw_longitude, 0, 50.0, &lat, &lon);
        CHECK(!ok, "local CPR: a reference 75 nm away is refused");
    }

    /* ---- NL: the table against the formula, and at the poles ---- */
    {
        int bad = 0;
        for (double lat = 0; lat < 87.0; lat += 0.0137) {
            int t = adsb_cpr_nl(lat), f = (int)nl_formula(lat);
            if (lat == 0) f = 59;
            if (t != f && fabs(nl_formula(lat + 1e-6) - nl_formula(lat - 1e-6)) == 0) bad++;   /* ignore points on a boundary */
            if (adsb_cpr_nl(-lat) != t) bad++;
        }
        CHECK(bad == 0, "NL: table and formula disagree at %d latitudes", bad);
        CHECK(adsb_cpr_nl(0) == 59 && adsb_cpr_nl(10.47) == 59 && adsb_cpr_nl(10.48) == 58, "NL near the equator");
        CHECK(adsb_cpr_nl(86.9) == 2 && adsb_cpr_nl(87.5) == 1 && adsb_cpr_nl(89.99) == 1 && adsb_cpr_nl(-88) == 1,
              "NL at the poles: %d %d %d %d", adsb_cpr_nl(86.9), adsb_cpr_nl(87.5), adsb_cpr_nl(89.99), adsb_cpr_nl(-88));
    }

    /* ---- known-address cache: DF17 and DF18 CF0 vouch, other DF18 do not ---- */
    {
        unsigned char me[7] = {0x20, 0x2C, 0xC3, 0x71, 0xC3, 0x2C, 0xE0}, f[14];
        build((unsigned char)(18 << 3 | 5), 0x7A0001, me, f);      /* DF18 CF5: TIS-B, non-ICAO address */
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && mm.msgtype == 18 && !icao_addr_was_recently_seen(&st, 0x7A0001), "DF18 CF5 address not cached");
        build((unsigned char)(18 << 3 | 1), 0x7A0002, me, f);      /* DF18 CF1: anonymous address */
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && !icao_addr_was_recently_seen(&st, 0x7A0002), "DF18 CF1 address not cached");
        build((unsigned char)(18 << 3 | 0), 0x7A0003, me, f);      /* DF18 CF0: ICAO address */
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && icao_addr_was_recently_seen(&st, 0x7A0003), "DF18 CF0 address cached");
        build((unsigned char)(17 << 3 | 5), 0x7A0004, me, f);      /* DF17 */
        mode_s_decode(&st, &mm, f);
        CHECK(mm.crcok && icao_addr_was_recently_seen(&st, 0x7A0004), "DF17 address cached");
    }

    printf("test_fields: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
