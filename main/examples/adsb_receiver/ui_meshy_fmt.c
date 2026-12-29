// ui_meshy_fmt.c - see ui_meshy_fmt.h.
#include "ui_meshy_fmt.h"

#include <string.h>

uint32_t ui_meshy_fnv1a(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261u;
    if (!p)
        return h;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint32_t)p[i];
        h *= 16777619u;
    }
    return h;
}

static bool mem_contains(const char *hay, size_t hay_len, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0)
        return true;
    if (!hay || hay_len < nlen)
        return false;
    for (size_t i = 0; i + nlen <= hay_len; i++) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0)
            return true;
    }
    return false;
}

int ui_meshy_select_lines(const char *msg_text,
                          ui_meshy_line_t *out, int max_out,
                          int keep_newest)
{
    if (!msg_text || !*msg_text || !out || max_out <= 0)
        return 0;

    int limit = max_out;
    if (keep_newest > 0 && keep_newest < limit)
        limit = keep_newest;

    // Count total lines (a trailing '\n' terminates the last line without adding an empty one).
    int total = 0;
    const char *q = msg_text;
    char last_ch = '\0';
    for (; *q; q++) {
        last_ch = *q;
        if (*q == '\n')
            total++;
    }
    if (last_ch != '\n')
        total++;

    // Advance past the oldest (total - limit) lines.
    const char *p = msg_text;
    int skip = total - limit;
    while (skip > 0 && *p) {
        while (*p && *p != '\n')
            p++;
        if (*p == '\n')
            p++;
        skip--;
    }

    int count = 0;
    while (*p && count < limit) {
        const char *eol = p;
        while (*eol && *eol != '\n')
            eol++;
        out[count].start = p;
        out[count].len = (size_t)(eol - p);
        count++;
        p = (*eol == '\n') ? (eol + 1) : eol;
    }

    return count;
}

uint32_t ui_meshy_line_color_hex(const char *line, size_t len)
{
    if (!line || len == 0)
        return UI_MESHY_COLOR_OTHER;

    if (mem_contains(line, len, "[DM "))
        return UI_MESHY_COLOR_DM;
    if (mem_contains(line, len, "[You]"))
        return UI_MESHY_COLOR_TX;
    if (mem_contains(line, len, "] ") &&
        !mem_contains(line, len, "] @") &&
        !mem_contains(line, len, "] joined") &&
        !mem_contains(line, len, "] bat:")) {
        return UI_MESHY_COLOR_RX_TEXT;
    }
    return UI_MESHY_COLOR_OTHER;
}

ui_meshy_diff_t ui_meshy_diff(const ui_meshy_view_state_t *st,
                              const ui_meshy_snap_t *snap,
                              bool force)
{
    ui_meshy_diff_t d = { false, false, false };
    if (!st || !snap)
        return d;

    d.update_mode = (snap->mc_mode != st->last_mc_mode);
    d.update_stats = force || !st->stats_drawn ||
                     (snap->stats_hash != st->last_stats_hash);
    d.redraw_messages = force || !st->msg_drawn ||
                        (snap->msg_hash != st->last_msg_hash) ||
                        (snap->msg_len != st->last_msg_len);
    return d;
}

void ui_meshy_view_commit(ui_meshy_view_state_t *st,
                          const ui_meshy_snap_t *snap,
                          const ui_meshy_diff_t *diff)
{
    if (!st || !snap || !diff)
        return;

    if (diff->update_mode) {
        st->last_mc_mode = snap->mc_mode;
    }
    if (diff->update_stats) {
        st->stats_drawn = true;
        st->last_stats_hash = snap->stats_hash;
    }
    if (diff->redraw_messages) {
        st->msg_drawn = true;
        st->last_msg_hash = snap->msg_hash;
        st->last_msg_len = snap->msg_len;
    }
}

bool ui_meshy_should_autoscroll(int32_t scroll_y, int32_t panel_h, int32_t prev_content_y)
{
    if (prev_content_y <= panel_h)
        return true;
    return (scroll_y + panel_h) >= (prev_content_y - 40);
}
