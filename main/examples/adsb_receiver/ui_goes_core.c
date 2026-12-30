// ui_goes_core.c - see ui_goes_core.h.
#include "ui_goes_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static inline uint16_t rgb888_to_565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                      ((uint16_t)(g >> 2) << 5)  |
                      (uint16_t)(b >> 3));
}

ui_goes_vit_band_t ui_goes_vit_band(uint16_t vit_avg)
{
    if (vit_avg <= 100u)  return UI_GOES_VIT_SOLID;
    if (vit_avg <= 400u)  return UI_GOES_VIT_FRAGILE;
    if (vit_avg <= 1000u) return UI_GOES_VIT_EDGE;
    return UI_GOES_VIT_NOSIG;
}

uint32_t ui_goes_vit_color_hex(uint16_t vit_avg)
{
    switch (ui_goes_vit_band(vit_avg)) {
        case UI_GOES_VIT_SOLID:   return 0x22C55Eu;  // green
        case UI_GOES_VIT_FRAGILE: return 0xEAB308u;  // yellow
        case UI_GOES_VIT_EDGE:    return 0xF97316u;  // orange
        case UI_GOES_VIT_NOSIG:
        default:                  return 0xEF4444u;  // red
    }
}

const char *ui_goes_vit_label(uint16_t vit_avg)
{
    switch (ui_goes_vit_band(vit_avg)) {
        case UI_GOES_VIT_SOLID:   return "SOLID LOCK";
        case UI_GOES_VIT_FRAGILE: return "FRAGILE";
        case UI_GOES_VIT_EDGE:    return "DISH EDGE";
        case UI_GOES_VIT_NOSIG:
        default:                  return "NO SIGNAL";
    }
}

int ui_goes_snr_pct(float snr_db)
{
    if (snr_db <= 0.0f)  return 0;
    if (snr_db >= 12.0f) return 100;
    return (int)(snr_db * (100.0f / 12.0f) + 0.5f);
}

uint16_t ui_goes_ir_color_rgb565(uint8_t val, ui_goes_palette_t pal)
{
    if (pal == UI_GOES_PAL_GRAY) {
        return rgb888_to_565(val, val, val);
    }

    // Enhanced IR (NOAA BD-inspired): warm surface/ocean stays dark slate/gray,
    // mid-level clouds ramp blue->cyan->yellow, coldest convective tops glow
    // orange->red->white.
    uint8_t r, g, b;
    if (val < 120u) {
        uint8_t v = (uint8_t)(val * 110u / 120u);
        r = (uint8_t)(v * 8u / 10u);
        g = (uint8_t)(v * 9u / 10u);
        b = v;
    } else if (val < 165u) {
        uint8_t t = (uint8_t)((val - 120u) * 255u / 45u);
        r = 16u;
        g = (uint8_t)(90u + (t * 140u) / 255u);
        b = (uint8_t)(180u + (t * 75u) / 255u);
    } else if (val < 205u) {
        uint8_t t = (uint8_t)((val - 165u) * 255u / 40u);
        r = (uint8_t)(32u + (t * 223u) / 255u);
        g = 230u;
        b = (uint8_t)(240u - (t * 200u) / 255u);
    } else if (val < 238u) {
        uint8_t t = (uint8_t)((val - 205u) * 255u / 33u);
        r = 255u;
        g = (uint8_t)(220u - (t * 180u) / 255u);
        b = 30u;
    } else {
        uint8_t t = (uint8_t)((val - 238u) * 255u / 17u);
        r = 255u;
        g = (uint8_t)(40u + (t * 215u) / 255u);
        b = (uint8_t)(40u + (t * 215u) / 255u);
    }
    return rgb888_to_565(r, g, b);
}

const char *ui_goes_band_name(ui_goes_band_t band)
{
    switch (band) {
        case UI_GOES_BAND_B02: return "B02 Vis";
        case UI_GOES_BAND_B08: return "B08 WV";
        case UI_GOES_BAND_B13:
        default:               return "B13 IR";
    }
}

