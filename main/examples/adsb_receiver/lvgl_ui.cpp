/*
 * @Description: Core LVGL UI shell (Home launcher, status bar, ui_router, shared dialogs).
 * @Author: LILYGO_L (modularized for adsb-scope S3)
 * @License: GPL 3.0
 */
#include "ui_internal.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_mac.h"
#include "esp_flash.h"
#include <sys/time.h>

static const char *day_suffix(int day)
{
    if (day % 100 >= 11 && day % 100 <= 13) return "th";
    switch (day % 10) {
        case 1:  return "st";
        case 2:  return "nd";
        case 3:  return "rd";
        default: return "th";
    }
}

// Format clock time respecting g_settings.time_24h and optional seconds
static void format_clock_time(int hour, int minute, char *buf, size_t bufsize,
                               int second = -1) {
    if (g_settings.time_24h) {
        if (second >= 0)
            snprintf(buf, bufsize, "%02d:%02d:%02d", hour, minute, second);
        else
            snprintf(buf, bufsize, "%02d:%02d", hour, minute);
    } else {
        int h12 = hour % 12;
        if (h12 == 0) h12 = 12;
        const char *ap = hour >= 12 ? "p" : "a";
        if (second >= 0)
            snprintf(buf, bufsize, "%d:%02d:%02d%s", h12, minute, second, ap);
        else
            snprintf(buf, bufsize, "%d:%02d%s", h12, minute, ap);
    }
}

namespace Lvgl_Ui
{
    namespace
    {
        void ui_mem_query(ui_mem_info_t *out, void *user)
        {
            (void)user;
            if (!out) return;
            out->psram_free_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
            out->internal_free_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
        }

        void ui_mem_log(const char *event,
                        ui_app_id_t app_id,
                        const char *app_name,
                        const ui_mem_info_t *now,
                        int32_t psram_delta_kb,
                        int32_t internal_delta_kb,
                        void *user)
        {
            (void)app_id;
            (void)user;
            if (!event || !app_name || !now) return;
            if (strcmp(event, "leave") == 0) {
                ESP_LOGI("UI_MEM", "leave=%s psram_free=%luKB internal_free=%luKB psram_delta=%+ldKB internal_delta=%+ldKB",
                         app_name,
                         (unsigned long)now->psram_free_kb,
                         (unsigned long)now->internal_free_kb,
                         (long)psram_delta_kb,
                         (long)internal_delta_kb);
            } else {
                ESP_LOGI("UI_MEM", "%s=%s psram_free=%luKB internal_free=%luKB",
                         event, app_name,
                         (unsigned long)now->psram_free_kb,
                         (unsigned long)now->internal_free_kb);
            }
        }

        bool enter_home_app(void *parent_obj, void *ctx)
        {
            System *self = static_cast<System *>(ctx);
            uint32_t fade_ms = parent_obj ? (uint32_t)(uintptr_t)parent_obj : 100u;
            self->init_win_home();
            lv_screen_load_anim(self->_registry.win.home.root, LV_SCR_LOAD_ANIM_FADE_OUT, fade_ms, 0, true);
            return true;
        }

        bool enter_music_app(void *parent_obj, void *ctx)
        {
            (void)parent_obj;
            System *self = static_cast<System *>(ctx);
            self->init_win_music();
            lv_screen_load_anim(self->_registry.win.music.root, LV_SCR_LOAD_ANIM_FADE_OUT, 500, 0, true);
            return true;
        }

        bool enter_meshy_app(void *parent_obj, void *ctx)
        {
            (void)parent_obj;
            System *self = static_cast<System *>(ctx);
            self->init_win_meshy();
            lv_screen_load_anim(self->_registry.win.meshy.root, LV_SCR_LOAD_ANIM_FADE_OUT, 500, 0, true);
            return true;
        }

        void leave_meshy_app(void *ctx)
        {
            System *self = static_cast<System *>(ctx);
            if (self->_registry.win.meshy.update_timer) {
                lv_timer_delete(self->_registry.win.meshy.update_timer);
                self->_registry.win.meshy.update_timer = nullptr;
            }
            if (self->_win_meshy_status_callback)
                self->_win_meshy_status_callback(false);
            lv_display_set_rotation(lv_display_get_default(), self->_home_rotation);
        }

        bool enter_adsb_app(void *parent_obj, void *ctx)
        {
            (void)parent_obj;
            System *self = static_cast<System *>(ctx);
            self->init_win_adsb();
            if (self->_registry.win.adsb.has_user_rotation) {
                // Load instantly, then apply rotation after a short
                // delay so the home screen is fully gone first.
                // The home screen is deleted once this event (on one of
                // its buttons) is over, as the other path does at the
                // end of its fade, and the first ADS-B screen once the
                // rotated one replaces it: up to coh8 both leaked.
                lv_obj_t *home_root = lv_screen_active();
                lv_screen_load(self->_registry.win.adsb.root);
                if (home_root && home_root != self->_registry.win.adsb.root)
                    lv_obj_delete_async(home_root);
                lv_timer_create([](lv_timer_t *t) {
                    System *s = static_cast<System *>(lv_timer_get_user_data(t));
                    if (s->_current_win != System::Current_Win::ADSB) {
                        lv_timer_delete(t);
                        return;
                    }
                    lv_obj_t *old_root = s->_registry.win.adsb.root;
                    lv_display_set_rotation(lv_display_get_default(), s->_registry.win.adsb.user_rotation);
                    s->_registry.win.adsb.rotated = true;
                    s->_registry.win.adsb.divider_y = 0;
                    s->init_win_adsb();
                    lv_screen_load(s->_registry.win.adsb.root);
                    if (old_root && old_root != s->_registry.win.adsb.root)
                        lv_obj_delete_async(old_root);
                    lv_timer_delete(t);
                }, 100, self);
            } else {
                lv_screen_load_anim(self->_registry.win.adsb.root, LV_SCR_LOAD_ANIM_FADE_OUT, 500, 0, true);
            }
            return true;
        }

        void leave_adsb_app(void *ctx)
        {
            System *self = static_cast<System *>(ctx);
            if (self->_registry.win.adsb.update_timer) {
                lv_timer_delete(self->_registry.win.adsb.update_timer);
                self->_registry.win.adsb.update_timer = nullptr;
            }
            if (self->_win_adsb_status_callback)
                self->_win_adsb_status_callback(false);
            lv_display_set_rotation(lv_display_get_default(), self->_home_rotation);
            self->_registry.win.adsb.rotated = false;
        }

        bool enter_scope_app(void *parent_obj, void *ctx)
        {
            (void)parent_obj;
            System *self = static_cast<System *>(ctx);
            self->init_win_scope();
            lv_screen_load_anim(self->_registry.win.scope.root, LV_SCR_LOAD_ANIM_FADE_OUT, 500, 0, true);
            return true;
        }

        void leave_scope_app(void *ctx)
        {
            System *self = static_cast<System *>(ctx);
            if (self->_registry.win.scope.redraw_timer) {
                lv_timer_delete(self->_registry.win.scope.redraw_timer);
                self->_registry.win.scope.redraw_timer = nullptr;
            }
            if (self->_win_scope_status_callback)
                self->_win_scope_status_callback(false);
            lv_display_set_rotation(lv_display_get_default(), self->_home_rotation);
        }

        bool enter_goes_app(void *parent_obj, void *ctx)
        {
            (void)parent_obj;
            System *self = static_cast<System *>(ctx);
            self->init_win_goes();
            lv_screen_load_anim(self->_registry.win.goes.root, LV_SCR_LOAD_ANIM_FADE_OUT, 500, 0, true);
            return true;
        }

        void leave_goes_app(void *ctx)
        {
            System *self = static_cast<System *>(ctx);
            if (self->_registry.win.goes.update_timer) {
                lv_timer_delete(self->_registry.win.goes.update_timer);
                self->_registry.win.goes.update_timer = nullptr;
            }
            lv_display_set_rotation(lv_display_get_default(), self->_home_rotation);
        }

        bool enter_diag_app(void *parent_obj, void *ctx)
        {
            (void)parent_obj;
            System *self = static_cast<System *>(ctx);
            self->init_win_cit();
            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_FADE_OUT, 500, 0, true);
            return true;
        }

        bool enter_camera_app(void *parent_obj, void *ctx)
        {
            (void)parent_obj;
            System *self = static_cast<System *>(ctx);
            self->init_win_camera();
            // Loaded with no fade (the preview is drawn straight to the
            // panel), so nothing deletes the screen it replaces: up to now
            // every Camera open left a whole Home screen behind, about 10 kB
            // of PSRAM a time, as ADS-B did up to coh8. Home is deleted once
            // this event (on one of its tiles) is over; lv_obj_is_valid
            // skips a screen LVGL already deleted while loading this one
            // (a fade still under way when the tile was tapped).
            lv_obj_t *home_root = lv_screen_active();
            lv_screen_load(self->_registry.win.camera.root);
            if (home_root && home_root != self->_registry.win.camera.root && lv_obj_is_valid(home_root))
                lv_obj_delete_async(home_root);
            return true;
        }

