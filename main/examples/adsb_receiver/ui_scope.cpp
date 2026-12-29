/*
 * ui_scope.cpp — ADS-B radar scope screen and trail buffer (mechanically split from lvgl_ui.cpp).
 */
#include "ui_internal.h"
#include "class_driver.h"
#include "aircraft_db.h"

// ═══════════════════════════════════════════════════════
// Persistent scope trail recording — runs from boot via esp_timer
// Independent of scope UI — records aircraft positions at 1Hz
// so trails are available immediately when the user opens Scope.
// ═══════════════════════════════════════════════════════

#define SCOPE_TRAIL_DEPTH 600   // 10 minutes at 1 position/second
#define SCOPE_TRAIL_MAX   MAX_SCOPE_AIRCRAFT

struct ScopeTrailPt { double lat, lon; int16_t alt; int16_t speed; };
struct ScopeTrailAC {
    uint32_t icao;
    int head;       // next write position (ring buffer)
    int count;      // valid entries (up to SCOPE_TRAIL_DEPTH)
    ScopeTrailPt pts[SCOPE_TRAIL_DEPTH];
};

static ScopeTrailAC *g_trails = nullptr;
static int g_trail_count = 0;

// Per-trail bookkeeping kept apart from the 14 kB trail records, so the
// once-a-second lookup below walks 2 kB instead of touching every record:
// the trail's ICAO address (a copy of g_trails[t].icao) and the uptime, in
// seconds, of its newest point.
static EXT_RAM_BSS_ATTR uint32_t g_trail_icao[SCOPE_TRAIL_MAX];
static EXT_RAM_BSS_ATTR uint32_t g_trail_last_s[SCOPE_TRAIL_MAX];
// A trail that has had no new point for this long belongs to an aircraft
// the scope stopped drawing (it hides them 180 s after the last message),
// so its slot can go to a new aircraft.
#define SCOPE_TRAIL_REUSE_S 180

// PSRAM-allocated aircraft buffers (replace three static 64-slot .bss arrays)
// g_trail_ac: used by esp_timer trail callback (separate task from LVGL)
// g_scope_ac: shared by LVGL task callsites (aircraft list update + scope radar draw)
static scope_aircraft_t *g_trail_ac = nullptr;
static scope_aircraft_t *g_scope_ac = nullptr;

// Timer callback — records aircraft positions at 1Hz
static void scope_trail_timer_cb(void *arg) {
    if (!g_trails || !g_trail_ac) return;

    int ac_count = adsb_get_aircraft_for_scope(g_trail_ac, MAX_SCOPE_AIRCRAFT);
    const uint32_t now_s = (uint32_t)(esp_timer_get_time() / 1000000);

    for (int i = 0; i < ac_count; i++) {
        if (!g_trail_ac[i].has_position) continue;
        if (g_trail_ac[i].lat == 0.0 && g_trail_ac[i].lon == 0.0) continue;

        int slot = -1;
        for (int t = 0; t < g_trail_count; t++) {
            if (g_trail_icao[t] == g_trail_ac[i].icao) { slot = t; break; }
        }
        if (slot < 0) {
            if (g_trail_count < SCOPE_TRAIL_MAX) {
                slot = g_trail_count++;
            } else {
                // Every slot has been used. Slots were never given back, so
                // after SCOPE_TRAIL_MAX different aircraft since boot no new
                // aircraft got a trail. Take over the trail that has gone
                // longest without a point, if it is old enough to be off
                // the screen.
                int oldest = 0;
                for (int t = 1; t < SCOPE_TRAIL_MAX; t++)
                    if (g_trail_last_s[t] < g_trail_last_s[oldest]) oldest = t;
                if (now_s - g_trail_last_s[oldest] > SCOPE_TRAIL_REUSE_S) slot = oldest;
            }
            if (slot >= 0) {
                g_trails[slot].count = 0;   // first: the scope skips a trail with fewer than 2 points
                g_trails[slot].head = 0;
                g_trails[slot].icao = g_trail_ac[i].icao;
                g_trail_icao[slot] = g_trail_ac[i].icao;
            }
        }
        if (slot >= 0) {
            g_trail_last_s[slot] = now_s;
            g_trails[slot].pts[g_trails[slot].head] = {
                g_trail_ac[i].lat, g_trail_ac[i].lon,
                (int16_t)(g_trail_ac[i].altitude > 32767 ? 32767 : g_trail_ac[i].altitude),
                (int16_t)(g_trail_ac[i].speed > 32767 ? 32767 : g_trail_ac[i].speed)
            };
            g_trails[slot].head = (g_trails[slot].head + 1) % SCOPE_TRAIL_DEPTH;
            if (g_trails[slot].count < SCOPE_TRAIL_DEPTH) g_trails[slot].count++;
        }
    }
}

// The aircraft class ('H' a helicopter) for the scope, from the database
// cache only: a frame must never wait for the lookup lock or read the card.
// The last answer per aircraft is kept here, so a frame drawn while the lookup
// task holds the cache (it does during its card reads) still knows it.
// Only the LVGL task calls this.
static char scope_ac_class(uint32_t icao) {
    static struct { uint32_t icao; char cls; } memo[128];
    static unsigned next;
    aircraft_db_entry_t db;
    const bool found = aircraft_db_lookup_cached(icao, &db);
    for (auto &m : memo) {
        if (m.icao != icao) continue;
        if (found) m.cls = db.ac_class;
        return m.cls;
    }
    if (!found) return 0;
    memo[next] = {icao, db.ac_class};
    next = (next + 1) % (sizeof(memo) / sizeof(memo[0]));
    return db.ac_class;
}

// Call from app_main after USB host and ADS-B are initialized
extern "C" void scope_trail_init(void) {
    if (g_trails) return; // already initialized

    // Allocate shared aircraft buffers in PSRAM (replaces three static .bss arrays)
    if (!g_trail_ac) {
        g_trail_ac = (scope_aircraft_t *)heap_caps_calloc(
            MAX_SCOPE_AIRCRAFT, sizeof(scope_aircraft_t), MALLOC_CAP_SPIRAM);
    }
    if (!g_scope_ac) {
        g_scope_ac = (scope_aircraft_t *)heap_caps_calloc(
            MAX_SCOPE_AIRCRAFT, sizeof(scope_aircraft_t), MALLOC_CAP_SPIRAM);
    }
    if (!g_trail_ac || !g_scope_ac) {
        printf("[TRAIL] Failed to allocate scope aircraft buffers in PSRAM\n");
        return;
    }
    printf("[TRAIL] Allocated scope aircraft buffers: 2 × %d slots (%d KB PSRAM)\n",
           MAX_SCOPE_AIRCRAFT, (int)(2 * MAX_SCOPE_AIRCRAFT * sizeof(scope_aircraft_t) / 1024));

    g_trails = (ScopeTrailAC *)heap_caps_calloc(SCOPE_TRAIL_MAX, sizeof(ScopeTrailAC), MALLOC_CAP_SPIRAM);
    if (!g_trails) {
        printf("[TRAIL] Failed to allocate trail buffer in PSRAM\n");
        return;
    }
    printf("[TRAIL] Allocated %d trail slots (%d KB PSRAM)\n",
           SCOPE_TRAIL_MAX, (int)(SCOPE_TRAIL_MAX * sizeof(ScopeTrailAC) / 1024));

    // Start 1Hz periodic timer
    esp_timer_handle_t timer;
    esp_timer_create_args_t args = {};
    args.callback = scope_trail_timer_cb;
    args.name = "scope_trail";
    esp_timer_create(&args, &timer);
    esp_timer_start_periodic(timer, 1000000); // 1 second
    printf("[TRAIL] 1Hz trail recording started\n");
}

namespace Lvgl_Ui
{
    // ================================================================
    // Scope — Radar-style aircraft display
    // ================================================================