const char *ui_goes_band_meta(ui_goes_band_t band)
{
    switch (band) {
        case UI_GOES_BAND_B02:
            return "GOES-18 Full Disk  |  Band 2 Red Vis (0.64 um)\nObs: 2026-12-30 18:00Z  |  VCID 2  |  DEMO";
        case UI_GOES_BAND_B08:
            return "GOES-18 Full Disk  |  Band 8 Water Vapor (6.2 um)\nObs: 2026-12-30 18:00Z  |  VCID 8  |  DEMO";
        case UI_GOES_BAND_B13:
        default:
            return "GOES-18 Full Disk  |  Band 13 Clean IR (10.3 um)\nObs: 2026-12-30 18:00Z  |  VCID 13  |  DEMO";
    }
}

const char *ui_goes_palette_name(ui_goes_palette_t pal)
{
    return (pal == UI_GOES_PAL_ENHANCED) ? "Enhanced IR" : "Grayscale";
}

static inline uint32_t xorshift32(uint32_t *s)
{
    uint32_t x = *s ? *s : 0xA341316Cu;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static inline void put_px(uint16_t *buf, int w, int h, int stride, int x, int y, uint16_t c)
{
    if (x >= 0 && x < w && y >= 0 && y < h)
        buf[y * stride + x] = c;
}

void ui_goes_render_constellation(uint16_t *rgb565, int w, int h, int stride_px,
                                  const ui_goes_snap_t *snap, uint32_t seed)
{
    if (!rgb565 || w <= 4 || h <= 4 || stride_px < w)
        return;

    const uint16_t bg   = rgb888_to_565(8, 18, 30);
    const uint16_t axis = rgb888_to_565(34, 62, 92);
    const uint16_t ring = rgb888_to_565(22, 44, 66);

    for (int y = 0; y < h; y++) {
        uint16_t *row = rgb565 + y * stride_px;
        for (int x = 0; x < w; x++)
            row[x] = bg;
    }

    const int cx = w / 2;
    const int cy = h / 2;
    const int r_ref = (w < h ? w : h) * 32 / 100;

    // Crosshair I/Q axes
    for (int x = 2; x < w - 2; x++)
        put_px(rgb565, w, h, stride_px, x, cy, axis);
    for (int y = 2; y < h - 2; y++)
        put_px(rgb565, w, h, stride_px, cx, y, axis);

    // Subtle unit circle reference ring
    const int r2_lo = (r_ref - 1) * (r_ref - 1);
    const int r2_hi = (r_ref + 1) * (r_ref + 1);
    for (int dy = -r_ref - 1; dy <= r_ref + 1; dy++) {
        for (int dx = -r_ref - 1; dx <= r_ref + 1; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 >= r2_lo && d2 <= r2_hi)
                put_px(rgb565, w, h, stride_px, cx + dx, cy + dy, ring);
        }
    }

    // Determine scatter radius from lock & SNR
    bool locked = snap ? snap->locked : false;
    float snr = snap ? snap->snr_db : 0.0f;
    if (snr < 0.0f) snr = 0.0f;
    if (snr > 12.0f) snr = 12.0f;

    uint32_t dot_hex = snap ? ui_goes_vit_color_hex(snap->vit_avg) : 0xEF4444u;
    uint16_t dot_c = rgb888_to_565((uint8_t)((dot_hex >> 16) & 0xFFu),
                                   (uint8_t)((dot_hex >> 8) & 0xFFu),
                                   (uint8_t)(dot_hex & 0xFFu));

    uint32_t rng = seed ^ 0x51A7F00Du;
    const int n_pts = 96;
    const float sigma = locked
        ? (float)r_ref * (0.48f - 0.028f * snr)  // tighter at higher SNR
        : (float)r_ref * 0.62f;

    for (int i = 0; i < n_pts; i++) {
        // Sum of 4 uniforms -> approximate Gaussian in [-2, +2]
        int g1 = 0, g2 = 0;
        for (int k = 0; k < 4; k++) {
            uint32_t u = xorshift32(&rng);
            g1 += (int)(u & 0xFFu) - 128;
            g2 += (int)((u >> 8) & 0xFFu) - 128;
        }
        float nx = (float)g1 / 256.0f;
        float ny = (float)g2 / 256.0f;

        float px, py;
        if (locked) {
            float sign = (i & 1) ? 1.0f : -1.0f;
            px = (float)cx + sign * (float)r_ref + nx * sigma;
            py = (float)cy + ny * sigma;
        } else {
            // Unlocked: rotating phase ring with noise
            float ang = (float)i * (6.2831853f / (float)n_pts) + (float)(seed & 31u) * 0.2f;
            px = (float)cx + cosf(ang) * (float)r_ref * 0.85f + nx * sigma * 0.6f;
            py = (float)cy + sinf(ang) * (float)r_ref * 0.85f + ny * sigma * 0.6f;
        }

        int ix = (int)(px + 0.5f);
        int iy = (int)(py + 0.5f);
        put_px(rgb565, w, h, stride_px, ix, iy, dot_c);
        put_px(rgb565, w, h, stride_px, ix + 1, iy, dot_c);
        put_px(rgb565, w, h, stride_px, ix, iy + 1, dot_c);
        put_px(rgb565, w, h, stride_px, ix + 1, iy + 1, dot_c);
    }
}

