/*
 * ui_adsb.cpp — ADS-B aircraft list screen (mechanically split from lvgl_ui.cpp).
 */
#include "ui_internal.h"

namespace Lvgl_Ui
{
    void System::init_win_adsb(void)
    {
        lv_display_t *disp = lv_display_get_default();

        // Get display dimensions (current orientation)
        int32_t w = lv_display_get_horizontal_resolution(disp);
        int32_t h = lv_display_get_vertical_resolution(disp);
        bool is_landscape = (w > h);

        // Sync sort state with backend
        adsb_set_sort(_registry.win.adsb.sort_col,
                      _registry.win.adsb.sort_asc);

        // Root screen
        _registry.win.adsb.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.adsb.root, lv_color_hex(0x0A1520), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.adsb.root, w, h);
        lv_obj_set_scrollbar_mode(_registry.win.adsb.root, LV_SCROLLBAR_MODE_OFF);

        // Title bar
        int32_t status_h = is_landscape ? 0 : 50;  // hide status bar in landscape for max space
        int32_t title_h = is_landscape ? 54 : 80;
        lv_obj_t *title_bar = lv_obj_create(_registry.win.adsb.root);
        lv_obj_set_size(title_bar, w, title_h);
        lv_obj_align(title_bar, LV_ALIGN_TOP_MID, 0, status_h);
        lv_obj_set_style_bg_color(title_bar, lv_color_hex(0x1A3A5C), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(title_bar, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(title_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(title_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(title_bar, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *title_label = lv_label_create(title_bar);
        lv_label_set_text(title_label, is_landscape ? LV_SYMBOL_GPS " ADS-B" : LV_SYMBOL_GPS " ADS-B Receiver");
        lv_obj_set_style_text_color(title_label, lv_color_hex(0x00DD00), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(title_label, is_landscape ? &lv_font_montserrat_22 : &lv_font_montserrat_28, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_align(title_label, LV_ALIGN_LEFT_MID, 10, 0);

        // Close / back button (rightmost)
        lv_obj_t *close_btn = lv_button_create(title_bar);
        lv_obj_set_size(close_btn, 50, 50);
        lv_obj_align(close_btn, LV_ALIGN_RIGHT_MID, -5, 0);
        lv_obj_set_style_bg_color(close_btn, lv_color_hex(0x404040), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(close_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(close_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(close_btn, 6, (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_t *close_lbl = lv_label_create(close_btn);
        lv_label_set_text(close_lbl, LV_SYMBOL_CLOSE);
        lv_obj_set_style_text_color(close_lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(close_lbl);

        lv_obj_add_event_cb(close_btn, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

                                self->set_vibration();
                                self->return_home();
                            }, LV_EVENT_ALL, this);

        // Rotate toggle button (left of close button)
        lv_obj_t *toggle_btn = lv_button_create(title_bar);
        lv_obj_set_size(toggle_btn, is_landscape ? 100 : 110, 50);
        lv_obj_align_to(toggle_btn, close_btn, LV_ALIGN_OUT_LEFT_MID, -5, 0);
        lv_obj_set_style_bg_color(toggle_btn, lv_color_hex(0x2A5A8C), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(toggle_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(toggle_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(toggle_btn, 6, (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_t *toggle_lbl = lv_label_create(toggle_btn);
        lv_label_set_text(toggle_lbl, LV_SYMBOL_LOOP " 90°");
        lv_obj_set_style_text_color(toggle_lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(toggle_lbl);

        lv_obj_add_event_cb(toggle_btn, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;

                                lv_display_t *d = lv_display_get_default();
                                // Mark as rotated (home rotation restored via _home_rotation on exit)
                                self->_registry.win.adsb.rotated = true;
                                // Cycle to next rotation (0 → 90 → 180 → 270 → 0 ...)
                                lv_display_rotation_t cur = lv_display_get_rotation(d);
                                lv_display_rotation_t next = (lv_display_rotation_t)((cur + 1) % 4);
                                lv_display_set_rotation(d, next);
                                // Remember for next visit
                                self->_registry.win.adsb.user_rotation = next;
                                self->_registry.win.adsb.has_user_rotation = true;
                                self->_registry.win.adsb.divider_y = 0;  // reset divider for new aspect
                                // Rebuild with new dimensions. The old screen is deleted
                                // once this event is over (up to coh8 each rotation
                                // leaked a whole screen).
                                lv_obj_t *old_root = self->_registry.win.adsb.root;
                                self->init_win_adsb();
                                lv_screen_load(self->_registry.win.adsb.root);
                                if (old_root && old_root != self->_registry.win.adsb.root) lv_obj_delete_async(old_root);
                            }, LV_EVENT_ALL, this);

        int32_t content_top = status_h + title_h + 4;
        int32_t content_h = h - content_top - 4;

        // Default divider position — just below the 5 stats lines.
        // Only set on first entry; user's drag position persists across visits.
        if (_registry.win.adsb.divider_y == 0) {
            _registry.win.adsb.divider_y = content_top + (is_landscape ? 70 : 155);
        }

        // Clamp divider to sensible range
        int32_t div_min = content_top + 50;
        int32_t div_max = h - 120;
        if (_registry.win.adsb.divider_y < div_min) _registry.win.adsb.divider_y = div_min;
        if (_registry.win.adsb.divider_y > div_max) _registry.win.adsb.divider_y = div_max;

        int32_t div_y = _registry.win.adsb.divider_y;

        // Stats panel — above divider
        _registry.win.adsb.stats_panel = lv_obj_create(_registry.win.adsb.root);
        lv_obj_set_size(_registry.win.adsb.stats_panel, w - 20, div_y - content_top);
        lv_obj_align(_registry.win.adsb.stats_panel, LV_ALIGN_TOP_MID, 0, content_top);
        lv_obj_set_style_bg_color(_registry.win.adsb.stats_panel, lv_color_hex(0x0F1F2E), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.adsb.stats_panel, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(_registry.win.adsb.stats_panel, lv_color_hex(0x1A3A5C), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.adsb.stats_panel, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.adsb.stats_panel, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(_registry.win.adsb.stats_panel, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(_registry.win.adsb.stats_panel, LV_OBJ_FLAG_SCROLLABLE);

        _registry.win.adsb.stats_label = lv_label_create(_registry.win.adsb.stats_panel);
        lv_obj_set_style_text_color(_registry.win.adsb.stats_label, lv_color_hex(0xCCDDEE), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(_registry.win.adsb.stats_label, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
        lv_label_set_text(_registry.win.adsb.stats_label, "Waiting for data...");
        lv_obj_set_width(_registry.win.adsb.stats_label, w - 40);

        // Draggable divider bar
        _registry.win.adsb.divider = lv_obj_create(_registry.win.adsb.root);
        lv_obj_set_size(_registry.win.adsb.divider, w - 40, 18);
        lv_obj_align(_registry.win.adsb.divider, LV_ALIGN_TOP_MID, 0, div_y);
        lv_obj_set_style_bg_color(_registry.win.adsb.divider, lv_color_hex(0x3A6A9C), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.adsb.divider, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.adsb.divider, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.adsb.divider, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_add_flag(_registry.win.adsb.divider, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(_registry.win.adsb.divider, LV_OBJ_FLAG_SCROLLABLE);

        // Drag handle visual (three small dots)
        lv_obj_t *handle_lbl = lv_label_create(_registry.win.adsb.divider);
        lv_label_set_text(handle_lbl, "= = =");
        lv_obj_set_style_text_color(handle_lbl, lv_color_hex(0x88AACC), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(handle_lbl);

        lv_obj_add_event_cb(_registry.win.adsb.divider, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);
                                if (code != LV_EVENT_PRESSING) return;

                                lv_indev_t *indev = lv_indev_active();
                                lv_point_t point;
                                lv_indev_get_point(indev, &point);

                                lv_display_t *d = lv_display_get_default();
                                int32_t h_now = lv_display_get_vertical_resolution(d);
                                int32_t w_now = lv_display_get_horizontal_resolution(d);
                                bool landscape = (w_now > h_now);
                                int32_t status_h_now = landscape ? 0 : 50;
                                int32_t title_h_now = landscape ? 40 : 80;
                                int32_t ct = status_h_now + title_h_now + 4;
                                int32_t d_min = ct + 50;
                                int32_t d_max = h_now - 120;

                                int32_t new_y = point.y;
                                if (new_y < d_min) new_y = d_min;
                                if (new_y > d_max) new_y = d_max;
                                self->_registry.win.adsb.divider_y = new_y;

                                // Move divider
                                lv_obj_align(self->_registry.win.adsb.divider, LV_ALIGN_TOP_MID, 0, new_y);

                                // Resize stats panel
                                lv_obj_set_height(self->_registry.win.adsb.stats_panel, new_y - ct);

                                // Move and resize list header + list panel
                                int32_t hdr_y = new_y + 14;
                                lv_obj_align(self->_registry.win.adsb.list_header, LV_ALIGN_TOP_MID, 0, hdr_y);
                                lv_obj_set_pos(self->_registry.win.adsb.list_panel, 10, hdr_y + 34);
                                lv_obj_set_height(self->_registry.win.adsb.list_panel, h_now - hdr_y - 38);
                            }, LV_EVENT_ALL, this);

        // Column header — below divider
        int32_t hdr_y = div_y + 20;
        _registry.win.adsb.list_header = lv_obj_create(_registry.win.adsb.root);
        lv_obj_set_size(_registry.win.adsb.list_header, w - 20, 32);
        lv_obj_align(_registry.win.adsb.list_header, LV_ALIGN_TOP_MID, 0, hdr_y);
        lv_obj_set_style_bg_color(_registry.win.adsb.list_header, lv_color_hex(0x1A3A5C), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.adsb.list_header, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.adsb.list_header, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.adsb.list_header, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(_registry.win.adsb.list_header, 4, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(_registry.win.adsb.list_header, LV_OBJ_FLAG_SCROLLABLE);

        // Sortable column headers — each is a clickable label
        // Sort indicator: ▲ ascending, ▼ descending appended to active column
        struct { const char *name; int x; int sort_col; } cols[] = {
            {"ICAO",  0,   1},  // ADSB_SORT_ICAO
            {"CALL",  78,  2},  // ADSB_SORT_CALL
            {"ALT",   185, 3},  // ADSB_SORT_ALT
            {"SPD",   260, 4},  // ADSB_SORT_SPD
            {"HDG",   320, 5},  // ADSB_SORT_HDG
            {"DIST",  385, 0},  // ADSB_SORT_DIST
        };
        for (int c = 0; c < 6; c++) {
            lv_obj_t *col_btn = lv_label_create(_registry.win.adsb.list_header);
            char hdr_txt[16];
            if (_registry.win.adsb.sort_col == cols[c].sort_col) {
                snprintf(hdr_txt, sizeof(hdr_txt), "%s%s", cols[c].name,
                         _registry.win.adsb.sort_asc ? LV_SYMBOL_UP : LV_SYMBOL_DOWN);
            } else {
                snprintf(hdr_txt, sizeof(hdr_txt), "%s", cols[c].name);
            }
            lv_label_set_text(col_btn, hdr_txt);
            lv_obj_set_style_text_font(col_btn, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(col_btn,
                (_registry.win.adsb.sort_col == cols[c].sort_col)
                    ? lv_color_hex(0xFFFFFF)
                    : lv_color_hex(0x88AACC),
                (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_align(col_btn, LV_ALIGN_LEFT_MID, cols[c].x, 0);
            lv_obj_add_flag(col_btn, LV_OBJ_FLAG_CLICKABLE);

            // Store sort_col in user_data for the click handler
            lv_obj_set_user_data(col_btn, (void *)(intptr_t)cols[c].sort_col);
            lv_obj_add_event_cb(col_btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                lv_obj_t *target = lv_event_get_target(e);
                int col_id = (int)(intptr_t)lv_obj_get_user_data(target);

                if (self->_registry.win.adsb.sort_col == col_id) {
                    // Same column — toggle direction
                    self->_registry.win.adsb.sort_asc = !self->_registry.win.adsb.sort_asc;
                } else {
                    // New column — default ascending (except DIST defaults descending... no, ascending = nearest first)
                    self->_registry.win.adsb.sort_col = col_id;
                    self->_registry.win.adsb.sort_asc = true;
                }
                adsb_set_sort(self->_registry.win.adsb.sort_col,
                              self->_registry.win.adsb.sort_asc);
                // Rebuild to update header visuals; the old screen is deleted
                // once this event is over (up to coh8 each sort leaked a screen)
                lv_obj_t *old_root = self->_registry.win.adsb.root;
                self->init_win_adsb();
                lv_screen_load(self->_registry.win.adsb.root);
                if (old_root && old_root != self->_registry.win.adsb.root) lv_obj_delete_async(old_root);
            }, LV_EVENT_ALL, this);
        }

        // Aircraft list — below header, fills remaining space
        int32_t list_top = hdr_y + 34;
        _registry.win.adsb.list_panel = lv_obj_create(_registry.win.adsb.root);
        lv_obj_set_size(_registry.win.adsb.list_panel, w - 20, h - list_top - 4);
        lv_obj_set_pos(_registry.win.adsb.list_panel, 10, list_top);
        lv_obj_set_style_bg_color(_registry.win.adsb.list_panel, lv_color_hex(0x0A1520), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.adsb.list_panel, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(_registry.win.adsb.list_panel, lv_color_hex(0x1A3A5C), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.adsb.list_panel, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.adsb.list_panel, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(_registry.win.adsb.list_panel, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_scrollbar_mode(_registry.win.adsb.list_panel, LV_SCROLLBAR_MODE_ACTIVE);

        _registry.win.adsb.list_label = lv_label_create(_registry.win.adsb.list_panel);
        lv_obj_set_style_text_color(_registry.win.adsb.list_label, lv_color_hex(0x00DD00), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(_registry.win.adsb.list_label, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
        lv_label_set_text(_registry.win.adsb.list_label, "No aircraft");
        lv_obj_set_width(_registry.win.adsb.list_label, w - 36);

        // Swipe to return home (restore rotation)
        lv_obj_add_event_cb(_registry.win.adsb.root, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_GESTURE)
                                {
                                    lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());

                                    if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT) && (self->_edge_touch_flag == true))
                                    {
                                        self->set_vibration();
                                        self->return_home();

                                        self->_edge_touch_flag = false;
                                    }
                                } }, LV_EVENT_ALL, this);

        if (!is_landscape)
            init_status_bar(_registry.win.adsb.root);

        lv_obj_update_layout(_registry.win.adsb.root);

        if (_win_adsb_status_callback)
            _win_adsb_status_callback(true);

        _current_win = Current_Win::ADSB;
    }

    void System::win_adsb_update(const char *stats_text, const char *list_text)
    {
        if (_registry.win.adsb.stats_label)
            lv_label_set_text(_registry.win.adsb.stats_label, stats_text);
        if (_registry.win.adsb.list_label)
            lv_label_set_text(_registry.win.adsb.list_label, list_text);
    }

} // namespace Lvgl_Ui
