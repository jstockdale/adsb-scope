// sdr_logic.h - decisions the dongle code makes, kept free of ESP-IDF so the
// host harness can test them (harness/test_sdr_logic.c, run by `make check`).
//
//   usb_enum_watch_step()  one second of the USB enumeration watch (main.cpp):
//                          when to restart the USB host for a device that
//                          attached but never opened, and when to give up.
//   gain_table_build()     the gain steps a tuner reports, made into the table
//                          the gain loops use (class_driver.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ── USB enumeration watch ────────────────────────────────────────────────
// Some dongles (the Nano 3) sometimes fail their first control transfer;
// ESP-IDF then disables the port with the device still counted, and no dongle
// ever opens. The watch restarts the USB host after USB_ENUM_STUCK_S seconds
// of that, at most USB_ENUM_MAX_TRIES times. The count starts over once a
// dongle opens, once the port has stayed empty for USB_ENUM_EMPTY_S seconds
// (a replug: not just the moment after a restart), or once the USB host is
// stopped (`adsb off`, MSC mode). An empty port is never touched.
#define USB_ENUM_STUCK_S   3
#define USB_ENUM_EMPTY_S   5
#define USB_ENUM_MAX_TRIES 5

typedef struct {
    int stuck_s;   // seconds a device has been attached with no dongle open
    int empty_s;   // seconds the port has been empty
    int tries;     // restarts so far; USB_ENUM_MAX_TRIES + 1 once given up
} usb_enum_watch_t;

typedef enum {
    USB_ENUM_WAIT,      // nothing to do this second
    USB_ENUM_RESTART,   // restart the USB host (this is try w->tries)
    USB_ENUM_GIVE_UP,   // the last try did not help: say so, once
} usb_enum_action_t;

// Everything starts over (a dongle is open; the task calls it without the lock).
void usb_enum_watch_reset(usb_enum_watch_t *w);

// One second of the watch. host_up: the USB host and class driver tasks run;
// attached: the USB host counts a device; dongle_active: a dongle is open
// (which, like the host being down, starts everything over).
usb_enum_action_t usb_enum_watch_step(usb_enum_watch_t *w, bool host_up,
                                      bool attached, bool dongle_active);

// ── Gain table ───────────────────────────────────────────────────────────
// The tuner's steps (tenths of a dB, as rtlsdr_get_tuner_gains() gives them)
// made into the table: negative steps left out (the E4000's -1 dB, so a gain
// is always unsigned tenths), each step above the one before (a repeated or
// out-of-order one is left out), at most max steps. *floor_idx is set to the
// lowest step at or above floor_tenths, or the top step if none is.
// Returns the number of steps; below 2, the table is not usable and *floor_idx
// is not set.
int gain_table_build(const int *steps, int n_steps, uint16_t *out, int max,
                     int floor_tenths, int *floor_idx);

#ifdef __cplusplus
}
#endif