void ui_goes_render_demo_disk(uint16_t *rgb565, int w, int h, int stride_px,
                              ui_goes_band_t band, ui_goes_palette_t pal)
{
    if (!rgb565 || w <= 8 || h <= 8 || stride_px < w)
        return;

    const uint16_t space_c = rgb888_to_565(4, 8, 16);
    const uint16_t limb_c  = rgb888_to_565(30, 90, 140);
    const uint16_t grid_c  = rgb888_to_565(38, 66, 92);

    const float cx = (float)(w - 1) * 0.5f;
    const float cy = (float)(h - 1) * 0.5f;
    const float R  = (float)(w < h ? w : h) * 0.455f;
    const float invR = 1.0f / R;

    for (int y = 0; y < h; y++) {
        uint16_t *row = rgb565 + y * stride_px;
        float ny = ((float)y - cy) * invR;
        float ny2 = ny * ny;

        for (int x = 0; x < w; x++) {
            float nx = ((float)x - cx) * invR;
            float r2 = nx * nx + ny2;

            if (r2 > 1.035f) {
                row[x] = space_c;
                continue;
            }
            if (r2 > 1.0f) {
                row[x] = limb_c;
                continue;
            }

            float nz = sqrtf(1.0f - r2);
            // Spherical coordinates (approximate GOES-18 geostationary projection)
            float lat = asinf(ny);                   // -pi/2 .. +pi/2
            float lon = atan2f(nx, nz);              // -pi/2 .. +pi/2

            // Subtle lat/lon graticule every 30 deg
            float lat_deg = lat * 57.29578f;
            float lon_deg = lon * 57.29578f;
            bool on_grid = (fabsf(fmodf(lat_deg + 90.0f, 30.0f)) < 0.7f) ||
                           (fabsf(fmodf(lon_deg + 90.0f, 30.0f)) < 0.7f);

            // Synthetic planetary cloud & IR structure (band-dependent)
            float swirl = sinf(lon * 4.2f + sinf(lat * 3.5f) * 1.4f) *
                          cosf(lat * 3.8f - 0.4f);
            float jet   = cosf(lat * 7.5f + sinf(lon * 3.0f) * 0.8f) * 0.45f;
            float itcz  = expf(-((lat - 0.14f) * (lat - 0.14f)) * 28.0f) *
                          (0.65f + 0.35f * sinf(lon * 8.0f + 0.7f));
            // Pacific storm vortex near mid-latitude NE Pacific
            float dxv = lon - 0.28f, dyv = lat + 0.55f;
            float vr = sqrtf(dxv * dxv + dyv * dyv);
            float vang = atan2f(dyv, dxv);
            float vortex = expf(-vr * vr * 16.0f) *
                           (0.55f + 0.45f * sinf(vang * 2.0f + vr * 14.0f));

            float val_f;
            if (band == UI_GOES_BAND_B02) {
                // Red Visible: sunlit western terminator + bright clouds over dark ocean
                float sun = 0.25f + 0.75f * fmaxf(0.0f, nz * 0.88f + nx * 0.32f - ny * 0.15f);
                float cloud = fmaxf(0.0f, 0.30f + 0.40f * swirl + 0.25f * jet + 0.55f * itcz + 0.70f * vortex);
                val_f = sun * (0.14f + 0.86f * fminf(1.0f, cloud));
            } else if (band == UI_GOES_BAND_B08) {
                // Water Vapor: smooth upper-tropospheric moisture filaments
                float wv = 0.46f + 0.26f * swirl + 0.20f * jet + 0.32f * itcz + 0.35f * vortex;
                val_f = wv * (0.85f + 0.15f * nz);
            } else {
                // Band 13 Clean IR: warm surface low, cold high cloud tops bright
                float ir = 0.32f + 0.30f * swirl + 0.18f * jet + 0.45f * itcz + 0.62f * vortex;
                val_f = ir * (0.88f + 0.12f * nz);
            }

            if (val_f < 0.0f) val_f = 0.0f;
            if (val_f > 1.0f) val_f = 1.0f;
            uint8_t v = (uint8_t)(val_f * 255.0f + 0.5f);

            row[x] = on_grid ? grid_c : ui_goes_ir_color_rgb565(v, pal);
        }
    }
}

