/*
 * ui_meshy.cpp — Meshy (Meshtastic / MeshCore) chat screen (mechanically split from lvgl_ui.cpp).
 */
#include "ui_internal.h"
#include "meshtastic_task.h"
#include "meshy_dm_picker.h"
#include "meshy_channels.h"
#include "emoji_draw.h"

namespace Lvgl_Ui
{
    // ================================================================
    // Meshy — Meshtastic mesh messaging app
    // ================================================================

    static inline bool meshy_ui_is_mc(void)
    {
        meshy_stats_t st = meshy_get_stats();
        return st.running ? meshy_mc_active() : (g_settings.meshy_protocol == 1);
    }

    void System::init_win_meshy(void)
    {
        if (_win_meshy_status_callback)
            _win_meshy_status_callback(true);

        lv_display_t *disp = lv_display_get_default();
        int32_t w = lv_display_get_horizontal_resolution(disp);
        int32_t h = lv_display_get_vertical_resolution(disp);

        // Reset registry pointers cleanly for this visit (zero leaks across visits)
        memset(&_registry.win.meshy, 0, sizeof(_registry.win.meshy));

        // Acquire screen-scoped PSRAM emoji LRU cache (~112 KB) + text pool (~25 KB)
        emoji_draw_acquire();

        // Root screen — dark green tint
        _registry.win.meshy.root = lv_obj_create(NULL);
        lv_obj_add_event_cb(_registry.win.meshy.root, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (self->_registry.win.meshy.root == lv_event_get_target_obj(e))
                memset(&self->_registry.win.meshy, 0, sizeof(self->_registry.win.meshy));
            emoji_draw_release();
        }, LV_EVENT_DELETE, this);
        lv_obj_set_style_bg_color(_registry.win.meshy.root, lv_color_hex(0x0A1A10), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.meshy.root, w, h);
        lv_obj_set_scrollbar_mode(_registry.win.meshy.root, LV_SCROLLBAR_MODE_OFF);

        // Status bar
        int32_t status_h = 50;
        init_status_bar(_registry.win.meshy.root);

