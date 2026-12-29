/*
 * ui_settings.cpp — Device settings screen (mechanically split from lvgl_ui.cpp).
 */
#include "ui_internal.h"
#include "class_driver.h"
#include "meshtastic_task.h"
#include "meshy_dm_picker.h"
#include "meshy_channels.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_mac.h"
#include "esp_flash.h"
#include <sys/time.h>

namespace Lvgl_Ui
{
    // ================================================================
    // Settings — Device configuration
    // ================================================================
    void System::settings_update_meshy_rows(void)
    {
        bool mc = (g_settings.meshy_protocol == 1);

        if (_registry.win.settings.meshy_proto_btn) {
            lv_obj_set_style_border_color(_registry.win.settings.meshy_proto_btn,
                lv_color_hex(mc ? 0x38BDF8 : 0x2A4A56), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *lbl = lv_obj_get_child(_registry.win.settings.meshy_proto_btn, 0);
            if (lbl) {
                lv_obj_set_style_text_color(lbl,
                    lv_color_hex(mc ? 0x38BDF8 : 0x00E5A0), (lv_style_selector_t)LV_PART_MAIN);
            }
        }

        if (_registry.win.settings.meshy_mc_net_row) {
            if (mc) lv_obj_remove_flag(_registry.win.settings.meshy_mc_net_row, LV_OBJ_FLAG_HIDDEN);
            else    lv_obj_add_flag(_registry.win.settings.meshy_mc_net_row, LV_OBJ_FLAG_HIDDEN);
        }
        if (_registry.win.settings.meshy_mc_rf_row) {
            if (mc) lv_obj_remove_flag(_registry.win.settings.meshy_mc_rf_row, LV_OBJ_FLAG_HIDDEN);
            else    lv_obj_add_flag(_registry.win.settings.meshy_mc_rf_row, LV_OBJ_FLAG_HIDDEN);
        }
        if (_registry.win.settings.meshy_mc_rf_label) {
            uint32_t f_hz = 0, bw_hz = 0;
            uint8_t sf = 0;
            meshy_mc_preset_info(g_settings.meshcore_preset, &f_hz, &bw_hz, &sf);
            char rf_buf[48];
            meshy_format_mc_rf_summary(f_hz, bw_hz, sf, rf_buf, sizeof(rf_buf));
            lv_label_set_text(_registry.win.settings.meshy_mc_rf_label, rf_buf);
        }

        for (size_t i = 0; i < sizeof(_registry.win.settings.meshy_mt_rows) / sizeof(_registry.win.settings.meshy_mt_rows[0]); i++) {
            lv_obj_t *r = _registry.win.settings.meshy_mt_rows[i];
            if (!r) continue;
            if (mc) lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN);
            else    lv_obj_remove_flag(r, LV_OBJ_FLAG_HIDDEN);
        }
    }

    void System::init_win_settings(void)
    {
        lv_display_t *disp = lv_display_get_default();
        int32_t w = lv_display_get_horizontal_resolution(disp);
        int32_t h = lv_display_get_vertical_resolution(disp);

        // Reset settings registry pointers cleanly for this visit
        memset(&_registry.win.settings, 0, sizeof(_registry.win.settings));

        // Root screen
        _registry.win.settings.root = lv_obj_create(NULL);
        lv_obj_add_event_cb(_registry.win.settings.root, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (self->_registry.win.settings.root == lv_event_get_target_obj(e))
                memset(&self->_registry.win.settings, 0, sizeof(self->_registry.win.settings));
        }, LV_EVENT_DELETE, this);
        lv_obj_set_style_bg_color(_registry.win.settings.root, lv_color_hex(0x0A0E14), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.settings.root, w, h);
        lv_obj_set_scrollbar_mode(_registry.win.settings.root, LV_SCROLLBAR_MODE_OFF);

        // Status bar
        int32_t status_h = 50;
        init_status_bar(_registry.win.settings.root);

