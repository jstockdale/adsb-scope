// ui_remote.c - see ui_remote.h.
#include "ui_remote.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool num(const char *tok, long lo, long hi, long *out)
{
    if (!tok || !*tok) return false;
    char *end;
    long v = strtol(tok, &end, 10);
    if (*end != '\0' || v < lo || v > hi) return false;
    *out = v;
    return true;
}

bool ui_gesture_parse(const char *args, ui_gesture_t *g, char *err, size_t err_len)
{
    char buf[96];
    const char *tok[8];
    int n = 0;
    memset(g, 0, sizeof(*g));
    if (!args || strlen(args) >= sizeof(buf)) {
        snprintf(err, err_len, "usage: ui tap|press|swipe|pinch ...");
        return false;
    }
    strcpy(buf, args);
    for (char *p = strtok(buf, " \t"); p && n < 8; p = strtok(NULL, " \t")) tok[n++] = p;
    if (n == 0) {
        snprintf(err, err_len, "usage: ui tap|press|swipe|pinch ...");
        return false;
    }
    long v[5];
    const char *k = tok[0];
    if (strcmp(k, "tap") == 0) {
        if (n != 3 || !num(tok[1], 0, UI_COORD_MAX, &v[0]) || !num(tok[2], 0, UI_COORD_MAX, &v[1])) {
            snprintf(err, err_len, "usage: ui tap X Y");
            return false;
        }
        g->kind = UI_GESTURE_TAP; g->x1 = (int16_t)v[0]; g->y1 = (int16_t)v[1]; g->ms = UI_TAP_MS;
        return true;
    }
    if (strcmp(k, "press") == 0) {
        if (n != 4 || !num(tok[1], 0, UI_COORD_MAX, &v[0]) || !num(tok[2], 0, UI_COORD_MAX, &v[1])
            || !num(tok[3], 1, UI_GESTURE_MS_MAX, &v[2])) {
            snprintf(err, err_len, "usage: ui press X Y MS (1 to %d)", UI_GESTURE_MS_MAX);
            return false;
        }
        g->kind = UI_GESTURE_PRESS; g->x1 = (int16_t)v[0]; g->y1 = (int16_t)v[1]; g->ms = (uint16_t)v[2];
        return true;
    }
    if (strcmp(k, "swipe") == 0) {
        int m = n;
        bool edge = false;
        if (m >= 2 && strcmp(tok[m - 1], "edge") == 0) { edge = true; m--; }
        v[4] = UI_SWIPE_MS_DEFAULT;
        if ((m != 5 && m != 6)
            || !num(tok[1], 0, UI_COORD_MAX, &v[0]) || !num(tok[2], 0, UI_COORD_MAX, &v[1])
            || !num(tok[3], 0, UI_COORD_MAX, &v[2]) || !num(tok[4], 0, UI_COORD_MAX, &v[3])
            || (m == 6 && !num(tok[5], 1, UI_GESTURE_MS_MAX, &v[4]))) {
            snprintf(err, err_len, "usage: ui swipe X1 Y1 X2 Y2 [MS] [edge]");
            return false;
        }
        g->kind = UI_GESTURE_SWIPE;
        g->x1 = (int16_t)v[0]; g->y1 = (int16_t)v[1]; g->x2 = (int16_t)v[2]; g->y2 = (int16_t)v[3];
        g->ms = (uint16_t)v[4]; g->edge = edge;
        return true;
    }
    if (strcmp(k, "pinch") == 0) {
        v[4] = UI_PINCH_MS_DEFAULT;
        if ((n != 5 && n != 6)
            || !num(tok[1], 0, UI_COORD_MAX, &v[0]) || !num(tok[2], 0, UI_COORD_MAX, &v[1])
            || !num(tok[3], 2, UI_COORD_MAX, &v[2]) || !num(tok[4], 2, UI_COORD_MAX, &v[3])
            || (n == 6 && !num(tok[5], 1, UI_GESTURE_MS_MAX, &v[4]))) {
            snprintf(err, err_len, "usage: ui pinch X Y FROM TO [MS] (FROM, TO: finger spacing, at least 2)");
            return false;
        }
        g->kind = UI_GESTURE_PINCH;
        g->x1 = (int16_t)v[0]; g->y1 = (int16_t)v[1]; g->x2 = (int16_t)v[2]; g->y2 = (int16_t)v[3];
        g->ms = (uint16_t)v[4];
        return true;
    }
    snprintf(err, err_len, "unknown gesture '%s': tap, press, swipe or pinch", k);
    return false;
}

static int16_t lerp(int16_t a, int16_t b, uint32_t t, uint32_t d)
{
    if (d == 0 || t >= d) return b;
    return (int16_t)(a + ((int32_t)(b - a) * (int32_t)t) / (int32_t)d);
}

bool ui_gesture_sample(const ui_gesture_t *g, uint32_t t_ms, ui_touch_sample_t *s)
{
    memset(s, 0, sizeof(*s));
    if (!g || g->kind == UI_GESTURE_NONE) return false;
    const uint32_t d = g->ms;
    if (t_ms > d + UI_RELEASE_MS) return false;   // over
    if (t_ms > d) return true;                    // released, before the panel takes over
    s->edge = g->edge;
    switch (g->kind) {
    case UI_GESTURE_TAP:
    case UI_GESTURE_PRESS:
        s->fingers = 1; s->x[0] = g->x1; s->y[0] = g->y1;
        break;
    case UI_GESTURE_SWIPE:
        s->fingers = 1;
        s->x[0] = lerp(g->x1, g->x2, t_ms, d);
        s->y[0] = lerp(g->y1, g->y2, t_ms, d);
        break;
    case UI_GESTURE_PINCH: {
        const int16_t apart = lerp(g->x2, g->y2, t_ms, d);
        s->fingers = 2;
        int32_t l = g->x1 - apart / 2, r = g->x1 + (apart - apart / 2);
        if (l < 0) l = 0;                       // a finger cannot be off the panel
        if (r > UI_COORD_MAX) r = UI_COORD_MAX;
        s->x[0] = (int16_t)l; s->y[0] = g->y1;
        s->x[1] = (int16_t)r; s->y[1] = g->y1;
        break;
    }
    default:
        return false;
    }
    return true;
}
