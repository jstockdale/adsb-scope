// ui_remote.h - touch gestures from the serial console (`ui tap`, `ui swipe`,
// ...), so the UI can be driven and tested over USB without a finger.
// Free of ESP-IDF and LVGL: the host harness tests it (harness/test_ui_remote.c).
//
// The console parses a command into a gesture and posts it; the touch read
// callback (main.cpp, on the LVGL task) then takes its touch points from
// ui_gesture_sample() instead of the touch panel until the gesture is over,
// so the UI sees exactly what a finger would give it: one or two points in
// the panel's own coordinates (as `screenshot` shows them), and the edge flag
// for an edge swipe ("back").
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UI_TAP_MS            80    // how long a tap holds the point
#define UI_SWIPE_MS_DEFAULT  300
#define UI_PINCH_MS_DEFAULT  500
#define UI_GESTURE_MS_MAX    10000
#define UI_RELEASE_MS        50    // released for this long before the panel takes over again
#define UI_COORD_MAX         4095

typedef enum {
    UI_GESTURE_NONE = 0,
    UI_GESTURE_TAP,     // x1,y1
    UI_GESTURE_PRESS,   // x1,y1 held for ms (a long press)
    UI_GESTURE_SWIPE,   // x1,y1 to x2,y2 over ms; edge: as from the screen edge
    UI_GESTURE_PINCH,   // two fingers on a horizontal line through x1,y1, from
                        // x2 apart to y2 apart over ms (apart > start: zoom in)
} ui_gesture_kind_t;

typedef struct {
    ui_gesture_kind_t kind;
    int16_t  x1, y1, x2, y2;
    uint16_t ms;
    bool     edge;
} ui_gesture_t;

typedef struct {
    uint8_t fingers;    // 0 released, 1 or 2
    int16_t x[2], y[2];
    bool    edge;
} ui_touch_sample_t;

// Parse the text after `ui`: "tap X Y", "press X Y MS", "swipe X1 Y1 X2 Y2 [MS] [edge]",
// "pinch X Y FROM TO [MS]". False with a message in err for anything else.
bool ui_gesture_parse(const char *args, ui_gesture_t *g, char *err, size_t err_len);

// The touch at t_ms after the gesture began. False once it is over: after its
// points, it reports released for UI_RELEASE_MS, then ends.
bool ui_gesture_sample(const ui_gesture_t *g, uint32_t t_ms, ui_touch_sample_t *s);

#ifdef __cplusplus
}
#endif
