// hackrf_proto.c - see hackrf_proto.h.
#include "hackrf_proto.h"

#include <string.h>

const char *hackrf_board_name(uint16_t vid, uint16_t pid)
{
    if (vid != HACKRF_VID) return NULL;
    switch (pid) {
        case HACKRF_PID_ONE:        return "HackRF One";
        case HACKRF_PID_JAWBREAKER: return "HackRF Jawbreaker";
        case HACKRF_PID_RAD1O:      return "rad1o";
        default:                    return NULL;
    }
}

bool hackrf_mode_allowed(int mode)
{
    return mode == HACKRF_MODE_OFF || mode == HACKRF_MODE_RECEIVE;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void hackrf_pack_freq(uint64_t hz, uint8_t out[8])
{
    put_le32(out, (uint32_t)(hz / 1000000ULL));
    put_le32(out + 4, (uint32_t)(hz % 1000000ULL));
}

bool hackrf_rate_params(uint32_t sps, uint32_t *freq_hz, uint32_t *divider)
{
    if (sps < HACKRF_RATE_MIN || sps > HACKRF_RATE_MAX) return false;
    *freq_hz = sps;
    *divider = 1;
    return true;
}

void hackrf_pack_rate(uint32_t freq_hz, uint32_t divider, uint8_t out[8])
{
    put_le32(out, freq_hz);
    put_le32(out + 4, divider);
}

static const uint32_t s_max2837_bw[] = {
    1750000, 2500000, 3500000, 5000000, 5500000, 6000000, 7000000, 8000000,
    9000000, 10000000, 12000000, 14000000, 15000000, 20000000, 24000000, 28000000,
};
#define N_BW (sizeof s_max2837_bw / sizeof s_max2837_bw[0])

uint32_t hackrf_baseband_bw(uint32_t want)
{
    size_t i = 0;
    while (i < N_BW - 1 && s_max2837_bw[i] < want) i++;
    // s_max2837_bw[i] >= want, or the widest
    if (s_max2837_bw[i] > want && i > 0) i--;
    return s_max2837_bw[i];
}

uint32_t hackrf_baseband_bw_for_rate(uint32_t sps)
{
    return hackrf_baseband_bw((uint32_t)((uint64_t)sps * 3u / 4u));
}

#define GAIN_STEP_DB   4
#define GAIN_MAX_DB  100

int hackrf_gain_table(int *tenths, int max)
{
    int n = 0;
    for (int g = 0; g <= GAIN_MAX_DB; g += GAIN_STEP_DB, n++)
        if (tenths && n < max) tenths[n] = g * 10;
    return n;
}

void hackrf_gain_split(int tenths, int *lna_db, int *vga_db, int *set_tenths)
{
    if (tenths < 0) tenths = 0;
    // nearest table step, rounded in tenths
    const int step = GAIN_STEP_DB * 10;
    int g = (tenths + step / 2) / step * GAIN_STEP_DB;
    if (g > GAIN_MAX_DB) g = GAIN_MAX_DB;
    int lna = g / 8 * 8;
    if (lna > 40) lna = 40;
    int vga = g - lna;          // even: g is a multiple of 4, lna of 8
    if (vga > 62) vga = 62;
    *lna_db = lna;
    *vga_db = vga;
    if (set_tenths) *set_tenths = (lna + vga) * 10;
}

void hackrf_iq_to_u8(uint8_t *buf, size_t len)
{
    size_t i = 0;
    // word at a time where aligned
    while (i < len && ((uintptr_t)(buf + i) & 3u)) buf[i++] ^= 0x80;
    for (; i + 4 <= len; i += 4) {
        uint32_t w;
        memcpy(&w, buf + i, 4);
        w ^= 0x80808080u;
        memcpy(buf + i, &w, 4);
    }
    for (; i < len; i++) buf[i] ^= 0x80;
}

void hackrf_iq_copy_u8(uint8_t *dst, const uint8_t *src, size_t len)
{
    // One pass: each source word is read once and written once, flipped
    // (a memcpy then an in-place flip would read and write PSRAM twice).
    size_t i = 0;
    for (; i + 8 <= len; i += 8) {
        uint64_t w;
        memcpy(&w, src + i, 8);
        w ^= 0x8080808080808080ULL;
        memcpy(dst + i, &w, 8);
    }
    for (; i < len; i++) dst[i] = src[i] ^ 0x80;
}