        // Title bar
        int32_t title_h = 80;
        lv_obj_t *title_bar = lv_obj_create(_registry.win.meshy.root);
        _registry.win.meshy.title_bar = title_bar;
        lv_obj_set_size(title_bar, w, title_h);
        lv_obj_set_pos(title_bar, 0, status_h);
        lv_obj_set_style_bg_color(title_bar, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(title_bar, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(title_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(title_bar, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(title_bar, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(title_bar, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *title_icon = lv_label_create(title_bar);
        lv_label_set_text(title_icon, LV_SYMBOL_WIFI);
        lv_obj_set_style_text_font(title_icon, &lv_font_montserrat_28, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(title_icon, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_align(title_icon, LV_ALIGN_LEFT_MID, 0, 0);

        lv_obj_t *title_label = lv_label_create(title_bar);
        lv_label_set_text(title_label, " Meshy");
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_28, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_align_to(title_label, title_icon, LV_ALIGN_OUT_RIGHT_MID, 4, 0);

        // Protocol mode badge pill (MESHCORE vs MESHTASTIC)
        lv_obj_t *mode_badge = lv_obj_create(title_bar);
        _registry.win.meshy.mode_badge = mode_badge;
        lv_obj_set_size(mode_badge, LV_SIZE_CONTENT, 34);
        lv_obj_set_style_bg_color(mode_badge, lv_color_hex(0x144A22), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(mode_badge, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(mode_badge, lv_color_hex(0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(mode_badge, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(mode_badge, 12, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_hor(mode_badge, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_ver(mode_badge, 4, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(mode_badge, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *mode_lbl = lv_label_create(mode_badge);
        _registry.win.meshy.mode_badge_label = mode_lbl;
        lv_label_set_text(mode_lbl, "MESHTASTIC");
        lv_obj_set_style_text_font(mode_lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(mode_lbl, lv_color_hex(0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(mode_lbl);
        lv_obj_align_to(mode_badge, title_label, LV_ALIGN_OUT_RIGHT_MID, 12, 0);

        // Close button
        lv_obj_t *close_btn = lv_button_create(title_bar);
        lv_obj_set_size(close_btn, 50, 50);
        lv_obj_align(close_btn, LV_ALIGN_RIGHT_MID, -5, 0);
        lv_obj_set_style_bg_color(close_btn, lv_color_hex(0x1A6628), (lv_style_selector_t)LV_PART_MAIN);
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
            self->set_vibration();
            self->return_home();
        }, LV_EVENT_ALL, this);

        // Content area
        int32_t content_top = status_h + title_h + 4;

        // Stats panel — connection info, node count, freq
        lv_obj_t *stats_panel = lv_obj_create(_registry.win.meshy.root);
        lv_obj_set_size(stats_panel, w - 20, 110);
        lv_obj_set_pos(stats_panel, 10, content_top);
        lv_obj_set_style_bg_color(stats_panel, lv_color_hex(0x143020), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(stats_panel, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(stats_panel, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(stats_panel, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(stats_panel, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(stats_panel, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(stats_panel, LV_OBJ_FLAG_SCROLLABLE);

        _registry.win.meshy.stats_label = lv_label_create(stats_panel);
        lv_obj_set_style_text_color(_registry.win.meshy.stats_label, lv_color_hex(0x00DD00), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(_registry.win.meshy.stats_label, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
        lv_label_set_text(_registry.win.meshy.stats_label, "Initializing...");
        lv_obj_set_width(_registry.win.meshy.stats_label, w - 40);
        lv_obj_align(_registry.win.meshy.stats_label, LV_ALIGN_TOP_LEFT, 0, 0);

        // Message list — fills remaining space minus TX bar
        int32_t tx_bar_h = 56;
        int32_t msg_top = content_top + 116;
        lv_obj_t *msg_panel = lv_obj_create(_registry.win.meshy.root);
        lv_obj_set_size(msg_panel, w - 20, h - msg_top - tx_bar_h - 8);
        lv_obj_set_pos(msg_panel, 10, msg_top);
        lv_obj_set_style_bg_color(msg_panel, lv_color_hex(0x0A1A10), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(msg_panel, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(msg_panel, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(msg_panel, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(msg_panel, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(msg_panel, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_scrollbar_mode(msg_panel, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_add_flag(msg_panel, LV_OBJ_FLAG_SCROLL_MOMENTUM);
        lv_obj_add_flag(msg_panel, LV_OBJ_FLAG_SCROLL_ELASTIC);

        // TX input bar
        lv_obj_t *tx_bar = lv_obj_create(_registry.win.meshy.root);
        lv_obj_set_size(tx_bar, w - 20, tx_bar_h);
        lv_obj_set_pos(tx_bar, 10, h - tx_bar_h - 4);
        lv_obj_set_style_bg_color(tx_bar, lv_color_hex(0x0A1A10), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(tx_bar, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(tx_bar, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(tx_bar, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(tx_bar, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(tx_bar, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(tx_bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(tx_bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(tx_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(tx_bar, 6, (lv_style_selector_t)LV_PART_MAIN);

        // Recipient pill button — Broadcast vs encrypted DM target
        _registry.win.meshy.dm_btn = lv_button_create(tx_bar);
        lv_obj_set_size(_registry.win.meshy.dm_btn, LV_SIZE_CONTENT, 40);
        lv_obj_set_style_min_width(_registry.win.meshy.dm_btn, 84, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_color(_registry.win.meshy.dm_btn, lv_color_hex(0x143020), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.meshy.dm_btn, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(_registry.win.meshy.dm_btn, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.meshy.dm_btn, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.meshy.dm_btn, 6, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(_registry.win.meshy.dm_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_hor(_registry.win.meshy.dm_btn, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_ver(_registry.win.meshy.dm_btn, 4, (lv_style_selector_t)LV_PART_MAIN);
        _registry.win.meshy.dm_btn_label = lv_label_create(_registry.win.meshy.dm_btn);
        lv_label_set_text(_registry.win.meshy.dm_btn_label, "All");
        lv_obj_set_style_text_color(_registry.win.meshy.dm_btn_label, lv_color_hex(0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(_registry.win.meshy.dm_btn_label, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(_registry.win.meshy.dm_btn_label);
        lv_obj_add_event_cb(_registry.win.meshy.dm_btn, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            haptic_tick();
            self->meshy_open_dm_picker();
        }, LV_EVENT_ALL, this);

        // Textarea
        _registry.win.meshy.tx_textarea = lv_textarea_create(tx_bar);
        lv_obj_set_flex_grow(_registry.win.meshy.tx_textarea, 1);
        lv_obj_set_height(_registry.win.meshy.tx_textarea, 40);
        lv_textarea_set_one_line(_registry.win.meshy.tx_textarea, true);
        lv_textarea_set_max_length(_registry.win.meshy.tx_textarea, 230);
        lv_textarea_set_placeholder_text(_registry.win.meshy.tx_textarea, "Send message...");
        lv_obj_set_style_bg_color(_registry.win.meshy.tx_textarea, lv_color_hex(0x143020), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(_registry.win.meshy.tx_textarea, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_color(_registry.win.meshy.tx_textarea, lv_color_hex(0x00DD00), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(_registry.win.meshy.tx_textarea, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);

        // On-screen keyboard — overlays message area when textarea focused
        lv_obj_t *kb = lv_keyboard_create(_registry.win.meshy.root);
        _registry.win.meshy.kb = kb;
        lv_obj_set_size(kb, w, h * 2 / 5);
        lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_keyboard_set_textarea(kb, _registry.win.meshy.tx_textarea);
        lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(kb, [](lv_event_t *) { haptic_tick(); }, LV_EVENT_VALUE_CHANGED, NULL);

        // Keyboard checkmark (✓) sends broadcast or encrypted DM depending on target
        lv_obj_add_event_cb(kb, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            lv_obj_t *ta = self->_registry.win.meshy.tx_textarea;
            if (!ta) return;
            const char *text = lv_textarea_get_text(ta);
            if (!text || text[0] == '\0') return;

            uint32_t target = self->_registry.win.meshy.dm_target;
            bool mc = meshy_ui_is_mc();
            if (target == 0) {
                if (meshy_send_text(text)) {
                    lv_textarea_set_text(ta, "");
                    if (self->_registry.win.meshy.preview_label) {
                        lv_obj_set_style_text_color(self->_registry.win.meshy.preview_label, lv_color_hex(0x00E5A0), 0);
                        lv_label_set_text(self->_registry.win.meshy.preview_label, "Broadcast queued");
                    }
                } else if (self->_registry.win.meshy.preview_label) {
                    lv_obj_set_style_text_color(self->_registry.win.meshy.preview_label, lv_color_hex(0xFF6B6B), 0);
                    lv_label_set_text(self->_registry.win.meshy.preview_label, "TX failed (radio off or queue full)");
                }
            } else {
                meshy_dm_result_t r = meshy_send_dm(target, text);
                if (r == MESHY_DM_QUEUED) {
                    lv_textarea_set_text(ta, "");
                    if (self->_registry.win.meshy.preview_label) {
                        lv_obj_set_style_text_color(self->_registry.win.meshy.preview_label, lv_color_hex(0x00E5A0), 0);
                        lv_label_set_text(self->_registry.win.meshy.preview_label, "DM queued");
                    }
                } else if (self->_registry.win.meshy.preview_label) {
                    lv_obj_set_style_text_color(self->_registry.win.meshy.preview_label, lv_color_hex(0xFF6B6B), 0);
                    lv_label_set_text(self->_registry.win.meshy.preview_label, meshy_dm_picker_result_text(r, mc));
                }
            }
        }, LV_EVENT_READY, this);
        lv_obj_set_style_bg_color(kb, lv_color_hex(0x0A1A10), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(kb, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);

        // Floating preview bar — sits just above the keyboard, mirrors textarea content
        lv_obj_t *preview_bar = lv_obj_create(_registry.win.meshy.root);
        _registry.win.meshy.preview_bar = preview_bar;
        int32_t kb_h = h * 2 / 5;
        lv_obj_set_size(preview_bar, w, 36);
        lv_obj_align(preview_bar, LV_ALIGN_BOTTOM_MID, 0, -kb_h);
        lv_obj_set_style_bg_color(preview_bar, lv_color_hex(0x0D2818), 0);
        lv_obj_set_style_border_color(preview_bar, lv_color_hex(0x2D8C3A), 0);
        lv_obj_set_style_border_width(preview_bar, 1, 0);
        lv_obj_set_style_border_side(preview_bar, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_radius(preview_bar, 0, 0);
        lv_obj_set_style_pad_hor(preview_bar, 8, 0);
        lv_obj_set_style_pad_ver(preview_bar, 4, 0);
        lv_obj_set_scrollbar_mode(preview_bar, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_scroll_dir(preview_bar, LV_DIR_HOR);
        lv_obj_add_flag(preview_bar, LV_OBJ_FLAG_HIDDEN);

        lv_obj_t *preview_lbl = lv_label_create(preview_bar);
        _registry.win.meshy.preview_label = preview_lbl;
        lv_label_set_long_mode(preview_lbl, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_width(preview_lbl, w - 20);
        lv_label_set_text(preview_lbl, "");
        lv_obj_set_style_text_color(preview_lbl, lv_color_hex(0x00FF00), 0);
        lv_obj_set_style_text_font(preview_lbl, &lv_font_montserrat_16, 0);

        // Show keyboard + preview on textarea focus, hide on defocus
        lv_obj_add_event_cb(_registry.win.meshy.tx_textarea, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            lv_obj_t *ta = lv_event_get_target_obj(e);
            lv_obj_t *kb_obj = self->_registry.win.meshy.kb;
            lv_obj_t *bar_obj = self->_registry.win.meshy.preview_bar;
            lv_obj_t *lbl_obj = self->_registry.win.meshy.preview_label;
            if (!kb_obj || !bar_obj || !lbl_obj) return;
            lv_event_code_t code = lv_event_get_code(e);
            if (code == LV_EVENT_FOCUSED || code == LV_EVENT_VALUE_CHANGED) {
                if (code == LV_EVENT_FOCUSED) {
                    self->meshy_close_dm_picker();
                    lv_keyboard_set_textarea(kb_obj, ta);
                    lv_obj_remove_flag(kb_obj, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_remove_flag(bar_obj, LV_OBJ_FLAG_HIDDEN);
                }
                const char *txt = lv_textarea_get_text(ta);
                uint32_t target = self->_registry.win.meshy.dm_target;
                if (target != 0) {
                    char pbuf[264];
                    const char *dn = self->_registry.win.meshy.dm_target_name;
                    if (dn[0]) snprintf(pbuf, sizeof(pbuf), "[DM %s] %s", dn, txt ? txt : "");
                    else snprintf(pbuf, sizeof(pbuf), "[DM !%08lx] %s", (unsigned long)target, txt ? txt : "");
                    lv_obj_set_style_text_color(lbl_obj, lv_color_hex(0xE5C07B), 0);
                    lv_label_set_text(lbl_obj, pbuf);
                } else {
                    lv_obj_set_style_text_color(lbl_obj, lv_color_hex(0x00FF00), 0);
                    lv_label_set_text(lbl_obj, txt && txt[0] ? txt : "");
                }
            } else if (code == LV_EVENT_DEFOCUSED || code == LV_EVENT_CANCEL) {
                lv_obj_add_flag(kb_obj, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(bar_obj, LV_OBJ_FLAG_HIDDEN);
            } else if (code == LV_EVENT_READY) {
                const char *txt = lv_textarea_get_text(ta);
                if (!txt || txt[0] == '\0') {
                    lv_obj_add_flag(kb_obj, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_add_flag(bar_obj, LV_OBJ_FLAG_HIDDEN);
                }
            }
        }, LV_EVENT_ALL, this);

        _registry.win.meshy.msg_label = nullptr;
        _registry.win.meshy.msg_canvas = nullptr;

        // Message display — 1800px scrollable canvas for emoji-capable rendering.
        // Messages render top-down from line 0. Panel scrolls to show newest.
        int32_t msg_canvas_w = w - 40;   // panel width minus padding
        int32_t msg_canvas_h = 1800;      // ~64 lines at 28px
        _registry.win.meshy.msg_canvas_w = msg_canvas_w;
        _registry.win.meshy.msg_canvas_max_h = msg_canvas_h;
        _registry.win.meshy.msg_canvas_stride = 0;

        lv_obj_t *mc = lv_canvas_create(msg_panel);
        // Allocate the message canvas draw buffer per visit and destroy it
        // when this canvas widget is deleted (after any screen fade-out).
        // Each screen instance owns its own lv_draw_buf_t via user_data so a
        // fast reopen before an outgoing fade finishes cannot clobber the new
        // buffer. Frees ~1.9 MB of PSRAM on leaving Meshy.
        lv_draw_buf_t *db = mc ? lv_draw_buf_create(msg_canvas_w, msg_canvas_h,
                                                    LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO)
                               : nullptr;
        if (mc && db) {
            lv_canvas_set_draw_buf(mc, db);
            lv_canvas_fill_bg(mc, lv_color_hex(0x0A1A10), LV_OPA_COVER);
            lv_obj_add_event_cb(mc, [](lv_event_t *e) {
                lv_obj_t *canvas = lv_event_get_target_obj(e);
                lv_draw_buf_t *b = static_cast<lv_draw_buf_t *>(lv_event_get_user_data(e));
                lv_image_set_src(canvas, NULL);
                if (b) {
                    lv_image_cache_drop(b);
                    lv_draw_buf_destroy(b);
                }
            }, LV_EVENT_DELETE, db);
            _registry.win.meshy.msg_canvas = mc;
            _registry.win.meshy.msg_canvas_buf = db->data;
            _registry.win.meshy.msg_canvas_stride = db->header.stride;
            ESP_LOGI("MESHY", "Canvas %ldx%ld via lv_draw_buf_create, data=%p stride=%u",
                     (long)msg_canvas_w, (long)msg_canvas_h, db->data, (unsigned)db->header.stride);
        } else {
            ESP_LOGW("MESHY", "Canvas alloc failed — falling back to label");
            if (mc) lv_obj_delete(mc);
            if (db) lv_draw_buf_destroy(db);
            _registry.win.meshy.msg_canvas = nullptr;
            _registry.win.meshy.msg_canvas_buf = nullptr;
            _registry.win.meshy.msg_label = lv_label_create(msg_panel);
            lv_obj_set_style_text_color(_registry.win.meshy.msg_label, lv_color_hex(0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(_registry.win.meshy.msg_label, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
            lv_label_set_text(_registry.win.meshy.msg_label, "Listening...");
            lv_obj_set_width(_registry.win.meshy.msg_label, w - 40);
        }

        // Enable vertical scrolling on the message panel
        lv_obj_set_scrollbar_mode(msg_panel, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_add_flag(msg_panel, LV_OBJ_FLAG_SCROLLABLE);

        // Swipe to return home
        lv_obj_add_event_cb(_registry.win.meshy.root, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_code(e) != LV_EVENT_GESTURE) return;
            lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
            if ((dir == LV_DIR_LEFT || dir == LV_DIR_RIGHT) && self->_edge_touch_flag) {
                self->set_vibration();
                self->return_home();
                self->_edge_touch_flag = false;
            }
        }, LV_EVENT_ALL, this);

        meshy_update_dm_ui();
        lv_obj_update_layout(_registry.win.meshy.root);
        _current_win = Current_Win::MESHY;
    }

    void System::meshy_update_dm_ui(void)
    {
        bool mc = meshy_ui_is_mc();
        _registry.win.meshy.dm_last_mc = mc;
        uint32_t target = _registry.win.meshy.dm_target;
        bool is_dm = (target != 0);

        if (_registry.win.meshy.title_bar) {
            lv_obj_set_style_bg_color(_registry.win.meshy.title_bar,
                lv_color_hex(mc ? 0x165E73 : 0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        }
        if (_registry.win.meshy.mode_badge && _registry.win.meshy.mode_badge_label) {
            lv_label_set_text(_registry.win.meshy.mode_badge_label, mc ? "MESHCORE" : "MESHTASTIC");
            lv_obj_set_style_bg_color(_registry.win.meshy.mode_badge,
                lv_color_hex(mc ? 0x0B2E3B : 0x144A22), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(_registry.win.meshy.mode_badge,
                lv_color_hex(mc ? 0x38BDF8 : 0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(_registry.win.meshy.mode_badge_label,
                lv_color_hex(mc ? 0x38BDF8 : 0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
        }

        if (_registry.win.meshy.dm_btn && _registry.win.meshy.dm_btn_label) {
            char btn_txt[28];
            meshy_dm_picker_format_btn(target, _registry.win.meshy.dm_target_name, mc, btn_txt, sizeof(btn_txt));
            lv_label_set_text(_registry.win.meshy.dm_btn_label, btn_txt);
            lv_obj_set_style_bg_color(_registry.win.meshy.dm_btn,
                lv_color_hex(is_dm ? 0x332810 : 0x143020), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(_registry.win.meshy.dm_btn,
                lv_color_hex(is_dm ? 0xE5C07B : 0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_color(_registry.win.meshy.dm_btn_label,
                lv_color_hex(is_dm ? 0xE5C07B : 0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
        }

        if (_registry.win.meshy.tx_textarea) {
            lv_textarea_set_max_length(_registry.win.meshy.tx_textarea, meshy_dm_picker_max_text(is_dm, mc));
            lv_obj_set_style_border_color(_registry.win.meshy.tx_textarea,
                lv_color_hex(is_dm ? 0xE5C07B : 0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
            char ph[48];
            if (is_dm) {
                if (_registry.win.meshy.dm_target_name[0])
                    snprintf(ph, sizeof(ph), "DM %s...", _registry.win.meshy.dm_target_name);
                else
                    snprintf(ph, sizeof(ph), "DM !%08lx...", (unsigned long)target);
            } else {
                snprintf(ph, sizeof(ph), "%s", mc ? "Send to Public..." : "Send broadcast...");
            }
            lv_textarea_set_placeholder_text(_registry.win.meshy.tx_textarea, ph);
        }

        if (_registry.win.meshy.preview_bar) {
            lv_obj_set_style_border_color(_registry.win.meshy.preview_bar,
                lv_color_hex(is_dm ? 0xE5C07B : 0x2D8C3A), 0);
        }
    }

    void System::meshy_close_dm_picker(void)
    {
        if (_registry.win.meshy.dm_picker_overlay) {
            lv_obj_t *ov = _registry.win.meshy.dm_picker_overlay;
            _registry.win.meshy.dm_picker_overlay = nullptr;
            lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN);
            lv_obj_delete_async(ov);
        }
    }

    void System::meshy_select_dm_target(uint32_t node_num, const char *badge_name)
    {
        _registry.win.meshy.dm_target = node_num;
        _registry.win.meshy.dm_target_name[0] = '\0';
        if (node_num != 0 && badge_name && badge_name[0]) {
            meshy_dm_copy_sanitized(_registry.win.meshy.dm_target_name,
                                    sizeof(_registry.win.meshy.dm_target_name),
                                    badge_name);
        }
        meshy_update_dm_ui();
        meshy_close_dm_picker();
    }

    void System::meshy_open_dm_picker(void)
    {
        if (!_registry.win.meshy.root) return;
        meshy_close_dm_picker();

        // Hide keyboard & preview bar so the modal picker is unobstructed
        if (_registry.win.meshy.kb) lv_obj_add_flag(_registry.win.meshy.kb, LV_OBJ_FLAG_HIDDEN);
        if (_registry.win.meshy.preview_bar) lv_obj_add_flag(_registry.win.meshy.preview_bar, LV_OBJ_FLAG_HIDDEN);

        lv_display_t *disp = lv_display_get_default();
        int32_t w = lv_display_get_horizontal_resolution(disp);
        int32_t h = lv_display_get_vertical_resolution(disp);
        bool mc = meshy_ui_is_mc();

        // Locked snapshot of heard nodes in PSRAM (never touch s_nodes directly, never on stack)
        meshy_node_t *nodes = (meshy_node_t *)heap_caps_malloc(
            MESHY_MAX_NODES * sizeof(meshy_node_t), MALLOC_CAP_SPIRAM);
        if (!nodes) nodes = (meshy_node_t *)heap_caps_malloc(
            MESHY_MAX_NODES * sizeof(meshy_node_t), MALLOC_CAP_DEFAULT);

        meshy_dm_candidate_t *cands = (meshy_dm_candidate_t *)heap_caps_malloc(
            MESHY_DM_PICKER_MAX * sizeof(meshy_dm_candidate_t), MALLOC_CAP_SPIRAM);
        if (!cands) cands = (meshy_dm_candidate_t *)heap_caps_malloc(
            MESHY_DM_PICKER_MAX * sizeof(meshy_dm_candidate_t), MALLOC_CAP_DEFAULT);

        int cand_count = 0;
        int with_key = 0;
        if (nodes && cands) {
            int n_nodes = meshy_get_nodes(nodes, MESHY_MAX_NODES);
            cand_count = meshy_dm_picker_build(nodes, n_nodes, meshy_own_node_num(), mc,
                                               cands, MESHY_DM_PICKER_MAX, &with_key);
        }
        if (nodes) heap_caps_free(nodes);

        // Full-screen dimmed backdrop
        lv_obj_t *overlay = lv_obj_create(_registry.win.meshy.root);
        _registry.win.meshy.dm_picker_overlay = overlay;
        lv_obj_set_size(overlay, w, h);
        lv_obj_align(overlay, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(overlay, 200, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(overlay, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(overlay, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(overlay, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(overlay, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (lv_event_get_target_obj(e) != self->_registry.win.meshy.dm_picker_overlay) return;
            self->meshy_close_dm_picker();
        }, LV_EVENT_ALL, this);

        // Centered picker card
        int32_t card_w = w - 36;
        int32_t card_h = (h * 68) / 100;
        if (card_h < 360) card_h = h - 80;
        lv_obj_t *card = lv_obj_create(overlay);
        lv_obj_set_size(card, card_w, card_h);
        lv_obj_center(card);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x0D2216), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(card, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(card, 2, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(card, 14, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(card, 14, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(card, 10, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

        // Header row: title + Refresh + Close
        lv_obj_t *hdr = lv_obj_create(card);
        lv_obj_set_size(hdr, LV_PCT(100), 48);
        lv_obj_set_style_bg_opa(hdr, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(hdr, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(hdr, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *title_col = lv_obj_create(hdr);
        lv_obj_set_size(title_col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(title_col, 1);
        lv_obj_set_style_bg_opa(title_col, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(title_col, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(title_col, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(title_col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(title_col, 2, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(title_col, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *hdr_title = lv_label_create(title_col);
        lv_label_set_text(hdr_title, "Send To");
        lv_obj_set_style_text_color(hdr_title, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(hdr_title, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_t *hdr_sub = lv_label_create(title_col);
        char sub_buf[48];
        snprintf(sub_buf, sizeof(sub_buf), "%d DM ready / %d heard", with_key, cand_count);
        lv_label_set_text(hdr_sub, sub_buf);
        lv_obj_set_style_text_color(hdr_sub, lv_color_hex(0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(hdr_sub, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_t *btn_grp = lv_obj_create(hdr);
        lv_obj_set_size(btn_grp, LV_SIZE_CONTENT, 44);
        lv_obj_set_style_bg_opa(btn_grp, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(btn_grp, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(btn_grp, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(btn_grp, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(btn_grp, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_remove_flag(btn_grp, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *ref_btn = lv_button_create(btn_grp);
        lv_obj_set_size(ref_btn, 44, 44);
        lv_obj_set_style_bg_color(ref_btn, lv_color_hex(0x143020), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(ref_btn, lv_color_hex(0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(ref_btn, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(ref_btn, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(ref_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_t *ref_lbl = lv_label_create(ref_btn);
        lv_label_set_text(ref_lbl, LV_SYMBOL_REFRESH);
        lv_obj_set_style_text_color(ref_lbl, lv_color_hex(0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(ref_lbl);
        lv_obj_add_event_cb(ref_btn, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            haptic_tick();
            self->meshy_open_dm_picker();
        }, LV_EVENT_ALL, this);

        lv_obj_t *cls_btn = lv_button_create(btn_grp);
        lv_obj_set_size(cls_btn, 44, 44);
        lv_obj_set_style_bg_color(cls_btn, lv_color_hex(0x1A3A24), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(cls_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(cls_btn, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(cls_btn, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_t *cls_lbl = lv_label_create(cls_btn);
        lv_label_set_text(cls_lbl, LV_SYMBOL_CLOSE);
        lv_obj_set_style_text_color(cls_lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_center(cls_lbl);
        lv_obj_add_event_cb(cls_btn, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            haptic_tick();
            self->meshy_close_dm_picker();
        }, LV_EVENT_ALL, this);

        // Scrollable recipient list
        lv_obj_t *list = lv_obj_create(card);
        lv_obj_set_width(list, LV_PCT(100));
        lv_obj_set_flex_grow(list, 1);
        lv_obj_set_style_bg_color(list, lv_color_hex(0x0A1A10), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(list, lv_color_hex(0x1E5A28), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(list, 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(list, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_all(list, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLL_MOMENTUM);

        // Row 0: Broadcast option
        bool is_bcast = (_registry.win.meshy.dm_target == 0);
        lv_obj_t *bcast_row = lv_button_create(list);
        lv_obj_set_size(bcast_row, LV_PCT(100), 56);
        lv_obj_set_style_bg_color(bcast_row,
            lv_color_hex(is_bcast ? 0x1E5A2C : 0x143020), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_color(bcast_row,
            lv_color_hex(is_bcast ? 0x00E5A0 : 0x2D8C3A), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_border_width(bcast_row, is_bcast ? 2 : 1, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_radius(bcast_row, 8, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_shadow_width(bcast_row, 0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_pad_hor(bcast_row, 12, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_flex_flow(bcast_row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(bcast_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_row(bcast_row, 2, (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_t *bcast_title = lv_label_create(bcast_row);
        lv_label_set_text(bcast_title, mc ? "Broadcast (Public channel)" : "Broadcast (Channel 0)");
        lv_label_set_long_mode(bcast_title, LV_LABEL_LONG_DOT);
        lv_obj_set_width(bcast_title, LV_PCT(100));
        lv_obj_set_style_text_color(bcast_title, lv_color_hex(0x00E5A0), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(bcast_title, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_t *bcast_sub = lv_label_create(bcast_row);
        lv_label_set_text(bcast_sub, is_bcast ? "Selected — visible to all nodes on channel" : "Send to everyone on default channel");
        lv_label_set_long_mode(bcast_sub, LV_LABEL_LONG_DOT);
        lv_obj_set_width(bcast_sub, LV_PCT(100));
        lv_obj_set_style_text_color(bcast_sub, lv_color_hex(0x88DDAA), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_text_font(bcast_sub, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_add_event_cb(bcast_row, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            haptic_tick();
            self->meshy_select_dm_target(0, "");
        }, LV_EVENT_ALL, this);

        if (cand_count == 0) {
            lv_obj_t *empty_lbl = lv_label_create(list);
            lv_label_set_text(empty_lbl, mc
                ? "No MeshCore contacts heard yet.\nContacts appear after an ADVERT is verified."
                : "No nodes heard yet.\nDM recipients appear after NodeInfo with a key.");
            lv_obj_set_width(empty_lbl, LV_PCT(100));
            lv_obj_set_style_text_color(empty_lbl, lv_color_hex(0x779988), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(empty_lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);
        }

        // Candidate rows (key-known first, then heard without key)
        for (int i = 0; i < cand_count; i++) {
            const meshy_dm_candidate_t &c = cands[i];
            bool selected = (_registry.win.meshy.dm_target == c.node_num);

            lv_obj_t *row = c.has_key ? lv_button_create(list) : lv_obj_create(list);
            lv_obj_set_size(row, LV_PCT(100), 58);
            lv_obj_set_style_bg_color(row,
                lv_color_hex(selected ? 0x3A2E12 : (c.has_key ? 0x143020 : 0x0B1911)),
                (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_color(row,
                lv_color_hex(selected ? 0xE5C07B : (c.has_key ? 0x4A6B38 : 0x1C3424)),
                (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_border_width(row, selected ? 2 : 1, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_radius(row, 8, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_shadow_width(row, 0, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_pad_hor(row, 12, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_pad_ver(row, 6, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
            lv_obj_set_style_pad_row(row, 2, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

            lv_obj_t *name_lbl = lv_label_create(row);
            lv_label_set_text(name_lbl, c.label);
            lv_label_set_long_mode(name_lbl, LV_LABEL_LONG_DOT);
            lv_obj_set_width(name_lbl, LV_PCT(100));
            lv_obj_set_style_text_color(name_lbl,
                lv_color_hex(selected ? 0xE5C07B : (c.has_key ? 0xFFFFFF : 0x6E8A78)),
                (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(name_lbl, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);

            char meta[64];
            if (c.has_key) {
                snprintf(meta, sizeof(meta), "!%08lx   RSSI:%.0f   %s",
                         (unsigned long)c.node_num, c.last_rssi,
                         selected ? "[SELECTED]" : (mc ? "[CONTACT]" : "[KEY]"));
            } else {
                snprintf(meta, sizeof(meta), "!%08lx   RSSI:%.0f   no public key yet",
                         (unsigned long)c.node_num, c.last_rssi);
            }
            lv_obj_t *meta_lbl = lv_label_create(row);
            lv_label_set_text(meta_lbl, meta);
            lv_label_set_long_mode(meta_lbl, LV_LABEL_LONG_DOT);
            lv_obj_set_width(meta_lbl, LV_PCT(100));
            lv_obj_set_style_text_color(meta_lbl,
                lv_color_hex(c.has_key ? 0xE5C07B : 0x557060),
                (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(meta_lbl, &lv_font_montserrat_16, (lv_style_selector_t)LV_PART_MAIN);

            if (c.has_key) {
                // Store node_num in button user_data (no per-row heap alloc)
                lv_obj_set_user_data(row, (void *)(uintptr_t)c.node_num);
                lv_obj_add_event_cb(row, [](lv_event_t *e) {
                    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                    uint32_t chosen = (uint32_t)(uintptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
                    haptic_tick();
                    // Resolve compact badge name from a locked node snapshot
                    char badge[20] = "";
                    meshy_node_t *snap = (meshy_node_t *)heap_caps_malloc(
                        MESHY_MAX_NODES * sizeof(meshy_node_t), MALLOC_CAP_SPIRAM);
                    if (!snap) snap = (meshy_node_t *)heap_caps_malloc(
                        MESHY_MAX_NODES * sizeof(meshy_node_t), MALLOC_CAP_DEFAULT);
                    if (snap) {
                        int n = meshy_get_nodes(snap, MESHY_MAX_NODES);
                        meshy_dm_picker_find_badge(snap, n, chosen, meshy_ui_is_mc(), badge, sizeof(badge));
                        heap_caps_free(snap);
                    }
                    self->meshy_select_dm_target(chosen, badge);
                }, LV_EVENT_ALL, this);
            }
        }

        if (cands) heap_caps_free(cands);
    }

    void System::win_meshy_update(const char *stats_text, const char *msg_text)
    {
        if (meshy_ui_is_mc() != _registry.win.meshy.dm_last_mc) {
            _registry.win.meshy.dm_target = 0;
            _registry.win.meshy.dm_target_name[0] = '\0';
            meshy_close_dm_picker();
            meshy_update_dm_ui();
        }
        if (_registry.win.meshy.stats_label)
            lv_label_set_text(_registry.win.meshy.stats_label, stats_text);

        // Canvas path — 1800px scrollable, newest messages, auto-scroll
        if (_registry.win.meshy.msg_canvas && _registry.win.meshy.msg_canvas_buf) {
            lv_obj_t *canvas = _registry.win.meshy.msg_canvas;
            lv_obj_t *panel = lv_obj_get_parent(canvas);
            int32_t cw = _registry.win.meshy.msg_canvas_w;
            int32_t buf_h = _registry.win.meshy.msg_canvas_max_h;  // 1800
            int32_t line_h = 28;
            // Reserve headroom for message wrapping — some messages consume
            // 2-3 visual lines, so select fewer messages than raw line count
            // to ensure the newest messages always render within the canvas.
            int32_t max_visual_lines = (buf_h - 10) / line_h;
            int32_t max_lines = max_visual_lines * 2 / 3;  // ~42 messages, room for ~21 wraps

            // Parse lines from message text: the newest 200. The text is
            // oldest first (meshy_format_messages, up to 1000 messages);
            // up to coh8 the first 200 lines were kept, so once the history
            // was longer the newest messages never reached the screen.
            static const char *line_starts[200];
            static int line_lens[200];
            int total_lines = 0;
            const char *p = msg_text;
            {
                int all = 0;
                for (const char *q = msg_text; *q; q++)
                    if (*q == '\n') all++;
                if (*msg_text && msg_text[strlen(msg_text) - 1] != '\n') all++;   // a last line without '\n'
                for (int skip = all - 200; skip > 0 && *p; skip--) {        // past the oldest
                    while (*p && *p != '\n') p++;
                    if (*p) p++;
                }
            }
            while (*p && total_lines < 200) {
                line_starts[total_lines] = p;
                const char *eol = p;
                while (*eol && *eol != '\n') eol++;
                line_lens[total_lines] = eol - p;
                total_lines++;
                p = *eol ? eol + 1 : eol;
            }

            // Show newest lines that fit in canvas buffer
            int render_start = 0;
            int render_count = total_lines;
            if (render_count > max_lines) {
                render_start = total_lines - max_lines;
                render_count = max_lines;
            }

            // Check if user is viewing the latest content before redraw.
            // The canvas is always 1800px tall, but content only fills to y.
            // "At bottom" means the user's viewport includes the content edge —
            // either they haven't scrolled (scroll_y near 0, content fits in panel),
            // or they're scrolled near the content bottom.
            bool at_bottom = true;
            static int32_t prev_content_y = 0;  // content height from last redraw
            if (panel) {
                int32_t scroll_y = lv_obj_get_scroll_y(panel);
                int32_t panel_h = lv_obj_get_content_height(panel);
                int32_t viewport_bottom = scroll_y + panel_h;
                // User is "at bottom" if the viewport bottom is near or past
                // where content was drawn last time
                at_bottom = (viewport_bottom >= prev_content_y - 40) || (prev_content_y <= panel_h);
            }

            // Clear and redraw
            lv_canvas_fill_bg(canvas, lv_color_hex(0x0A1A10), LV_OPA_COVER);

            draw_text_emoji_reset_pool();
            lv_layer_t layer;
            lv_canvas_init_layer(canvas, &layer);

            // Usable pixel width for text (canvas minus left+right margin)
            int32_t text_max_w = cw - 8;

            int32_t y = 4;
            static char line_buf[512];
            for (int i = render_start; i < render_start + render_count && y < buf_h - line_h; i++) {
                int len = line_lens[i];
                if (len > (int)sizeof(line_buf) - 1) len = sizeof(line_buf) - 1;
                memcpy(line_buf, line_starts[i], len);
                line_buf[len] = '\0';

                // Per-line color: DM=warm amber, TX=accent cyan, RX text=white, other=dim green
                lv_color_t line_color;
                if (strstr(line_buf, "[DM ")) {
                    line_color = lv_color_hex(0xE5C07B);  // encrypted DM — amber
                } else if (strstr(line_buf, "[You]")) {
                    line_color = lv_color_hex(0x00E5A0);  // our TX — accent green
                } else if (strstr(line_buf, "] ") && !strstr(line_buf, "] @") &&
                           !strstr(line_buf, "] joined") && !strstr(line_buf, "] bat:")) {
                    line_color = lv_color_hex(0xFFFFFF);  // RX text — white
                } else {
                    line_color = lv_color_hex(0x88DDAA);  // position/telem/join — dim green
                }

                // Manual word-wrap: split long lines at word boundaries so each
                // chunk fits within canvas width. draw_text_with_emoji never wraps
                // (area width = 16384), so chunks that fit will render cleanly and
                // any slight overestimate just clips at the canvas edge.
                char *remaining = line_buf;
                while (*remaining && y < buf_h - line_h) {
                    // Check if the rest fits on one line
                    lv_point_t full_sz;
                    lv_text_get_size(&full_sz, remaining, &lv_font_montserrat_22,
                                     0, 0, 16384, LV_TEXT_FLAG_EXPAND);
                    if (full_sz.x <= text_max_w) {
                        // Fits — draw and done with this message
                        draw_text_with_emoji((uint16_t *)_registry.win.meshy.msg_canvas_buf,
                                             cw, buf_h, &layer,
                                             remaining, 4, y,
                                             &lv_font_montserrat_22, line_color);
                        y += line_h;
                        break;
                    }

                    // Doesn't fit — find the longest prefix that does.
                    // Walk down from full length (already know it doesn't fit).
                    int rlen = strlen(remaining);
                    int cut = 1;  // fallback: at least 1 char per chunk to guarantee progress

                    static char measure_buf[512];
                    for (int try_len = rlen - 1; try_len > 0; try_len--) {
                        if (try_len > (int)sizeof(measure_buf) - 1) continue;
                        memcpy(measure_buf, remaining, try_len);
                        measure_buf[try_len] = '\0';
                        lv_point_t sz;
                        lv_text_get_size(&sz, measure_buf, &lv_font_montserrat_22,
                                         0, 0, 16384, LV_TEXT_FLAG_EXPAND);
                        if (sz.x <= text_max_w) {
                            cut = try_len;
                            break;
                        }
                    }

                    // Back up to a word boundary (space)
                    int break_at = cut;
                    for (int j = cut; j > cut / 2; j--) {
                        if (remaining[j] == ' ') {
                            break_at = j;
                            break;
                        }
                    }

                    // Draw this chunk
                    char saved = remaining[break_at];
                    remaining[break_at] = '\0';
                    draw_text_with_emoji((uint16_t *)_registry.win.meshy.msg_canvas_buf,
                                         cw, buf_h, &layer,
                                         remaining, 4, y,
                                         &lv_font_montserrat_22, line_color);
                    remaining[break_at] = saved;
                    y += line_h;

                    // Advance past the break — skip the space if we broke on one
                    remaining += break_at;
                    if (*remaining == ' ') remaining++;
                }
            }

            lv_canvas_finish_layer(canvas, &layer);

            // Canvas stays at full buf_h — don't resize widget.
            // LVGL canvas fill_bg/layer ops need widget height == draw_buf height.
            lv_obj_invalidate(canvas);

            // Auto-scroll panel so the last drawn line is visible
            prev_content_y = y;
            if (panel && at_bottom && y > 0) {
                int32_t panel_h = lv_obj_get_content_height(panel);
                if (y > panel_h) {
                    // Content exceeds panel — scroll to show bottom
                    int32_t target_y = y - panel_h + 20;
                    lv_obj_scroll_to_y(panel, target_y, LV_ANIM_OFF);
                } else {
                    // Content fits in panel — stay at top
                    lv_obj_scroll_to_y(panel, 0, LV_ANIM_OFF);
                }
            }
            return;
        }

        // Fallback: plain label (no emoji)
        if (_registry.win.meshy.msg_label) {
            lv_obj_t *panel = lv_obj_get_parent(_registry.win.meshy.msg_label);
            bool at_bottom = true;
            if (panel) {
                int32_t scroll_remaining = lv_obj_get_scroll_bottom(panel);
                at_bottom = (scroll_remaining < 60);
            }

            lv_label_set_text(_registry.win.meshy.msg_label, msg_text);

            if (panel && at_bottom) {
                lv_obj_scroll_to_y(panel, LV_COORD_MAX, LV_ANIM_OFF);
            }
        }
    }

} // namespace Lvgl_Ui
