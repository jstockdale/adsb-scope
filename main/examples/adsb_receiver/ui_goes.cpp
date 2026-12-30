/*
 * ui_goes.cpp — GOES HRIT app shell (plan G1, DESIGN-GOES-HRIT.md §7.4).
 *
 * Registered on ui_router with declared memory budgets (1024 kB PSRAM,
 * 32 kB internal SRAM). Allocates its two RGB565 canvases (~32 KiB BPSK
 * constellation + ~259 KiB Full-Disk preview) on open and frees both in
 * their own LV_EVENT_DELETE callbacks (0 B PSRAM retained after exit).
 *
 * Pulls ui_goes_snap_t from ui_model; while no live GOES receiver has
 * published yet, renders deterministic DEMO data across all three tabs
 * (Aim, Image, EMWIN).
 */
#include "ui_internal.h"
#include "ui_model.h"
#include "ui_goes_core.h"

namespace Lvgl_Ui
{
    namespace
    {
        constexpr int32_t kConstSize = 128;   // 128x128 RGB565 = 32 KiB PSRAM
        constexpr int32_t kDiskSize  = 360;   // 360x360 RGB565 = 259.2 KiB PSRAM

        lv_obj_t *make_goes_canvas(lv_obj_t *parent, int32_t w, int32_t h,
                                   void **out_buf, int32_t *out_stride_px)
        {
            *out_buf = nullptr;
            *out_stride_px = 0;
            lv_obj_t *c = lv_canvas_create(parent);
            lv_draw_buf_t *db = c ? lv_draw_buf_create(w, h, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO)
                                  : nullptr;
            if (!c || !db) {
                if (c) lv_obj_delete(c);
                if (db) lv_draw_buf_destroy(db);
                return nullptr;
            }
            lv_canvas_set_draw_buf(c, db);
            lv_canvas_fill_bg(c, lv_color_hex(0x08121E), LV_OPA_COVER);
            lv_obj_add_event_cb(c, [](lv_event_t *e) {
                lv_obj_t *canvas = lv_event_get_target_obj(e);
                lv_draw_buf_t *b = static_cast<lv_draw_buf_t *>(lv_event_get_user_data(e));
                lv_image_set_src(canvas, NULL);
                if (b) {
                    lv_image_cache_drop(b);
                    lv_draw_buf_destroy(b);
                }
            }, LV_EVENT_DELETE, db);
            *out_buf = db->data;
            *out_stride_px = (int32_t)(db->header.stride / sizeof(uint16_t));
            return c;
        }
    }