        void leave_camera_app(void *ctx)
        {
            System *self = static_cast<System *>(ctx);
            self->set_camera_status(false);
        }

        bool enter_settings_app(void *parent_obj, void *ctx)
        {
            (void)parent_obj;
            System *self = static_cast<System *>(ctx);
            self->init_win_settings();
            lv_screen_load_anim(self->_registry.win.settings.root, LV_SCR_LOAD_ANIM_FADE_OUT, 100, 0, true);
            return true;
        }

        void leave_settings_app(void *ctx)
        {
            System *self = static_cast<System *>(ctx);
            lv_display_set_rotation(lv_display_get_default(), self->_home_rotation);
        }

        void home_tile_click_cb(lv_event_t *e)
        {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            lv_obj_t *target = lv_event_get_current_target_obj(e);
            ui_app_id_t app_id = (ui_app_id_t)(uintptr_t)lv_obj_get_user_data(target);
            const ui_app_t *app = ui_router_find(&self->_ui_router, app_id);
            if (app && app->tile.vibrate_on_open) {
                self->set_vibration();
            }
            self->open_app(app_id);
        }

        lv_obj_t *create_home_tile_widget(lv_obj_t *parent, const ui_app_t *app, System *self)
        {
            static const lv_style_prop_t tr_prop[] = {LV_STYLE_TRANSFORM_SCALE_X, LV_STYLE_TRANSFORM_SCALE_Y, 0};
            static lv_style_transition_dsc_t tr;
            static lv_style_t style_def;
            static lv_style_t style_pr;
            static bool styles_inited = false;
            if (!styles_inited) {
                lv_style_transition_dsc_init(&tr, tr_prop, lv_anim_path_ease_out, 100, 0, NULL);
                lv_style_init(&style_def);
                lv_style_set_transition(&style_def, &tr);
                lv_style_set_transform_pivot_x(&style_def, LV_PCT(50));
                lv_style_set_transform_pivot_y(&style_def, LV_PCT(50));
                lv_style_init(&style_pr);
                lv_style_set_transform_scale_x(&style_pr, 256 * 0.9);
                lv_style_set_transform_scale_y(&style_pr, 256 * 0.9);
                lv_style_set_transform_pivot_x(&style_pr, LV_PCT(50));
                lv_style_set_transform_pivot_y(&style_pr, LV_PCT(50));
                styles_inited = true;
            }

            lv_obj_t *btn = nullptr;
            if (app->tile.icon != nullptr) {
                const lv_image_dsc_t *img = static_cast<const lv_image_dsc_t *>(app->tile.icon);
                btn = lv_imagebutton_create(parent);
                lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_RELEASED, NULL, img, NULL);
                lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_PRESSED, NULL, img, NULL);
                lv_imagebutton_set_src(btn, LV_IMAGEBUTTON_STATE_DISABLED, NULL, img, NULL);
                lv_obj_add_style(btn, &style_def, (lv_style_selector_t)LV_PART_MAIN);
                lv_obj_add_style(btn, &style_pr, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_PRESSED);
            } else {
                btn = lv_button_create(parent);
                lv_obj_set_size(btn, APP_STYLE_ICON_WIDTH_HEIGHT, APP_STYLE_ICON_WIDTH_HEIGHT);
                lv_obj_set_style_radius(btn, 20, (lv_style_selector_t)LV_PART_MAIN);
                lv_obj_set_style_bg_color(btn, lv_color_hex(app->tile.bg_hex), (lv_style_selector_t)LV_PART_MAIN);
                if (app->tile.grad_hex != 0) {
                    lv_obj_set_style_bg_grad_color(btn, lv_color_hex(app->tile.grad_hex), (lv_style_selector_t)LV_PART_MAIN);
                    lv_obj_set_style_bg_grad_dir(btn, LV_GRAD_DIR_VER, (lv_style_selector_t)LV_PART_MAIN);
                }
                lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, (lv_style_selector_t)LV_PART_MAIN);
                lv_obj_set_style_shadow_width(btn, 0, (lv_style_selector_t)LV_PART_MAIN);
                lv_obj_set_style_border_width(btn, 0, (lv_style_selector_t)LV_PART_MAIN);
                lv_obj_set_style_bg_color(btn, lv_color_hex(app->tile.pressed_hex),
                                          (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_PRESSED);

                lv_obj_t *icon_lbl = lv_label_create(btn);
                lv_label_set_text(icon_lbl, app->tile.symbol ? app->tile.symbol : "");
                lv_obj_set_style_text_font(icon_lbl, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN);
                lv_obj_set_style_text_color(icon_lbl,
                                            app->tile.fg_hex ? lv_color_hex(app->tile.fg_hex) : lv_color_white(),
                                            (lv_style_selector_t)LV_PART_MAIN);
                lv_obj_center(icon_lbl);
            }

            lv_obj_set_user_data(btn, (void *)(uintptr_t)app->id);
            lv_obj_add_event_cb(btn, home_tile_click_cb, LV_EVENT_CLICKED, self);
            return btn;
        }
    } // anonymous namespace

    void System::register_ui_apps(void)
    {
        ui_router_init(&_ui_router);
        ui_router_set_mem_hooks(&_ui_router, ui_mem_query, ui_mem_log, this);

        /*
         * S3 mechanical split: memory budgets stay at 0 KB until S2 reclaims
         * the static camera/CIT/trail PSRAM buffers, while [UI_MEM] logs every
         * enter/leave delta on both PSRAM and internal SRAM.
         */
        ui_app_t home = {};
        home.id = UI_APP_HOME;
        home.name = "Home";
        home.show_on_home = false;
        home.tick_ms = 1000;
        home.enter = enter_home_app;
        home.ctx = this;
        ui_router_register(&_ui_router, &home);

        ui_app_t music = {};
        music.id = UI_APP_MUSIC;
        music.name = "Music";
        music.show_on_home = true;
        music.tile.slot = UI_HOME_GRID_ROW1;
        music.tile.order = 0;
        music.tile.symbol = LV_SYMBOL_AUDIO;
        music.tile.bg_hex = 0xC44B2D;
        music.tile.grad_hex = 0x8B2FC9;
        music.tile.pressed_hex = 0x9A3522;
        music.tile.fg_hex = 0xFFFFFF;
        music.tick_ms = 500;
        music.enter = enter_music_app;
        music.ctx = this;
        ui_router_register(&_ui_router, &music);

        ui_app_t meshy = {};
        meshy.id = UI_APP_MESHY;
        meshy.name = "Meshy";
        meshy.show_on_home = true;
        meshy.tile.slot = UI_HOME_GRID_ROW1;
        meshy.tile.order = 1;
        meshy.tile.symbol = LV_SYMBOL_WIFI;
        meshy.tile.bg_hex = 0x2D8C3A;
        meshy.tile.pressed_hex = 0x1A6628;
        meshy.tile.fg_hex = 0xFFFFFF;
        meshy.tick_ms = 500;
        meshy.enter = enter_meshy_app;
        meshy.leave = leave_meshy_app;
        meshy.ctx = this;
        ui_router_register(&_ui_router, &meshy);

        ui_app_t adsb = {};
        adsb.id = UI_APP_ADSB;
        adsb.name = "ADS-B";
        adsb.show_on_home = true;
        adsb.tile.slot = UI_HOME_GRID_ROW1;
        adsb.tile.order = 2;
        adsb.tile.symbol = LV_SYMBOL_GPS;
        adsb.tile.bg_hex = 0x1A3A5C;
        adsb.tile.pressed_hex = 0x0E2640;
        adsb.tile.fg_hex = 0x00DD00;
        adsb.tick_ms = 500;
        adsb.enter = enter_adsb_app;
        adsb.leave = leave_adsb_app;
        adsb.ctx = this;
        ui_router_register(&_ui_router, &adsb);

        ui_app_t scope = {};
        scope.id = UI_APP_SCOPE;
        scope.name = "Scope";
        scope.show_on_home = true;
        scope.tile.slot = UI_HOME_GRID_ROW1;
        scope.tile.order = 3;
        scope.tile.symbol = LV_SYMBOL_EYE_OPEN;
        scope.tile.bg_hex = 0x0E2640;
        scope.tile.pressed_hex = 0x091A30;
        scope.tile.fg_hex = 0x00E5A0;
        scope.tick_ms = 100;
        scope.enter = enter_scope_app;
        scope.leave = leave_scope_app;
        scope.ctx = this;
        ui_router_register(&_ui_router, &scope);

        ui_app_t diag = {};
        diag.id = UI_APP_DIAG;
        diag.name = "Cit";
        diag.show_on_home = true;
        diag.tile.slot = UI_HOME_GRID_ROW2;
        diag.tile.order = 0;
        diag.tile.icon = &win_home_app_icon_cit_110x110px_rgb565a8;
        diag.enter = enter_diag_app;
        diag.ctx = this;
        ui_router_register(&_ui_router, &diag);

        ui_app_t goes = {};
        goes.id = UI_APP_GOES;
        goes.name = "GOES";
        goes.show_on_home = true;
        goes.tile.slot = UI_HOME_GRID_ROW2;
        goes.tile.order = 1;
        goes.tile.symbol = LV_SYMBOL_IMAGE;
        goes.tile.bg_hex = 0x0B3D6B;
        goes.tile.grad_hex = 0x0E7490;
        goes.tile.pressed_hex = 0x082A4A;
        goes.tile.fg_hex = 0x38BDF8;
        goes.tick_ms = 250;
        goes.budget_psram_kb = 1024;
        goes.budget_internal_kb = 32;
        goes.enter = enter_goes_app;
        goes.leave = leave_goes_app;
        goes.ctx = this;
        ui_router_register(&_ui_router, &goes);

        ui_app_t camera = {};
        camera.id = UI_APP_CAMERA;
        camera.name = "Camera";
        camera.show_on_home = true;
        camera.tile.slot = UI_HOME_DOCK;
        camera.tile.order = 0;
        camera.tile.icon = &win_home_app_icon_camera_110x110px_rgb565a8;
        camera.enter = enter_camera_app;
        camera.leave = leave_camera_app;
        camera.ctx = this;
        ui_router_register(&_ui_router, &camera);

        ui_app_t settings = {};
        settings.id = UI_APP_SETTINGS;
        settings.name = "Settings";
        settings.show_on_home = true;
        settings.tile.slot = UI_HOME_DOCK;
        settings.tile.order = 1;
        settings.tile.icon = &win_home_app_icon_setings_110x110px_rgb565a8;
        settings.tile.vibrate_on_open = true;
        settings.enter = enter_settings_app;
        settings.leave = leave_settings_app;
        settings.ctx = this;
        ui_router_register(&_ui_router, &settings);
    }

    ui_nav_result_t System::open_app(ui_app_id_t app_id)
    {
        return ui_router_open(&_ui_router, app_id, nullptr);
    }

    ui_nav_result_t System::return_home(uint32_t fade_ms)
    {
        if (ui_router_current(&_ui_router) == UI_APP_HOME) {
            /* Fallback for screens not entered via ui_router (e.g. legacy RF) */
            init_win_home();
            lv_screen_load_anim(_registry.win.home.root, LV_SCR_LOAD_ANIM_FADE_OUT, fade_ms, 0, true);
            return UI_NAV_OK;
        }
        return ui_router_open(&_ui_router, UI_APP_HOME, (void *)(uintptr_t)fade_ms);
    }

    void System::begin(bool has_sd)
    {
        _has_sd = has_sd;
        _home_rotation = lv_display_get_rotation(lv_display_get_default());
#if defined SCREEN_ROTATION_DIRECTION_0
        _app_style.icon.edge_distance.height = std::min(_width, _height) / 5;
        _app_style.icon.edge_distance.width = _app_style.icon.edge_distance.height / 5;
        _app_style.icon.icon_distance.width = (_width - (_app_style.icon.edge_distance.width * 2) - (4 * APP_STYLE_ICON_WIDTH_HEIGHT)) / 3;
        _app_style.icon.icon_distance.height = APP_STYLE_ICON_WIDTH_HEIGHT + (APP_STYLE_ICON_WIDTH_HEIGHT / 1.5);
        _app_style.label.width = APP_STYLE_ICON_WIDTH_HEIGHT;
        _app_style.label.height = APP_STYLE_ICON_WIDTH_HEIGHT / 3;
        _app_style.icon.edge_distance_fixed.width = _app_style.icon.edge_distance.width + 40;
        _app_style.icon.edge_distance_fixed.height = 10;
        _app_style.icon.icon_distance.fixed_width = (_width - (_app_style.icon.edge_distance_fixed.width * 2) - (3 * APP_STYLE_ICON_WIDTH_HEIGHT)) / 2;
#elif defined SCREEN_ROTATION_DIRECTION_90
        _app_style.icon.edge_distance.height = std::min(_width, _height) / 6;
        _app_style.icon.edge_distance.width = _app_style.icon.edge_distance.height / 5;
        _app_style.icon.icon_distance.width = (_width - (_app_style.icon.edge_distance.width * 2) - (9 * APP_STYLE_ICON_WIDTH_HEIGHT)) / 3;
        _app_style.icon.icon_distance.height = APP_STYLE_ICON_WIDTH_HEIGHT + (APP_STYLE_ICON_WIDTH_HEIGHT / 1.5);
        _app_style.label.width = APP_STYLE_ICON_WIDTH_HEIGHT;
        _app_style.label.height = APP_STYLE_ICON_WIDTH_HEIGHT / 3;
        _app_style.icon.edge_distance_fixed.width = _app_style.icon.edge_distance.width + 40;
        _app_style.icon.edge_distance_fixed.height = 10;
        _app_style.icon.icon_distance.fixed_width = (_width - (_app_style.icon.edge_distance_fixed.width * 2) - (8 * APP_STYLE_ICON_WIDTH_HEIGHT)) / 2;
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

        _device_information_list[0].info = "esp32p4";

        uint8_t mac[6];
        esp_efuse_mac_get_default(mac);
        char mac_str[18];

        snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        _device_information_list[1].info = mac_str;

        esp_chip_info_t chip_info;
        esp_chip_info(&chip_info);
        char revision_str[10];
        snprintf(revision_str, sizeof(revision_str), "v%d.%d", chip_info.revision / 100, chip_info.revision % 100);
        _device_information_list[2].info = revision_str;

        char cores_str[10];
        snprintf(cores_str, sizeof(cores_str), "%d", chip_info.cores);
        _device_information_list[3].info = cores_str;

        uint32_t flash_size;
        ESP_ERROR_CHECK(esp_flash_get_size(NULL, &flash_size));
        char flash_size_str[20];
        snprintf(flash_size_str, sizeof(flash_size_str), "%lu bytes", flash_size);
        _device_information_list[4].info = flash_size_str;

        _device_information_list[5].info = (chip_info.features & CHIP_FEATURE_EMB_FLASH) ? "embedded" : "external";

        char free_heap_size_str[20];
        snprintf(free_heap_size_str, sizeof(free_heap_size_str), "%lu bytes", esp_get_free_heap_size());
        _device_information_list[6].info = free_heap_size_str;

        _device_information_list[7].info = esp_get_idf_version();

        // Runtime screen type (detected by I2C probe in main.cpp)
        _device_information_list[11].info = screen_is_rm69a10() ? "rm69a10 (amoled)" : "hi8561 (lcd)";

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
        _registry.keyboard_group = lv_group_create();
        set_keyboard_group(_registry.keyboard_group);
#endif

        register_ui_apps();
        ui_router_open(&_ui_router, UI_APP_HOME, (void *)(uintptr_t)500);

        // The status bar and Home's clock come from ui_model (plan S4a): the
        // RTC and status tasks publish snapshots and never take the LVGL lock
        // for them; this timer, on the LVGL task, applies a new one when there
        // is one. 200 ms: the seconds tick within a fifth of a second.
        lv_timer_create([](lv_timer_t *t) {
            static_cast<System *>(lv_timer_get_user_data(t))->model_poll();
        }, 200, this);
    }

    void System::set_time_snap(const ui_clock_snap_t &c)
    {
        static const char *const wday[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
        _time.week = c.weekday < 7 ? wday[c.weekday] : "";
        _time.year = c.year;
        _time.month = c.month;
        _time.day = c.day;
        _time.hour = c.hour;
        _time.minute = c.minute;
        _time.second = c.second;
    }

    void System::model_poll(void)
    {
        static uint32_t s_clock_seq = 0, s_status_seq = 0;
        ui_clock_snap_t c;
        if (ui_model_clock_read(&c, &s_clock_seq)) {
            set_time_snap(c);
            status_bar_time_update();
            if (_current_win == Current_Win::HOME)
                win_home_time_update();
        }
        ui_status_snap_t s;
        if (ui_model_status_read(&s, &s_status_seq)) {
            set_battery_level(s.battery_pct);
            set_gps_status(s.gps_fix, s.gps_sats);
            set_adsb_status(s.rtlsdr_connected, s.rtlsdr_error, s.active_aircraft);
            set_net_status(s.wifi_state, s.mqtt_state);
            set_sd_status(s.sd_mounted, s.sd_logging, s.sd_msc_active);
            status_bar_battery_level_update();
            status_bar_gps_update();
            status_bar_adsb_update();
            status_bar_sd_update();
        }
    }

    System::Current_Win System::get_current_win(void)
    {
        return _current_win;
    }

    void System::set_time(Pcf8563x::Time time)
    {
        std::string week_str;
        switch (time.week)
        {
        case Pcf8563x::Week::SUNDAY:
            week_str = "Sun";
            break;
        case Pcf8563x::Week::MONDAY:
            week_str = "Mon";
            break;
        case Pcf8563x::Week::TUESDAY:
            week_str = "Tue";
            break;
        case Pcf8563x::Week::WEDNESDAY:
            week_str = "Wed";
            break;
        case Pcf8563x::Week::THURSDAY:
            week_str = "Thu";
            break;
        case Pcf8563x::Week::FRIDAY:
            week_str = "Fri";
            break;
        case Pcf8563x::Week::SATURDAY:
            week_str = "Sat";
            break;

        default:
            break;
        }

        _time.week = week_str;
        _time.year = static_cast<uint16_t>(time.year + 2000);
        _time.month = time.month;
        _time.day = time.day;
        _time.hour = time.hour;
        _time.minute = time.minute;
        _time.second = time.second;
    }

    void System::set_battery_level(uint16_t battery_level)
    {
        _battery_level = battery_level;
    }

    void System::set_wifi_connect_status(bool status)
    {
        _wifi_connect_status = status;
    }

    void System::set_net_status(uint8_t wifi, uint8_t mqtt)
    {
        _net_wifi = wifi;
        _net_mqtt = mqtt;
    }

    void System::set_vibration(uint8_t vibration_count)
    {
        if (_device_vibration_callback != nullptr)
        {
            _device_vibration_callback(vibration_count);
        }
    }

    void System::init_win_home(void)
    {
        // 主界面
        _registry.win.home.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.home.root, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN);

#if defined SCREEN_ROTATION_DIRECTION_0
        if (_has_sd) {
            if (screen_is_rm69a10())
                lv_obj_set_style_bg_image_src(_registry.win.home.root, GET_WALLPAPER_PATH("wallpaper_1_568x1232px.png"), (lv_style_selector_t)LV_PART_MAIN);
            else
                lv_obj_set_style_bg_image_src(_registry.win.home.root, GET_WALLPAPER_PATH("wallpaper_1_540x1168px.png"), (lv_style_selector_t)LV_PART_MAIN);
        }
#elif defined SCREEN_ROTATION_DIRECTION_90
        if (_has_sd) {
            if (screen_is_rm69a10())
                lv_obj_set_style_bg_image_src(_registry.win.home.root, GET_WALLPAPER_PATH("wallpaper_1_1232x568px.png"), (lv_style_selector_t)LV_PART_MAIN);
            else
                lv_obj_set_style_bg_image_src(_registry.win.home.root, GET_WALLPAPER_PATH("wallpaper_1_1168x540px.png"), (lv_style_selector_t)LV_PART_MAIN);
        }
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

        lv_obj_set_size(_registry.win.home.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.home.root, LV_SCROLLBAR_MODE_OFF);

        // 页
        lv_obj_t *tileview = lv_tileview_create(_registry.win.home.root);
        lv_obj_set_size(tileview, _width, _height - (APP_STYLE_ICON_WIDTH_HEIGHT + 40));
        lv_obj_set_style_bg_opa(tileview, LV_OPA_0, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_scrollbar_mode(tileview, LV_SCROLLBAR_MODE_ACTIVE);

        // 页1
        lv_obj_t *tileview_tile_1 = lv_tileview_add_tile(tileview, 0, 0, (lv_dir_t)(LV_DIR_LEFT | LV_DIR_RIGHT));


        // Build Row 1 & Row 2 app tiles from ui_router registry
        const ui_app_t *row1_apps[UI_APP_MAX];
        size_t row1_count = ui_router_list_home(&_ui_router, UI_HOME_GRID_ROW1, row1_apps, UI_APP_MAX);
        for (size_t i = 0; i < row1_count; i++)
        {
            lv_obj_t *btn = create_home_tile_widget(tileview_tile_1, row1_apps[i], this);
#if defined SCREEN_ROTATION_DIRECTION_0
            lv_obj_align(btn, LV_ALIGN_TOP_LEFT,
                         _app_style.icon.edge_distance.width + (APP_STYLE_ICON_WIDTH_HEIGHT * i) + (_app_style.icon.icon_distance.width * i),
                         _app_style.icon.edge_distance.height + 300);
#elif defined SCREEN_ROTATION_DIRECTION_90
            lv_obj_align(btn, LV_ALIGN_TOP_LEFT,
                         _app_style.icon.edge_distance.width + (APP_STYLE_ICON_WIDTH_HEIGHT * i) + (_app_style.icon.icon_distance.width * i) + 400,
                         _app_style.icon.edge_distance.height);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
            lv_obj_t *lbl = lv_label_create(tileview_tile_1);
            lv_label_set_text(lbl, row1_apps[i]->name);
            lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_set_size(lbl, _app_style.label.width, _app_style.label.height);
            lv_obj_set_style_text_color(lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
            lv_obj_align_to(lbl, btn, LV_ALIGN_OUT_BOTTOM_MID, 0, 0);
        }

        const ui_app_t *row2_apps[UI_APP_MAX];
        size_t row2_count = ui_router_list_home(&_ui_router, UI_HOME_GRID_ROW2, row2_apps, UI_APP_MAX);
        for (size_t i = 0; i < row2_count; i++)
        {
            lv_obj_t *btn = create_home_tile_widget(tileview_tile_1, row2_apps[i], this);
#if defined SCREEN_ROTATION_DIRECTION_0
            lv_obj_align(btn, LV_ALIGN_TOP_LEFT,
                         _app_style.icon.edge_distance.width + (APP_STYLE_ICON_WIDTH_HEIGHT * i) + (_app_style.icon.icon_distance.width * i),
                         _app_style.icon.edge_distance.height + 300 + _app_style.icon.icon_distance.height);
#elif defined SCREEN_ROTATION_DIRECTION_90
            lv_obj_align(btn, LV_ALIGN_TOP_LEFT,
                         _app_style.icon.edge_distance.width + (APP_STYLE_ICON_WIDTH_HEIGHT * i) + (_app_style.icon.icon_distance.width * i) + 400,
                         _app_style.icon.edge_distance.height + _app_style.icon.icon_distance.height);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
            lv_obj_t *lbl = lv_label_create(tileview_tile_1);
            lv_label_set_text(lbl, row2_apps[i]->name);
            lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
            lv_obj_set_size(lbl, _app_style.label.width, _app_style.label.height);
            lv_obj_set_style_text_color(lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
            lv_obj_align_to(lbl, btn, LV_ALIGN_OUT_BOTTOM_MID, 0, 0);
        }

        // 时钟
        _registry.win.home.clock.time_label = lv_label_create(tileview_tile_1);
        char buffer_time[16];
        format_clock_time(_time.hour, _time.minute, buffer_time, sizeof(buffer_time), g_settings.show_seconds ? _time.second : -1);
        lv_label_set_text(_registry.win.home.clock.time_label, buffer_time);
        lv_obj_set_style_text_align(_registry.win.home.clock.time_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.home.clock.time_label, &lvgl_font_lineseedkr_rg_120, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        // The width of the page, not 400: "23:59:59" is 486 px in this font and used to wrap
        // into a second line that the label's height cut off.
        lv_obj_set_size(_registry.win.home.clock.time_label, _width - 20, 110);
        lv_label_set_long_mode(_registry.win.home.clock.time_label, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_color(_registry.win.home.clock.time_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.home.clock.time_label, tileview_tile_1, LV_ALIGN_TOP_LEFT, 10, 90);
        // Seconds (and a/p) in the small font, used when the whole time does not fit in the big one
        _registry.win.home.clock.sec_label = lv_label_create(tileview_tile_1);
        lv_obj_set_style_text_font(_registry.win.home.clock.sec_label, &lvgl_font_lineseedkr_th_60, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_color(_registry.win.home.clock.sec_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.home.clock.sec_label, "");
        lv_obj_add_flag(_registry.win.home.clock.sec_label, LV_OBJ_FLAG_HIDDEN);
        home_clock_time_render();

        _registry.win.home.clock.month_label = lv_label_create(tileview_tile_1);

        std::string month_str = "null";
        switch (_time.month)
        {
        case 1:
            month_str = "January";
            break;
        case 2:
            month_str = "February";
            break;
        case 3:
            month_str = "March";
            break;
        case 4:
            month_str = "April";
            break;
        case 5:
            month_str = "May";
            break;
        case 6:
            month_str = "June";
            break;
        case 7:
            month_str = "July";
            break;
        case 8:
            month_str = "August";
            break;
        case 9:
            month_str = "September";
            break;
        case 10:
            month_str = "October";
            break;
        case 11:
            month_str = "November";
            break;
        case 12:
            month_str = "December";
            break;

        default:
            break;
        }
        char buffer_month[20];
        snprintf(buffer_month, sizeof(buffer_month), "%s %d%s", month_str.c_str(), _time.day, day_suffix(_time.day));
        lv_label_set_text(_registry.win.home.clock.month_label, buffer_month);
        lv_obj_set_style_text_align(_registry.win.home.clock.month_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.home.clock.month_label, &lvgl_font_lineseedkr_th_60, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        // "September 27th" is 440 px: the page's width here too, and no wrapping
        lv_obj_set_size(_registry.win.home.clock.month_label, _width - 30, 70);
        lv_label_set_long_mode(_registry.win.home.clock.month_label, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_color(_registry.win.home.clock.month_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.home.clock.month_label, _registry.win.home.clock.time_label, LV_ALIGN_OUT_BOTTOM_LEFT, 10, 0);

        _registry.win.home.clock.week_label = lv_label_create(tileview_tile_1);
        lv_label_set_text(_registry.win.home.clock.week_label, _time.week.c_str());
        lv_obj_set_style_text_align(_registry.win.home.clock.week_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.home.clock.week_label, &lvgl_font_lineseedkr_th_60, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.home.clock.week_label, _width - 30, 50);
        lv_label_set_long_mode(_registry.win.home.clock.week_label, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_color(_registry.win.home.clock.week_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.home.clock.week_label, _registry.win.home.clock.month_label, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        // 页2
        lv_obj_t *tileview_tile_2 = lv_tileview_add_tile(tileview, 1, 0, (lv_dir_t)(LV_DIR_LEFT | LV_DIR_RIGHT));

        // 固定页
        lv_obj_t *tileview_fixed = lv_tileview_create(_registry.win.home.root);
        lv_obj_set_size(tileview_fixed, _width, APP_STYLE_ICON_WIDTH_HEIGHT + 50);
        lv_obj_set_style_bg_color(tileview_fixed, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_bg_opa(tileview_fixed, LV_OPA_30, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_align(tileview_fixed, LV_ALIGN_BOTTOM_MID, 0, 0);

        // 页1
        lv_obj_t *tileview_fixed_tile_1 = lv_tileview_add_tile(tileview_fixed, 0, 0, (lv_dir_t)(LV_DIR_LEFT | LV_DIR_RIGHT));


        const ui_app_t *dock_apps[UI_APP_MAX];
        size_t dock_count = ui_router_list_home(&_ui_router, UI_HOME_DOCK, dock_apps, UI_APP_MAX);
        for (size_t i = 0; i < dock_count; i++)
        {
            lv_obj_t *btn = create_home_tile_widget(tileview_fixed_tile_1, dock_apps[i], this);
            lv_obj_align(btn, LV_ALIGN_TOP_LEFT,
                         _app_style.icon.edge_distance_fixed.width + (APP_STYLE_ICON_WIDTH_HEIGHT * i) + (_app_style.icon.icon_distance.fixed_width * i),
                         _app_style.icon.edge_distance_fixed.height);

            lv_obj_t *lbl = lv_label_create(tileview_fixed_tile_1);
            lv_label_set_text(lbl, dock_apps[i]->name);
            lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
            lv_obj_set_size(lbl, _app_style.label.width, _app_style.label.height);
            lv_obj_set_style_text_color(lbl, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
            lv_obj_align_to(lbl, btn, LV_ALIGN_OUT_BOTTOM_MID, 0, 0);
        }

        init_status_bar(_registry.win.home.root);

        lv_obj_update_layout(_registry.win.home.root);

        _current_win = Current_Win::HOME;
    }

    void System::status_bar_time_update(void)
    {
        if (!_registry.status_bar.root) return;   // none on this screen (landscape ADS-B), or its screen was deleted
        char buffer_time[16];
        format_clock_time(_time.hour, _time.minute, buffer_time, sizeof(buffer_time), g_settings.show_seconds ? _time.second : -1);
        lv_label_set_text(_registry.status_bar.time_label, buffer_time);
    }

    void System::status_bar_battery_level_update(void)
    {
        if (!_registry.status_bar.root) return;   // none on this screen (landscape ADS-B), or its screen was deleted
        if (_battery_level == 100)
        {
            lv_label_set_text(_registry.status_bar.battery_icon, LV_SYMBOL_BATTERY_FULL);
        }
        else if ((_battery_level >= 66) && (_battery_level < 100))
        {
            lv_label_set_text(_registry.status_bar.battery_icon, LV_SYMBOL_BATTERY_3);
        }
        else if ((_battery_level >= 33) && (_battery_level < 66))
        {
            lv_label_set_text(_registry.status_bar.battery_icon, LV_SYMBOL_BATTERY_2);
        }
        else if ((_battery_level > 0) && (_battery_level < 33))
        {
            lv_label_set_text(_registry.status_bar.battery_icon, LV_SYMBOL_BATTERY_1);
        }
        else
        {
            lv_label_set_text(_registry.status_bar.battery_icon, LV_SYMBOL_BATTERY_EMPTY);
        }
    }

    // WiFi and MQTT in the status bar, as one group, in the status bar's colours
    // (as GPS): green working, amber wanted but not there, hidden off.
    //   WiFi glyph   hidden: WiFi off     amber: on, no network yet           green: connected
    //   arrow        hidden: MQTT off     amber: wanted, broker not reached   green: connected to the broker
    void System::status_bar_wifi_connect_status_update(void)
    {
        if (!_registry.status_bar.root) return;   // none on this screen (landscape ADS-B), or its screen was deleted
        lv_obj_t *wifi = _registry.status_bar.wifi_signal_icon, *mqtt = _registry.status_bar.mqtt_icon;
        if (!wifi) return;
        if (_net_wifi == 0)
        {
            lv_obj_add_flag(wifi, LV_OBJ_FLAG_HIDDEN);
        }
        else
        {
            lv_obj_remove_flag(wifi, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_color(wifi, _net_wifi == 2 ? lv_color_hex(0x00CC00) : lv_color_hex(0xFFAA00), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        }
        if (!mqtt) return;
        if (_net_mqtt == 0 || _net_wifi == 0)
        {
            lv_obj_add_flag(mqtt, LV_OBJ_FLAG_HIDDEN);
        }
        else
        {
            lv_obj_remove_flag(mqtt, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_text_color(mqtt, _net_mqtt == 2 ? lv_color_hex(0x00CC00) : lv_color_hex(0xFFAA00), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        }
    }

    void System::set_gps_status(bool fix_valid, int sats)
    {
        _gps_fix_valid = fix_valid;
        _gps_sats = sats;
    }

    void System::status_bar_gps_update(void)
    {
        if (!_registry.status_bar.root) return;   // none on this screen (landscape ADS-B), or its screen was deleted
        if (!_registry.status_bar.gps_icon) return;  // not yet created
        char buf[16];
        if (_gps_fix_valid && _gps_sats > 0) {
            // Green — have GPS fix with satellite count
            snprintf(buf, sizeof(buf), "%d " LV_SYMBOL_GPS, _gps_sats);
            lv_obj_set_style_text_color(_registry.status_bar.gps_icon, lv_color_hex(0x00CC00), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        } else if (_gps_sats > 0) {
            // Yellow — searching, can see satellites
            snprintf(buf, sizeof(buf), "%d " LV_SYMBOL_GPS, _gps_sats);
            lv_obj_set_style_text_color(_registry.status_bar.gps_icon, lv_color_hex(0xFFAA00), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        } else {
            // Gray — no GPS data
            snprintf(buf, sizeof(buf), LV_SYMBOL_GPS);
            lv_obj_set_style_text_color(_registry.status_bar.gps_icon, lv_color_hex(0x666666), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        }
        lv_label_set_text(_registry.status_bar.gps_icon, buf);

        // Reposition WiFi relative to GPS icon
        if (_registry.status_bar.wifi_signal_icon) {
            lv_obj_update_layout(_registry.status_bar.gps_icon);
            lv_obj_align_to(_registry.status_bar.wifi_signal_icon,
                            _registry.status_bar.gps_icon, LV_ALIGN_OUT_LEFT_MID, -5, 0);
            // State first (this runs once a second, in the UI's own context), then the arrow next to the glyph
            status_bar_wifi_connect_status_update();
            if (_registry.status_bar.mqtt_icon) {
                lv_obj_update_layout(_registry.status_bar.wifi_signal_icon);
                lv_obj_align_to(_registry.status_bar.mqtt_icon,
                                _registry.status_bar.wifi_signal_icon, LV_ALIGN_OUT_LEFT_MID, -3, 0);
            }
        }
    }

    void System::set_adsb_status(bool connected, bool error, int aircraft_count)
    {
        _adsb_connected = connected;
        _adsb_error = error;
        _adsb_aircraft_count = aircraft_count;
    }

    void System::status_bar_adsb_update(void)
    {
        if (!_registry.status_bar.root) return;   // none on this screen (landscape ADS-B), or its screen was deleted
        if (!_registry.status_bar.adsb_icon) return;  // not yet created
        char buf[16];
        if (_adsb_error) {
            // Red — device seen but can't read (e.g. buffer alloc failed)
            snprintf(buf, sizeof(buf), "! " LV_SYMBOL_UP);
            lv_obj_set_style_text_color(_registry.status_bar.adsb_icon, lv_color_hex(0xCC0000), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        } else if (_adsb_connected && _adsb_aircraft_count > 0) {
            // Green — receiving aircraft
            snprintf(buf, sizeof(buf), "%d " LV_SYMBOL_UP, _adsb_aircraft_count);
            lv_obj_set_style_text_color(_registry.status_bar.adsb_icon, lv_color_hex(0x00CC00), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        } else if (_adsb_connected) {
            // White — connected but no aircraft yet
            snprintf(buf, sizeof(buf), "0 " LV_SYMBOL_UP);
            lv_obj_set_style_text_color(_registry.status_bar.adsb_icon, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        } else {
            // Gray — RTL-SDR not plugged in (icon only, no number)
            snprintf(buf, sizeof(buf), LV_SYMBOL_UP);
            lv_obj_set_style_text_color(_registry.status_bar.adsb_icon, lv_color_hex(0x666666), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        }
        lv_label_set_text(_registry.status_bar.adsb_icon, buf);

        // Reposition GPS and WiFi relative to ADS-B icon (chains left from right edge).
        // Uses lv_obj_align_to so it works regardless of screen width or rotation.
        if (_registry.status_bar.gps_icon && _registry.status_bar.wifi_signal_icon) {
            lv_obj_update_layout(_registry.status_bar.adsb_icon);
            lv_obj_align_to(_registry.status_bar.gps_icon,
                            _registry.status_bar.adsb_icon, LV_ALIGN_OUT_LEFT_MID, -6, 0);

            lv_obj_update_layout(_registry.status_bar.gps_icon);
            lv_obj_align_to(_registry.status_bar.wifi_signal_icon,
                            _registry.status_bar.gps_icon, LV_ALIGN_OUT_LEFT_MID, -5, 0);
            // State first (this runs once a second, in the UI's own context), then the arrow next to the glyph
            status_bar_wifi_connect_status_update();
            if (_registry.status_bar.mqtt_icon) {
                lv_obj_update_layout(_registry.status_bar.wifi_signal_icon);
                lv_obj_align_to(_registry.status_bar.mqtt_icon,
                                _registry.status_bar.wifi_signal_icon, LV_ALIGN_OUT_LEFT_MID, -3, 0);
            }
        }
    }

    void System::set_sd_status(bool mounted, bool logging, bool msc)
    {
        _sd_mounted = mounted;
        _sd_logging = logging;
        _sd_msc = msc;
    }

    void System::status_bar_sd_update(void)
    {
        if (!_registry.status_bar.root) return;   // none on this screen (landscape ADS-B), or its screen was deleted
        if (_sd_msc) {
            // Blue — USB Mass Storage mode active
            lv_label_set_text(_registry.status_bar.sd_icon, LV_SYMBOL_USB);
            lv_obj_set_style_text_color(_registry.status_bar.sd_icon, lv_color_hex(0x4488FF), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        } else if (_sd_logging) {
            // Green — actively logging
            lv_label_set_text(_registry.status_bar.sd_icon, LV_SYMBOL_SD_CARD);
            lv_obj_set_style_text_color(_registry.status_bar.sd_icon, lv_color_hex(0x00CC00), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        } else if (_sd_mounted) {
            // Red — logging is on in the settings but not happening (an error);
            // white — mounted, logging switched off in the settings
            lv_label_set_text(_registry.status_bar.sd_icon, LV_SYMBOL_SD_CARD);
            lv_obj_set_style_text_color(_registry.status_bar.sd_icon,
                                        g_settings.adsb_sd_logging ? lv_color_hex(0xCC0000) : lv_color_white(),
                                        (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        } else {
            // Gray — no SD card
            lv_label_set_text(_registry.status_bar.sd_icon, LV_SYMBOL_SD_CARD);
            lv_obj_set_style_text_color(_registry.status_bar.sd_icon, lv_color_hex(0x666666), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        }
    }

    // The home screen's time. One label in the 120 px font when the time fits the page's
    // width in it; when it does not - seconds in 12-hour form, "10:00:00a", is 571 px on a
    // 540 px screen - hours and minutes stay big and ":SS" with a/p goes next to them in
    // the 60 px font, on the same baseline. Which of the two is decided by the widest time
    // the current settings can produce, so the layout does not change with the hour.
    void System::home_clock_time_render(void)
    {
        lv_obj_t *big = _registry.win.home.clock.time_label, *small = _registry.win.home.clock.sec_label;
        if (!big) return;
        const lv_font_t *f_big = &lvgl_font_lineseedkr_rg_120, *f_small = &lvgl_font_lineseedkr_th_60;
        const int avail = _width - 20;
        char buffer_time[16];
        bool split = false;
        if (g_settings.show_seconds && small)
        {
            // the widest time these settings can show: every digit the font's widest one
            char d = '0'; int d_w = 0;
            for (char c = '0'; c <= '9'; c++)
            {
                int w = lv_text_get_width(&c, 1, f_big, 0);
                if (w > d_w) { d_w = w; d = c; }
            }
            char widest[12];
            if (g_settings.time_24h) snprintf(widest, sizeof(widest), "%c%c:%c%c:%c%c", d, d, d, d, d, d);
            else                     snprintf(widest, sizeof(widest), "1%c:%c%c:%c%ca", d, d, d, d, d);
            split = lv_text_get_width(widest, strlen(widest), f_big, 0) > avail;
        }
        if (!split)
        {
            format_clock_time(_time.hour, _time.minute, buffer_time, sizeof(buffer_time), g_settings.show_seconds ? _time.second : -1);
            lv_label_set_text(big, buffer_time);
            if (small) lv_obj_add_flag(small, LV_OBJ_FLAG_HIDDEN);
            return;
        }
        char buffer_sec[8];
        if (g_settings.time_24h)
        {
            snprintf(buffer_time, sizeof(buffer_time), "%02d:%02d", _time.hour, _time.minute);
            snprintf(buffer_sec, sizeof(buffer_sec), ":%02d", _time.second);
        }
        else
        {
            int h12 = _time.hour % 12;
            if (h12 == 0) h12 = 12;
            snprintf(buffer_time, sizeof(buffer_time), "%d:%02d", h12, _time.minute);
            snprintf(buffer_sec, sizeof(buffer_sec), ":%02d%s", _time.second, _time.hour >= 12 ? "p" : "a");
        }
        lv_label_set_text(big, buffer_time);
        lv_label_set_text(small, buffer_sec);
        lv_obj_remove_flag(small, LV_OBJ_FLAG_HIDDEN);
        // right after the big text, baselines level
        int x = lv_text_get_width(buffer_time, strlen(buffer_time), f_big, 0) + 4;
        int y = (f_big->line_height - f_big->base_line) - (f_small->line_height - f_small->base_line);
        lv_obj_align_to(small, big, LV_ALIGN_TOP_LEFT, x, y);
    }

    void System::win_home_time_update(void)
    {
        home_clock_time_render();

        std::string month_str = "null";
        switch (_time.month)
        {
        case 1:
            month_str = "January";
            break;
        case 2:
            month_str = "February";
            break;
        case 3:
            month_str = "March";
            break;
        case 4:
            month_str = "April";
            break;
        case 5:
            month_str = "May";
            break;
        case 6:
            month_str = "June";
            break;
        case 7:
            month_str = "July";
            break;
        case 8:
            month_str = "August";
            break;
        case 9:
            month_str = "September";
            break;
        case 10:
            month_str = "October";
            break;
        case 11:
            month_str = "November";
            break;
        case 12:
            month_str = "December";
            break;

        default:
            break;
        }
        char buffer_month[20];
        snprintf(buffer_month, sizeof(buffer_month), "%s %d%s", month_str.c_str(), _time.day, day_suffix(_time.day));
        lv_label_set_text(_registry.win.home.clock.month_label, buffer_month);

        lv_label_set_text(_registry.win.home.clock.week_label, _time.week.c_str());
    }

    void System::init_status_bar(lv_obj_t *parent)
    {
        // 创建一个容器来放置状态栏内容
        _registry.status_bar.root = lv_obj_create(parent);
        // When the screen it is on is deleted, the registry must not keep
        // pointing into it: the status updaters run every second.
        lv_obj_add_event_cb(_registry.status_bar.root, [](lv_event_t *e) {
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            if (self->_registry.status_bar.root == lv_event_get_target_obj(e))
                memset(&self->_registry.status_bar, 0, sizeof self->_registry.status_bar);
        }, LV_EVENT_DELETE, this);
        lv_obj_set_size(_registry.status_bar.root, LV_HOR_RES, 50);                                                // 设置状态栏的宽度和高度
        lv_obj_set_style_bg_opa(_registry.status_bar.root, LV_OPA_20, (lv_style_selector_t)LV_PART_MAIN);          // 设置背景透明度
        lv_obj_set_style_bg_color(_registry.status_bar.root, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色
        lv_obj_set_style_border_width(_registry.status_bar.root, 0, (lv_style_selector_t)LV_PART_MAIN);            // 移除边框
        lv_obj_align(_registry.status_bar.root, LV_ALIGN_TOP_MID, 0, 0);                                           // 将状态栏对齐到顶部中间
        lv_obj_remove_flag(_registry.status_bar.root, LV_OBJ_FLAG_SCROLLABLE); // 禁止滚动
        lv_obj_remove_flag(_registry.status_bar.root, LV_OBJ_FLAG_CLICKABLE);  // 禁止触摸

        // 创建时间标签
        _registry.status_bar.time_label = lv_label_create(_registry.status_bar.root);
        lv_obj_set_style_text_color(_registry.status_bar.time_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.status_bar.time_label, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        char buffer_time[16];
        format_clock_time(_time.hour, _time.minute, buffer_time, sizeof(buffer_time), g_settings.show_seconds ? _time.second : -1);
        lv_label_set_text(_registry.status_bar.time_label, buffer_time);
        lv_obj_align(_registry.status_bar.time_label, LV_ALIGN_LEFT_MID, 0, 0);

        // 创建电池图标 (rightmost)
        _registry.status_bar.battery_icon = lv_label_create(_registry.status_bar.root);
        lv_obj_set_style_text_color(_registry.status_bar.battery_icon, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.status_bar.battery_icon, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        status_bar_battery_level_update();
        lv_obj_align(_registry.status_bar.battery_icon, LV_ALIGN_RIGHT_MID, 0, 0);

        // SD card status icon
        _registry.status_bar.sd_icon = lv_label_create(_registry.status_bar.root);
        lv_obj_set_style_text_font(_registry.status_bar.sd_icon, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align(_registry.status_bar.sd_icon, LV_ALIGN_RIGHT_MID, -39, 0);
        status_bar_sd_update();

        // ADS-B aircraft count icon
        _registry.status_bar.adsb_icon = lv_label_create(_registry.status_bar.root);
        lv_obj_set_style_text_font(_registry.status_bar.adsb_icon, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align(_registry.status_bar.adsb_icon, LV_ALIGN_RIGHT_MID, -68, 0);

        // GPS status icon — positioned dynamically by status_bar_adsb_update()
        _registry.status_bar.gps_icon = lv_label_create(_registry.status_bar.root);
        lv_obj_set_style_text_font(_registry.status_bar.gps_icon, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);

        // 创建wifi信号强度图标 — positioned dynamically by status_bar_gps_update()
        _registry.status_bar.wifi_signal_icon = lv_label_create(_registry.status_bar.root);
        lv_obj_set_style_text_color(_registry.status_bar.wifi_signal_icon, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.status_bar.wifi_signal_icon, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.status_bar.wifi_signal_icon, LV_SYMBOL_WIFI);

        // MQTT arrow, left of the WiFi glyph — positioned with it wherever the WiFi glyph is positioned
        _registry.status_bar.mqtt_icon = lv_label_create(_registry.status_bar.root);
        lv_obj_set_style_text_font(_registry.status_bar.mqtt_icon, &lv_font_montserrat_22, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.status_bar.mqtt_icon, LV_SYMBOL_UPLOAD);
        status_bar_wifi_connect_status_update();

        // Update dynamic icons AFTER all status bar objects exist.
        // adsb_update repositions gps_icon; gps_update repositions wifi_icon.
        status_bar_adsb_update();
        status_bar_gps_update();
    }

    void System::create_keyboard(lv_obj_t *parent)
    {
        _registry.keyboard = lv_keyboard_create(parent);
        lv_obj_set_size(_registry.keyboard, _width, _height / 3.5);
        lv_obj_set_style_radius(_registry.keyboard, 8, (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_DEFAULT);
        // 设置键盘按钮间距更密集
        lv_obj_set_style_pad_row(_registry.keyboard, 8, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_column(_registry.keyboard, 4, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.keyboard, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align(_registry.keyboard, LV_ALIGN_BOTTOM_MID, 0, 0); // 对齐到屏幕底部
        lv_obj_add_flag(_registry.keyboard, LV_OBJ_FLAG_HIDDEN);     // 初始隐藏键盘

        static const char *kb_map_lower[] = {
            "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
            " ", "a", "s", "d", "f", "g", "h", "j", "k", "l", " ", "\n",
            LV_SYMBOL_EJECT, "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
            LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_NEW_LINE, NULL};

        static const char *kb_map_upper[] = {
            "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
            " ", "A", "S", "D", "F", "G", "H", "J", "K", "L", " ", "\n",
            LV_SYMBOL_EJECT, "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
            LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_NEW_LINE, NULL};

        static const char *kb_map_num[] = {
            "1", "2", "3", LV_SYMBOL_BACKSPACE, "\n",
            "4", "5", "6", LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, "\n",
            "7", "8", "9", LV_SYMBOL_NEW_LINE, "\n",
            "+/-", "0", ".", LV_SYMBOL_KEYBOARD, NULL};

        static const char *kb_map_sym[] = {
            "!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "\n",
            "_", "-", "+", "=", "[", "]", "{", "}", "|", ";", "\n",
            ":", "'", "\"", ",", "<", ">", ".", "?", "/", "\\", "`", "~", "\n",
            LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, LV_SYMBOL_BACKSPACE, NULL};

        static const lv_buttonmatrix_ctrl_t kb_ctrl[] =
            {
                // 字母键盘第一行
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,

                // 字母键盘第二行
                LV_BUTTONMATRIX_CTRL_HIDDEN | LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_HIDDEN | LV_BUTTONMATRIX_CTRL_WIDTH_1,

                // 字母键盘第三行
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2,

                // 字母键盘第四行
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2, // 键盘切换按钮
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_1, // 左箭头
                LV_BUTTONMATRIX_CTRL_WIDTH_3,                                // Space
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_1, // 右箭头
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2, // New line
            };

        // 为数字键盘创建单独的控制数组
        static const lv_buttonmatrix_ctrl_t kb_ctrl_num[] =
            {
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2,

                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_1,

                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2,

                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2};

        // 为符号键盘创建单独的控制数组
        static const lv_buttonmatrix_ctrl_t kb_ctrl_sym[] =
            {
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,

                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1,

                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1, LV_BUTTONMATRIX_CTRL_WIDTH_1,

                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2,
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_1,
                LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_WIDTH_2};

        lv_keyboard_set_map(_registry.keyboard, LV_KEYBOARD_MODE_USER_1, kb_map_lower, kb_ctrl);
        lv_keyboard_set_map(_registry.keyboard, LV_KEYBOARD_MODE_USER_2, kb_map_upper, kb_ctrl);
        lv_keyboard_set_map(_registry.keyboard, LV_KEYBOARD_MODE_USER_3, kb_map_num, kb_ctrl_num);
        lv_keyboard_set_map(_registry.keyboard, LV_KEYBOARD_MODE_USER_4, kb_map_sym, kb_ctrl_sym);

        lv_keyboard_set_mode(_registry.keyboard, LV_KEYBOARD_MODE_USER_1);

        // 使用lambda表达式添加事件处理回调
        lv_obj_add_event_cb(_registry.keyboard, [](lv_event_t *e)
                            {
                                lv_obj_t * kb = lv_event_get_target_obj(e);
                                uint16_t btn_id = lv_keyboard_get_selected_button(kb);
                                
                                // 安全地获取按钮文本
                                const char * txt = lv_keyboard_get_button_text(kb, btn_id);
                                if(txt == nullptr) 
                                {
                                    return;  // 如果文本为空，直接返回
                                }
                                
                                // 处理键盘切换按钮
                                if(strcmp(txt, LV_SYMBOL_KEYBOARD) == 0) 
                                {
                                    // 获取当前模式并循环切换
                                    lv_keyboard_mode_t current_mode = lv_keyboard_get_mode(kb);
                                    lv_keyboard_mode_t next_mode;
                                    
                                    switch(current_mode) {
                                        case LV_KEYBOARD_MODE_USER_1: // 小写英文 -> 数字
                                            next_mode = LV_KEYBOARD_MODE_USER_3;
                                            break;
                                        case LV_KEYBOARD_MODE_USER_2: // 大写英文 -> 数字
                                            next_mode = LV_KEYBOARD_MODE_USER_3;
                                            break;
                                        case LV_KEYBOARD_MODE_USER_3: // 数字 -> 符号
                                            next_mode = LV_KEYBOARD_MODE_USER_4;
                                            break;
                                        case LV_KEYBOARD_MODE_USER_4: // 符号 -> 小写英文
                                            next_mode = LV_KEYBOARD_MODE_USER_1;
                                            break;
                                        default: // 默认回到小写英文
                                            next_mode = LV_KEYBOARD_MODE_USER_1;
                                            break;
                                    }
                                    
                                    lv_keyboard_set_mode(kb, next_mode);
                                }
                                else if(strcmp(txt, LV_SYMBOL_EJECT) == 0) 
                                {
                                    // 大小写切换功能保持不变
                                    lv_keyboard_mode_t mode = lv_keyboard_get_mode(kb);
                                    if(mode == LV_KEYBOARD_MODE_USER_1) 
                                    {
                                        lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_2);
                                    } 
                                    else if(mode == LV_KEYBOARD_MODE_USER_2) 
                                    {
                                        lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_1);
                                    }
                                } }, LV_EVENT_VALUE_CHANGED, nullptr);
    }

    void System::create_system_message_box(lv_obj_t *parent, std::string message_title, std::string message_data)
    {
        // 创建全屏灰色透明遮罩
        lv_obj_t *message_box_mask = lv_obj_create(parent);
        lv_obj_set_style_pad_top(message_box_mask, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(message_box_mask, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(message_box_mask, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(message_box_mask, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(message_box_mask, _width, _height);
        lv_obj_set_style_bg_color(message_box_mask, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(message_box_mask, LV_OPA_30, LV_PART_MAIN);
        lv_obj_set_style_border_width(message_box_mask, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(message_box_mask, 0, LV_PART_MAIN);
        lv_obj_align(message_box_mask, LV_ALIGN_CENTER, 0, 0);
        lv_obj_remove_flag(message_box_mask, LV_OBJ_FLAG_SCROLLABLE); // 禁止滚动

        // 灰色透明遮罩回调函数，删除整个消息框
        lv_obj_add_event_cb(message_box_mask, [](lv_event_t *e)
                            {
                                lv_obj_t *message_box_mask = lv_event_get_target_obj(e);
                                System *self = static_cast<System *>(lv_event_get_user_data(e));

                                lv_obj_remove_flag(message_box_mask, LV_OBJ_FLAG_CLICKABLE); // 禁止触摸

                                // 创建向下消失的动画
                                lv_anim_t anim;
                                lv_anim_init(&anim);
                                lv_anim_set_var(&anim, self->_registry.system_message_box.message_box);
                                lv_anim_set_exec_cb(&anim, (lv_anim_exec_xcb_t)lv_obj_set_y);
                                // 从当前位置移动到屏幕底部
                                lv_anim_set_values(&anim, -((self->_width / 7) / 4), self->_registry.system_message_box.system_message_height); // 屏幕底部
                                lv_anim_set_duration(&anim, 300);
                                lv_anim_set_delay(&anim, 0);
                                lv_anim_set_path_cb(&anim, lv_anim_path_ease_in);

                                lv_anim_set_completed_cb(&anim, [](lv_anim_t *anim)
                                                         {
                                    lv_obj_t *message_box = (lv_obj_t *)anim->var;
                                    lv_obj_t *message_box_mask = lv_obj_get_parent(message_box);
                                    lv_obj_delete(message_box_mask); });

                                lv_anim_start(&anim);

                                self->_registry.system_message_box.occupancy_flag = false; }, LV_EVENT_CLICKED, this);

        // 创建消息框容器
        _registry.system_message_box.message_box = lv_obj_create(message_box_mask);
        lv_obj_set_style_pad_all(_registry.system_message_box.message_box, 0, LV_PART_MAIN);
        lv_obj_set_size(_registry.system_message_box.message_box, _width - (_width / 7), _registry.system_message_box.system_message_height);
        lv_obj_set_style_bg_color(_registry.system_message_box.message_box, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.system_message_box.message_box, 45, LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.system_message_box.message_box, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(_registry.system_message_box.message_box, 16, LV_PART_MAIN);

        // 创建消息标题标签，顶部居中
        lv_obj_t *message_title_label = lv_label_create(_registry.system_message_box.message_box);
        lv_label_set_text(message_title_label, message_title.c_str());
        lv_obj_set_style_text_align(message_title_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_font(message_title_label, &lv_font_montserrat_36, LV_PART_MAIN);
        lv_obj_set_style_text_color(message_title_label, lv_color_black(), LV_PART_MAIN);
        lv_obj_align(message_title_label, LV_ALIGN_TOP_MID, 0, 35);

        // 创建消息内容标签，居中显示
        lv_obj_t *message_label = lv_label_create(_registry.system_message_box.message_box);
        lv_label_set_text(message_label, message_data.c_str());
        lv_obj_set_style_text_align(message_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_width(message_label, _width - (_width / 7) - 80);
        lv_label_set_long_mode(message_label, LV_LABEL_LONG_WRAP); // 自动换行
        lv_obj_set_style_text_font(message_label, &lv_font_montserrat_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(message_label, lv_color_black(), LV_PART_MAIN);
        lv_obj_align_to(message_label, message_title_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 30);

        // 创建OK按钮
        lv_obj_t *ok_btn = lv_button_create(_registry.system_message_box.message_box);
        lv_obj_set_size(ok_btn, (_width - _width / 8) * (2.0 / 3.0), 70);
        lv_obj_align(ok_btn, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_radius(ok_btn, 20, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(ok_btn, 0, LV_PART_MAIN);
        lv_obj_align(ok_btn, LV_ALIGN_BOTTOM_MID, 0, -30);

        lv_obj_t *ok_label = lv_label_create(ok_btn);
        lv_label_set_text(ok_label, "OK");
        lv_obj_set_style_text_font(ok_label, &lv_font_montserrat_26, LV_PART_MAIN);
        lv_obj_center(ok_label);

        // 重新设置消息框正确高度
        _registry.system_message_box.system_message_height = 35 + 30 + lv_obj_get_height(message_title_label) + 40 + lv_obj_get_height(message_label) + 30 + 30 + 70;
        lv_obj_set_height(_registry.system_message_box.message_box, _registry.system_message_box.system_message_height);
        // 初始位置：隐藏在屏幕下方
        lv_obj_align(_registry.system_message_box.message_box, LV_ALIGN_BOTTOM_MID, 0, _registry.system_message_box.system_message_height);

        // OK按钮回调函数，删除整个消息框
        lv_obj_add_event_cb(ok_btn, [](lv_event_t *e)
                            {
                                lv_obj_t *ok_btn = lv_event_get_target_obj(e);
                                System *self = static_cast<System *>(lv_event_get_user_data(e));

                                lv_obj_remove_flag(ok_btn, LV_OBJ_FLAG_CLICKABLE); // 禁止触摸

                                // 创建向下消失的动画
                                lv_anim_t anim;
                                lv_anim_init(&anim);
                                lv_anim_set_var(&anim, self->_registry.system_message_box.message_box);
                                lv_anim_set_exec_cb(&anim, (lv_anim_exec_xcb_t)lv_obj_set_y);
                                // 从当前位置移动到屏幕底部
                                lv_anim_set_values(&anim, -((self->_width / 7) / 4), self->_registry.system_message_box.system_message_height);
                                lv_anim_set_duration(&anim, 300);
                                lv_anim_set_delay(&anim, 0);
                                lv_anim_set_path_cb(&anim, lv_anim_path_ease_in);

                                lv_anim_set_completed_cb(&anim, [](lv_anim_t *anim)
                                                         {
                                    lv_obj_t *message_box = (lv_obj_t *)anim->var;
                                    lv_obj_t *message_box_mask = lv_obj_get_parent(message_box);
                                    lv_obj_delete(message_box_mask); });

                                lv_anim_start(&anim);

                                self->_registry.system_message_box.occupancy_flag = false; }, LV_EVENT_CLICKED, this);

        lv_obj_add_event_cb(parent, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_GESTURE)
                                {
                                    lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());

                                    // 边缘检测以及左右滑动
                                    if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                    {   
                                        // 创建向下消失的动画
                                        lv_anim_t anim;
                                        lv_anim_init(&anim);
                                        lv_anim_set_var(&anim, self->_registry.system_message_box.message_box);
                                        lv_anim_set_exec_cb(&anim, (lv_anim_exec_xcb_t)lv_obj_set_y);
                                        // 从当前位置移动到屏幕底部
                                        lv_anim_set_values(&anim, -((self->_width / 7) / 4), self->_registry.system_message_box.system_message_height);             // 屏幕底部
                                        lv_anim_set_duration(&anim, 300);
                                        lv_anim_set_delay(&anim, 0);
                                        lv_anim_set_path_cb(&anim, lv_anim_path_ease_in);

                                        lv_anim_set_completed_cb(&anim, [](lv_anim_t *anim)
                                        {
                                            lv_obj_t *message_box = (lv_obj_t *)anim->var;
                                            lv_obj_t *message_box_mask = lv_obj_get_parent(message_box);
                                            lv_obj_delete(message_box_mask);
                                        });

                                        lv_anim_start(&anim); 

                                        self->_registry.system_message_box.occupancy_flag = false;

                                        self->set_vibration();

                                        self->_edge_touch_flag = false;
                                    }
                                } }, LV_EVENT_ALL, this);

        // 创建向上弹出的动画
        lv_anim_t anim;
        lv_anim_init(&anim);
        lv_anim_set_var(&anim, _registry.system_message_box.message_box);
        lv_anim_set_exec_cb(&anim, (lv_anim_exec_xcb_t)lv_obj_set_y);
        lv_anim_set_values(&anim, _registry.system_message_box.system_message_height, -((_width / 7) / 4)); // 从下方移动到正常位置
        lv_anim_set_duration(&anim, 300);
        lv_anim_set_delay(&anim, 0);
        lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);

        lv_anim_start(&anim);

        _registry.system_message_box.occupancy_flag = true;
    }

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
    bool System::set_keyboard_group(lv_group_t *group)
    {
        // 查找类型为KEYPAD的输入设备
        lv_indev_t *kb_indev = nullptr;
        lv_indev_t *indev_iter = lv_indev_get_next(NULL);
        while (indev_iter)
        {
            if (lv_indev_get_type(indev_iter) == LV_INDEV_TYPE_KEYPAD)
            {
                kb_indev = indev_iter;
                break;
            }
            indev_iter = lv_indev_get_next(indev_iter);
        }
        if (kb_indev == nullptr)
        {
            return false;
        }

        lv_indev_set_group(kb_indev, group);
        return true;
    }
#endif
} // namespace Lvgl_Ui