    void System::init_win_scope(void)
    {
        if (_win_scope_status_callback)
            _win_scope_status_callback(true);

        lv_display_t *disp = lv_display_get_default();
        int32_t w = lv_display_get_horizontal_resolution(disp);
        int32_t h = lv_display_get_vertical_resolution(disp);

        // Root screen — dark radar background
        _registry.win.scope.root = lv_obj_create(NULL);
        lv_obj_add_event_cb(_registry.win.scope.root, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (self->_registry.win.scope.root == lv_event_get_target_obj(e)) {
                if (self->_registry.win.scope.redraw_timer) {
                    lv_timer_delete(self->_registry.win.scope.redraw_timer);
                    self->_registry.win.scope.redraw_timer = nullptr;
                }
                self->_registry.win.scope.root = nullptr;
                self->_registry.win.scope.canvas = nullptr;
                self->_registry.win.scope.canvas_buf = nullptr;
                self->_registry.win.scope.info_label = nullptr;
                self->_registry.win.scope.detail_label = nullptr;
            }
        }, LV_EVENT_DELETE, this);
        lv_obj_set_style_bg_color(_registry.win.scope.root, lv_color_hex(0x0a0e14), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.scope.root, w, h);
        lv_obj_set_scrollbar_mode(_registry.win.scope.root, LV_SCROLLBAR_MODE_OFF);

        // Status bar
        int32_t status_h = 50;
        init_status_bar(_registry.win.scope.root);

        // Canvas — rectangular, width fills screen, height is 1.5× width (or max available)
        int32_t canvas_margin = 4;   // minimal margin below status bar
        int32_t canvas_w = w;
        int32_t canvas_top = status_h + canvas_margin;
        int32_t canvas_avail_h = h - canvas_top - 80; // room for info + detail labels below
        int32_t canvas_h = (int32_t)(canvas_w * 1.5f);
        if (canvas_h > canvas_avail_h) canvas_h = canvas_avail_h;

        _registry.win.scope.canvas_w = canvas_w;
        _registry.win.scope.canvas_h = canvas_h;

        // Allocate canvas buffer in PSRAM per visit — aligned per LVGL 9 PPA
        // requirements and freed when this canvas widget is deleted (after any
        // screen fade-out). Frees ~945 kB of PSRAM on leaving Scope.
        size_t buf_size = (size_t)canvas_w * (size_t)canvas_h * 2; // RGB565
        size_t align = LV_DRAW_BUF_ALIGN < 64 ? 64 : LV_DRAW_BUF_ALIGN;
        size_t alloc_size = (buf_size + align - 1) / align * align;
        void *buf = heap_caps_aligned_alloc(align, alloc_size, MALLOC_CAP_SPIRAM);
        ESP_LOGI("SCOPE", "Canvas %dx%d buf=%zuB at %p (align=%zu, mod=%zu)",
                 (int)canvas_w, (int)canvas_h, buf_size, buf, align,
                 buf ? ((uintptr_t)buf % align) : 0);
        if (!buf) {
            ESP_LOGE("SCOPE", "Failed to allocate canvas buffer (%zu bytes)", buf_size);
            _registry.win.scope.canvas = nullptr;
            _registry.win.scope.canvas_buf = nullptr;
            return;
        }

        lv_obj_t *canvas = lv_canvas_create(_registry.win.scope.root);
        if (!canvas) {
            heap_caps_free(buf);
            _registry.win.scope.canvas = nullptr;
            _registry.win.scope.canvas_buf = nullptr;
            return;
        }
        _registry.win.scope.canvas = canvas;
        _registry.win.scope.canvas_buf = buf;
        lv_canvas_set_buffer(canvas, buf, canvas_w, canvas_h, LV_COLOR_FORMAT_RGB565);
        lv_obj_add_event_cb(canvas, [](lv_event_t *e) {
            lv_obj_t *c = lv_event_get_target_obj(e);
            void *b = lv_event_get_user_data(e);
            const void *src = lv_image_get_src(c);
            if (src) lv_image_cache_drop(src);
            lv_image_set_src(c, NULL);
            if (b) heap_caps_free(b);
        }, LV_EVENT_DELETE, buf);
        lv_obj_set_pos(canvas, (w - canvas_w) / 2, canvas_top);