void ui_goes_demo_snapshot(uint32_t tick, ui_goes_snap_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    out->live = false;
    out->scid = 18;
    snprintf(out->satellite, sizeof(out->satellite), "GOES-18 (West)");

    // Cycle smoothly through realistic dish-aiming stages every 40 ticks (10 s at 4 Hz):
    //   0..5   : off-satellite / searching (red)
    //   6..11  : dish edge (orange)
    //   12..17 : locked, fragile (yellow)
    //   18..39 : solid lock (green, ~7.4 dB SNR, vit_avg ~38..52)
    uint32_t phase = tick % 40u;
    if (phase < 6u) {
        out->locked = false;
        out->snr_db = 0.8f + 0.15f * (float)phase;
        out->vit_avg = (uint16_t)(1980u - phase * 60u);
        out->cadu_per_sec = 0.0f;
        out->rs_ok = 0;
        out->rs_fail = 12u + phase;
        out->freq_offset_hz = -1420 + (int32_t)(phase * 90u);
        snprintf(out->last_product, sizeof(out->last_product), "Searching ASM 0x1ACFFC1D...");
    } else if (phase < 12u) {
        uint32_t k = phase - 6u;
        out->locked = false;
        out->snr_db = 2.4f + 0.3f * (float)k;
        out->vit_avg = (uint16_t)(920u - k * 75u);
        out->cadu_per_sec = 18.0f + 5.0f * (float)k;
        out->rs_ok = 40u + k * 15u;
        out->rs_fail = 18u + k * 2u;
        out->freq_offset_hz = -640 + (int32_t)(k * 60u);
        snprintf(out->last_product, sizeof(out->last_product), "EMWIN_P2_SFO_20261230.txt");
    } else if (phase < 18u) {
        uint32_t k = phase - 12u;
        out->locked = true;
        out->snr_db = 4.6f + 0.35f * (float)k;
        out->vit_avg = (uint16_t)(340u - k * 35u);
        out->cadu_per_sec = 54.2f + 0.4f * (float)k;
        out->rs_ok = 420u + k * 55u;
        out->rs_fail = 2u;
        out->freq_offset_hz = -320 + (int32_t)(k * 12u);
        snprintf(out->last_product, sizeof(out->last_product), "OR_ABI-L2-FD-B13_1800Z.lrit");
    } else {
        uint32_t k = phase - 18u;
        out->locked = true;
        out->snr_db = 7.2f + 0.25f * sinf((float)k * 0.45f);
        out->vit_avg = (uint16_t)(42 + (int)(8.0f * cosf((float)k * 0.5f)));
        out->cadu_per_sec = 56.6f;
        out->rs_ok = 12450u + tick * 14u;
        out->rs_fail = 0;
        out->freq_offset_hz = -285 + (int32_t)(12.0f * sinf((float)k * 0.3f));
        snprintf(out->last_product, sizeof(out->last_product), "OR_ABI-L2-FD-B13_1800Z.lrit");
    }

    out->gain_tenths = 420;  // 42.0 dB (E4000 max)
    out->products_rx = 24u + (tick / 20u);
}

