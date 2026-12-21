/*
 * adsb_cpr.h - Compact Position Reporting (airborne), pure C.
 *
 * The position decoding that class_driver.c does for DF17 airborne position
 * messages, in a form harness/fields/test_fields.c runs on a PC.
 *   adsb_cpr_nl()      number of longitude zones at a latitude (from the
 *                      table of transition latitudes, not acos/pow: exact
 *                      at the boundaries, defined at and above 87 deg, and
 *                      cheap on a processor without double-precision FPU)
 *   adsb_cpr_global()  position from an even and an odd frame
 *   adsb_cpr_local()   position from one frame and a nearby reference
 * Raw latitude and longitude are the 17-bit fields of the message.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int adsb_cpr_nl(double lat);

/* odd_is_latest: the odd frame is the newer one (its position is returned).
 * Returns 1, or 0 when the two frames are in different latitude zones. */
int adsb_cpr_global(int even_lat, int even_lon, int odd_lat, int odd_lon, int odd_is_latest,
                    double *lat, double *lon);

/* odd: this frame is an odd one. Returns 1, or 0 when the result lies more
 * than max_nm from the reference (or outside -90..90). */
int adsb_cpr_local(double ref_lat, double ref_lon, int raw_lat, int raw_lon, int odd,
                   double max_nm, double *lat, double *lon);

#ifdef __cplusplus
}
#endif