        // Title bar
        int32_t title_h = 60;
        lv_obj_t *title_bar = lv_obj_create(_registry.win.settings.root);
        lv_obj_set_size(title_bar, w, title_h);
        lv_obj_set_pos(title_bar, 0, status_h);
        lv_obj_set_style_bg_color(title_bar, lv_color_hex(0x1a2a36), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(title_bar, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(title_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(title_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(title_bar, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(title_bar, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *title_icon = lv_label_create(title_bar);
        lv_label_set_text(title_icon, LV_SYMBOL_SETTINGS);
        lv_obj_set_style_text_font(title_icon, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(title_icon, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_align(title_icon, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_t *title_label = lv_label_create(title_bar);
        lv_label_set_text(title_label, " Settings");
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_align_to(title_label, title_icon, LV_ALIGN_OUT_RIGHT_MID, 4, 0);

        // Close button
        lv_obj_t *close_btn = lv_button_create(title_bar);
        lv_obj_set_size(close_btn, 50, 42);
        lv_obj_align(close_btn, LV_ALIGN_RIGHT_MID, -5, 0);
        lv_obj_set_style_bg_color(close_btn, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(close_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(close_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(close_btn, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_t *close_lbl = lv_label_create(close_btn);
        lv_label_set_text(close_lbl, LV_SYMBOL_CLOSE);
        lv_obj_set_style_text_color(close_lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(close_lbl);
        lv_obj_add_event_cb(close_btn, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            settings_save();
            self->set_vibration();
            self->return_home();
        }, LV_EVENT_ALL, this);

        // Scrollable content area
        int32_t content_top = status_h + title_h;
        lv_obj_t *scroll = lv_obj_create(_registry.win.settings.root);
        lv_obj_set_size(scroll, w, h - content_top);
        lv_obj_set_pos(scroll, 0, content_top);
        lv_obj_set_style_bg_color(scroll, lv_color_hex(0x0A0E14), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(scroll, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(scroll, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(scroll, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(scroll, 12, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(scroll, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_row(scroll, 4, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_ACTIVE);
        _registry.win.settings.scroll_container = scroll;

        // Style constants
        lv_color_t col_section = lv_color_hex(0x4dabf7);
        lv_color_t col_label = lv_color_hex(0xc8d6e5);
        lv_color_t col_value = lv_color_hex(0x00e5a0);
        lv_color_t col_row_bg = lv_color_hex(0x141e28);
        int32_t row_w = w - 28;

        // --- Helper lambdas ---

        // Section header
        auto add_section = [&](const char *text) {
            lv_obj_t *lbl = lv_label_create(scroll);
            lv_label_set_text(lbl, text);
            lv_obj_set_style_text_color(lbl, col_section, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_width(lbl, row_w);
            lv_obj_set_style_pad_top(lbl, 12, (lv_style_selector_t)LV_PART_MAIN);
        };

        // Setting row container
        auto add_row = [&]() -> lv_obj_t * {
            lv_obj_t *row = lv_obj_create(scroll);
            lv_obj_set_size(row, row_w, 52);
            lv_obj_set_style_bg_color(row, col_row_bg, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(row, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(row, 8, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_pad_all(row, 8, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
            return row;
        };

        // Label on left side of a row
        auto add_row_label = [&](lv_obj_t *row, const char *text) {
            lv_obj_t *lbl = lv_label_create(row);
            lv_label_set_text(lbl, text);
            lv_obj_set_style_text_color(lbl, col_label, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);
        };

        // Toggle switch on right side of a row
        auto add_toggle = [&](lv_obj_t *row, bool *setting) -> lv_obj_t * {
            lv_obj_t *sw = lv_switch_create(row);
            lv_obj_set_size(sw, 56, 30);
            lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(sw, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_color(sw, lv_color_hex(0x00e5a0), (lv_style_selector_t)(LV_PART_INDICATOR | LV_STATE_CHECKED));
            if (*setting) lv_obj_add_state(sw, LV_STATE_CHECKED);
            // Store pointer to setting in user_data for the callback
            lv_obj_set_user_data(sw, (void *)setting);
            lv_obj_add_event_cb(sw, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                lv_obj_t *sw = lv_event_get_target_obj(e);
                bool *s = (bool *)lv_obj_get_user_data(sw);
                if (s) *s = lv_obj_has_state(sw, LV_STATE_CHECKED);
                settings_save();
            }, LV_EVENT_ALL, nullptr);
            return sw;
        };

        // Value display button on right side (tap to cycle)
        auto add_value_btn = [&](lv_obj_t *row, const char *text) -> lv_obj_t * {
            lv_obj_t *btn = lv_button_create(row);
            lv_obj_set_size(btn, LV_SIZE_CONTENT, 36);
            lv_obj_set_style_min_width(btn, 80, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x1a2a36), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_shadow_width(btn, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(btn, lv_color_hex(0x2a4a56), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(btn, 1, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(btn, 6, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_pad_hor(btn, 12, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *lbl = lv_label_create(btn);
            lv_label_set_text(lbl, text);
            lv_obj_set_style_text_color(lbl, col_value, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_center(lbl);
            return btn;
        };

        // Slider on right side of a row
        auto add_slider = [&](lv_obj_t *row, int32_t min, int32_t max, int32_t value) -> lv_obj_t * {
            lv_obj_t *slider = lv_slider_create(row);
            lv_obj_set_size(slider, 180, 20);
            lv_obj_align(slider, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_slider_set_range(slider, min, max);
            lv_slider_set_value(slider, value, LV_ANIM_OFF);
            lv_obj_set_style_bg_color(slider, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_color(slider, lv_color_hex(0x00e5a0), (lv_style_selector_t)LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(slider, lv_color_hex(0xc8d6e5), (lv_style_selector_t)LV_PART_KNOB);
            return slider;
        };

        // Info row (read-only value on right)
        auto add_info_row = [&](const char *label, const char *value) {
            lv_obj_t *row = add_row();
            add_row_label(row, label);
            lv_obj_t *val = lv_label_create(row);
            lv_label_set_text(val, value);
            lv_obj_set_style_text_color(val, col_value, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(val, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_align(val, LV_ALIGN_RIGHT_MID, 0, 0);
        };

        // ═══════════════════════════════════════════════════════════════
        // DISPLAY
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_IMAGE "  Display");

        // Display type (read-only)
        add_info_row("Display", screen_type_name());

        // Brightness slider
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Brightness");
            lv_obj_t *slider = add_slider(row, 5, 100, (int32_t)g_settings.brightness);
            lv_obj_add_event_cb(slider, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                g_settings.brightness = (uint8_t)lv_slider_get_value(lv_event_get_target_obj(e));
                if (self->_device_brightness_callback)
                    self->_device_brightness_callback(g_settings.brightness);
            }, LV_EVENT_ALL, this);
            // Save on release
            lv_obj_add_event_cb(slider, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_RELEASED) return;
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // Screen timeout
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Screen Timeout");
            static const uint16_t timeout_vals[] = {0, 30, 60, 120, 300, 600};
            static const char *timeout_labels[] = {"Never", "30s", "1m", "2m", "5m", "10m"};
            int cur = 0;
            for (int i = 0; i < 6; i++) {
                if (g_settings.screen_timeout_s == timeout_vals[i]) { cur = i; break; }
            }
            lv_obj_t *btn = add_value_btn(row, timeout_labels[cur]);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                static const uint16_t vals[] = {0, 30, 60, 120, 300, 600};
                static const char *labels[] = {"Never", "30s", "1m", "2m", "5m", "10m"};
                int cur = 0;
                for (int i = 0; i < 6; i++) if (g_settings.screen_timeout_s == vals[i]) { cur = i; break; }
                cur = (cur + 1) % 6;
                g_settings.screen_timeout_s = vals[cur];
                // Reset touch timer so the new timeout starts from now
                g_last_touch_ms = esp_log_timestamp();
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, labels[cur]);
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // Double-tap wake/sleep
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Double-Tap Wake");
            add_toggle(row, &g_settings.double_tap_wake);
        }

        // Auto-rotation
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Auto Rotation");
            add_toggle(row, &g_settings.auto_rotation);
        }

        // ═══════════════════════════════════════════════════════════════
        // TIME & DATE
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_BELL "  Time & Date");

        // Timezone controls — shared state for refresh
        static lv_obj_t *tz_val_lbl = nullptr;   // timezone value label
        static lv_obj_t *tz_minus_btn = nullptr;  // − button
        static lv_obj_t *tz_plus_btn = nullptr;   // + button
        static lv_obj_t *dst_sw = nullptr;        // DST toggle
        static lv_obj_t *dst_info_lbl = nullptr;  // DST auto info label

        // Helper: get auto-detected timezone string for display
        auto get_auto_tz = [&]() -> const char * {
            static char abuf[24];
            receiver_pos_t rx = adsb_get_receiver_pos();
            if (rx.fix_valid) {
                struct timeval tv; gettimeofday(&tv, NULL);
                struct tm tm_utc; gmtime_r(&tv.tv_sec, &tm_utc);
                tz_result_t tz = tz_lookup(rx.lat, rx.lon,
                    tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
                int h = tz.total_offset_min / 60;
                int m = abs(tz.total_offset_min) % 60;
                snprintf(abuf, sizeof(abuf), "UTC%+d:%02d%s", h, m,
                         tz.dst_active ? " DST" : "");
                return abuf;
            }
            return "No GPS fix";
        };

        // Helper: get manual timezone string (without DST — shown separately)
        auto get_manual_tz = [&]() -> const char * {
            static char mbuf[16];
            snprintf(mbuf, sizeof(mbuf), "UTC%+d:%02d",
                     g_settings.tz_offset_h, abs(g_settings.tz_offset_m));
            return mbuf;
        };

        // Helper: refresh timezone UI state based on tz_auto
        auto tz_ui_refresh = [&]() {
            bool manual = !g_settings.tz_auto;
            lv_color_t dim = lv_color_hex(0x445566);
            lv_color_t active = lv_color_hex(0xccddee);

            // Timezone value label
            if (tz_val_lbl) {
                lv_label_set_text(tz_val_lbl, g_settings.tz_auto ? get_auto_tz() : get_manual_tz());
                lv_obj_set_style_text_color(tz_val_lbl, manual ? active : dim, (lv_style_selector_t)LV_PART_MAIN);
            }
            // ± buttons visibility
            if (tz_minus_btn) { if (manual) lv_obj_remove_flag(tz_minus_btn, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(tz_minus_btn, LV_OBJ_FLAG_HIDDEN); }
            if (tz_plus_btn)  { if (manual) lv_obj_remove_flag(tz_plus_btn, LV_OBJ_FLAG_HIDDEN);  else lv_obj_add_flag(tz_plus_btn, LV_OBJ_FLAG_HIDDEN); }
            // DST toggle vs info label
            if (dst_sw) { if (manual) lv_obj_remove_flag(dst_sw, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(dst_sw, LV_OBJ_FLAG_HIDDEN); }
            if (dst_info_lbl) {
                if (manual) {
                    lv_obj_add_flag(dst_info_lbl, LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_remove_flag(dst_info_lbl, LV_OBJ_FLAG_HIDDEN);
                    receiver_pos_t rx = adsb_get_receiver_pos();
                    if (rx.fix_valid) {
                        struct timeval tv; gettimeofday(&tv, NULL);
                        struct tm tm_utc; gmtime_r(&tv.tv_sec, &tm_utc);
                        tz_result_t tz = tz_lookup(rx.lat, rx.lon,
                            tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
                        lv_label_set_text(dst_info_lbl, tz.has_dst ? (tz.dst_active ? "Active" : "Inactive") : "N/A");
                    } else {
                        lv_label_set_text(dst_info_lbl, "---");
                    }
                    lv_obj_set_style_text_color(dst_info_lbl, dim, (lv_style_selector_t)LV_PART_MAIN);
                }
            }
        };

        // Auto Timezone toggle
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Auto Timezone");
            lv_obj_t *sw = lv_switch_create(row);
            lv_obj_set_size(sw, 56, 30);
            lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(sw, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_color(sw, lv_color_hex(0x00e5a0), (lv_style_selector_t)(LV_PART_INDICATOR | LV_STATE_CHECKED));
            if (g_settings.tz_auto) lv_obj_add_state(sw, LV_STATE_CHECKED);
            lv_obj_add_event_cb(sw, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                g_settings.tz_auto = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
                settings_apply_timezone();
                settings_save();
                // Refresh timezone UI widgets
                bool manual = !g_settings.tz_auto;
                lv_color_t dim = lv_color_hex(0x445566);
                lv_color_t active = lv_color_hex(0xccddee);
                if (tz_val_lbl) {
                    if (g_settings.tz_auto) {
                        // Show auto-detected offset
                        receiver_pos_t rx = adsb_get_receiver_pos();
                        if (rx.fix_valid) {
                            struct timeval tv; gettimeofday(&tv, NULL);
                            struct tm tm_utc; gmtime_r(&tv.tv_sec, &tm_utc);
                            tz_result_t tz = tz_lookup(rx.lat, rx.lon,
                                tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
                            lv_label_set_text(tz_val_lbl, settings_format_offset(tz.total_offset_min, tz.dst_active));
                        } else {
                            lv_label_set_text(tz_val_lbl, "No GPS fix");
                        }
                    } else {
                        lv_label_set_text(tz_val_lbl, settings_format_offset(
                            g_settings.tz_offset_h * 60 + g_settings.tz_offset_m, false));
                    }
                    lv_obj_set_style_text_color(tz_val_lbl, manual ? active : dim, (lv_style_selector_t)LV_PART_MAIN);
                }
                if (tz_minus_btn) { if (manual) lv_obj_remove_flag(tz_minus_btn, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(tz_minus_btn, LV_OBJ_FLAG_HIDDEN); }
                if (tz_plus_btn)  { if (manual) lv_obj_remove_flag(tz_plus_btn, LV_OBJ_FLAG_HIDDEN);  else lv_obj_add_flag(tz_plus_btn, LV_OBJ_FLAG_HIDDEN); }
                if (dst_sw)       { if (manual) lv_obj_remove_flag(dst_sw, LV_OBJ_FLAG_HIDDEN);       else lv_obj_add_flag(dst_sw, LV_OBJ_FLAG_HIDDEN); }
                if (dst_info_lbl) {
                    if (manual) {
                        lv_obj_add_flag(dst_info_lbl, LV_OBJ_FLAG_HIDDEN);
                    } else {
                        lv_obj_remove_flag(dst_info_lbl, LV_OBJ_FLAG_HIDDEN);
                        receiver_pos_t rx = adsb_get_receiver_pos();
                        if (rx.fix_valid) {
                            struct timeval tv; gettimeofday(&tv, NULL);
                            struct tm tm_utc; gmtime_r(&tv.tv_sec, &tm_utc);
                            tz_result_t tz = tz_lookup(rx.lat, rx.lon,
                                tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday);
                            lv_label_set_text(dst_info_lbl, tz.has_dst ? (tz.dst_active ? "Active" : "Inactive") : "N/A");
                        } else {
                            lv_label_set_text(dst_info_lbl, "---");
                        }
                        lv_obj_set_style_text_color(dst_info_lbl, dim, (lv_style_selector_t)LV_PART_MAIN);
                    }
                }
            }, LV_EVENT_ALL, nullptr);
        }

        // Timezone row — with ± buttons for manual mode
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Timezone");

            // Container for [−] [value] [+] on the right
            lv_obj_t *ctl = lv_obj_create(row);
            lv_obj_set_size(ctl, LV_SIZE_CONTENT, 36);
            lv_obj_align(ctl, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_opa(ctl, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(ctl, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_pad_all(ctl, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_remove_flag(ctl, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_flex_flow(ctl, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(ctl, 4, (lv_style_selector_t)LV_PART_MAIN);

            // − button
            tz_minus_btn = lv_button_create(ctl);
            lv_obj_set_size(tz_minus_btn, 36, 32);
            lv_obj_set_style_bg_color(tz_minus_btn, lv_color_hex(0x1a2a36), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_shadow_width(tz_minus_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(tz_minus_btn, 4, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *ml = lv_label_create(tz_minus_btn);
            lv_label_set_text(ml, LV_SYMBOL_MINUS);
            lv_obj_set_style_text_color(ml, lv_color_hex(0xccddee), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_center(ml);
            lv_obj_add_event_cb(tz_minus_btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                g_settings.tz_offset_h--;
                if (g_settings.tz_offset_h < -12) g_settings.tz_offset_h = 14;
                settings_apply_timezone();
                settings_save();
                if (tz_val_lbl) lv_label_set_text(tz_val_lbl,
                    settings_format_offset(g_settings.tz_offset_h * 60 + g_settings.tz_offset_m, false));
            }, LV_EVENT_ALL, nullptr);

            // Value label
            tz_val_lbl = lv_label_create(ctl);
            lv_obj_set_style_text_font(tz_val_lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_min_width(tz_val_lbl, 90, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_align(tz_val_lbl, LV_TEXT_ALIGN_CENTER, (lv_style_selector_t)LV_PART_MAIN);

            // + button
            tz_plus_btn = lv_button_create(ctl);
            lv_obj_set_size(tz_plus_btn, 36, 32);
            lv_obj_set_style_bg_color(tz_plus_btn, lv_color_hex(0x1a2a36), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_shadow_width(tz_plus_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(tz_plus_btn, 4, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *pl = lv_label_create(tz_plus_btn);
            lv_label_set_text(pl, LV_SYMBOL_PLUS);
            lv_obj_set_style_text_color(pl, lv_color_hex(0xccddee), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_center(pl);
            lv_obj_add_event_cb(tz_plus_btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                g_settings.tz_offset_h++;
                if (g_settings.tz_offset_h > 14) g_settings.tz_offset_h = -12;
                settings_apply_timezone();
                settings_save();
                if (tz_val_lbl) lv_label_set_text(tz_val_lbl,
                    settings_format_offset(g_settings.tz_offset_h * 60 + g_settings.tz_offset_m, false));
            }, LV_EVENT_ALL, nullptr);
        }

        // DST row — toggle (manual) or info label (auto)
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Daylight Saving");

            // Manual mode: toggle switch
            dst_sw = lv_switch_create(row);
            lv_obj_set_size(dst_sw, 56, 30);
            lv_obj_align(dst_sw, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(dst_sw, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_color(dst_sw, lv_color_hex(0x00e5a0), (lv_style_selector_t)(LV_PART_INDICATOR | LV_STATE_CHECKED));
            if (g_settings.dst_enabled) lv_obj_add_state(dst_sw, LV_STATE_CHECKED);
            lv_obj_add_event_cb(dst_sw, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                g_settings.dst_enabled = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
                settings_apply_timezone();
                settings_save();
            }, LV_EVENT_ALL, nullptr);

            // Auto mode: info label (read-only)
            dst_info_lbl = lv_label_create(row);
            lv_obj_align(dst_info_lbl, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_text_font(dst_info_lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        }

        // Apply initial state
        tz_ui_refresh();

        // 24h format
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "24-Hour Format");
            add_toggle(row, &g_settings.time_24h);
        }

        // Show seconds
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Show Seconds");
            add_toggle(row, &g_settings.show_seconds);
        }

        // ═══════════════════════════════════════════════════════════════
        // ADS-B
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_GPS "  ADS-B");

        // ADS-B enable
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "RTL-SDR Receiver");
            add_toggle(row, &g_settings.adsb_enabled);
        }

        // RTL-SDR dongle model (read-only, populated from adsb_get_stats)
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Dongle");
            adsb_stats_t st = adsb_get_stats();
            lv_obj_t *val = lv_label_create(row);
            lv_label_set_text(val, st.dongle_model[0] ? st.dongle_model : "not connected");
            lv_obj_set_style_text_color(val, col_value, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(val, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_align(val, LV_ALIGN_RIGHT_MID, 0, 0);
        }

        // SD logging
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "SD Card Logging");
            add_toggle(row, &g_settings.adsb_sd_logging);
        }

        // Bias-T power (live toggle — no radio reset needed)
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Bias-T Power");
            lv_obj_t *sw = lv_switch_create(row);
            lv_obj_set_size(sw, 56, 30);
            lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(sw, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_color(sw, lv_color_hex(0x00e5a0), (lv_style_selector_t)(LV_PART_INDICATOR | LV_STATE_CHECKED));
            if (g_settings.adsb_bias_tee) lv_obj_add_state(sw, LV_STATE_CHECKED);
            lv_obj_add_event_cb(sw, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                lv_obj_t *sw = lv_event_get_target_obj(e);
                bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
                g_settings.adsb_bias_tee = on;
                adsb_set_bias_tee(on);
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // Auto Gain toggle + manual gain slider
        {
            // The tuner's gain steps in tenths of dB (class_driver.c: the
            // R820T's 29 until a dongle is opened, the E4000's 13 with one).
            // This screen is built once; when a dongle of another kind is
            // opened later, the slider takes its range from the table again
            // when it is moved and when manual gain is switched on.
            const uint16_t *gain_steps;
            const int gain_count = adsb_gain_steps(&gain_steps, nullptr);

            // The step nearest the saved gain
            int cur_idx = gain_count - 1;
            for (int i = 0; i < gain_count; i++) {
                if (abs((int)gain_steps[i] - (int)g_settings.adsb_gain_tenths) <
                    abs((int)gain_steps[cur_idx] - (int)g_settings.adsb_gain_tenths)) cur_idx = i;
            }

            // Auto Gain toggle row
            lv_obj_t *row_auto = add_row();
            add_row_label(row_auto, "Auto Gain");
            lv_obj_t *auto_sw = lv_switch_create(row_auto);
            lv_obj_set_size(auto_sw, 56, 30);
            lv_obj_align(auto_sw, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(auto_sw, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_color(auto_sw, lv_color_hex(0x00e5a0), (lv_style_selector_t)(LV_PART_INDICATOR | LV_STATE_CHECKED));
            if (g_settings.adsb_gain_mode == 0) lv_obj_add_state(auto_sw, LV_STATE_CHECKED);

            // Manual gain row (slider + value label)
            lv_obj_t *row_gain = add_row();
            add_row_label(row_gain, "Tuner Gain");

            // Value label on right showing current dB
            lv_obj_t *gain_lbl = lv_label_create(row_gain);
            char gain_txt[16];
            snprintf(gain_txt, sizeof(gain_txt), "%.1f dB", gain_steps[cur_idx] / 10.0);
            lv_label_set_text(gain_lbl, gain_txt);
            lv_obj_set_style_text_color(gain_lbl, col_value, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(gain_lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_align(gain_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

            // Slider (index 0 to gain_count - 1, one per tuner gain step)
            lv_obj_t *gain_slider = lv_slider_create(row_gain);
            lv_obj_set_size(gain_slider, 140, 20);
            lv_obj_align(gain_slider, LV_ALIGN_RIGHT_MID, -70, 0);
            lv_slider_set_range(gain_slider, 0, gain_count - 1);
            lv_slider_set_value(gain_slider, cur_idx, LV_ANIM_OFF);
            lv_obj_set_style_bg_color(gain_slider, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_color(gain_slider, lv_color_hex(0x00e5a0), (lv_style_selector_t)LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(gain_slider, lv_color_hex(0xc8d6e5), (lv_style_selector_t)LV_PART_KNOB);

            // Store gain label pointer in slider user_data for live update
            lv_obj_set_user_data(gain_slider, (void *)gain_lbl);

            // Slider value change — update label and apply gain live
            lv_obj_add_event_cb(gain_slider, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                const uint16_t *gains;
                const int n = adsb_gain_steps(&gains, nullptr);
                lv_obj_t *slider = lv_event_get_target_obj(e);
                if (lv_slider_get_max_value(slider) != n - 1)
                    lv_slider_set_range(slider, 0, n - 1);   // another tuner since the screen was built
                int idx = lv_slider_get_value(slider);
                if (idx < 0) idx = 0;
                if (idx > n - 1) idx = n - 1;
                // Update label
                lv_obj_t *lbl = (lv_obj_t *)lv_obj_get_user_data(slider);
                if (lbl) {
                    char txt[16];
                    snprintf(txt, sizeof(txt), "%.1f dB", gains[idx] / 10.0);
                    lv_label_set_text(lbl, txt);
                }
                // Apply gain immediately
                adsb_set_gain(1, gains[idx]);
            }, LV_EVENT_ALL, nullptr);

            // Save on release
            lv_obj_add_event_cb(gain_slider, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_RELEASED) return;
                settings_save();
            }, LV_EVENT_ALL, nullptr);

            // Hide gain row when auto gain is on
            if (g_settings.adsb_gain_mode == 0) {
                lv_obj_add_flag(row_gain, LV_OBJ_FLAG_HIDDEN);
            }

            // Pack references for the auto toggle callback
            struct gain_ui_ctx {
                lv_obj_t *row_gain;
                lv_obj_t *gain_slider;
                lv_obj_t *gain_lbl;
            };
            static gain_ui_ctx g_ctx;
            g_ctx.row_gain = row_gain;
            g_ctx.gain_slider = gain_slider;
            g_ctx.gain_lbl = gain_lbl;

            lv_obj_set_user_data(auto_sw, (void *)&g_ctx);
            lv_obj_add_event_cb(auto_sw, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                lv_obj_t *sw = lv_event_get_target_obj(e);
                bool auto_on = lv_obj_has_state(sw, LV_STATE_CHECKED);
                gain_ui_ctx *ctx = (gain_ui_ctx *)lv_obj_get_user_data(sw);

                if (auto_on) {
                    // Switch to adaptive — hide slider, start at max
                    adsb_set_gain(0, 0);
                    lv_obj_add_flag(ctx->row_gain, LV_OBJ_FLAG_HIDDEN);
                } else {
                    // Switch to manual — show slider, apply current slider value
                    const uint16_t *gains;
                    const int n = adsb_gain_steps(&gains, nullptr);
                    if (lv_slider_get_max_value(ctx->gain_slider) != n - 1)
                        lv_slider_set_range(ctx->gain_slider, 0, n - 1);   // another tuner since the screen was built
                    int idx = lv_slider_get_value(ctx->gain_slider);
                    if (idx < 0) idx = 0;
                    if (idx > n - 1) idx = n - 1;
                    lv_slider_set_value(ctx->gain_slider, idx, LV_ANIM_OFF);
                    char txt[16];
                    snprintf(txt, sizeof(txt), "%.1f dB", gains[idx] / 10.0);
                    lv_label_set_text(ctx->gain_lbl, txt);
                    adsb_set_gain(1, gains[idx]);
                    lv_obj_remove_flag(ctx->row_gain, LV_OBJ_FLAG_HIDDEN);
                }
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // ═══════════════════════════════════════════════════════════════
        // MESHTASTIC
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_WIFI "  Meshy");

        // Enable — actually start/stop radio
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "LoRa Radio");
            lv_obj_t *sw = lv_switch_create(row);
            lv_obj_set_size(sw, 56, 30);
            lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
            lv_obj_set_style_bg_color(sw, lv_color_hex(0x2a3a46), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_color(sw, lv_color_hex(0x00e5a0), (lv_style_selector_t)(LV_PART_INDICATOR | LV_STATE_CHECKED));
            if (g_settings.meshy_enabled) lv_obj_add_state(sw, LV_STATE_CHECKED);
            lv_obj_add_event_cb(sw, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                lv_obj_t *sw = lv_event_get_target_obj(e);
                bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
                g_settings.meshy_enabled = on;
                settings_save();
                if (on) meshy_start();
                else    meshy_stop();
            }, LV_EVENT_ALL, nullptr);
        }

        // SD logging
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "SD Card Logging");
            add_toggle(row, &g_settings.meshy_sd_logging);
        }

        // Protocol: which mesh the radio speaks (swaps protocol-specific rows live)
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Protocol");
            lv_obj_t *btn = add_value_btn(row, g_settings.meshy_protocol == 1 ? "MeshCore" : "Meshtastic");
            _registry.win.settings.meshy_proto_btn = btn;
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                g_settings.meshy_protocol = g_settings.meshy_protocol == 1 ? 0 : 1;
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, g_settings.meshy_protocol == 1 ? "MeshCore" : "Meshtastic");
                self->settings_update_meshy_rows();
                settings_save();
                if (g_settings.meshy_enabled) meshy_restart();
            }, LV_EVENT_ALL, this);
        }

        // MeshCore network (shown only in MeshCore mode)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mc_net_row = row;
            add_row_label(row, "MeshCore Net");
            lv_obj_t *btn = add_value_btn(row, meshy_mc_preset_name(g_settings.meshcore_preset));
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                g_settings.meshcore_preset = (uint8_t)((g_settings.meshcore_preset + 1) % meshy_mc_preset_count());
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, meshy_mc_preset_name(g_settings.meshcore_preset));
                self->settings_update_meshy_rows();
                settings_save();
                if (g_settings.meshy_enabled && g_settings.meshy_protocol == 1) meshy_restart();
            }, LV_EVENT_ALL, this);
        }

        // MeshCore RF summary (read-only live readout of active MeshCore preset params)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mc_rf_row = row;
            add_row_label(row, "MeshCore RF");
            lv_obj_t *rf_lbl = lv_label_create(row);
            _registry.win.settings.meshy_mc_rf_label = rf_lbl;
            lv_obj_set_style_text_color(rf_lbl, lv_color_hex(0x38BDF8), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(rf_lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_align(rf_lbl, LV_ALIGN_RIGHT_MID, -4, 0);
            lv_label_set_text(rf_lbl, "");
        }

        // Region (Meshtastic only)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mt_rows[0] = row;
            add_row_label(row, "Region");
            lv_obj_t *btn = add_value_btn(row, settings_region_name(g_settings.meshy_region));
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                g_settings.meshy_region = (g_settings.meshy_region + 1) % 15;
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, settings_region_name(g_settings.meshy_region));
                settings_save();
                if (g_settings.meshy_enabled && g_settings.meshy_protocol == 0) meshy_restart();
            }, LV_EVENT_ALL, nullptr);
        }

        // Channel preset (Meshtastic only)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mt_rows[1] = row;
            add_row_label(row, "Preset");
            lv_obj_t *btn = add_value_btn(row, settings_preset_name(g_settings.meshy_preset));
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                g_settings.meshy_preset = (g_settings.meshy_preset + 1) % 6;
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, settings_preset_name(g_settings.meshy_preset));
                settings_save();
                if (g_settings.meshy_enabled && g_settings.meshy_protocol == 0) meshy_restart();
            }, LV_EVENT_ALL, nullptr);
        }

        // Frequency slot override (Meshtastic only)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mt_rows[2] = row;
            add_row_label(row, "Freq Slot");
            static char slot_buf[8];
            if (g_settings.meshy_freq_slot == 0)
                snprintf(slot_buf, sizeof(slot_buf), "Auto");
            else
                snprintf(slot_buf, sizeof(slot_buf), "%d", g_settings.meshy_freq_slot);
            lv_obj_t *btn = add_value_btn(row, slot_buf);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                // Cycle: 0 (Auto) → 1 → 2 → ... → 50 → 0
                g_settings.meshy_freq_slot = (g_settings.meshy_freq_slot + 1) % 51;
                static char buf[8];
                if (g_settings.meshy_freq_slot == 0)
                    snprintf(buf, sizeof(buf), "Auto");
                else
                    snprintf(buf, sizeof(buf), "%d", g_settings.meshy_freq_slot);
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, buf);
                settings_save();
                if (g_settings.meshy_enabled && g_settings.meshy_protocol == 0) meshy_restart();
            }, LV_EVENT_ALL, nullptr);
        }

        // OK to MQTT (Meshtastic only)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mt_rows[3] = row;
            add_row_label(row, "OK to MQTT");
            add_toggle(row, &g_settings.meshy_ok_to_mqtt);
        }

        // Hop Limit (Meshtastic only)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mt_rows[4] = row;
            add_row_label(row, "Hop Limit");
            static char hop_buf[4];
            snprintf(hop_buf, sizeof(hop_buf), "%d", g_settings.meshy_hop_limit);
            lv_obj_t *btn = add_value_btn(row, hop_buf);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                uint8_t h = g_settings.meshy_hop_limit;
                h = (h >= 7) ? 1 : h + 1;
                g_settings.meshy_hop_limit = h;
                static char buf[4];
                snprintf(buf, sizeof(buf), "%d", h);
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, buf);
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // TX power (shared: applies to both Meshtastic and MeshCore)
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "TX Power");
            static char pwr_buf[8];
            snprintf(pwr_buf, sizeof(pwr_buf), "%ddBm", g_settings.meshy_tx_power);
            lv_obj_t *btn = add_value_btn(row, pwr_buf);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                static const uint8_t powers[] = {10, 17, 20, 22, 27, 30};
                int cur = 0;
                for (int i = 0; i < 6; i++) if (g_settings.meshy_tx_power == powers[i]) { cur = i; break; }
                cur = (cur + 1) % 6;
                g_settings.meshy_tx_power = powers[cur];
                static char buf[8];
                snprintf(buf, sizeof(buf), "%ddBm", g_settings.meshy_tx_power);
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, buf);
                settings_save();
                if (g_settings.meshy_enabled) meshy_restart();
            }, LV_EVENT_ALL, nullptr);
        }

        // Role (Meshtastic only)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mt_rows[5] = row;
            add_row_label(row, "Role");
            lv_obj_t *btn = add_value_btn(row, settings_role_name(g_settings.meshy_role));
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                g_settings.meshy_role = (g_settings.meshy_role + 1) % 3;
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, settings_role_name(g_settings.meshy_role));
                settings_save();
                if (g_settings.meshy_enabled && g_settings.meshy_protocol == 0) meshy_restart();
            }, LV_EVENT_ALL, nullptr);
        }

        // NODEINFO Period (Meshtastic only)
        {
            lv_obj_t *row = add_row();
            _registry.win.settings.meshy_mt_rows[6] = row;
            add_row_label(row, "NODEINFO");
            static const uint16_t ni_vals[] = {15, 30, 60, 120, 240, 480, 1440};
            static const char *ni_labels[] = {"15m", "30m", "1h", "2h", "4h", "8h", "24h"};
            int cur = 1; // default 30m
            for (int i = 0; i < 7; i++) if (g_settings.meshy_nodeinfo_period_m == ni_vals[i]) { cur = i; break; }
            lv_obj_t *btn = add_value_btn(row, ni_labels[cur]);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                static const uint16_t vals[] = {15, 30, 60, 120, 240, 480, 1440};
                static const char *labels[] = {"15m", "30m", "1h", "2h", "4h", "8h", "24h"};
                int cur = 1;
                for (int i = 0; i < 7; i++) if (g_settings.meshy_nodeinfo_period_m == vals[i]) { cur = i; break; }
                cur = (cur + 1) % 7;
                g_settings.meshy_nodeinfo_period_m = vals[cur];
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_current_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, labels[cur]);
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // Apply initial protocol visibility (hide Meshtastic-only rows in MeshCore mode and vice versa)
        settings_update_meshy_rows();

        // ═══════════════════════════════════════════════════════════════
        // GPS
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_GPS "  GPS");

        {
            lv_obj_t *row = add_row();
            add_row_label(row, "GPS Module");
            add_toggle(row, &g_settings.gps_enabled);
        }

        // ═══════════════════════════════════════════════════════════════
        // WIFI
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_WIFI "  WiFi");

        // WiFi enable toggle
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "WiFi");
            add_toggle(row, &g_settings.wifi_enabled);
        }

        // SSID
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "SSID");
            const char *ssid_display = g_settings.wifi_ssid[0] ? g_settings.wifi_ssid : "(not set)";
            lv_obj_t *btn = add_value_btn(row, ssid_display);
            // Get the label inside the button for later update
            lv_obj_t *btn_lbl = lv_obj_get_child(btn, 0);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                lv_obj_t *btn_lbl = (lv_obj_t *)lv_event_get_user_data(e);
                auto open_fn = [](lv_obj_t *parent, char *buf, size_t sz,
                                   const char *t, const char *p, lv_obj_t *bl, bool pw) {
                    // Semi-transparent scrim behind keyboard
                    lv_obj_t *scrim = lv_obj_create(lv_screen_active());
                    lv_obj_set_size(scrim, LV_PCT(100), LV_PCT(100));
                    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
                    lv_obj_set_style_bg_opa(scrim, LV_OPA_50, 0);
                    lv_obj_set_style_border_width(scrim, 0, 0);
                    lv_obj_set_style_radius(scrim, 0, 0);
                    lv_obj_set_style_pad_all(scrim, 0, 0);
                    // Bottom-anchored keyboard panel (50% height)
                    lv_obj_t *overlay = lv_obj_create(scrim);
                    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(50));
                    lv_obj_align(overlay, LV_ALIGN_BOTTOM_MID, 0, 0);
                    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x111111), 0);
                    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
                    lv_obj_set_style_border_width(overlay, 0, 0);
                    lv_obj_set_style_radius(overlay, 12, 0);
                    lv_obj_set_style_pad_all(overlay, 12, 0);
                    lv_obj_set_flex_flow(overlay, LV_FLEX_FLOW_COLUMN);
                    lv_obj_t *title = lv_label_create(overlay);
                    lv_label_set_text(title, t);
                    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
                    lv_obj_set_style_text_color(title, lv_color_white(), 0);
                    lv_obj_t *ta = lv_textarea_create(overlay);
                    lv_obj_set_width(ta, LV_PCT(100));
                    lv_obj_set_height(ta, 44);
                    lv_textarea_set_one_line(ta, true);
                    lv_textarea_set_max_length(ta, (uint32_t)(sz - 1));
                    lv_textarea_set_placeholder_text(ta, p);
                    if (pw) lv_textarea_set_password_mode(ta, true);
                    if (buf[0]) lv_textarea_set_text(ta, buf);
                    lv_obj_set_style_text_font(ta, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
                    struct Ctx { char *buf; size_t sz; lv_obj_t *bl; lv_obj_t *ov; bool pw; };
                    Ctx *ctx = (Ctx *)lv_malloc(sizeof(Ctx));
                    *ctx = { buf, sz, bl, scrim, pw };
                    lv_obj_t *kb = lv_keyboard_create(overlay);
                    lv_obj_set_width(kb, LV_PCT(100));
                    lv_obj_set_flex_grow(kb, 1);
                    lv_keyboard_set_textarea(kb, ta);
                    lv_obj_add_event_cb(kb, [](lv_event_t *) { haptic_tick(); }, LV_EVENT_VALUE_CHANGED, NULL);
                    lv_obj_add_event_cb(kb, [](lv_event_t *e2) {
                        auto code = lv_event_get_code(e2);
                        Ctx *c = (Ctx *)lv_event_get_user_data(e2);
                        if (code == LV_EVENT_READY) {
                            lv_obj_t *ta2 = lv_keyboard_get_textarea(lv_event_get_target_obj(e2));
                            const char *txt = lv_textarea_get_text(ta2);
                            strncpy(c->buf, txt ? txt : "", c->sz - 1);
                            c->buf[c->sz - 1] = '\0';
                            g_settings_save_pending = true;
                            if (c->bl) {
                                if (c->pw && c->buf[0]) lv_label_set_text(c->bl, "********");
                                else lv_label_set_text(c->bl, c->buf[0] ? c->buf : "(not set)");
                            }
                        }
                        if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
                            lv_obj_t *ov = c->ov;
                            lv_free(c);
                            lv_obj_del(ov);
                        }
                    }, LV_EVENT_ALL, ctx);
                };
                open_fn(NULL, g_settings.wifi_ssid, sizeof(g_settings.wifi_ssid),
                        "Enter WiFi SSID", "Network name", btn_lbl, false);
            }, LV_EVENT_CLICKED, btn_lbl);
        }

        // Password
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Password");
            const char *pass_display = g_settings.wifi_pass[0] ? "********" : "(not set)";
            lv_obj_t *btn = add_value_btn(row, pass_display);
            lv_obj_t *btn_lbl = lv_obj_get_child(btn, 0);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                lv_obj_t *btn_lbl = (lv_obj_t *)lv_event_get_user_data(e);
                auto open_fn = [](char *buf, size_t sz, const char *t, const char *p, lv_obj_t *bl, bool pw) {
                    // Semi-transparent scrim behind keyboard
                    lv_obj_t *scrim = lv_obj_create(lv_screen_active());
                    lv_obj_set_size(scrim, LV_PCT(100), LV_PCT(100));
                    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
                    lv_obj_set_style_bg_opa(scrim, LV_OPA_50, 0);
                    lv_obj_set_style_border_width(scrim, 0, 0);
                    lv_obj_set_style_radius(scrim, 0, 0);
                    lv_obj_set_style_pad_all(scrim, 0, 0);
                    // Bottom-anchored keyboard panel (50% height)
                    lv_obj_t *overlay = lv_obj_create(scrim);
                    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(50));
                    lv_obj_align(overlay, LV_ALIGN_BOTTOM_MID, 0, 0);
                    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x111111), 0);
                    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
                    lv_obj_set_style_border_width(overlay, 0, 0);
                    lv_obj_set_style_radius(overlay, 12, 0);
                    lv_obj_set_style_pad_all(overlay, 12, 0);
                    lv_obj_set_flex_flow(overlay, LV_FLEX_FLOW_COLUMN);
                    lv_obj_t *title = lv_label_create(overlay);
                    lv_label_set_text(title, t);
                    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
                    lv_obj_set_style_text_color(title, lv_color_white(), 0);
                    lv_obj_t *ta = lv_textarea_create(overlay);
                    lv_obj_set_width(ta, LV_PCT(100));
                    lv_obj_set_height(ta, 44);
                    lv_textarea_set_one_line(ta, true);
                    lv_textarea_set_max_length(ta, (uint32_t)(sz - 1));
                    lv_textarea_set_placeholder_text(ta, p);
                    if (pw) lv_textarea_set_password_mode(ta, true);
                    if (buf[0]) lv_textarea_set_text(ta, buf);
                    lv_obj_set_style_text_font(ta, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
                    struct Ctx { char *buf; size_t sz; lv_obj_t *bl; lv_obj_t *ov; bool pw; };
                    Ctx *ctx = (Ctx *)lv_malloc(sizeof(Ctx));
                    *ctx = { buf, sz, bl, scrim, pw };
                    lv_obj_t *kb = lv_keyboard_create(overlay);
                    lv_obj_set_width(kb, LV_PCT(100));
                    lv_obj_set_flex_grow(kb, 1);
                    lv_keyboard_set_textarea(kb, ta);
                    lv_obj_add_event_cb(kb, [](lv_event_t *) { haptic_tick(); }, LV_EVENT_VALUE_CHANGED, NULL);
                    lv_obj_add_event_cb(kb, [](lv_event_t *e2) {
                        auto code = lv_event_get_code(e2);
                        Ctx *c = (Ctx *)lv_event_get_user_data(e2);
                        if (code == LV_EVENT_READY) {
                            lv_obj_t *ta2 = lv_keyboard_get_textarea(lv_event_get_target_obj(e2));
                            const char *txt = lv_textarea_get_text(ta2);
                            strncpy(c->buf, txt ? txt : "", c->sz - 1);
                            c->buf[c->sz - 1] = '\0';
                            g_settings_save_pending = true;
                            if (c->bl) {
                                if (c->pw && c->buf[0]) lv_label_set_text(c->bl, "********");
                                else lv_label_set_text(c->bl, c->buf[0] ? c->buf : "(not set)");
                            }
                        }
                        if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
                            lv_obj_t *ov = c->ov;
                            lv_free(c);
                            lv_obj_del(ov);
                        }
                    }, LV_EVENT_ALL, ctx);
                };
                open_fn(g_settings.wifi_pass, sizeof(g_settings.wifi_pass),
                        "Enter WiFi Password", "Password", btn_lbl, true);
            }, LV_EVENT_CLICKED, btn_lbl);
        }

        // NTP Server
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "NTP Server");
            lv_obj_t *btn = add_value_btn(row, g_settings.ntp_server);
            lv_obj_t *btn_lbl = lv_obj_get_child(btn, 0);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                lv_obj_t *btn_lbl = (lv_obj_t *)lv_event_get_user_data(e);
                auto open_fn = [](char *buf, size_t sz, const char *t, const char *p, lv_obj_t *bl) {
                    // Semi-transparent scrim behind keyboard
                    lv_obj_t *scrim = lv_obj_create(lv_screen_active());
                    lv_obj_set_size(scrim, LV_PCT(100), LV_PCT(100));
                    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
                    lv_obj_set_style_bg_opa(scrim, LV_OPA_50, 0);
                    lv_obj_set_style_border_width(scrim, 0, 0);
                    lv_obj_set_style_radius(scrim, 0, 0);
                    lv_obj_set_style_pad_all(scrim, 0, 0);
                    // Bottom-anchored keyboard panel (50% height)
                    lv_obj_t *overlay = lv_obj_create(scrim);
                    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(50));
                    lv_obj_align(overlay, LV_ALIGN_BOTTOM_MID, 0, 0);
                    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x111111), 0);
                    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
                    lv_obj_set_style_border_width(overlay, 0, 0);
                    lv_obj_set_style_radius(overlay, 12, 0);
                    lv_obj_set_style_pad_all(overlay, 12, 0);
                    lv_obj_set_flex_flow(overlay, LV_FLEX_FLOW_COLUMN);
                    lv_obj_t *title = lv_label_create(overlay);
                    lv_label_set_text(title, t);
                    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
                    lv_obj_set_style_text_color(title, lv_color_white(), 0);
                    lv_obj_t *ta = lv_textarea_create(overlay);
                    lv_obj_set_width(ta, LV_PCT(100));
                    lv_obj_set_height(ta, 44);
                    lv_textarea_set_one_line(ta, true);
                    lv_textarea_set_max_length(ta, (uint32_t)(sz - 1));
                    lv_textarea_set_placeholder_text(ta, p);
                    if (buf[0]) lv_textarea_set_text(ta, buf);
                    lv_obj_set_style_text_font(ta, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
                    struct Ctx { char *buf; size_t sz; lv_obj_t *bl; lv_obj_t *ov; };
                    Ctx *ctx = (Ctx *)lv_malloc(sizeof(Ctx));
                    *ctx = { buf, sz, bl, scrim };
                    lv_obj_t *kb = lv_keyboard_create(overlay);
                    lv_obj_set_width(kb, LV_PCT(100));
                    lv_obj_set_flex_grow(kb, 1);
                    lv_keyboard_set_textarea(kb, ta);
                    lv_obj_add_event_cb(kb, [](lv_event_t *) { haptic_tick(); }, LV_EVENT_VALUE_CHANGED, NULL);
                    lv_obj_add_event_cb(kb, [](lv_event_t *e2) {
                        auto code = lv_event_get_code(e2);
                        Ctx *c = (Ctx *)lv_event_get_user_data(e2);
                        if (code == LV_EVENT_READY) {
                            lv_obj_t *ta2 = lv_keyboard_get_textarea(lv_event_get_target_obj(e2));
                            const char *txt = lv_textarea_get_text(ta2);
                            strncpy(c->buf, txt ? txt : "", c->sz - 1);
                            c->buf[c->sz - 1] = '\0';
                            g_settings_save_pending = true;
                            if (c->bl) lv_label_set_text(c->bl, c->buf[0] ? c->buf : "(not set)");
                            time_manager_set_ntp_config_fn(c->buf, g_settings.ntp_poll_s);
                        }
                        if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
                            lv_obj_t *ov = c->ov;
                            lv_free(c);
                            lv_obj_del(ov);
                        }
                    }, LV_EVENT_ALL, ctx);
                };
                open_fn(g_settings.ntp_server, sizeof(g_settings.ntp_server),
                        "Enter NTP Server", "pool.ntp.org", btn_lbl);
            }, LV_EVENT_CLICKED, btn_lbl);
        }

        // ═══════════════════════════════════════════════════════════════
        // USB STORAGE
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_USB "  USB Storage");

        {
            lv_obj_t *row = add_row();
            add_row_label(row, "USB Mass Storage");
            lv_obj_t *btn = add_value_btn(row, "CONNECT");
            auto *self = this;
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                auto *self = (Lvgl_Ui::System *)lv_event_get_user_data(e);
                // Show confirmation dialog
                lv_obj_t *overlay = lv_obj_create(self->_registry.win.settings.root);
                lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(100));
                lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
                lv_obj_set_style_bg_opa(overlay, LV_OPA_50, 0);
                lv_obj_center(overlay);
                lv_obj_set_style_border_width(overlay, 0, 0);
                lv_obj_set_style_radius(overlay, 0, 0);
                lv_obj_set_style_pad_all(overlay, 0, 0);
                lv_obj_set_scrollbar_mode(overlay, LV_SCROLLBAR_MODE_OFF);

                lv_obj_t *dialog = lv_obj_create(overlay);
                lv_obj_set_size(dialog, 300, 200);
                lv_obj_center(dialog);
                lv_obj_set_style_pad_all(dialog, 16, 0);
                lv_obj_set_flex_flow(dialog, LV_FLEX_FLOW_COLUMN);
                lv_obj_set_flex_align(dialog, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
                lv_obj_set_scrollbar_mode(dialog, LV_SCROLLBAR_MODE_OFF);

                lv_obj_t *title = lv_label_create(dialog);
                lv_label_set_text(title, "Enter USB Storage Mode?");
                lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);

                lv_obj_t *msg = lv_label_create(dialog);
                lv_label_set_text(msg, "SD logging and ADS-B receiver\nwill pause during USB mode.");
                lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);

                lv_obj_t *btn_row = lv_obj_create(dialog);
                lv_obj_set_size(btn_row, LV_PCT(100), LV_SIZE_CONTENT);
                lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);
                lv_obj_set_flex_align(btn_row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
                lv_obj_set_style_border_width(btn_row, 0, 0);
                lv_obj_set_style_bg_opa(btn_row, LV_OPA_TRANSP, 0);
                lv_obj_set_style_pad_all(btn_row, 4, 0);
                lv_obj_set_scrollbar_mode(btn_row, LV_SCROLLBAR_MODE_OFF);

                // Cancel button
                lv_obj_t *cancel = lv_btn_create(btn_row);
                lv_obj_t *cancel_lbl = lv_label_create(cancel);
                lv_label_set_text(cancel_lbl, "Cancel");
                lv_obj_add_event_cb(cancel, [](lv_event_t *e2) {
                    // Walk up to overlay and delete it
                    lv_obj_t *btn_row2 = lv_obj_get_parent(lv_event_get_target(e2));
                    lv_obj_t *dialog2 = lv_obj_get_parent(btn_row2);
                    lv_obj_t *overlay2 = lv_obj_get_parent(dialog2);
                    lv_obj_del(overlay2);
                }, LV_EVENT_CLICKED, NULL);

                // Confirm button
                lv_obj_t *confirm = lv_btn_create(btn_row);
                lv_obj_set_style_bg_color(confirm, lv_palette_main(LV_PALETTE_BLUE), 0);
                lv_obj_t *confirm_lbl = lv_label_create(confirm);
                lv_label_set_text(confirm_lbl, "Connect");
                lv_obj_add_event_cb(confirm, [](lv_event_t *e2) {
                    // Delete dialog
                    lv_obj_t *btn_row2 = lv_obj_get_parent(lv_event_get_target(e2));
                    lv_obj_t *dialog2 = lv_obj_get_parent(btn_row2);
                    lv_obj_t *overlay2 = lv_obj_get_parent(dialog2);
                    lv_obj_del(overlay2);

                    // Enter MSC mode (functions declared at file scope)

                    if (sd_msc_enter_fn()) {
                        printf("[MSC] USB Storage mode active from Settings UI\n");

                        // ── MSC Status Screen ──
                        lv_obj_t *msc_screen = lv_obj_create(lv_screen_active());
                        lv_obj_set_size(msc_screen, LV_PCT(100), LV_PCT(100));
                        lv_obj_set_style_bg_color(msc_screen, lv_color_hex(0x0A0A1A), 0);
                        lv_obj_set_style_bg_opa(msc_screen, LV_OPA_COVER, 0);
                        lv_obj_set_style_border_width(msc_screen, 0, 0);
                        lv_obj_set_style_radius(msc_screen, 0, 0);
                        lv_obj_set_style_pad_all(msc_screen, 0, 0);
                        lv_obj_set_flex_flow(msc_screen, LV_FLEX_FLOW_COLUMN);
                        lv_obj_set_flex_align(msc_screen, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

                        // Branding: "Off by One"
                        lv_obj_t *brand1 = lv_label_create(msc_screen);
                        lv_label_set_text(brand1, "Off by One");
                        lv_obj_set_style_text_color(brand1, lv_color_hex(0x556677), 0);
                        lv_obj_set_style_text_font(brand1, &lv_font_montserrat_14, 0);

                        // Branding: "ADS-B Scope"
                        lv_obj_t *brand2 = lv_label_create(msc_screen);
                        lv_label_set_text(brand2, "ADS-B Scope");
                        lv_obj_set_style_text_color(brand2, lv_color_hex(0x8899BB), 0);
                        lv_obj_set_style_text_font(brand2, &lv_font_montserrat_16, 0);

                        // Spacer
                        lv_obj_t *spacer1 = lv_obj_create(msc_screen);
                        lv_obj_set_size(spacer1, 1, 16);
                        lv_obj_set_style_bg_opa(spacer1, LV_OPA_TRANSP, 0);
                        lv_obj_set_style_border_width(spacer1, 0, 0);

                        // USB Icon (large)
                        lv_obj_t *usb_icon = lv_label_create(msc_screen);
                        lv_label_set_text(usb_icon, LV_SYMBOL_USB);
                        lv_obj_set_style_text_font(usb_icon, &lv_font_montserrat_16, 0);
                        lv_obj_set_style_text_color(usb_icon, lv_color_hex(0x44AAFF), 0);

                        // "USB Storage Active"
                        lv_obj_t *status_lbl = lv_label_create(msc_screen);
                        lv_label_set_text(status_lbl, "USB Storage Active");
                        lv_obj_set_style_text_color(status_lbl, lv_color_white(), 0);
                        lv_obj_set_style_text_font(status_lbl, &lv_font_montserrat_16, 0);

                        // Spacer
                        lv_obj_t *spacer2 = lv_obj_create(msc_screen);
                        lv_obj_set_size(spacer2, 1, 8);
                        lv_obj_set_style_bg_opa(spacer2, LV_OPA_TRANSP, 0);
                        lv_obj_set_style_border_width(spacer2, 0, 0);

                        // Transfer stats (updated by timer)
                        lv_obj_t *read_lbl = lv_label_create(msc_screen);
                        lv_label_set_text(read_lbl, LV_SYMBOL_UPLOAD "  0.0 MB read");
                        lv_obj_set_style_text_color(read_lbl, lv_color_hex(0x88CC88), 0);

                        lv_obj_t *write_lbl = lv_label_create(msc_screen);
                        lv_label_set_text(write_lbl, LV_SYMBOL_DOWNLOAD "  0.0 MB written");
                        lv_obj_set_style_text_color(write_lbl, lv_color_hex(0xCCCC88), 0);

                        // Spacer
                        lv_obj_t *spacer3 = lv_obj_create(msc_screen);
                        lv_obj_set_size(spacer3, 1, 4);
                        lv_obj_set_style_bg_opa(spacer3, LV_OPA_TRANSP, 0);
                        lv_obj_set_style_border_width(spacer3, 0, 0);

                        // Warning
                        lv_obj_t *warn_lbl = lv_label_create(msc_screen);
                        lv_label_set_text(warn_lbl, "ADS-B + Meshy logging paused");
                        lv_obj_set_style_text_color(warn_lbl, lv_color_hex(0x887744), 0);
                        lv_obj_set_style_text_font(warn_lbl, &lv_font_montserrat_14, 0);

                        // Spacer
                        lv_obj_t *spacer4 = lv_obj_create(msc_screen);
                        lv_obj_set_size(spacer4, 1, 16);
                        lv_obj_set_style_bg_opa(spacer4, LV_OPA_TRANSP, 0);
                        lv_obj_set_style_border_width(spacer4, 0, 0);

                        // Disconnect button
                        lv_obj_t *dc_btn = lv_btn_create(msc_screen);
                        lv_obj_set_size(dc_btn, 200, 48);
                        lv_obj_set_style_bg_color(dc_btn, lv_color_hex(0xCC4444), 0);
                        lv_obj_set_style_shadow_width(dc_btn, 0, 0);
                        lv_obj_set_style_radius(dc_btn, 8, 0);
                        lv_obj_t *dc_lbl = lv_label_create(dc_btn);
                        lv_label_set_text(dc_lbl, "Disconnect");
                        lv_obj_set_style_text_color(dc_lbl, lv_color_white(), 0);
                        lv_obj_set_style_text_font(dc_lbl, &lv_font_montserrat_16, 0);
                        lv_obj_center(dc_lbl);

                        // Disconnect callback — exit MSC, delete screen
                        lv_obj_add_event_cb(dc_btn, [](lv_event_t *e3) {
                            if (lv_event_get_code(e3) != LV_EVENT_CLICKED) return;
                            lv_obj_t *msc_scr = (lv_obj_t *)lv_event_get_user_data(e3);
                            sd_msc_exit_fn();
                            // Delete the MSC overlay — returns to settings
                            lv_obj_del(msc_scr);
                        }, LV_EVENT_ALL, msc_screen);

                        // Stats update timer — runs every 500ms while MSC screen exists
                        struct MscTimerCtx { lv_obj_t *rd; lv_obj_t *wr; };
                        MscTimerCtx *tctx = (MscTimerCtx *)lv_malloc(sizeof(MscTimerCtx));
                        tctx->rd = read_lbl;
                        tctx->wr = write_lbl;

                        lv_timer_t *stats_timer = lv_timer_create([](lv_timer_t *timer) {
                            MscTimerCtx *c = (MscTimerCtx *)lv_timer_get_user_data(timer);
                            if (!sd_msc_is_active_fn()) {
                                lv_free(c);
                                lv_timer_del(timer);
                                return;
                            }
                            uint64_t rd = 0, wr = 0;
                            sd_msc_get_stats_fn(&rd, &wr);
                            char buf[48];
                            snprintf(buf, sizeof(buf), LV_SYMBOL_UPLOAD "  %.1f MB read", rd / 1048576.0);
                            lv_label_set_text(c->rd, buf);
                            snprintf(buf, sizeof(buf), LV_SYMBOL_DOWNLOAD "  %.1f MB written", wr / 1048576.0);
                            lv_label_set_text(c->wr, buf);
                        }, 500, tctx);
                    }
                }, LV_EVENT_CLICKED, NULL);
            }, LV_EVENT_CLICKED, self);
        }

        // ═══════════════════════════════════════════════════════════════
        // SCOPE DISPLAY
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_EYE_OPEN "  Scope Display");

        // FPS cap
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "FPS Cap");
            static const uint8_t fps_vals[] = {0, 5, 10, 15, 30};
            static const char *fps_labels[] = {"Auto", "5", "10", "15", "30"};
            int cur = 0;
            for (int i = 0; i < 5; i++) if (g_settings.scope_fps_cap == fps_vals[i]) { cur = i; break; }
            lv_obj_t *btn = add_value_btn(row, fps_labels[cur]);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                static const uint8_t vals[] = {0, 5, 10, 15, 30};
                static const char *labels[] = {"Auto", "5", "10", "15", "30"};
                int cur = 0;
                for (int i = 0; i < 5; i++) if (g_settings.scope_fps_cap == vals[i]) { cur = i; break; }
                cur = (cur + 1) % 5;
                g_settings.scope_fps_cap = vals[cur];
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, labels[cur]);
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // Max aircraft
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Max Aircraft");
            static const uint8_t ac_vals[] = {0, 16, 32, 48, 64, 96, 128, 192};
            static const char *ac_labels[] = {"All", "16", "32", "48", "64", "96", "128", "192"};
            int cur = 0;
            for (int i = 0; i < 8; i++) if (g_settings.scope_max_aircraft == ac_vals[i]) { cur = i; break; }
            lv_obj_t *btn = add_value_btn(row, ac_labels[cur]);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                static const uint8_t vals[] = {0, 16, 32, 48, 64, 96, 128, 192};
                static const char *labels[] = {"All", "16", "32", "48", "64", "96", "128", "192"};
                int cur = 0;
                for (int i = 0; i < 8; i++) if (g_settings.scope_max_aircraft == vals[i]) { cur = i; break; }
                cur = (cur + 1) % 8;
                g_settings.scope_max_aircraft = vals[cur];
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, labels[cur]);
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // ═══════════════════════════════════════════════════════════════
        // AUDIO & HAPTICS
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_VOLUME_MAX "  Audio & Haptics");

        // Volume slider
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Volume");
            lv_obj_t *slider = add_slider(row, 0, 100, (int32_t)g_settings.volume);
            lv_obj_add_event_cb(slider, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                g_settings.volume = (uint8_t)lv_slider_get_value(lv_event_get_target_obj(e));
                if (self->_device_volume_callback)
                    self->_device_volume_callback(g_settings.volume);
            }, LV_EVENT_ALL, this);
            lv_obj_add_event_cb(slider, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_RELEASED) return;
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // Haptic
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Haptic Feedback");
            add_toggle(row, &g_settings.haptic_enabled);
        }

        // ═══════════════════════════════════════════════════════════════
        // SYSTEM
        // ═══════════════════════════════════════════════════════════════
        add_section(LV_SYMBOL_CHARGE "  System");

        // Reboot device
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Reboot Device");
            lv_obj_t *btn = add_value_btn(row, "REBOOT");
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x1a2a3a), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(btn, lv_color_hex(0x2a4a6a), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *rlbl = lv_obj_get_child(btn, 0);
            if (rlbl) lv_obj_set_style_text_color(rlbl, lv_color_hex(0x4dabf7), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                esp_restart();
            }, LV_EVENT_ALL, nullptr);
        }

        // Memory info
        {
            static char mem_buf[64];
            snprintf(mem_buf, sizeof(mem_buf), "%luKB / %.1fMB",
                     (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (double)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / (1024.0 * 1024.0));
            add_info_row("Free RAM / PSRAM", mem_buf);
        }

        // Console heartbeat
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Console Heartbeat");
            add_toggle(row, &g_settings.heartbeat_enabled);
        }
        {
            static const uint8_t hb_vals[] = {5, 10, 15, 30, 60, 120};
            static const char *hb_labels[] = {"5s", "10s", "15s", "30s", "60s", "120s"};
            lv_obj_t *row = add_row();
            add_row_label(row, "Heartbeat Period");
            static char hb_buf[8];
            snprintf(hb_buf, sizeof(hb_buf), "%ds", g_settings.heartbeat_period_s);
            lv_obj_t *btn = add_value_btn(row, hb_buf);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                static const uint8_t vals[] = {5, 10, 15, 30, 60, 120};
                static const char *labels[] = {"5s", "10s", "15s", "30s", "60s", "120s"};
                int cur = 3; // default 30s
                for (int i = 0; i < 6; i++) {
                    if (g_settings.heartbeat_period_s == vals[i]) { cur = i; break; }
                }
                cur = (cur + 1) % 6;
                g_settings.heartbeat_period_s = vals[cur];
                lv_obj_t *lbl = lv_obj_get_child(lv_event_get_target_obj(e), 0);
                if (lbl) lv_label_set_text(lbl, labels[cur]);
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // Firmware version
        {
            const esp_app_desc_t *app = esp_app_get_description();
            add_info_row("Firmware", app->version);
        }

        // Factory reset
        {
            lv_obj_t *row = add_row();
            add_row_label(row, "Factory Reset");
            lv_obj_t *btn = add_value_btn(row, "RESET...");
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a1a1a), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(btn, lv_color_hex(0x6a2a2a), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_t *rlbl = lv_obj_get_child(btn, 0);
            if (rlbl) lv_obj_set_style_text_color(rlbl, lv_color_hex(0xff4444), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_add_event_cb(btn, [](lv_event_t *e) {
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

                // ─── Reset Options Dialog ──────────────────────────────
                lv_obj_t *overlay = lv_obj_create(self->_registry.win.settings.root);
                lv_obj_set_size(overlay, self->_width, self->_height);
                lv_obj_align(overlay, LV_ALIGN_CENTER, 0, 0);
                lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), LV_PART_MAIN);
                lv_obj_set_style_bg_opa(overlay, 200, LV_PART_MAIN);
                lv_obj_set_style_border_width(overlay, 0, LV_PART_MAIN);

                lv_obj_t *dialog = lv_obj_create(overlay);
                lv_obj_set_size(dialog, 440, 500);
                lv_obj_center(dialog);
                lv_obj_set_style_bg_color(dialog, lv_color_hex(0x1A1A1A), LV_PART_MAIN);
                lv_obj_set_style_radius(dialog, 20, LV_PART_MAIN);
                lv_obj_set_style_border_width(dialog, 0, LV_PART_MAIN);
                lv_obj_set_style_pad_all(dialog, 20, LV_PART_MAIN);
                lv_obj_set_flex_flow(dialog, LV_FLEX_FLOW_COLUMN);
                lv_obj_set_style_pad_row(dialog, 12, LV_PART_MAIN);

                // Title
                lv_obj_t *title = lv_label_create(dialog);
                lv_label_set_text(title, "Factory Reset");
                lv_obj_set_style_text_color(title, lv_color_hex(0xff4444), LV_PART_MAIN);
                lv_obj_set_style_text_font(title, &lv_font_montserrat_26, LV_PART_MAIN);

                lv_obj_t *desc = lv_label_create(dialog);
                lv_label_set_text(desc, "Select what to reset:");
                lv_obj_set_style_text_color(desc, lv_color_hex(0xAAAAAA), LV_PART_MAIN);
                lv_obj_set_style_text_font(desc, &lv_font_montserrat_22, LV_PART_MAIN);

                // Checkbox: Device Settings
                lv_obj_t *cb_settings = lv_checkbox_create(dialog);
                lv_checkbox_set_text(cb_settings, "Device Settings");
                lv_obj_add_state(cb_settings, LV_STATE_CHECKED);  // default on
                lv_obj_set_style_text_color(cb_settings, lv_color_white(), LV_PART_MAIN);
                lv_obj_set_style_text_font(cb_settings, &lv_font_montserrat_22, LV_PART_MAIN);

                // Checkbox: Meshy Identity + Channels
                lv_obj_t *cb_meshy = lv_checkbox_create(dialog);
                lv_checkbox_set_text(cb_meshy, "Meshy Identity + Channels");
                lv_obj_set_style_text_color(cb_meshy, lv_color_white(), LV_PART_MAIN);
                lv_obj_set_style_text_font(cb_meshy, &lv_font_montserrat_22, LV_PART_MAIN);

                // Checkbox: PKI Keypair
                lv_obj_t *cb_pki = lv_checkbox_create(dialog);
                lv_checkbox_set_text(cb_pki, "PKI Keypair (X25519)");
                lv_obj_set_style_text_color(cb_pki, lv_color_white(), LV_PART_MAIN);
                lv_obj_set_style_text_font(cb_pki, &lv_font_montserrat_22, LV_PART_MAIN);

                // Warning label
                lv_obj_t *warn = lv_label_create(dialog);
                lv_label_set_text(warn, "PKI reset generates a new key.\nOther nodes won't recognize you.");
                lv_obj_set_style_text_color(warn, lv_color_hex(0x996633), LV_PART_MAIN);
                lv_obj_set_style_text_font(warn, &lv_font_montserrat_16, LV_PART_MAIN);
                lv_obj_set_width(warn, 390);

                // Button row
                lv_obj_t *btn_row = lv_obj_create(dialog);
                lv_obj_set_size(btn_row, 400, 55);
                lv_obj_set_style_bg_opa(btn_row, 0, LV_PART_MAIN);
                lv_obj_set_style_border_width(btn_row, 0, LV_PART_MAIN);
                lv_obj_set_style_pad_all(btn_row, 0, LV_PART_MAIN);
                lv_obj_set_flex_flow(btn_row, LV_FLEX_FLOW_ROW);
                lv_obj_set_style_pad_column(btn_row, 15, LV_PART_MAIN);
                lv_obj_set_flex_align(btn_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

                // Cancel button
                lv_obj_t *cancel_btn = lv_button_create(btn_row);
                lv_obj_set_size(cancel_btn, 180, 45);
                lv_obj_set_style_bg_color(cancel_btn, lv_color_hex(0x333333), LV_PART_MAIN);
                lv_obj_set_style_radius(cancel_btn, 10, LV_PART_MAIN);
                lv_obj_set_style_shadow_width(cancel_btn, 0, LV_PART_MAIN);
                lv_obj_t *cancel_lbl = lv_label_create(cancel_btn);
                lv_label_set_text(cancel_lbl, "Cancel");
                lv_obj_set_style_text_color(cancel_lbl, lv_color_white(), LV_PART_MAIN);
                lv_obj_set_style_text_font(cancel_lbl, &lv_font_montserrat_22, LV_PART_MAIN);
                lv_obj_center(cancel_lbl);
                lv_obj_set_user_data(cancel_btn, overlay);
                lv_obj_add_event_cb(cancel_btn, [](lv_event_t *e) {
                    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                    lv_obj_t *ov = (lv_obj_t *)lv_obj_get_user_data(lv_event_get_target_obj(e));
                    if (ov) lv_obj_delete(ov);
                }, LV_EVENT_ALL, nullptr);

                // Confirm button — stores checkbox refs in user_data via static struct
                lv_obj_t *confirm_btn = lv_button_create(btn_row);
                lv_obj_set_size(confirm_btn, 180, 45);
                lv_obj_set_style_bg_color(confirm_btn, lv_color_hex(0x661111), LV_PART_MAIN);
                lv_obj_set_style_radius(confirm_btn, 10, LV_PART_MAIN);
                lv_obj_set_style_shadow_width(confirm_btn, 0, LV_PART_MAIN);
                lv_obj_t *confirm_lbl = lv_label_create(confirm_btn);
                lv_label_set_text(confirm_lbl, "RESET");
                lv_obj_set_style_text_color(confirm_lbl, lv_color_hex(0xff4444), LV_PART_MAIN);
                lv_obj_set_style_text_font(confirm_lbl, &lv_font_montserrat_22, LV_PART_MAIN);
                lv_obj_center(confirm_lbl);

                // Pack refs for the confirm callback
                struct ResetCtx {
                    lv_obj_t *overlay;
                    lv_obj_t *cb_settings;
                    lv_obj_t *cb_meshy;
                    lv_obj_t *cb_pki;
                    System   *self;
                };
                static ResetCtx s_reset_ctx;
                s_reset_ctx = { overlay, cb_settings, cb_meshy, cb_pki, self };
                lv_obj_set_user_data(confirm_btn, &s_reset_ctx);

                lv_obj_add_event_cb(confirm_btn, [](lv_event_t *e) {
                    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                    ResetCtx *ctx = (ResetCtx *)lv_obj_get_user_data(lv_event_get_target_obj(e));
                    if (!ctx) return;

                    bool reset_settings = lv_obj_has_state(ctx->cb_settings, LV_STATE_CHECKED);
                    bool reset_meshy    = lv_obj_has_state(ctx->cb_meshy, LV_STATE_CHECKED);
                    bool reset_pki      = lv_obj_has_state(ctx->cb_pki, LV_STATE_CHECKED);

                    // 1. Optionally reset device settings
                    if (reset_settings) {
                        settings_reset();
                    }

                    // 2. Optionally reset Meshy identity + channels
                    //    Always erase the NVS blob first (clean slate, clears corruption).
                    //    Then rebuild with only the preserved fields.
                    if (reset_meshy || reset_pki) {
                        // Save PKI if keeping it
                        uint8_t saved_priv[32] = {0}, saved_pub[32] = {0};
                        uint8_t saved_valid = 0;
                        if (!reset_pki && g_meshy_channels.pki_valid) {
                            memcpy(saved_priv, g_meshy_channels.pki_private_key, 32);
                            memcpy(saved_pub, g_meshy_channels.pki_public_key, 32);
                            saved_valid = g_meshy_channels.pki_valid;
                        }

                        // Save identity if keeping it
                        char saved_long[MESHY_LONG_NAME_LEN] = {0};
                        char saved_short[MESHY_SHORT_NAME_LEN] = {0};
                        if (!reset_meshy) {
                            memcpy(saved_long, g_meshy_channels.node_long_name, sizeof(saved_long));
                            memcpy(saved_short, g_meshy_channels.node_short_name, sizeof(saved_short));
                        }

                        // Erase NVS — clean slate (on an internal-RAM stack:
                        // this runs in the LVGL task, whose stack is in PSRAM)
                        meshy_channels_erase_nvs();

                        // Rebuild in-memory struct from zero
                        memset(&g_meshy_channels, 0, sizeof(g_meshy_channels));

                        // Restore preserved fields
                        if (saved_valid) {
                            memcpy(g_meshy_channels.pki_private_key, saved_priv, 32);
                            memcpy(g_meshy_channels.pki_public_key, saved_pub, 32);
                            g_meshy_channels.pki_valid = saved_valid;
                        }
                        if (!reset_meshy) {
                            memcpy(g_meshy_channels.node_long_name, saved_long, sizeof(saved_long));
                            memcpy(g_meshy_channels.node_short_name, saved_short, sizeof(saved_short));
                        }

                        // Wipe saved private key from stack
                        memset(saved_priv, 0, sizeof(saved_priv));

                        // Write the clean blob back to NVS
                        meshy_channels_save();

                        ESP_LOGI("SETTINGS", "Meshy reset: identity=%s pki=%s (NVS erased + rebuilt)",
                                 reset_meshy ? "cleared" : "kept",
                                 reset_pki ? "cleared" : "kept");
                    }

                    // Clean up and navigate home
                    g_last_touch_ms = esp_log_timestamp();
                    lv_obj_delete(ctx->overlay);
                    ctx->self->set_vibration();
                    ctx->self->return_home();
                }, LV_EVENT_ALL, nullptr);

            }, LV_EVENT_ALL, this);
        }

        // Bottom padding
        {
            lv_obj_t *pad = lv_obj_create(scroll);
            lv_obj_set_size(pad, row_w, 40);
            lv_obj_set_style_bg_opa(pad, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(pad, 0, (lv_style_selector_t)LV_PART_MAIN);
        }

        // Swipe to return home
        lv_obj_add_event_cb(_registry.win.settings.root, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_code(e) != LV_EVENT_GESTURE) return;
            lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
            if ((dir == LV_DIR_LEFT || dir == LV_DIR_RIGHT) && self->_edge_touch_flag) {
                settings_save();
                self->set_vibration();
                self->return_home();
                self->_edge_touch_flag = false;
            }
        }, LV_EVENT_ALL, this);

        lv_obj_update_layout(_registry.win.settings.root);
        _current_win = Current_Win::SETTINGS;
    }

} // namespace Lvgl_Ui
