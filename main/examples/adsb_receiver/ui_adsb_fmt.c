// ui_adsb_fmt.c - see ui_adsb_fmt.h.
#include "ui_adsb_fmt.h"
#include "adsb_fmt.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

_Static_assert(UI_ADSB_LIST_BUF_SIZE - 80 > (UI_ADSB_MAX_AIRCRAFT - 1) * UI_ADSB_LIST_ROW_LEN,
               "UI ADS-B aircraft list buffer too small");

static int row_cmp(const ui_aircraft_t *a, const ui_aircraft_t *b, ui_adsb_sort_col_t col)
{
    switch (col) {
        case UI_ADSB_SORT_ICAO: return (int)(a->icao > b->icao) - (int)(a->icao < b->icao);
        case UI_ADSB_SORT_CALL: return strcmp(a->callsign, b->callsign);
        case UI_ADSB_SORT_ALT:  return (a->altitude > b->altitude) - (a->altitude < b->altitude);
        case UI_ADSB_SORT_SPD:  return (a->speed > b->speed) - (a->speed < b->speed);
        case UI_ADSB_SORT_HDG:  return (a->heading > b->heading) - (a->heading < b->heading);
        case UI_ADSB_SORT_DIST:
        default:                return (a->dist_km > b->dist_km) - (a->dist_km < b->dist_km);
    }
}

static size_t appendf(char *buf, size_t buf_sz, size_t pos, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static size_t appendf(char *buf, size_t buf_sz, size_t pos, const char *fmt, ...)
{
    if (pos + 1 >= buf_sz)
        return pos;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + pos, buf_sz - pos, fmt, ap);
    va_end(ap);
    if (n <= 0)
        return pos;
    if ((size_t)n >= buf_sz - pos)
        return buf_sz - 1;
    return pos + (size_t)n;
}

int ui_adsb_sort_indices(const ui_adsb_snap_t *snap,
                         ui_adsb_sort_col_t col, bool ascending,
                         uint16_t *order, int max_order)
{
    if (!snap || !order || max_order <= 0)
        return 0;

    int count = snap->count;
    if (count > UI_ADSB_MAX_AIRCRAFT)
        count = UI_ADSB_MAX_AIRCRAFT;
    if (count > max_order)
        count = max_order;

    // Stable insertion sort matching the original class_driver.c order.
    for (int i = 0; i < count; i++) {
        int j = i - 1;
        while (j >= 0) {
            int cmp = row_cmp(&snap->aircraft[order[j]], &snap->aircraft[i], col);
            if (!ascending)
                cmp = -cmp;
            if (cmp <= 0)
                break;
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = (uint16_t)i;
    }

    return count;
}

int ui_adsb_format_list(const ui_adsb_snap_t *snap,
                        ui_adsb_sort_col_t col, bool ascending,
                        char *buf, size_t buf_sz)
{
    if (!buf || buf_sz == 0)
        return 0;

    buf[0] = '\0';

    if (!snap || !snap->initialized) {
        appendf(buf, buf_sz, 0, "Not initialized");
        return 0;
    }

    if (snap->count == 0) {
        appendf(buf, buf_sz, 0, "No aircraft");
        return 0;
    }

    uint16_t order[UI_ADSB_MAX_AIRCRAFT];
    int count = ui_adsb_sort_indices(snap, col, ascending, order, UI_ADSB_MAX_AIRCRAFT);

    size_t pos = 0;
    int written = 0;

    for (int e = 0; e < count && pos + 80 < buf_sz; e++) {
        const ui_aircraft_t *ac = &snap->aircraft[order[e]];

        char call[9] = "--------";
        if (ac->callsign[0]) {
            snprintf(call, sizeof(call), "%-8.8s", ac->callsign);
        }

        char dist_str[12] = "   --";
        if (snap->rx_fix_valid && ac->has_position && ac->dist_km < 1e8f) {
            adsb_put_fixed_f(dist_str, sizeof(dist_str), ac->dist_km * 0.539957f, 1, 5, ' ');
        }

        char alt_str[12] = "  ----";
        if (ac->altitude != 0) {
            snprintf(alt_str, sizeof(alt_str), "%6d", (int)ac->altitude);
        }

        char spd_str[12] = " ---";
        if (ac->speed > 0) {
            snprintf(spd_str, sizeof(spd_str), "%4d", (int)ac->speed);
        }

        char hdg_str[12] = "---";
        if (ac->has_heading) {
            snprintf(hdg_str, sizeof(hdg_str), "%3d", (int)ac->heading);
        }

        pos = appendf(buf, buf_sz, pos, "%06lX %-8s%s %s %s %s\n",
                      (unsigned long)ac->icao, call, alt_str, spd_str, hdg_str, dist_str);
        written++;
    }

    return written;
}

int ui_adsb_format_stats(const ui_adsb_snap_t *snap,
                         bool has_utc, int utc_h, int utc_m, int utc_s,
                         char *buf, size_t buf_sz)
{
    if (!buf || buf_sz == 0)
        return 0;

    buf[0] = '\0';

    if (!snap) {
        return (int)appendf(buf, buf_sz, 0, "Waiting for data...");
    }

    size_t pos = 0;

    if (snap->rtlsdr_error) {
        pos = appendf(buf, buf_sz, pos, "RTL-SDR: ERROR (buffer alloc failed)");
    } else {
        pos = appendf(buf, buf_sz, pos, "RTL-SDR: %s",
                      snap->rtlsdr_connected ? "connected" : "disconnected");
    }

    if (snap->rtlsdr_connected) {
        pos = appendf(buf, buf_sz, pos, "   %.1f msg/s", (double)snap->msg_rate);
    }

    pos = appendf(buf, buf_sz, pos, "\nAircraft: %d   Messages: %lu",
                  (int)snap->active_aircraft, (unsigned long)snap->total_messages);

    pos = appendf(buf, buf_sz, pos, "\nDF18: %lu  (%lu/min)",
                  (unsigned long)snap->df18_total, (unsigned long)snap->df18_last_min);

    if (snap->rx_fix_valid) {
        pos = appendf(buf, buf_sz, pos, "\nGPS: %.4f, %.4f (%d sats)",
                      snap->rx_lat, snap->rx_lon, (int)snap->rx_sats);
    } else {
        pos = appendf(buf, buf_sz, pos, "\nGPS: searching...");
    }

    if (snap->nearest_icao) {
        pos = appendf(buf, buf_sz, pos, "\nNearest: %06lX %s  %.1fnm  %dft",
                      (unsigned long)snap->nearest_icao,
                      snap->nearest_callsign[0] ? snap->nearest_callsign : "----",
                      (double)snap->nearest_dist_nm, (int)snap->nearest_alt);
    }

    if (has_utc) {
        pos = appendf(buf, buf_sz, pos, "\nUTC: %02d:%02d:%02d",
                      utc_h, utc_m, utc_s);
    }

    return (int)pos;
}
