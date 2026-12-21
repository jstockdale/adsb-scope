/*
 * adsb_cpr.c - see adsb_cpr.h.
 */
#include "adsb_cpr.h"

#include <math.h>

/* Latitudes at which NL falls from 59 to 58, ... from 2 to 1 (ICAO Annex 10
 * Vol IV / DO-260B: lat = acos(sqrt((1 - cos(pi/30)) / (1 - cos(2 pi/NL))))).
 * Computed with that formula; they agree with the published table. */
static const double NL_LAT[58] = {
    10.47047130,
    14.82817437,
    18.18626357,
    21.02939493,
    23.54504487,
    25.82924707,
    27.93898710,
    29.91135686,
    31.77209708,
    33.53993436,
    35.22899598,
    36.85025108,
    38.41241892,
    39.92256684,
    41.38651832,
    42.80914012,
    44.19454951,
    45.54626723,
    46.86733252,
    48.16039128,
    49.42776439,
    50.67150166,
    51.89342469,
    53.09516153,
    54.27817472,
    55.44378444,
    56.59318756,
    57.72747354,
    58.84763776,
    59.95459277,
    61.04917774,
    62.13216659,
    63.20427479,
    64.26616523,
    65.31845310,
    66.36171008,
    67.39646774,
    68.42322022,
    69.44242631,
    70.45451075,
    71.45986473,
    72.45884545,
    73.45177442,
    74.43893416,
    75.42056257,
    76.39684391,
    77.36789461,
    78.33374083,
    79.29428225,
    80.24923213,
    81.19801349,
    82.13956981,
    83.07199445,
    83.99173563,
    84.89166191,
    85.75541621,
    86.53536998,
    87.00000000
};

int adsb_cpr_nl(double lat)
{
    if (lat < 0) lat = -lat;
    for (int i = 0; i < 58; i++)
        if (lat < NL_LAT[i]) return 59 - i;
    return 1;
}

static double mod_pos(double a, double b)
{
    double r = fmod(a, b);
    return r < 0 ? r + b : r;
}

int adsb_cpr_global(int even_lat, int even_lon, int odd_lat, int odd_lon, int odd_is_latest,
                    double *out_lat, double *out_lon)
{
    const double lat_e = even_lat / 131072.0, lat_o = odd_lat / 131072.0;
    const double lon_e = even_lon / 131072.0, lon_o = odd_lon / 131072.0;

    int j = (int)floor(59 * lat_e - 60 * lat_o + 0.5);
    double rlat_e = (360.0 / 60) * (((j % 60) + 60) % 60 + lat_e);
    double rlat_o = (360.0 / 59) * (((j % 59) + 59) % 59 + lat_o);
    if (rlat_e >= 270) rlat_e -= 360;
    if (rlat_o >= 270) rlat_o -= 360;
    if (adsb_cpr_nl(rlat_e) != adsb_cpr_nl(rlat_o)) return 0;   // different zones: wait for a new pair

    const double rlat = odd_is_latest ? rlat_o : rlat_e;
    const int nl = adsb_cpr_nl(rlat);
    const int ni = odd_is_latest ? (nl - 1 > 1 ? nl - 1 : 1) : (nl > 1 ? nl : 1);
    const int m = (int)floor(lon_e * (nl - 1) - lon_o * nl + 0.5);
    double rlon = (360.0 / ni) * (((m % ni) + ni) % ni + (odd_is_latest ? lon_o : lon_e));
    if (rlon >= 180) rlon -= 360;

    *out_lat = rlat;
    *out_lon = rlon;
    return 1;
}

int adsb_cpr_local(double ref_lat, double ref_lon, int raw_lat, int raw_lon, int odd,
                   double max_nm, double *out_lat, double *out_lon)
{
    const double d_lat = odd ? (360.0 / 59.0) : (360.0 / 60.0);
    const double cprlat = raw_lat / 131072.0, cprlon = raw_lon / 131072.0;

    const int j = (int)floor(ref_lat / d_lat) +
                  (int)floor(0.5 + mod_pos(ref_lat, d_lat) / d_lat - cprlat);
    const double rlat = d_lat * (j + cprlat);
    if (rlat < -90 || rlat > 90) return 0;

    const int nl = adsb_cpr_nl(rlat);
    const int ni = odd ? (nl - 1 > 1 ? nl - 1 : 1) : (nl > 1 ? nl : 1);
    const double d_lon = 360.0 / ni;
    const int m = (int)floor(ref_lon / d_lon) +
                  (int)floor(0.5 + mod_pos(ref_lon, d_lon) / d_lon - cprlon);
    double rlon = d_lon * (m + cprlon);
    if (rlon >= 180) rlon -= 360;
    if (rlon < -180) rlon += 360;

    // A local decode is only right within half a zone of the reference;
    // results further than max_nm from it are refused.
    const double dlat = rlat - ref_lat;
    const double dlon = (rlon - ref_lon) * cos(ref_lat * M_PI / 180.0);
    if (sqrt(dlat * dlat + dlon * dlon) * 60.0 > max_nm) return 0;

    *out_lat = rlat;
    *out_lon = rlon;
    return 1;
}