static const ui_goes_emwin_item_t kDemoEmwin[] = {
    {
        20, 1, "18:42Z",
        "GALE WARNING — COASTAL WATERS PZZ545",
        "NWS Monterey CA: NW winds 25 to 35 kt with gusts to 42 kt and combined seas 11 to 14 ft through 09Z."
    },
    {
        20, 1, "18:35Z",
        "SIGMET TANGO 4 — MODERATE TURBULENCE",
        "Aviation Weather Center: Occasional moderate turbulence FL240 to FL380 over N California & coastal Oregon."
    },
    {
        22, 2, "18:18Z",
        "AREA FORECAST DISCUSSION — KMTR",
        "Upper-level trough approaching 130W on GOES-18 Band 8 WV imagery; coastal rain spreading inland after 03Z."
    },
    {
        22, 3, "18:02Z",
        "GOES-18 FULL DISK B13 COMPLETE",
        "ABI Band 13 Clean IR (10.3 um) segment 10/10 verified (0 RS failures). Queued for goesview index."
    },
    {
        0, 3, "17:45Z",
        "NOAA HRIT/EMWIN ADMIN SCHEDULE",
        "Nominal GOES-18 West L-band broadcast on 1694.100 MHz (927.27 ksym/s BPSK). Next mesoscale scan at 18:15Z."
    },
};

size_t ui_goes_demo_emwin_count(void)
{
    return sizeof(kDemoEmwin) / sizeof(kDemoEmwin[0]);
}

const ui_goes_emwin_item_t *ui_goes_demo_emwin_get(size_t idx)
{
    if (idx >= ui_goes_demo_emwin_count())
        return NULL;
    return &kDemoEmwin[idx];
}

int ui_goes_format_telemetry(const ui_goes_snap_t *snap, char *buf, size_t buf_sz)
{
    if (!buf || buf_sz == 0)
        return 0;
    if (!snap) {
        buf[0] = '\0';
        return 0;
    }

    int g = snap->gain_tenths < 0 ? -snap->gain_tenths : snap->gain_tenths;
    int n = snprintf(buf, buf_sz,
        "Satellite: %s\n"
        "Freq: 1694.100 MHz   Offset: %+ld Hz\n"
        "CADU/s: %.1f / 56.6   Gain: %s%d.%d dB\n"
        "RS OK: %lu   RS Fail: %lu   Files: %lu\n"
        "Last: %s",
        snap->satellite[0] ? snap->satellite : "GOES-18",
        (long)snap->freq_offset_hz,
        (double)snap->cadu_per_sec,
        snap->gain_tenths < 0 ? "-" : "", g / 10, g % 10,
        (unsigned long)snap->rs_ok,
        (unsigned long)snap->rs_fail,
        (unsigned long)snap->products_rx,
        snap->last_product[0] ? snap->last_product : "none");
    if (n < 0) return 0;
    if ((size_t)n >= buf_sz) return (int)(buf_sz - 1);
    return n;
}