    void System::win_goes_redraw_disk(void)
    {
        auto &g = _registry.win.goes;
        if (g.disk_canvas && g.disk_buf && g.disk_size > 0 && g.disk_stride_px >= g.disk_size) {
            ui_goes_render_demo_disk(static_cast<uint16_t *>(g.disk_buf),
                                     g.disk_size, g.disk_size, g.disk_stride_px,
                                     g.active_band, g.active_pal);
            lv_obj_invalidate(g.disk_canvas);
            g.disk_rendered = true;
        }
        for (int b = 0; b < UI_GOES_BAND_COUNT; b++) {
            if (!g.band_btns[b]) continue;
            bool sel = (g.active_band == (ui_goes_band_t)b);
            lv_obj_set_style_bg_color(g.band_btns[b],
                lv_color_hex(sel ? 0x0E7490 : 0x102336), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(g.band_btns[b],
                lv_color_hex(sel ? 0x38BDF8 : 0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
        }
        if (g.pal_btn_label) {
            lv_label_set_text(g.pal_btn_label, ui_goes_palette_name(g.active_pal));
        }
        if (g.disk_meta_label) {
            lv_label_set_text(g.disk_meta_label, ui_goes_band_meta(g.active_band));
        }
    }

    void System::win_goes_select_tab(ui_goes_tab_t tab)
    {
        auto &g = _registry.win.goes;
        if ((int)tab < 0 || tab >= UI_GOES_TAB_COUNT)
            tab = UI_GOES_TAB_AIM;
        g.active_tab = tab;

        for (int t = 0; t < UI_GOES_TAB_COUNT; t++) {
            bool active = (t == (int)tab);
            if (g.tab_views[t]) {
                if (active) lv_obj_remove_flag(g.tab_views[t], LV_OBJ_FLAG_HIDDEN);
                else        lv_obj_add_flag(g.tab_views[t], LV_OBJ_FLAG_HIDDEN);
            }
            if (g.tab_btns[t]) {
                lv_obj_set_style_bg_color(g.tab_btns[t],
                    lv_color_hex(active ? 0x0E7490 : 0x0F1F30), (lv_style_selector_t)LV_PART_MAIN);
                lv_obj_set_style_border_color(g.tab_btns[t],
                    lv_color_hex(active ? 0x38BDF8 : 0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
            }
        }

        if (tab == UI_GOES_TAB_IMAGE && !g.disk_rendered) {
            win_goes_redraw_disk();
        } else if (tab == UI_GOES_TAB_AIM) {
            win_goes_refresh();
        }
    }

    void System::win_goes_refresh(void)
    {
        auto &g = _registry.win.goes;
        if (!g.root) return;

        ui_goes_snap_t snap = {};
        if (ui_model_goes_read(&snap, &g.last_seq)) {
            g.live_seen = snap.live;
        }
        if (!g.live_seen) {
            ui_goes_demo_snapshot(g.demo_tick++, &snap);
        } else if (snap.satellite[0] == '\0') {
            // Live mode active, no new seqlock publish on this tick -> keep screen as-is
            return;
        }

        // Mode pill (DEMO amber vs LIVE green)
        if (g.mode_badge && g.mode_badge_label) {
            lv_label_set_text(g.mode_badge_label, snap.live ? "LIVE" : "DEMO");
            lv_obj_set_style_bg_color(g.mode_badge,
                lv_color_hex(snap.live ? 0x14532D : 0x452A0B), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(g.mode_badge,
                lv_color_hex(snap.live ? 0x22C55E : 0xF59E0B), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(g.mode_badge_label,
                lv_color_hex(snap.live ? 0x4ADE80 : 0xFBBF24), (lv_style_selector_t)LV_PART_MAIN);
        }

        // Only repaint Aim widgets while Aim tab is visible
        if (g.active_tab != UI_GOES_TAB_AIM)
            return;

        uint32_t vit_hex = ui_goes_vit_color_hex(snap.vit_avg);
        if (g.lock_badge && g.lock_label) {
            char lock_txt[32];
            snprintf(lock_txt, sizeof(lock_txt), "%s  (%s)",
                     snap.locked ? "LOCKED" : "SEARCHING",
                     ui_goes_vit_label(snap.vit_avg));
            lv_label_set_text(g.lock_label, lock_txt);
            lv_obj_set_style_border_color(g.lock_badge, lv_color_hex(vit_hex), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(g.lock_label, lv_color_hex(vit_hex), (lv_style_selector_t)LV_PART_MAIN);
        }

        if (g.snr_bar && g.snr_label) {
            lv_bar_set_value(g.snr_bar, ui_goes_snr_pct(snap.snr_db), LV_ANIM_OFF);
            lv_obj_set_style_bg_color(g.snr_bar, lv_color_hex(vit_hex), (lv_style_selector_t)LV_PART_INDICATOR);
            char snr_txt[32];
            snprintf(snr_txt, sizeof(snr_txt), "SNR: %.1f dB", (double)snap.snr_db);
            lv_label_set_text(g.snr_label, snr_txt);
        }

        if (g.vit_label) {
            char vit_txt[40];
            snprintf(vit_txt, sizeof(vit_txt), "vit_avg: %u / frame", (unsigned)snap.vit_avg);
            lv_label_set_text(g.vit_label, vit_txt);
            lv_obj_set_style_text_color(g.vit_label, lv_color_hex(vit_hex), (lv_style_selector_t)LV_PART_MAIN);
        }

        if (g.const_canvas && g.const_buf && g.const_stride_px >= kConstSize) {
            ui_goes_render_constellation(static_cast<uint16_t *>(g.const_buf),
                                         kConstSize, kConstSize, g.const_stride_px,
                                         &snap, g.demo_tick * 17u + snap.rs_ok);
            lv_obj_invalidate(g.const_canvas);
        }

        if (g.telem_label) {
            char telem[256];
            ui_goes_format_telemetry(&snap, telem, sizeof(telem));
            lv_label_set_text(g.telem_label, telem);
        }
    }

    void System::init_win_goes(void)
    {
        lv_display_t *disp = lv_display_get_default();
        int32_t w = lv_display_get_horizontal_resolution(disp);
        int32_t h = lv_display_get_vertical_resolution(disp);

        if (_registry.win.goes.update_timer) {
            lv_timer_delete(_registry.win.goes.update_timer);
            _registry.win.goes.update_timer = nullptr;
        }
        _registry.win.goes = {};

        auto &g = _registry.win.goes;
        g.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(g.root, lv_color_hex(0x06101B), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(g.root, w, h);
        lv_obj_set_scrollbar_mode(g.root, LV_SCROLLBAR_MODE_OFF);

        lv_obj_add_event_cb(g.root, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (self->_registry.win.goes.root != lv_event_get_target_obj(e)) return;
            if (self->_registry.win.goes.update_timer) {
                lv_timer_delete(self->_registry.win.goes.update_timer);
                self->_registry.win.goes.update_timer = nullptr;
            }
            self->_registry.win.goes = {};
        }, LV_EVENT_DELETE, this);

        // Status bar
        int32_t status_h = 50;
        init_status_bar(g.root);

        // Title bar
        int32_t title_h = 72;
        lv_obj_t *title_bar = lv_obj_create(g.root);
        lv_obj_set_size(title_bar, w, title_h);
        lv_obj_set_pos(title_bar, 0, status_h);
        lv_obj_set_style_bg_color(title_bar, lv_color_hex(0x0B3D6B), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(title_bar, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(title_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(title_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_hor(title_bar, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(title_bar, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *title_lbl = lv_label_create(title_bar);
        lv_label_set_text(title_lbl, LV_SYMBOL_IMAGE " GOES HRIT");
        lv_obj_set_style_text_font(title_lbl, &lv_font_montserrat_28, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(title_lbl, lv_color_hex(0xE0F2FE), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_align(title_lbl, LV_ALIGN_LEFT_MID, 0, 0);

        g.mode_badge = lv_obj_create(title_bar);
        lv_obj_set_size(g.mode_badge, LV_SIZE_CONTENT, 32);
        lv_obj_set_style_bg_color(g.mode_badge, lv_color_hex(0x452A0B), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(g.mode_badge, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(g.mode_badge, lv_color_hex(0xF59E0B), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(g.mode_badge, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(g.mode_badge, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_hor(g.mode_badge, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_ver(g.mode_badge, 4, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(g.mode_badge, LV_OBJ_FLAG_SCROLLABLE);
        g.mode_badge_label = lv_label_create(g.mode_badge);
        lv_label_set_text(g.mode_badge_label, "DEMO");
        lv_obj_set_style_text_font(g.mode_badge_label, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(g.mode_badge_label, lv_color_hex(0xFBBF24), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(g.mode_badge_label);
        lv_obj_align_to(g.mode_badge, title_lbl, LV_ALIGN_OUT_RIGHT_MID, 12, 0);

        lv_obj_t *close_btn = lv_button_create(title_bar);
        lv_obj_set_size(close_btn, 48, 48);
        lv_obj_align(close_btn, LV_ALIGN_RIGHT_MID, -2, 0);
        lv_obj_set_style_bg_color(close_btn, lv_color_hex(0x164E63), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(close_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(close_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(close_btn, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_t *close_lbl = lv_label_create(close_btn);
        lv_label_set_text(close_lbl, LV_SYMBOL_CLOSE);
        lv_obj_set_style_text_color(close_lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(close_lbl);
        lv_obj_add_event_cb(close_btn, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            self->set_vibration();
            self->return_home();
        }, LV_EVENT_ALL, this);

        // 3-tab switcher bar (Aim | Image | EMWIN)
        int32_t tab_top = status_h + title_h + 8;
        int32_t tab_h = 48;
        lv_obj_t *tab_bar = lv_obj_create(g.root);
        lv_obj_set_size(tab_bar, w - 20, tab_h);
        lv_obj_set_pos(tab_bar, 10, tab_top);
        lv_obj_set_style_bg_opa(tab_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(tab_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(tab_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(tab_bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(tab_bar, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(tab_bar, LV_OBJ_FLAG_SCROLLABLE);

        static const char *kTabLabels[UI_GOES_TAB_COUNT] = { "Aim", "Image", "EMWIN" };
        for (int t = 0; t < UI_GOES_TAB_COUNT; t++) {
            lv_obj_t *btn = lv_button_create(tab_bar);
            g.tab_btns[t] = btn;
            lv_obj_set_height(btn, tab_h);
            lv_obj_set_flex_grow(btn, 1);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x0F1F30), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(btn, lv_color_hex(0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(btn, 1, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(btn, 8, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_shadow_width(btn, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *lbl = lv_label_create(btn);
            lv_label_set_text(lbl, kTabLabels[t]);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_center(lbl);
            lv_obj_set_user_data(btn, (void *)(intptr_t)t);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
                haptic_tick();
                self->win_goes_select_tab((ui_goes_tab_t)idx);
            }, LV_EVENT_ALL, this);
        }

        int32_t body_top = tab_top + tab_h + 10;
        int32_t body_h   = h - body_top - 10;

        // ── Tab 0: Dish Aiming View ──────────────────────────────────────────
        lv_obj_t *aim = lv_obj_create(g.root);
        g.tab_views[UI_GOES_TAB_AIM] = aim;
        lv_obj_set_size(aim, w - 20, body_h);
        lv_obj_set_pos(aim, 10, body_top);
        lv_obj_set_style_bg_opa(aim, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(aim, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(aim, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(aim, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(aim, 12, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_scrollbar_mode(aim, LV_SCROLLBAR_MODE_AUTO);

        // Lock status banner
        g.lock_badge = lv_obj_create(aim);
        lv_obj_set_size(g.lock_badge, LV_PCT(100), 64);
        lv_obj_set_style_bg_color(g.lock_badge, lv_color_hex(0x0D1E30), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(g.lock_badge, lv_color_hex(0x22C55E), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(g.lock_badge, 2, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(g.lock_badge, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(g.lock_badge, LV_OBJ_FLAG_SCROLLABLE);
        g.lock_label = lv_label_create(g.lock_badge);
        lv_label_set_text(g.lock_label, "SEARCHING");
        lv_obj_set_style_text_font(g.lock_label, &lv_font_montserrat_28, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(g.lock_label, lv_color_hex(0x22C55E), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(g.lock_label);

        // Signal quality row: SNR bar + vit_avg on left, 128x128 BPSK constellation on right
        lv_obj_t *sig_card = lv_obj_create(aim);
        lv_obj_set_size(sig_card, LV_PCT(100), 176);
        lv_obj_set_style_bg_color(sig_card, lv_color_hex(0x0D1E30), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(sig_card, lv_color_hex(0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(sig_card, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(sig_card, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(sig_card, 12, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(sig_card, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(sig_card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(sig_card, 12, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(sig_card, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *sig_left = lv_obj_create(sig_card);
        lv_obj_set_size(sig_left, LV_SIZE_CONTENT, LV_PCT(100));
        lv_obj_set_flex_grow(sig_left, 1);
        lv_obj_set_style_bg_opa(sig_left, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(sig_left, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(sig_left, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(sig_left, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(sig_left, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_row(sig_left, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(sig_left, LV_OBJ_FLAG_SCROLLABLE);

        g.snr_label = lv_label_create(sig_left);
        lv_label_set_text(g.snr_label, "SNR: 0.0 dB");
        lv_obj_set_style_text_font(g.snr_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(g.snr_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);

        g.snr_bar = lv_bar_create(sig_left);
        lv_obj_set_size(g.snr_bar, LV_PCT(100), 22);
        lv_bar_set_range(g.snr_bar, 0, 100);
        lv_bar_set_value(g.snr_bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(g.snr_bar, lv_color_hex(0x1E293B), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_color(g.snr_bar, lv_color_hex(0x22C55E), (lv_style_selector_t)LV_PART_INDICATOR);
        lv_obj_set_style_radius(g.snr_bar, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(g.snr_bar, 6, (lv_style_selector_t)LV_PART_INDICATOR);

        g.vit_label = lv_label_create(sig_left);
        lv_label_set_text(g.vit_label, "vit_avg: -- / frame");
        lv_obj_set_style_text_font(g.vit_label, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(g.vit_label, lv_color_hex(0x94A3B8), (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_t *const_frame = lv_obj_create(sig_card);
        lv_obj_set_size(const_frame, kConstSize + 8, kConstSize + 8);
        lv_obj_set_style_bg_color(const_frame, lv_color_hex(0x08121E), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(const_frame, lv_color_hex(0x38BDF8), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(const_frame, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(const_frame, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(const_frame, 3, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(const_frame, LV_OBJ_FLAG_SCROLLABLE);

        g.const_canvas = make_goes_canvas(const_frame, kConstSize, kConstSize,
                                          &g.const_buf, &g.const_stride_px);
        if (g.const_canvas) {
            lv_obj_center(g.const_canvas);
        }

        // Telemetry readout card
        lv_obj_t *telem_card = lv_obj_create(aim);
        lv_obj_set_size(telem_card, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(telem_card, lv_color_hex(0x0D1E30), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(telem_card, lv_color_hex(0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(telem_card, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(telem_card, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(telem_card, 14, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(telem_card, LV_OBJ_FLAG_SCROLLABLE);

        g.telem_label = lv_label_create(telem_card);
        lv_obj_set_width(g.telem_label, LV_PCT(100));
        lv_obj_set_style_text_font(g.telem_label, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(g.telem_label, lv_color_hex(0xCBD5E1), (lv_style_selector_t)LV_PART_MAIN);
        lv_label_set_text(g.telem_label, "Initializing GOES-18...");

        // Aiming legend card
        lv_obj_t *legend_card = lv_obj_create(aim);
        lv_obj_set_size(legend_card, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(legend_card, lv_color_hex(0x0A1624), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(legend_card, lv_color_hex(0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(legend_card, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(legend_card, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(legend_card, 12, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(legend_card, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *legend_lbl = lv_label_create(legend_card);
        lv_obj_set_width(legend_lbl, LV_PCT(100));
        lv_obj_set_style_text_font(legend_lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(legend_lbl, lv_color_hex(0x94A3B8), (lv_style_selector_t)LV_PART_MAIN);
        lv_label_set_text(legend_lbl,
            "vit_avg guide (goestools scale):\n"
            "<=100 Solid lock  |  101-400 Fragile  |  401-1000 Dish edge  |  >1000 No signal");

        // ── Tab 1: Full-Disk Image Viewer ────────────────────────────────────
        lv_obj_t *img = lv_obj_create(g.root);
        g.tab_views[UI_GOES_TAB_IMAGE] = img;
        lv_obj_set_size(img, w - 20, body_h);
        lv_obj_set_pos(img, 10, body_top);
        lv_obj_set_style_bg_opa(img, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(img, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(img, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(img, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(img, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(img, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);

        // Band selector row + palette toggle
        lv_obj_t *ctrl_row = lv_obj_create(img);
        lv_obj_set_size(ctrl_row, LV_PCT(100), 46);
        lv_obj_set_style_bg_opa(ctrl_row, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(ctrl_row, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(ctrl_row, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(ctrl_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(ctrl_row, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(ctrl_row, LV_OBJ_FLAG_SCROLLABLE);

        for (int b = 0; b < UI_GOES_BAND_COUNT; b++) {
            lv_obj_t *bb = lv_button_create(ctrl_row);
            g.band_btns[b] = bb;
            lv_obj_set_height(bb, 44);
            lv_obj_set_flex_grow(bb, 1);
            lv_obj_set_style_bg_color(bb, lv_color_hex(0x102336), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(bb, lv_color_hex(0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(bb, 1, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(bb, 8, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_shadow_width(bb, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *bl = lv_label_create(bb);
            lv_label_set_text(bl, ui_goes_band_name((ui_goes_band_t)b));
            lv_obj_set_style_text_font(bl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(bl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_center(bl);
            lv_obj_set_user_data(bb, (void *)(intptr_t)b);
            lv_obj_add_event_cb(bb, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
                haptic_tick();
                self->_registry.win.goes.active_band = (ui_goes_band_t)idx;
                self->win_goes_redraw_disk();
            }, LV_EVENT_ALL, this);
        }

        lv_obj_t *pal_btn = lv_button_create(ctrl_row);
        lv_obj_set_size(pal_btn, 132, 44);
        lv_obj_set_style_bg_color(pal_btn, lv_color_hex(0x1E293B), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(pal_btn, lv_color_hex(0x38BDF8), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(pal_btn, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(pal_btn, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(pal_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        g.pal_btn_label = lv_label_create(pal_btn);
        lv_label_set_text(g.pal_btn_label, ui_goes_palette_name(g.active_pal));
        lv_obj_set_style_text_font(g.pal_btn_label, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(g.pal_btn_label, lv_color_hex(0x7DD3FC), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(g.pal_btn_label);
        lv_obj_add_event_cb(pal_btn, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            haptic_tick();
            self->_registry.win.goes.active_pal =
                (self->_registry.win.goes.active_pal == UI_GOES_PAL_ENHANCED)
                    ? UI_GOES_PAL_GRAY : UI_GOES_PAL_ENHANCED;
            self->win_goes_redraw_disk();
        }, LV_EVENT_ALL, this);

        // Full-Disk preview canvas (360x360 RGB565 in PSRAM, freed on LV_EVENT_DELETE)
        int32_t disk_px = (w - 40 < kDiskSize) ? (w - 40) : kDiskSize;
        g.disk_size = disk_px;
        lv_obj_t *disk_frame = lv_obj_create(img);
        lv_obj_set_size(disk_frame, disk_px + 10, disk_px + 10);
        lv_obj_set_style_bg_color(disk_frame, lv_color_hex(0x040810), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(disk_frame, lv_color_hex(0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(disk_frame, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(disk_frame, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(disk_frame, 4, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(disk_frame, LV_OBJ_FLAG_SCROLLABLE);

        g.disk_canvas = make_goes_canvas(disk_frame, disk_px, disk_px,
                                         &g.disk_buf, &g.disk_stride_px);
        if (g.disk_canvas) {
            lv_obj_center(g.disk_canvas);
        }

        // Metadata footer
        lv_obj_t *meta_card = lv_obj_create(img);
        lv_obj_set_size(meta_card, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(meta_card, lv_color_hex(0x0D1E30), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(meta_card, lv_color_hex(0x1E3A5F), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(meta_card, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(meta_card, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(meta_card, 12, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(meta_card, LV_OBJ_FLAG_SCROLLABLE);

        g.disk_meta_label = lv_label_create(meta_card);
        lv_obj_set_width(g.disk_meta_label, LV_PCT(100));
        lv_obj_set_style_text_font(g.disk_meta_label, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(g.disk_meta_label, lv_color_hex(0xCBD5E1), (lv_style_selector_t)LV_PART_MAIN);
        lv_label_set_text(g.disk_meta_label, ui_goes_band_meta(g.active_band));

        // ── Tab 2: EMWIN Alert Ticker ────────────────────────────────────────
        lv_obj_t *emwin = lv_obj_create(g.root);
        g.tab_views[UI_GOES_TAB_EMWIN] = emwin;
        lv_obj_set_size(emwin, w - 20, body_h);
        lv_obj_set_pos(emwin, 10, body_top);
        lv_obj_set_style_bg_opa(emwin, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(emwin, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(emwin, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(emwin, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(emwin, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_scrollbar_mode(emwin, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_add_flag(emwin, LV_OBJ_FLAG_SCROLL_MOMENTUM);
        lv_obj_add_flag(emwin, LV_OBJ_FLAG_HIDDEN);

        size_t n_emwin = ui_goes_demo_emwin_count();
        for (size_t i = 0; i < n_emwin; i++) {
            const ui_goes_emwin_item_t *it = ui_goes_demo_emwin_get(i);
            if (!it) continue;

            uint32_t border_hex = (it->priority == 1) ? 0xEF4444u
                                : (it->priority == 2) ? 0xF59E0Bu
                                : 0x38BDF8u;
            uint32_t bg_hex     = (it->priority == 1) ? 0x261015u : 0x0D1E30u;

            lv_obj_t *card = lv_obj_create(emwin);
            lv_obj_set_size(card, LV_PCT(100), LV_SIZE_CONTENT);
            lv_obj_set_style_bg_color(card, lv_color_hex(bg_hex), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(card, lv_color_hex(border_hex), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(card, (it->priority == 1) ? 2 : 1, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(card, 10, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_pad_all(card, 12, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_style_pad_row(card, 6, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

            char hdr[96];
            snprintf(hdr, sizeof(hdr), "[VCID %u  %s] %s",
                     (unsigned)it->vcid, it->utc_time, it->title);
            lv_obj_t *hl = lv_label_create(card);
            lv_obj_set_width(hl, LV_PCT(100));
            lv_label_set_text(hl, hdr);
            lv_obj_set_style_text_font(hl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(hl, lv_color_hex(border_hex), (lv_style_selector_t)LV_PART_MAIN);

            lv_obj_t *bl = lv_label_create(card);
            lv_obj_set_width(bl, LV_PCT(100));
            lv_label_set_text(bl, it->body);
            lv_obj_set_style_text_font(bl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(bl, lv_color_hex(0xE2E8F0), (lv_style_selector_t)LV_PART_MAIN);
        }

        // Swipe to return home
        lv_obj_add_event_cb(g.root, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_GESTURE) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
            if ((dir == LV_DIR_LEFT || dir == LV_DIR_RIGHT) && self->_edge_touch_flag) {
                self->set_vibration();
                self->return_home();
                self->_edge_touch_flag = false;
            }
        }, LV_EVENT_ALL, this);

        lv_obj_update_layout(g.root);

        g.update_timer = lv_timer_create([](lv_timer_t *t) {
            static_cast<System *>(lv_timer_get_user_data(t))->win_goes_refresh();
        }, 250, this);

        _current_win = Current_Win::GOES;
        win_goes_select_tab(UI_GOES_TAB_AIM);
    }

} // namespace Lvgl_Ui
