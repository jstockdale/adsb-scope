// sdr_logic.c - see sdr_logic.h.
#include "sdr_logic.h"

void usb_enum_watch_reset(usb_enum_watch_t *w)
{
    w->stuck_s = 0;
    w->empty_s = 0;
    w->tries = 0;
}

usb_enum_action_t usb_enum_watch_step(usb_enum_watch_t *w, bool host_up,
                                      bool attached, bool dongle_active)
{
    if (!host_up || dongle_active) {
        // Stopped (`adsb off`, MSC mode), or a dongle opened: a later failure
        // gets fresh tries
        usb_enum_watch_reset(w);
        return USB_ENUM_WAIT;
    }
    if (!attached) {
        // Empty for a while (not just the moment after a restart): replugged
        w->stuck_s = 0;
        if (++w->empty_s >= USB_ENUM_EMPTY_S) w->tries = 0;
        return USB_ENUM_WAIT;
    }
    w->empty_s = 0;
    if (++w->stuck_s < USB_ENUM_STUCK_S) return USB_ENUM_WAIT;
    w->stuck_s = 0;
    if (w->tries < USB_ENUM_MAX_TRIES) {
        w->tries++;
        return USB_ENUM_RESTART;
    }
    if (w->tries == USB_ENUM_MAX_TRIES) {
        w->tries++;   // still stuck after the last try: say so once
        return USB_ENUM_GIVE_UP;
    }
    return USB_ENUM_WAIT;
}

int gain_table_build(const int *steps, int n_steps, uint16_t *out, int max,
                     int floor_tenths, int *floor_idx)
{
    int n = 0;
    for (int i = 0; i < n_steps && n < max; i++)
        if (steps[i] >= 0 && steps[i] <= UINT16_MAX && (n == 0 || steps[i] > out[n - 1]))
            out[n++] = (uint16_t)steps[i];
    if (n < 2) return n;
    *floor_idx = n - 1;
    for (int i = 0; i < n; i++)
        if (out[i] >= floor_tenths) { *floor_idx = i; break; }
    return n;
}