        // Info label below canvas
        _registry.win.scope.info_label = lv_label_create(_registry.win.scope.root);
        lv_obj_set_style_text_color(_registry.win.scope.info_label, lv_color_hex(0x5c7080), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(_registry.win.scope.info_label, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        lv_label_set_text(_registry.win.scope.info_label, "Scope initializing...");
        lv_obj_set_width(_registry.win.scope.info_label, w - 20);
        lv_obj_set_style_text_align(_registry.win.scope.info_label, LV_TEXT_ALIGN_CENTER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_pos(_registry.win.scope.info_label, 10, canvas_top + canvas_h + 4);

        // Detail label for selected aircraft (below info)
        _registry.win.scope.detail_label = lv_label_create(_registry.win.scope.root);
        lv_obj_set_style_text_color(_registry.win.scope.detail_label, lv_color_hex(0x4dabf7), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(_registry.win.scope.detail_label, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        lv_label_set_text(_registry.win.scope.detail_label, "");
        lv_obj_set_width(_registry.win.scope.detail_label, w - 20);
        lv_obj_set_style_text_align(_registry.win.scope.detail_label, LV_TEXT_ALIGN_CENTER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_pos(_registry.win.scope.detail_label, 10, canvas_top + canvas_h + 26);

        // Zoom +/- buttons (bottom-right of canvas, overlaid)
        int32_t zoom_btn_size = 60;
        int32_t btn_inset = 8;
        int32_t canvas_left = (w - canvas_w) / 2;
        // Zoom +/- at bottom corners of canvas, 5px inset
        auto make_zoom_btn = [&](const char *symbol, int32_t x_pos, int32_t y_pos) -> lv_obj_t * {
            lv_obj_t *btn = lv_button_create(_registry.win.scope.root);
            lv_obj_set_size(btn, zoom_btn_size, zoom_btn_size);
            lv_obj_set_pos(btn, x_pos, y_pos);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x1a3a2a), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_opa(btn, 200, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_shadow_width(btn, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(btn, lv_color_hex(0x1a5c3a), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(btn, 1, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(btn, 6, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *lbl = lv_label_create(btn);
            lv_label_set_text(lbl, symbol);
            lv_obj_set_style_text_color(lbl, lv_color_hex(0x00e5a0), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_center(lbl);
            return btn;
        };

        lv_obj_t *zoom_out_btn = make_zoom_btn(LV_SYMBOL_MINUS, canvas_left + btn_inset, canvas_top + canvas_h - zoom_btn_size - btn_inset);
        lv_obj_t *zoom_in_btn = make_zoom_btn(LV_SYMBOL_PLUS, canvas_left + canvas_w - zoom_btn_size - btn_inset, canvas_top + canvas_h - zoom_btn_size - btn_inset);

        lv_obj_add_event_cb(zoom_in_btn, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            auto &s = self->_registry.win.scope;
            s.zoom *= 1.5f;
            if (s.zoom > 8.0f) s.zoom = 8.0f;
        }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(zoom_out_btn, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            auto &s = self->_registry.win.scope;
            s.zoom /= 1.5f;
            if (s.zoom < 0.25f) { s.zoom = 0.25f; s.pan_x = 0; s.pan_y = 0; }
        }, LV_EVENT_ALL, this);

        // Close button (top-right, created after canvas so it's on top)
        lv_obj_t *close_btn = lv_button_create(_registry.win.scope.root);
        lv_obj_set_size(close_btn, 60, 60);
        lv_obj_set_pos(close_btn, canvas_left + canvas_w - 60 - btn_inset, canvas_top + btn_inset);
        lv_obj_set_style_bg_color(close_btn, lv_color_hex(0x1a3a2a), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(close_btn, 200, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(close_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(close_btn, lv_color_hex(0x1a5c3a), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(close_btn, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(close_btn, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_t *close_lbl = lv_label_create(close_btn);
        lv_label_set_text(close_lbl, LV_SYMBOL_CLOSE);
        lv_obj_set_style_text_color(close_lbl, lv_color_hex(0x00e5a0), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(close_lbl, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(close_lbl);
        lv_obj_add_event_cb(close_btn, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            self->set_vibration();
            self->return_home();
        }, LV_EVENT_ALL, this);

        // Color mode button (top-left of canvas)
        static const char *color_mode_labels[] = {"MONO", "RNBO", "ALT", "SPD"};
        lv_obj_t *color_btn = lv_button_create(_registry.win.scope.root);
        lv_obj_set_size(color_btn, 80, 60);
        lv_obj_set_pos(color_btn, canvas_left + btn_inset, canvas_top + btn_inset);
        lv_obj_set_style_bg_color(color_btn, lv_color_hex(0x1a3a2a), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(color_btn, 200, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(color_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(color_btn, lv_color_hex(0x1a5c3a), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(color_btn, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(color_btn, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_t *color_lbl = lv_label_create(color_btn);
        lv_label_set_text(color_lbl, color_mode_labels[_registry.win.scope.color_mode]);
        lv_obj_set_style_text_color(color_lbl, lv_color_hex(0x00e5a0), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(color_lbl, &lv_font_montserrat_14, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(color_lbl);
        lv_obj_add_event_cb(color_btn, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            auto &s = self->_registry.win.scope;
            s.color_mode = (s.color_mode + 1) % 4;
            lv_obj_t *lbl = lv_obj_get_child(lv_event_get_target_obj(e), 0);
            if (lbl) lv_label_set_text(lbl, color_mode_labels[s.color_mode]);
        }, LV_EVENT_ALL, this);

        // Reset pan/zoom on entry (keep selected_icao and color_mode across visits)
        _registry.win.scope.pan_x = 0;
        _registry.win.scope.pan_y = 0;
        _registry.win.scope.zoom = 1.0f;
        _registry.win.scope.pinch_active = false;   // never enter Scope mid-pinch

        // Touch events on canvas — drag to pan, tap to select aircraft
        lv_obj_add_flag(_registry.win.scope.canvas, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(_registry.win.scope.canvas, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(_registry.win.scope.canvas, LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_add_event_cb(_registry.win.scope.canvas, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            lv_event_code_t code = lv_event_get_code(e);
            if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
                code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
            lv_indev_t *indev = lv_indev_active();
            if (!indev) return;
            lv_point_t p;
            lv_indev_get_point(indev, &p);

            auto &s = self->_registry.win.scope;
            // Track last known good touch position
            static int32_t last_x = 0, last_y = 0;

            if (code == LV_EVENT_PRESSED) {
                // A finger lifted last at the end of a pinch is neither a tap nor a pan
                if (s.pinch_active || lv_tick_elaps(s.pinch_end_ms) < 400) { s.touch_active = false; return; }
                s.touch_active = true;
                s.touch_start_x = p.x;
                s.touch_start_y = p.y;
                s.pan_start_x = s.pan_x;
                s.pan_start_y = s.pan_y;
                last_x = p.x; last_y = p.y;
            }
            else if (code == LV_EVENT_PRESSING) {
                if (s.touch_active) {
                    s.pan_x = s.pan_start_x + (p.x - s.touch_start_x);
                    s.pan_y = s.pan_start_y + (p.y - s.touch_start_y);
                    last_x = p.x; last_y = p.y;
                }
            }
            else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
                if (s.touch_active) {
                    // Use last known position — RELEASED may not have valid coords
                    int32_t dx = last_x - s.touch_start_x;
                    int32_t dy = last_y - s.touch_start_y;
                    // If barely moved, treat as tap → select aircraft
                    if (dx * dx + dy * dy < 400) {  // ~20px movement threshold
                        int32_t canvas_x_off = lv_obj_get_x(s.canvas);
                        int32_t canvas_y_off = lv_obj_get_y(s.canvas);
                        int32_t tap_cx = last_x - canvas_x_off;
                        int32_t tap_cy = last_y - canvas_y_off;

                        // Check if this tap is near the last tap (cycle mode)
                        int32_t ldx = tap_cx - s.last_tap_x;
                        int32_t ldy = tap_cy - s.last_tap_y;
                        bool same_area = (s.last_tap_x >= 0 && ldx * ldx + ldy * ldy < 2500);

                        if (same_area && s.tap_candidate_count > 1) {
                            // Cycle to next candidate
                            s.tap_cycle_idx = (s.tap_cycle_idx + 1) % s.tap_candidate_count;
                            s.selected_icao = s.tap_candidates[s.tap_cycle_idx];
                        } else {
                            // Build new candidate list — uses shared PSRAM buffer
                            int ac_cnt = g_scope_ac ? adsb_get_aircraft_for_scope(g_scope_ac, MAX_SCOPE_AIRCRAFT) : 0;
                            receiver_pos_t rx = adsb_get_receiver_pos();
                            bool has_fix = rx.fix_valid;
                            double center_lat = rx.lat, center_lon = rx.lon;

                            if (!has_fix) {
                                double sl = 0, sn = 0; int np = 0;
                                for (int i = 0; i < ac_cnt; i++) {
                                    if (g_scope_ac[i].has_position) { sl += g_scope_ac[i].lat; sn += g_scope_ac[i].lon; np++; }
                                }
                                if (np > 0) { center_lat = sl / np; center_lon = sn / np; }
                            }

                            int32_t cx = s.canvas_w / 2;
                            int32_t cy = s.canvas_h / 2;
                            double cos_lat = cos(center_lat * M_PI / 180.0);
                            double scale = (double)(cx - 20) / (double)s.range_nm;

                            // Collect candidates within 60px, sorted by distance
                            struct { uint32_t icao; int32_t dsq; } cands[8];
                            int ncands = 0;
                            for (int i = 0; i < ac_cnt && ncands < 8; i++) {
                                if (!g_scope_ac[i].has_position) continue;
                                int32_t ax, ay;
                                if (has_fix) {
                                    double brd = g_scope_ac[i].bearing_deg * M_PI / 180.0;
                                    ax = cx + (int32_t)(g_scope_ac[i].dist_nm * sin(brd) * scale + s.pan_x);
                                    ay = cy + (int32_t)(-g_scope_ac[i].dist_nm * cos(brd) * scale + s.pan_y);
                                } else {
                                    double ddx = (g_scope_ac[i].lon - center_lon) * 60.0 * cos_lat;
                                    double ddy = -(g_scope_ac[i].lat - center_lat) * 60.0;
                                    ax = cx + (int32_t)(ddx * scale + s.pan_x);
                                    ay = cy + (int32_t)(ddy * scale + s.pan_y);
                                }
                                int32_t tdx = tap_cx - ax, tdy = tap_cy - ay;
                                int32_t dsq = tdx * tdx + tdy * tdy;
                                if (dsq < 3600) { // 60px radius
                                    cands[ncands++] = { g_scope_ac[i].icao, dsq };
                                }
                            }
                            // Sort by distance
                            for (int i = 0; i < ncands - 1; i++)
                                for (int j = i + 1; j < ncands; j++)
                                    if (cands[j].dsq < cands[i].dsq) {
                                        auto tmp = cands[i]; cands[i] = cands[j]; cands[j] = tmp;
                                    }

                            s.tap_candidate_count = ncands;
                            s.tap_cycle_idx = 0;
                            for (int i = 0; i < ncands; i++) s.tap_candidates[i] = cands[i].icao;
                            s.last_tap_x = tap_cx;
                            s.last_tap_y = tap_cy;

                            if (ncands > 0) {
                                s.selected_icao = (s.tap_candidates[0] == s.selected_icao && ncands == 1) ? 0 : s.tap_candidates[0];
                            } else {
                                s.selected_icao = 0;
                            }
                        }
                    } else {
                        // Was a drag, clear tap cycle state
                        s.last_tap_x = -1;
                        s.tap_candidate_count = 0;
                    }
                    s.touch_active = false;
                }
            }
        }, LV_EVENT_ALL, this);

        // Swipe to return home
        lv_obj_add_event_cb(_registry.win.scope.root, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_code(e) != LV_EVENT_GESTURE) return;
            lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
            if ((dir == LV_DIR_LEFT || dir == LV_DIR_RIGHT) && self->_edge_touch_flag) {
                self->set_vibration();
                self->return_home();
                self->_edge_touch_flag = false;
            }
        }, LV_EVENT_ALL, this);

        // Create LVGL timer for periodic redraw (runs inside lv_timer_handler context)
        // This is critical — canvas pixel buffer changes are only visible to LVGL
        // when invalidated from within the LVGL timer/render cycle.
        if (_registry.win.scope.redraw_timer) {
            lv_timer_delete(_registry.win.scope.redraw_timer);
        }
        _registry.win.scope.redraw_timer = lv_timer_create([](lv_timer_t *t) {
            System *self = static_cast<System *>(lv_timer_get_user_data(t));
            if (self->get_current_win() == Current_Win::SCOPE) {
                self->win_scope_redraw();
            }
        }, 100, this);  // initial 100ms, adaptive code adjusts per frame

        // Initial draw
        win_scope_redraw();

        lv_obj_update_layout(_registry.win.scope.root);
        _current_win = Current_Win::SCOPE;
    }

    // --- Scope color helpers (matching ADS-B Scope web app) ---
    static lv_color_t hsl_to_lv_color(float h, float s, float l) {
        // h: 0-360, s: 0-1, l: 0-1
        float c = (1.0f - fabsf(2.0f * l - 1.0f)) * s;
        float x = c * (1.0f - fabsf(fmodf(h / 60.0f, 2.0f) - 1.0f));
        float m = l - c / 2.0f;
        float r = 0, g = 0, b = 0;
        if (h < 60)       { r = c; g = x; }
        else if (h < 120) { r = x; g = c; }
        else if (h < 180) { g = c; b = x; }
        else if (h < 240) { g = x; b = c; }
        else if (h < 300) { r = x; b = c; }
        else              { r = c; b = x; }
        return lv_color_make((uint8_t)((r + m) * 255), (uint8_t)((g + m) * 255), (uint8_t)((b + m) * 255));
    }

    static lv_color_t scope_aircraft_color(int color_mode, uint32_t icao, int altitude, int speed) {
        switch (color_mode) {
            case 0: // MONO — green
                return lv_color_hex(0x00e5a0);
            case 1: { // RAINBOW — hash of ICAO
                uint32_t h = 0;
                // Same DJB2-like hash as ADS-B Scope: h = (h*31 + byte) & 0xFFFF
                h = ((icao >> 20) & 0xF); // hash the hex digits
                for (int i = 0; i < 6; i++) {
                    uint8_t nibble = (icao >> (20 - i * 4)) & 0xF;
                    uint8_t ch = nibble < 10 ? '0' + nibble : 'A' + nibble - 10;
                    h = (h * 31 + ch) & 0xFFFF;
                }
                return hsl_to_lv_color((float)(h % 360), 0.85f, 0.60f);
            }
            case 2: { // ALT — blue(low) → green → yellow → red(high)
                float a = (float)(altitude < 0 ? 0 : (altitude > 45000 ? 45000 : altitude));
                float hue = 240.0f - (a / 45000.0f) * 240.0f;
                return hsl_to_lv_color(hue, 0.85f, 0.55f);
            }
            case 3: { // SPD — green(slow) → yellow → red(fast)
                float s = (float)(speed < 0 ? 0 : (speed > 500 ? 500 : speed));
                float hue = 120.0f - (s / 500.0f) * 120.0f;
                return hsl_to_lv_color(hue, 0.85f, 0.55f);
            }
            default:
                return lv_color_hex(0x00e5a0);
        }
    }

    // Pinch to zoom on the scope. Two fingers are not a pointer to LVGL (the
    // touch read passes it one finger only), so the scope reads both from
    // _touch_point, which the touch read keeps (finger_count 0 once released),
    // here on the LVGL task at the start of each frame. The zoom follows the
    // change in finger spacing from the start of the pinch, within the +/-
    // buttons' range, about the scope's centre as they do.
    void System::win_scope_pinch_poll(void)
    {
        auto &s = _registry.win.scope;
        const TouchPoint &tp = _touch_point;
        if (tp.finger_count == 2 && tp.info.size() >= 2) {
            const float dx = (float)tp.info[1].x - (float)tp.info[0].x;
            const float dy = (float)tp.info[1].y - (float)tp.info[0].y;
            const float dist = sqrtf(dx * dx + dy * dy);
            if (dist < 1.0f) return;
            if (!s.pinch_active) {
                s.pinch_active = true;
                s.pinch_start_dist = dist;
                s.zoom_start = s.zoom;
                s.touch_active = false;   // no pan or tap from the first finger down
                return;
            }
            float z = s.zoom_start * dist / s.pinch_start_dist;
            if (z > 8.0f) z = 8.0f;
            if (z < 0.25f) z = 0.25f;
            s.zoom = z;
        } else if (s.pinch_active) {
            s.pinch_active = false;
            s.pinch_end_ms = lv_tick_get();   // the finger left last is not a tap or a pan
        }
    }

    void System::win_scope_redraw(void)
    {
        win_scope_pinch_poll();
        lv_obj_t *canvas = _registry.win.scope.canvas;
        if (!canvas || !_registry.win.scope.canvas_buf) return;

        int64_t render_start = esp_timer_get_time();

        int32_t cw = _registry.win.scope.canvas_w;
        int32_t ch = _registry.win.scope.canvas_h;
        int32_t cx = cw / 2;
        int32_t cy = ch / 2;

        // Static text buffers — LVGL 9 canvas draw is deferred; dsc.text must
        // persist until lv_canvas_finish_layer() renders everything.
        static char ring_labels[8][16];
        static EXT_RAM_BSS_ATTR char ac_labels[MAX_SCOPE_AIRCRAFT][28];   // PSRAM

        // Colors
        lv_color_t col_bg    = lv_color_hex(0x0a0e14);
        lv_color_t col_ring  = lv_color_hex(0x1a5c3a);  // green rings (outer)
        lv_color_t col_ring2 = lv_color_hex(0x0e3320);  // green rings (inner, dimmer)
        lv_color_t col_rx    = lv_color_hex(0x00e5a0);
        lv_color_t col_label = lv_color_hex(0x1a5c3a);  // green label text

        // Clear canvas
        lv_canvas_fill_bg(canvas, col_bg, LV_OPA_COVER);

        // Get aircraft data — apply max aircraft limit from settings
        int max_ac = MAX_SCOPE_AIRCRAFT;
        if (g_settings.scope_max_aircraft > 0 && g_settings.scope_max_aircraft < MAX_SCOPE_AIRCRAFT)
            max_ac = g_settings.scope_max_aircraft;
        int ac_count = g_scope_ac ? adsb_get_aircraft_for_scope(g_scope_ac, max_ac) : 0;
        receiver_pos_t rx = adsb_get_receiver_pos();

        // Count positioned aircraft
        int positioned = 0;
        for (int i = 0; i < ac_count; i++) {
            if (g_scope_ac[i].has_position) positioned++;
        }

        // Determine center and scale
        bool has_fix = rx.fix_valid;
        double center_lat = rx.lat, center_lon = rx.lon;

        // If no GPS fix, center on average of aircraft positions
        if (!has_fix && positioned > 0) {
            double sum_lat = 0, sum_lon = 0;
            for (int i = 0; i < ac_count; i++) {
                if (g_scope_ac[i].has_position) {
                    sum_lat += g_scope_ac[i].lat;
                    sum_lon += g_scope_ac[i].lon;
                }
            }
            center_lat = sum_lat / positioned;
            center_lon = sum_lon / positioned;
        }

        // Compute pixel positions for each aircraft
        // We need this before range calc. Use haversine-like approximation.
        // For display purposes, simple equirectangular projection is fine.
        double cos_lat = cos(center_lat * M_PI / 180.0);
        double nm_per_deg_lat = 60.0;       // 1 deg lat ≈ 60 nm
        double nm_per_deg_lon = 60.0 * cos_lat;

        // Calculate distance from center for all positioned aircraft
        static EXT_RAM_BSS_ATTR double ac_dx[MAX_SCOPE_AIRCRAFT];     // PSRAM, as are the next two
        static EXT_RAM_BSS_ATTR double ac_dy[MAX_SCOPE_AIRCRAFT];
        static EXT_RAM_BSS_ATTR double ac_dist[MAX_SCOPE_AIRCRAFT];
        memset(ac_dx, 0, sizeof(ac_dx));
        memset(ac_dy, 0, sizeof(ac_dy));
        memset(ac_dist, 0, sizeof(ac_dist));
        double max_range_nm = 0;
        for (int i = 0; i < ac_count; i++) {
            if (!g_scope_ac[i].has_position) continue;
            if (has_fix) {
                // Use precomputed haversine distance/bearing
                ac_dx[i] = g_scope_ac[i].dist_nm * sin(g_scope_ac[i].bearing_deg * M_PI / 180.0);
                ac_dy[i] = -g_scope_ac[i].dist_nm * cos(g_scope_ac[i].bearing_deg * M_PI / 180.0);  // -Y = north
                ac_dist[i] = g_scope_ac[i].dist_nm;
            } else {
                // Equirectangular from centroid
                ac_dx[i] = (g_scope_ac[i].lon - center_lon) * nm_per_deg_lon;
                ac_dy[i] = -(g_scope_ac[i].lat - center_lat) * nm_per_deg_lat;  // -Y = north
                ac_dist[i] = sqrt(ac_dx[i] * ac_dx[i] + ac_dy[i] * ac_dy[i]);
            }
            if (ac_dist[i] > max_range_nm) max_range_nm = ac_dist[i];
        }

        // Snap to nice range values (default 50nm when no positioned aircraft)
        double range_nm;
        if (positioned == 0) range_nm = 50.0;  // no positioned aircraft — nice default
        else if (max_range_nm <= 10.0) range_nm = 10.0;
        else if (max_range_nm <= 25.0) range_nm = 25.0;
        else if (max_range_nm <= 50.0) range_nm = 50.0;
        else if (max_range_nm <= 100.0) range_nm = 100.0;
        else range_nm = 200.0;

        // Apply zoom
        range_nm /= _registry.win.scope.zoom;
        _registry.win.scope.range_nm = (float)range_nm;
        double scale = (double)(cx - 20) / range_nm; // pixels per nm

        // Pan offset
        float pan_x = _registry.win.scope.pan_x;
        float pan_y = _registry.win.scope.pan_y;

        lv_layer_t layer;
        lv_canvas_init_layer(canvas, &layer);

        if (has_fix) {
            // Dynamic range rings — pick from standard distances, draw all that
            // are visible on screen with enough spacing to be readable
            static const double ring_nms[] = {1, 2, 5, 10, 25, 50, 100, 150, 200};
            static const int ring_nm_count = sizeof(ring_nms) / sizeof(ring_nms[0]);
            int ring_drawn = 0;

            for (int r = 0; r < ring_nm_count && ring_drawn < 8; r++) {
                int32_t radius = (int32_t)(ring_nms[r] * scale);

                // Skip if too small to be useful
                if (radius < 35) continue;
                // Cap radius to prevent LVGL renderer overflow
                if (radius > cw) break;

                // Skip if arc doesn't intersect canvas at all
                int32_t arc_cx = cx + (int32_t)pan_x;
                int32_t arc_cy = cy + (int32_t)pan_y;
                if (arc_cx + radius < 0 || arc_cx - radius > cw ||
                    arc_cy + radius < 0 || arc_cy - radius > ch) continue;

                // Outer rings brighter, inner rings dimmer
                bool is_outermost = (r == ring_nm_count - 1) ||
                    ((int32_t)(ring_nms[r + 1] * scale) > cw);
                lv_color_t ring_col = is_outermost ? col_ring : col_ring2;

                lv_draw_arc_dsc_t arc_dsc;
                lv_draw_arc_dsc_init(&arc_dsc);
                arc_dsc.color = ring_col;
                arc_dsc.width = 2;
                arc_dsc.center.x = cx + (int32_t)pan_x;
                arc_dsc.center.y = cy + (int32_t)pan_y;
                arc_dsc.radius = radius;
                arc_dsc.start_angle = 0;
                arc_dsc.end_angle = 360;
                arc_dsc.opa = LV_OPA_COVER;
                lv_draw_arc(&layer, &arc_dsc);

                // Label just inside the ring, north side (skip if off-canvas)
                int32_t lbl_y = cy + (int32_t)pan_y - radius + 4;
                if (lbl_y > -16 && lbl_y < ch) {
                    int nm_int = (int)ring_nms[r];
                    snprintf(ring_labels[ring_drawn], sizeof(ring_labels[ring_drawn]),
                             "%d nm", nm_int);
                    lv_draw_label_dsc_t lbl_dsc;
                    lv_draw_label_dsc_init(&lbl_dsc);
                    lbl_dsc.color = col_label;
                    lbl_dsc.font = &lv_font_montserrat_14;
                    lbl_dsc.opa = LV_OPA_COVER;
                    lbl_dsc.text = ring_labels[ring_drawn];
                    lv_area_t lbl_area;
                    lbl_area.x1 = cx + (int32_t)pan_x + 4;
                    lbl_area.y1 = lbl_y;
                    lbl_area.x2 = lbl_area.x1 + 60;
                    lbl_area.y2 = lbl_area.y1 + 16;
                    lv_draw_label(&layer, &lbl_dsc, &lbl_area);
                }

                ring_drawn++;
            }

            // Receiver dot (skip if center is way off canvas)
            int32_t rx_cx = cx + (int32_t)pan_x;
            int32_t rx_cy = cy + (int32_t)pan_y;
            if (rx_cx > -50 && rx_cx < cw + 50 && rx_cy > -50 && rx_cy < ch + 50) {
                lv_draw_arc_dsc_t rx_dsc;
                lv_draw_arc_dsc_init(&rx_dsc);
                rx_dsc.color = col_rx;
                rx_dsc.width = 4;
                rx_dsc.center.x = rx_cx;
                rx_dsc.center.y = rx_cy;
                rx_dsc.radius = 4;
                rx_dsc.start_angle = 0;
                rx_dsc.end_angle = 360;
                rx_dsc.opa = LV_OPA_COVER;
                lv_draw_arc(&layer, &rx_dsc);
            }
        } else {
            // No GPS fix — draw a scale bar in bottom-left corner
            // Pick a nice scale: find largest round distance that fits in ~1/4 canvas width
            double bar_target_px = (double)cw * 0.25;
            double bar_nm_options[] = {1, 2, 5, 10, 25, 50, 100};
            double bar_nm = 10;
            for (int i = 6; i >= 0; i--) {
                if (bar_nm_options[i] * scale <= bar_target_px) { bar_nm = bar_nm_options[i]; break; }
            }
            int32_t bar_px = (int32_t)(bar_nm * scale);
            if (bar_px < 20) bar_px = 20;
            int32_t bar_x = 16;
            int32_t bar_y = ch - 84;  // above zoom-out button (60px + 8px inset + margin)

            // Scale bar line
            lv_draw_line_dsc_t bar_dsc;
            lv_draw_line_dsc_init(&bar_dsc);
            bar_dsc.color = col_ring;
            bar_dsc.width = 2;
            bar_dsc.opa = LV_OPA_COVER;
            bar_dsc.p1.x = bar_x; bar_dsc.p1.y = bar_y;
            bar_dsc.p2.x = bar_x + bar_px; bar_dsc.p2.y = bar_y;
            lv_draw_line(&layer, &bar_dsc);
            // End caps
            bar_dsc.p1.y = bar_y - 4; bar_dsc.p2.x = bar_x; bar_dsc.p2.y = bar_y + 4;
            lv_draw_line(&layer, &bar_dsc);
            bar_dsc.p1.x = bar_x + bar_px; bar_dsc.p1.y = bar_y - 4;
            bar_dsc.p2.x = bar_x + bar_px; bar_dsc.p2.y = bar_y + 4;
            lv_draw_line(&layer, &bar_dsc);

            // Scale label
            static char scale_label[16];
            snprintf(scale_label, sizeof(scale_label), "%dnm", (int)bar_nm);
            lv_draw_label_dsc_t slbl;
            lv_draw_label_dsc_init(&slbl);
            slbl.color = col_label;
            slbl.font = &lv_font_montserrat_14;
            slbl.opa = LV_OPA_COVER;
            slbl.text = scale_label;
            lv_area_t sa;
            sa.x1 = bar_x + bar_px + 6;
            sa.y1 = bar_y - 8;
            sa.x2 = sa.x1 + 60;
            sa.y2 = sa.y1 + 16;
            lv_draw_label(&layer, &slbl, &sa);
        }

        // Draw crosshair lines (always)
        lv_draw_line_dsc_t line_dsc;
        lv_draw_line_dsc_init(&line_dsc);
        line_dsc.color = col_ring2;
        line_dsc.width = 1;
        line_dsc.opa = 60;
        line_dsc.p1.x = cx; line_dsc.p1.y = 0;
        line_dsc.p2.x = cx; line_dsc.p2.y = ch;
        lv_draw_line(&layer, &line_dsc);
        line_dsc.p1.x = 0; line_dsc.p1.y = cy;
        line_dsc.p2.x = cw; line_dsc.p2.y = cy;
        lv_draw_line(&layer, &line_dsc);

        // Cardinal labels (string literals — safe for deferred draw)
        static const char *cardinals[] = {"N", "E", "S", "W"};
        int32_t card_x[] = {cx - 4, cw - 18, cx - 4, 4};
        int32_t card_y[] = {4, cy - 8, ch - 20, cy - 8};
        for (int i = 0; i < 4; i++) {
            lv_draw_label_dsc_t cdsc;
            lv_draw_label_dsc_init(&cdsc);
            cdsc.color = col_label;
            cdsc.font = &lv_font_montserrat_14;
            cdsc.opa = LV_OPA_COVER;
            cdsc.text = cardinals[i];
            lv_area_t ca;
            ca.x1 = card_x[i]; ca.y1 = card_y[i];
            ca.x2 = ca.x1 + 20; ca.y2 = ca.y1 + 16;
            lv_draw_label(&layer, &cdsc, &ca);
        }

        // --- Trail data (recorded by scope_trail_timer_cb at 1Hz from boot) ---
        // Just reference the file-scope g_trails / g_trail_count for drawing.

        // Draw trails — budget-based to prevent watchdog on busy airspace
        // Total trail line draws capped at ~800 to stay under render budget
        #define SCOPE_TRAIL_BUDGET 800
        #define SCOPE_TRAIL_MAX_DRAW 60
        if (g_trails) {
          // Count visible trails to compute per-trail segment budget
          int visible_trails = 0;
          for (int t = 0; t < g_trail_count; t++) {
              if (g_trails[t].count < 2) continue;
              // Match the age/selection filter used in the draw loop
              int32_t t_age = 999000;
              for (int a = 0; a < ac_count; a++) {
                  if (g_scope_ac[a].icao == g_trails[t].icao) { t_age = g_scope_ac[a].age_ms; break; }
              }
              bool t_sel = (g_trails[t].icao == _registry.win.scope.selected_icao);
              if (t_age > 180000 && !t_sel) continue;
              visible_trails++;
          }
          int segs_per_trail = (visible_trails > 0) ?
              (SCOPE_TRAIL_BUDGET / visible_trails) : SCOPE_TRAIL_MAX_DRAW;
          if (segs_per_trail > SCOPE_TRAIL_MAX_DRAW) segs_per_trail = SCOPE_TRAIL_MAX_DRAW;
          if (segs_per_trail < 4) segs_per_trail = 4;  // minimum for recognizable trail

          for (int t = 0; t < g_trail_count; t++) {
            if (g_trails[t].count < 2) continue;
            int trail_alt = 0, trail_spd = 0;
            int32_t trail_age_ms = 999000;  // assume stale if not found
            for (int a = 0; a < ac_count; a++) {
                if (g_scope_ac[a].icao == g_trails[t].icao) {
                    trail_alt = g_scope_ac[a].altitude; trail_spd = g_scope_ac[a].speed;
                    trail_age_ms = g_scope_ac[a].age_ms; break;
                }
            }
            bool trail_sel = (g_trails[t].icao == _registry.win.scope.selected_icao);
            // Hide trails for aircraft aged out >180s (unless selected)
            if (trail_age_ms > 180000 && !trail_sel) continue;
            bool trail_gray = (trail_age_ms > 60000);
            int cm = _registry.win.scope.color_mode;
            // Per-segment coloring in ALT/SPD modes — use each point's recorded values
            bool per_seg = !trail_gray && (cm == 2 || cm == 3);
            lv_color_t trail_ac_color = trail_gray ? lv_color_hex(0x556677) :
                scope_aircraft_color(cm, g_trails[t].icao, trail_alt, trail_spd);
            if (trail_sel && cm == 0 && !trail_gray)
                trail_ac_color = lv_color_hex(0x4dabf7);
            int trail_width = (visible_trails > 20) ? 1 : 2;
            if (trail_sel) trail_width = 3;  // selected trail always prominent
            int total = g_trails[t].count;
            int step = (total > segs_per_trail) ? total / segs_per_trail : 1;
            int start = (g_trails[t].head - total + SCOPE_TRAIL_DEPTH) % SCOPE_TRAIL_DEPTH;
            int32_t prev_x = -1, prev_y = -1;
            int draw_idx = 0;
            int actual_segs = total / step;
            for (int j = 0; j < total; j += step) {
                int idx = (start + j) % SCOPE_TRAIL_DEPTH;
                double pt_dx = (g_trails[t].pts[idx].lon - center_lon) * nm_per_deg_lon;
                double pt_dy = -(g_trails[t].pts[idx].lat - center_lat) * nm_per_deg_lat;
                int32_t tx = cx + (int32_t)(pt_dx * scale + pan_x);
                int32_t ty = cy + (int32_t)(pt_dy * scale + pan_y);
                if (tx < 0 || tx > cw || ty < 0 || ty > ch) { prev_x = -1; draw_idx++; continue; }
                if (prev_x >= 0) {
                    lv_draw_line_dsc_t tdsc;
                    lv_draw_line_dsc_init(&tdsc);
                    tdsc.color = per_seg ?
                        scope_aircraft_color(cm, g_trails[t].icao,
                            g_trails[t].pts[idx].alt, g_trails[t].pts[idx].speed)
                        : trail_ac_color;
                    tdsc.width = trail_width;
                    tdsc.opa = trail_sel ? 220 : (uint8_t)(80 + (draw_idx * 140) / (actual_segs > 0 ? actual_segs : 1));
                    tdsc.p1.x = prev_x; tdsc.p1.y = prev_y;
                    tdsc.p2.x = tx; tdsc.p2.y = ty;
                    lv_draw_line(&layer, &tdsc);
                }
                prev_x = tx; prev_y = ty;
                draw_idx++;
            }
            // Connect to most recent point
            if (total > 1 && step > 1) {
                int last_idx = (g_trails[t].head - 1 + SCOPE_TRAIL_DEPTH) % SCOPE_TRAIL_DEPTH;
                double pt_dx = (g_trails[t].pts[last_idx].lon - center_lon) * nm_per_deg_lon;
                double pt_dy = -(g_trails[t].pts[last_idx].lat - center_lat) * nm_per_deg_lat;
                int32_t tx = cx + (int32_t)(pt_dx * scale + pan_x);
                int32_t ty = cy + (int32_t)(pt_dy * scale + pan_y);
                if (prev_x >= 0 && tx >= 0 && tx <= cw && ty >= 0 && ty <= ch) {
                    lv_draw_line_dsc_t tdsc;
                    lv_draw_line_dsc_init(&tdsc);
                    tdsc.color = per_seg ?
                        scope_aircraft_color(cm, g_trails[t].icao,
                            g_trails[t].pts[last_idx].alt, g_trails[t].pts[last_idx].speed)
                        : trail_ac_color;
                    tdsc.width = trail_width;
                    tdsc.opa = 220;
                    tdsc.p1.x = prev_x; tdsc.p1.y = prev_y;
                    tdsc.p2.x = tx; tdsc.p2.y = ty;
                    lv_draw_line(&layer, &tdsc);
                }
            }
          }
        } // end if(g_trails)

        // Draw aircraft
        int drawn = 0;
        int visible = 0;
        lv_color_t col_gray = lv_color_hex(0x667788);
        for (int i = 0; i < ac_count && drawn < MAX_SCOPE_AIRCRAFT; i++) {
            if (!g_scope_ac[i].has_position) continue;

            bool selected = (g_scope_ac[i].icao == _registry.win.scope.selected_icao);

            // Age-based visibility (matching ADS-B Scope webapp rules):
            // <30s  → full opacity, normal color
            // 30-60s → 50% opacity, normal color
            // >60s  → 35% opacity, gray color
            // >180s → skip unless selected (accessor already filters at 180s)
            int32_t age_s = g_scope_ac[i].age_ms / 1000;
            uint8_t age_opa;
            bool age_gray;
            if (age_s < 30)       { age_opa = 255; age_gray = false; }
            else if (age_s < 60)  { age_opa = 128; age_gray = false; }
            else                  { age_opa = 90;  age_gray = true;  }
            // Selected aircraft stay visible
            if (selected && age_opa < 200) age_opa = 200;

            // Convert to pixel coordinates
            int32_t ax = cx + (int32_t)(ac_dx[i] * scale + pan_x);
            int32_t ay = cy + (int32_t)(ac_dy[i] * scale + pan_y);

            // Clamp to canvas (with margin for labels)
            if (ax < 2 || ax > cw - 2 || ay < 2 || ay > ch - 2) { continue; }

            lv_color_t ac_color = age_gray ? col_gray :
                scope_aircraft_color(_registry.win.scope.color_mode,
                                     g_scope_ac[i].icao, g_scope_ac[i].altitude, g_scope_ac[i].speed);
            lv_color_t dot_color = ac_color;
            // In MONO mode, selected aircraft uses blue
            if (selected && _registry.win.scope.color_mode == 0 && !age_gray) {
                dot_color = lv_color_hex(0x4dabf7);
            }

            // Check aircraft class for helicopter icon
            bool is_heli = scope_ac_class(g_scope_ac[i].icao) == 'H';

            if (is_heli) {
                // ── Helicopter silhouette ──
                // Design A: body (dot) + tail boom + tail rotor + X rotor blades
                // Faces east at heading 0, matching the webapp SVG orientation.
                // Local coords (centered, nose/body at +lx, tail at -lx, right side at +ly):
                //   Body:       dot at (0,0)
                //   Tail boom:  (-3,0) → (-9,0)
                //   Tail rotor: (-9,-3) → (-9,3)
                //   Rotor 1:    (8,-6.5) → (-4,6.5)
                //   Rotor 2:    (8,6.5) → (-4,-6.5)
                // Scale factor: sz/12 where sz = half-extent in pixels

                int32_t sz = selected ? 11 : 7;
                double hdg_rad = g_scope_ac[i].heading * M_PI / 180.0;
                double cs = cos(hdg_rad), sn = sin(hdg_rad);

                // Rotate local (lx,ly) to screen pixel using heading convention:
                // +lx (nose/forward) → (sin θ, -cos θ), +ly (right side) → (cos θ, sin θ)
                #define HRX(lx, ly) (ax + (int32_t)(((double)(lx)*sn + (double)(ly)*cs) * sz / 12.0))
                #define HRY(lx, ly) (ay + (int32_t)((-(double)(lx)*cs + (double)(ly)*sn) * sz / 12.0))

                // Body dot
                lv_draw_arc_dsc_t bd;
                lv_draw_arc_dsc_init(&bd);
                bd.color = dot_color;
                bd.width = selected ? 4 : 3;
                bd.center.x = ax; bd.center.y = ay;
                bd.radius = selected ? 4 : 3;
                bd.start_angle = 0; bd.end_angle = 360;
                bd.opa = age_opa;
                lv_draw_arc(&layer, &bd);

                // Tail boom: extends behind body (-lx direction)
                lv_draw_line_dsc_t tl;
                lv_draw_line_dsc_init(&tl);
                tl.color = dot_color; tl.opa = age_opa;
                tl.width = selected ? 2 : 1;
                tl.p1.x = HRX(-3,0);  tl.p1.y = HRY(-3,0);
                tl.p2.x = HRX(-9,0);  tl.p2.y = HRY(-9,0);
                lv_draw_line(&layer, &tl);

                // Tail rotor: perpendicular at end of boom
                tl.width = selected ? 2 : 1;
                tl.p1.x = HRX(-9,-3); tl.p1.y = HRY(-9,-3);
                tl.p2.x = HRX(-9,3);  tl.p2.y = HRY(-9,3);
                lv_draw_line(&layer, &tl);

                // Rotor blade 1 (semi-transparent)
                tl.opa = (uint8_t)(age_opa * 7 / 10);
                tl.width = 1;
                tl.p1.x = HRX(8,-6.5); tl.p1.y = HRY(8,-6.5);
                tl.p2.x = HRX(-4,6.5); tl.p2.y = HRY(-4,6.5);
                lv_draw_line(&layer, &tl);

                // Rotor blade 2
                tl.p1.x = HRX(8,6.5);  tl.p1.y = HRY(8,6.5);
                tl.p2.x = HRX(-4,-6.5); tl.p2.y = HRY(-4,-6.5);
                lv_draw_line(&layer, &tl);

                #undef HRX
                #undef HRY

                // Selection ring
                if (selected) {
                    lv_draw_arc_dsc_t sr;
                    lv_draw_arc_dsc_init(&sr);
                    sr.color = lv_color_white();
                    sr.width = 2;
                    sr.center.x = ax; sr.center.y = ay;
                    sr.radius = 14;
                    sr.start_angle = 0; sr.end_angle = 360;
                    sr.opa = 220;
                    lv_draw_arc(&layer, &sr);
                }
            } else {
            // ── Fixed-wing icon (dot + heading line) ──

            // Aircraft dot — selected gets bigger + outer ring for emphasis
            lv_draw_arc_dsc_t ac_dsc;
            lv_draw_arc_dsc_init(&ac_dsc);
            ac_dsc.color = dot_color;
            ac_dsc.width = selected ? 5 : 3;
            ac_dsc.center.x = ax;
            ac_dsc.center.y = ay;
            ac_dsc.radius = selected ? 5 : 3;
            ac_dsc.start_angle = 0;
            ac_dsc.end_angle = 360;
            ac_dsc.opa = age_opa;
            lv_draw_arc(&layer, &ac_dsc);

            // Selection ring — white outline to make selected aircraft pop
            if (selected) {
                lv_draw_arc_dsc_t sel_ring;
                lv_draw_arc_dsc_init(&sel_ring);
                sel_ring.color = lv_color_white();
                sel_ring.width = 2;
                sel_ring.center.x = ax;
                sel_ring.center.y = ay;
                sel_ring.radius = 14;
                sel_ring.start_angle = 0;
                sel_ring.end_angle = 360;
                sel_ring.opa = 220;
                lv_draw_arc(&layer, &sel_ring);
            }

            // Heading line
            if (g_scope_ac[i].has_heading) {
                double hdg_rad = g_scope_ac[i].heading * M_PI / 180.0;
                int32_t hlen = selected ? 22 : 12;
                int32_t hx = ax + (int32_t)(hlen * sin(hdg_rad));
                int32_t hy = ay - (int32_t)(hlen * cos(hdg_rad));

                lv_draw_line_dsc_t hdg_dsc;
                lv_draw_line_dsc_init(&hdg_dsc);
                hdg_dsc.color = dot_color;
                hdg_dsc.width = selected ? 3 : 2;
                hdg_dsc.opa = age_opa;
                hdg_dsc.p1.x = ax; hdg_dsc.p1.y = ay;
                hdg_dsc.p2.x = hx; hdg_dsc.p2.y = hy;
                lv_draw_line(&layer, &hdg_dsc);
            }
            } // end fixed-wing

            // Callsign + FL label (static buffer!)
            if (g_scope_ac[i].callsign[0]) {
                snprintf(ac_labels[drawn], sizeof(ac_labels[drawn]), "%s FL%d",
                         g_scope_ac[i].callsign, g_scope_ac[i].altitude / 100);
            } else {
                snprintf(ac_labels[drawn], sizeof(ac_labels[drawn]), "%06lX FL%d",
                         (unsigned long)g_scope_ac[i].icao, g_scope_ac[i].altitude / 100);
            }

            lv_draw_label_dsc_t acdsc;
            lv_draw_label_dsc_init(&acdsc);
            acdsc.color = age_gray ? col_gray : ((selected && _registry.win.scope.color_mode == 0) ? lv_color_hex(0x4dabf7) : ac_color);
            acdsc.font = &lv_font_montserrat_14;
            acdsc.opa = (age_opa < 200) ? age_opa : 200;
            acdsc.text = ac_labels[drawn];
            lv_area_t ac_area;
            ac_area.x1 = ax + 18;
            ac_area.y1 = ay - 8;
            ac_area.x2 = ac_area.x1 + 160;
            ac_area.y2 = ac_area.y1 + 16;
            lv_draw_label(&layer, &acdsc, &ac_area);

            drawn++;
            visible++;
        }

        lv_canvas_finish_layer(canvas, &layer);
        // Force LVGL to see the new pixel data:
        // 1. Re-set buffer flushes the image cache (LVGL 9 canvas = image widget)
        // 2. Invalidate marks the area dirty for the current render cycle
        // Both are needed. This runs inside lv_timer_handler() context via LVGL timer.
        lv_canvas_set_buffer(canvas, _registry.win.scope.canvas_buf,
                             _registry.win.scope.canvas_w, _registry.win.scope.canvas_h,
                             LV_COLOR_FORMAT_RGB565);
        lv_obj_invalidate(canvas);

        // Store visible count
        _registry.win.scope.visible_count = visible;

        // --- Adaptive FPS based on actual render time ---
        int64_t render_end = esp_timer_get_time();
        uint32_t render_us = (uint32_t)(render_end - render_start);
        _registry.win.scope.last_render_us = render_us;

        // Determine target period
        uint32_t target_period_ms;
        if (g_settings.scope_fps_cap > 0) {
            // User-set FPS cap
            target_period_ms = 1000 / g_settings.scope_fps_cap;
        } else {
            // Auto: aim for render time < 60% of frame period (leave headroom for LVGL + touch)
            // Minimum: render_ms * 1.7 (so render is ~60% of frame time)
            uint32_t render_ms = render_us / 1000;
            uint32_t min_period = (render_ms < 10) ? 33 :     // <10ms render → 30fps
                                  (render_ms < 30) ? 50 :     // <30ms → 20fps
                                  (render_ms < 60) ? 100 :    // <60ms → 10fps
                                  (render_ms < 100) ? 200 :   // <100ms → 5fps
                                  (render_ms < 200) ? 500 :   // <200ms → 2fps
                                  1000;                        // >200ms → 1fps
            target_period_ms = min_period;
        }

        // Clamp to 1-30 FPS range
        if (target_period_ms < 33) target_period_ms = 33;    // max 30fps
        if (target_period_ms > 1000) target_period_ms = 1000; // min 1fps

        if (_registry.win.scope.redraw_timer) {
            lv_timer_set_period(_registry.win.scope.redraw_timer, target_period_ms);
        }

        // Update info label with visible count
        char info[128];
        if (has_fix) {
            snprintf(info, sizeof(info), "%.0fnm  %d ac  %d pos  %d vis  ~%lu FPS",
                     range_nm, ac_count, positioned, visible, (unsigned long)(1000 / target_period_ms));
        } else {
            snprintf(info, sizeof(info), "%d ac  %d pos  %d vis  ~%lu FPS  no GPS",
                     ac_count, positioned, visible, (unsigned long)(1000 / target_period_ms));
        }
        if (_registry.win.scope.info_label)
            lv_label_set_text(_registry.win.scope.info_label, info);

        // Update detail label for selected aircraft
        if (_registry.win.scope.detail_label) {
            if (_registry.win.scope.selected_icao != 0) {
                for (int i = 0; i < ac_count; i++) {
                    if (g_scope_ac[i].icao == _registry.win.scope.selected_icao) {
                        bool det_gray = (g_scope_ac[i].age_ms > 60000);
                        lv_color_t det_color = det_gray ? lv_color_hex(0x667788) :
                            ((_registry.win.scope.color_mode == 0)
                            ? lv_color_hex(0x4dabf7)
                            : scope_aircraft_color(_registry.win.scope.color_mode,
                                                   g_scope_ac[i].icao, g_scope_ac[i].altitude, g_scope_ac[i].speed));
                        lv_obj_set_style_text_color(_registry.win.scope.detail_label, det_color, (lv_style_selector_t)LV_PART_MAIN);
                        char det[400];
                        int p = 0;
                        // Line 1: callsign + ICAO + msgs
                        p += snprintf(det + p, sizeof(det) - p, "%s  %06lX  %lu msgs",
                                     g_scope_ac[i].callsign[0] ? g_scope_ac[i].callsign : "----",
                                     (unsigned long)g_scope_ac[i].icao,
                                     (unsigned long)g_scope_ac[i].msg_count);
                        // Line 2: ALT SPD HDG V/S
                        p += snprintf(det + p, sizeof(det) - p, "\nALT %d  SPD %d  HDG %d\xC2\xB0  V/S %+d",
                                     g_scope_ac[i].altitude, g_scope_ac[i].speed, g_scope_ac[i].heading, g_scope_ac[i].vert_rate);
                        // Line 3: distance + bearing + age
                        if (has_fix && g_scope_ac[i].has_position) {
                            p += snprintf(det + p, sizeof(det) - p, "\n%.1fnm  %d\xC2\xB0  %ds ago",
                                         g_scope_ac[i].dist_nm, (int)g_scope_ac[i].bearing_deg, (int)(g_scope_ac[i].age_ms / 1000));
                        } else {
                            p += snprintf(det + p, sizeof(det) - p, "\n%ds ago%s",
                                         (int)(g_scope_ac[i].age_ms / 1000), has_fix ? "" : "  (no GPS)");
                        }
                        // Lines 4–5: aircraft DB info (registration, type, model, owner)
                        {
                            aircraft_db_entry_t db;   // the cache only: this runs on the LVGL task
                            if (aircraft_db_lookup_cached(g_scope_ac[i].icao, &db)) {
                                bool show_reg = db.reg[0] &&
                                    strncmp(db.reg, g_scope_ac[i].callsign, sizeof(db.reg)) != 0;
                                p += snprintf(det + p, sizeof(det) - p, "\n%s%s%s%s%s",
                                             show_reg ? db.reg : "",
                                             show_reg && db.typecode[0] ? "  " : "",
                                             db.typecode[0] ? db.typecode : "",
                                             db.model[0] ? "  " : "",
                                             db.model[0] ? db.model : "");
                                if (db.owner[0]) {
                                    p += snprintf(det + p, sizeof(det) - p, "\n%s", db.owner);
                                }
                            }
                        }
                        lv_label_set_text(_registry.win.scope.detail_label, det);
                        break;
                    }
                }
            } else {
                lv_label_set_text(_registry.win.scope.detail_label, "");
            }
        }
    }

} // namespace Lvgl_Ui
