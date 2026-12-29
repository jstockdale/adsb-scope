/*
 * ui_cit.cpp — CIT hardware self-test screens (mechanically split from lvgl_ui.cpp).
 */
#include "ui_internal.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_mac.h"
#include "esp_flash.h"

namespace Lvgl_Ui
{
    System::Win_Cit_Test_Item System::_win_cit_test_item_list[] =
        {
            {"version information test", LV_SYMBOL_WARNING, 0xFFA500},
            {"touch test", LV_SYMBOL_REFRESH, 0x000000},
            {"screen color test", LV_SYMBOL_WARNING, 0xFFA500},
            {"vibration test", LV_SYMBOL_WARNING, 0xFFA500},
            {"speaker test", LV_SYMBOL_WARNING, 0xFFA500},
            {"microphone test", LV_SYMBOL_WARNING, 0xFFA500},
            {"imu test", LV_SYMBOL_WARNING, 0xFFA500},
            {"battery health test", LV_SYMBOL_WARNING, 0xFFA500},
            {"gps test", LV_SYMBOL_WARNING, 0xFFA500},
            {"ethernet test", LV_SYMBOL_WARNING, 0xFFA500},
            {"rtc test", LV_SYMBOL_WARNING, 0xFFA500},
            {"adsb test", LV_SYMBOL_WARNING, 0xFFA500},
// {"sleep test", LV_SYMBOL_WARNING, 0xFFA500},
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
            {"keyboard test", LV_SYMBOL_WARNING, 0xFFA500},
            {"nfc test", LV_SYMBOL_WARNING, 0xFFA500},
#endif
    };

    System::Device_Information System::_device_information_list[] =
        {
            {"chip model: ", ""},
            {"chip efuse mac:\n     ", ""},
            {"chip revision: ", ""},
            {"chip cores: ", ""},
            {"chip flash size: ", ""},
            {"chip flash features: ", ""},
            {"chip free heap size:\n     ", ""},
            {"espidf version:\n     ", ""},
            {"company: ", "lilygo"},
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
            {"board name: ", "t-display-p4"},
#elif defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
            {"board name: ", "t-display-p4-keyboard"},
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
            {"software name: ", "lvgl_9_ui"},

            {"screen type: ", "detecting..."},  // overridden at runtime in begin()

#if defined CONFIG_SCREEN_PIXEL_FORMAT_RGB565
            {"screen pixel format: ", "rgb565"},
#elif defined CONFIG_SCREEN_PIXEL_FORMAT_RGB888
            {"screen pixel format: ", "rgb888"},
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

#if defined CONFIG_CAMERA_TYPE_SC2336
            {"camera type: ", "sc2333"},
#elif defined CONFIG_CAMERA_TYPE_OV2710
            {"camera type: ", "ov2710"},
#elif defined CONFIG_CAMERA_TYPE_OV5645
            {"camera type: ", "ov5645"},
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

            {"firmware build date:\n     ", "202601211405"},
    };

    void System::add_event_cb_win_return_to_cit(lv_obj_t *obj)
    {
        lv_obj_add_event_cb(obj, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_GESTURE)
                                {
                                    lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());

                                    // 边缘检测以及左右滑动
                                    if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                    {
                                        self->set_vibration();
                                        self->init_win_cit();
                                        
                                        lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);

                                        self->_edge_touch_flag = false;
                                    }
                                } }, LV_EVENT_ALL, this);
    }

    void System::add_win_cit_test_item_pass_fail_button(lv_obj_t *parent)
    {
        // 创建一个容器来存放两个按键
        lv_obj_t *button_container = lv_obj_create(parent);
        lv_obj_set_size(button_container, _width, 140);
        lv_obj_align(button_container, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(button_container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(button_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(button_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建PASS按键
        lv_obj_t *pass_button = lv_button_create(button_container);
        lv_obj_set_size(pass_button, 200, 60);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_align(pass_button, LV_ALIGN_LEFT_MID, 10, 0);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_align(pass_button, LV_ALIGN_LEFT_MID, 150, 0);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_obj_set_style_radius(pass_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(pass_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *pass_label = lv_label_create(pass_button);
        lv_obj_set_style_text_font(pass_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(pass_label, "PASS");
        lv_obj_center(pass_label);

        lv_obj_add_event_cb(pass_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_OK;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0x008B45;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        // 创建FAIL按键
        lv_obj_t *fail_button = lv_button_create(button_container);
        lv_obj_set_size(fail_button, 200, 60);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_align(fail_button, LV_ALIGN_RIGHT_MID, -10, 0);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_align(fail_button, LV_ALIGN_RIGHT_MID, -150, 0);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_obj_set_style_radius(fail_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(fail_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *fail_label = lv_label_create(fail_button);
        lv_obj_set_style_text_font(fail_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(fail_label, "FAIL");
        lv_obj_center(fail_label);

        lv_obj_add_event_cb(fail_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_CLOSE;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0xEE2C2C;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);
    }

    void System::set_speaker_test(void)
    {
        if (_win_cit_speaker_test_callback != nullptr)
        {
            _win_cit_speaker_test_callback();
        }
    }

    void System::set_microphone_test(bool status)
    {
        if (_win_cit_microphone_test_callback != nullptr)
        {
            _win_cit_microphone_test_callback(status);
        }
    }

    void System::set_adc_to_dac_switch_status(bool status)
    {
        if (_win_cit_adc_to_dac_switch_callback != nullptr)
        {
            _win_cit_adc_to_dac_switch_callback(status);
        }
    }

    void System::set_imu_test(bool status)
    {
        if (_win_cit_imu_test_callback != nullptr)
        {
            _win_cit_imu_test_callback(status);
        }
    }

    void System::set_gps_test(bool status)
    {
        if (_win_cit_gps_test_callback != nullptr)
        {
            _win_cit_gps_test_callback(status);
        }
    }

    void System::set_ethernet_test(bool status)
    {
        if (_win_cit_ethernet_test_callback != nullptr)
        {
            _win_cit_ethernet_test_callback(status);
        }
    }

    void System::set_esp32c6_at_test(bool status)
    {
        if (_win_cit_esp32c6_at_test_callback != nullptr)
        {
            _win_cit_esp32c6_at_test_callback(status);
        }
    }

    // void System::start_sleep_test(Sleep_Mode mode)
    // {
    //     if (_device_start_sleep_test_callback != nullptr)
    //     {
    //         _device_start_sleep_test_callback(mode);
    //     }
    // }

    void System::init_win_cit(void)
    {
        // 主界面
        _registry.win.cit.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.root);
        lv_label_set_text(title_label, "CIT");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建列表
        lv_obj_t *list = lv_list_create(_registry.win.cit.root);
        lv_obj_set_size(list, _width, _height - 50 - 80);
        lv_obj_align(list, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_pad_left(list, 20, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(list, 20, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(list, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(list, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_radius(list, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);

        lv_obj_t *list_button[sizeof(_win_cit_test_item_list) / sizeof(Win_Cit_Test_Item)];
        for (uint16_t i = 0; i < sizeof(_win_cit_test_item_list) / sizeof(Win_Cit_Test_Item); i++)
        {
            list_button[i] = lv_list_add_button(list, _win_cit_test_item_list[i].symbol.c_str(), _win_cit_test_item_list[i].name.c_str());
            lv_obj_set_style_text_color(list_button[i], lv_color_hex(_win_cit_test_item_list[i].color), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
            lv_obj_set_style_text_font(list_button[i], &lv_font_montserrat_30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        }

        lv_obj_add_event_cb(list_button[0], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 0;

                                self->init_win_cit_version_information_test();

                                lv_screen_load_anim(self->_registry.win.cit.version_information_test, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[1], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 1;

                                self->init_win_cit_touch_test();

                                lv_screen_load_anim(self->_registry.win.cit.touch_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);
        lv_obj_add_event_cb(list_button[2], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 2;

                                self->init_win_cit_screen_color_test();

                                lv_screen_load_anim(self->_registry.win.cit.screen_color_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[3], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 3;

                                self->init_win_cit_vibration_test();

                                lv_screen_load_anim(self->_registry.win.cit.vibration_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[4], [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    switch (code)
                                    {
                                    case LV_EVENT_CLICKED:
                                    self->_registry.win.cit.current_test_item_index = 4;
    
                                    self->init_win_cit_speaker_test();
    
                                    lv_screen_load_anim(self->_registry.win.cit.speaker_test, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                    break;
                                    default:
                                    break;
                                    } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[5], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 5;

                                self->init_win_cit_microphone_test();

                                lv_screen_load_anim(self->_registry.win.cit.microphone_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[6], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 6;

                                self->init_win_cit_imu_test();

                                lv_screen_load_anim(self->_registry.win.cit.imu_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[7], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 7;

                                self->init_win_cit_battery_health_test();

                                lv_screen_load_anim(self->_registry.win.cit.battery_health_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[8], [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    switch (code)
                                    {
                                    case LV_EVENT_CLICKED:
                                    self->_registry.win.cit.current_test_item_index = 8;
    
                                    self->init_win_cit_gps_test();
    
                                    lv_screen_load_anim(self->_registry.win.cit.gps_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                    break;
                                    default:
                                    break;
                                    } }, LV_EVENT_ALL, this);
        lv_obj_add_event_cb(list_button[9], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 9;

                                self->init_win_cit_ethernet_test();

                                lv_screen_load_anim(self->_registry.win.cit.ethernet_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[10], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 10;

                                self->init_win_cit_rtc_test();

                                lv_screen_load_anim(self->_registry.win.cit.rtc_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[11], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 11;

                                self->init_win_cit_esp32c6_at_test();

                                lv_screen_load_anim(self->_registry.win.cit.esp32c6_at_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
        lv_obj_add_event_cb(list_button[12], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 12;

                                self->init_win_cit_keyboard_test();

                                lv_screen_load_anim(self->_registry.win.cit.keyboard_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(list_button[13], [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                self->_registry.win.cit.current_test_item_index = 13;

                                self->init_win_cit_nfc_test();

                                lv_screen_load_anim(self->_registry.win.cit.nfc_test.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);
#endif

        // lv_obj_add_event_cb(list_button[12], [](lv_event_t *e)
        //                     {
        //                         System *self = static_cast<System *>(lv_event_get_user_data(e));
        //                         lv_event_code_t code = lv_event_get_code(e);

        //                         switch (code)
        //                         {
        //                         case LV_EVENT_CLICKED:
        //                         self->_registry.win.cit.current_test_item_index = 12;

        //                         self->init_win_cit_sleep_test();

        //                         lv_screen_load_anim(self->_registry.win.cit.sleep_test, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
        //                         break;
        //                         default:
        //                         break;
        //                         } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(_registry.win.cit.root, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_GESTURE)
                                {
                                    lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());

                                    // 边缘检测以及左右滑动
                                    if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                    {
                                        self->set_vibration();
                                        self->return_home();

                                        self->_edge_touch_flag = false;
                                    }
                                } }, LV_EVENT_ALL, this);

        init_status_bar(_registry.win.cit.root);

        lv_obj_update_layout(_registry.win.cit.root);

        _current_win = Current_Win::CIT;
    }

    void System::init_win_cit_version_information_test(void)
    {
        _registry.win.cit.version_information_test = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.version_information_test, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.version_information_test, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.version_information_test, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.version_information_test);
        lv_label_set_text(title_label, "Version Information Test");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建列表
        lv_obj_t *list = lv_list_create(_registry.win.cit.version_information_test);
        lv_obj_set_size(list, _width, _height - 50 - 80 - 140);
        lv_obj_align(list, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_pad_left(list, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(list, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(list, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(list, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_radius(list, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);

        for (uint16_t i = 0; i < sizeof(_device_information_list) / sizeof(Device_Information); i++)
        {
            lv_obj_t *list_button = lv_list_add_button(list, NULL, (_device_information_list[i].name + _device_information_list[i].info).c_str());

            lv_obj_set_style_text_font(list_button, &lv_font_montserrat_28, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        }

        add_win_cit_test_item_pass_fail_button(_registry.win.cit.version_information_test);

        add_event_cb_win_return_to_cit(_registry.win.cit.version_information_test);

        init_status_bar(_registry.win.cit.version_information_test);

        lv_obj_update_layout(_registry.win.cit.version_information_test);
    }

    void System::init_win_cit_touch_test(void)
    {
        _registry.win.cit.touch_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.touch_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.touch_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.touch_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建画布并初始化调色板
        _registry.win.cit.touch_test.canvas = lv_canvas_create(_registry.win.cit.touch_test.root);
        lv_canvas_set_buffer(_registry.win.cit.touch_test.canvas, _lv_color_win_draw_buf.get(), _width, _height, LVGL_COLOR_FORMAT);
        lv_canvas_fill_bg(_registry.win.cit.touch_test.canvas, lv_color_hex(0xCCCCCC), LV_OPA_COVER);
        lv_obj_center(_registry.win.cit.touch_test.canvas);

        lv_canvas_init_layer(_registry.win.cit.touch_test.canvas, &_registry.win.cit.touch_test.layer);

        _registry.win.cit.touch_test.draw_x.clear();
        _registry.win.cit.touch_test.draw_y.clear();

        lv_obj_add_event_cb(_registry.win.cit.touch_test.root, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_PRESSING:
                                {
                                    lv_point_t point;
                                    lv_indev_get_point(lv_indev_active(), &point);

                                    // printf("touch x: %ld y: %ld\n", point.x, point.y);

                                    // 在画布上绘制点
                                    // lv_canvas_set_px(canvas, point.x, point.y, lv_palette_main(LV_PALETTE_RED), LV_OPA_COVER);

                                    // printf("touch finger: %d edge touch flag: %d\n", self->_touch_point.finger_count, self->_touch_point.edge_touch_flag);
                                    // for (uint8_t i = 0; i < self->_touch_point.info.size(); i++)
                                    // {
                                    //     printf("touch num [%d] x: %d y: %d p: %d\n", i + 1, self->_touch_point.info[i].x, self->_touch_point.info[i].y, self->_touch_point.info[i].pressure_value);
                                    // }

                                    // 将触摸数据格式化为字符串
                                    std::string touch_data = "touch data:\n";
                                    touch_data += "finger count: " + std::to_string(self->_touch_point.finger_count) + "\n";
                                    touch_data += "edge touch flag: " + std::to_string(self->_touch_point.edge_touch_flag) + "\n";

                                    for (uint8_t i = 0; i < self->_touch_point.info.size(); i++)
                                    {
                                        touch_data += "touch [" + std::to_string(i + 1) + "] x: " + std::to_string(self->_touch_point.info[i].x) +
                                                      " y: " + std::to_string(self->_touch_point.info[i].y) +
                                                      " p: " + std::to_string(self->_touch_point.info[i].pressure_value) + "\n";
                                    }
                                    // 更新触摸数据的标签
                                    lv_label_set_text(self->_registry.win.cit.touch_test.touch_data_label, touch_data.c_str());
                                    lv_obj_align(self->_registry.win.cit.touch_test.touch_data_label, LV_ALIGN_CENTER, 0, 0);

                                    self->_registry.win.cit.touch_test.draw_x.push_back(point.x);
                                    self->_registry.win.cit.touch_test.draw_y.push_back(point.y);

                                    if ((self->_registry.win.cit.touch_test.draw_x.size() >= 2) && (self->_registry.win.cit.touch_test.draw_y.size() >= 2))
                                    {
                                        lv_draw_line_dsc_t dsc;
                                        lv_draw_line_dsc_init(&dsc);
                                        dsc.color = lv_palette_main(LV_PALETTE_RED);
                                        dsc.width = 4;
                                        dsc.round_end = 1;
                                        dsc.round_start = 1;
                                        dsc.p1.x = self->_registry.win.cit.touch_test.draw_x[0];
                                        dsc.p1.y = self->_registry.win.cit.touch_test.draw_y[0];
                                        dsc.p2.x = self->_registry.win.cit.touch_test.draw_x[1];
                                        dsc.p2.y = self->_registry.win.cit.touch_test.draw_y[1];
                                        lv_draw_line(&self->_registry.win.cit.touch_test.layer, &dsc);

                                        lv_canvas_finish_layer(self->_registry.win.cit.touch_test.canvas, &self->_registry.win.cit.touch_test.layer);

                                        self->_registry.win.cit.touch_test.draw_x.erase(self->_registry.win.cit.touch_test.draw_x.begin());
                                        self->_registry.win.cit.touch_test.draw_y.erase(self->_registry.win.cit.touch_test.draw_y.begin());
                                    }
                                }
                                    break;

                                case LV_EVENT_RELEASED:
                                    self->_registry.win.cit.touch_test.draw_x.clear();
                                    self->_registry.win.cit.touch_test.draw_y.clear();
                                break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        // 创建一个标签用于显示触摸点数据
        _registry.win.cit.touch_test.touch_data_label = lv_label_create(_registry.win.cit.touch_test.root);
        lv_obj_set_style_text_color(_registry.win.cit.touch_test.touch_data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.touch_test.touch_data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.touch_test.touch_data_label, "touch data:");
        lv_obj_align(_registry.win.cit.touch_test.touch_data_label, LV_ALIGN_CENTER, 0, 0);

        add_event_cb_win_return_to_cit(_registry.win.cit.touch_test.root);

        init_status_bar(_registry.win.cit.touch_test.root);

        lv_obj_update_layout(_registry.win.cit.touch_test.root);

        _current_win = Current_Win::CIT_TOUCH_TEST;
    }

    void System::init_win_cit_screen_color_test(void)
    {
        // 主界面
        _registry.win.cit.screen_color_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.screen_color_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.screen_color_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.screen_color_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.screen_color_test.root);
        lv_label_set_text(title_label, "Screen Color");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.screen_color_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建START按键
        lv_obj_t *start_button = lv_button_create(container);
        lv_obj_set_size(start_button, 150, 80);
        lv_obj_align(start_button, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_set_style_radius(start_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(start_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影
        lv_obj_set_style_bg_color(start_button, lv_color_hex(0xFF6A6A), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align(start_button, LV_ALIGN_CENTER, 0, 0);

        lv_obj_t *start_label = lv_label_create(start_button);
        lv_obj_set_style_text_font(start_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(start_label, "START");
        lv_obj_center(start_label);

        lv_obj_add_event_cb(start_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:

                                    self->_registry.win.cit.screen_color_test.color_change_count = 0;

                                    self->init_win_cit_screen_color_test_start_color_test();

                                    lv_screen_load(self->_registry.win.cit.screen_color_test.start_color_test);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        add_win_cit_test_item_pass_fail_button(_registry.win.cit.screen_color_test.root);

        add_event_cb_win_return_to_cit(_registry.win.cit.screen_color_test.root);

        init_status_bar(_registry.win.cit.screen_color_test.root);

        lv_obj_update_layout(_registry.win.cit.screen_color_test.root);
    }

    void System::init_win_cit_screen_color_test_start_color_test(void)
    {
        // 主界面
        _registry.win.cit.screen_color_test.start_color_test = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.screen_color_test.start_color_test, lv_color_hex(0xFF0000), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.screen_color_test.start_color_test, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.screen_color_test.start_color_test, LV_SCROLLBAR_MODE_OFF);
        const uint32_t color_list[4] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF};
        lv_obj_add_event_cb(_registry.win.cit.screen_color_test.start_color_test, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->_registry.win.cit.screen_color_test.color_change_count++;

                                    switch (self->_registry.win.cit.screen_color_test.color_change_count)
                                    {
                                    case 1:
                                        lv_obj_set_style_bg_color(self->_registry.win.cit.screen_color_test.start_color_test, lv_color_hex(0x00FF00), (lv_style_selector_t)LV_PART_MAIN);
                                        break;
                                    case 2:
                                        lv_obj_set_style_bg_color(self->_registry.win.cit.screen_color_test.start_color_test, lv_color_hex(0x00FF00), (lv_style_selector_t)LV_PART_MAIN);
                                        break;
                                    case 3:
                                        lv_obj_set_style_bg_color(self->_registry.win.cit.screen_color_test.start_color_test, lv_color_hex(0x0000FF), (lv_style_selector_t)LV_PART_MAIN);
                                        break;
                                    case 4:
                                        lv_obj_set_style_bg_color(self->_registry.win.cit.screen_color_test.start_color_test, lv_color_hex(0xFFFFFF), (lv_style_selector_t)LV_PART_MAIN);
                                        break;
                                    case 5:
                                        self->init_win_cit_screen_color_test();

                                        lv_screen_load_anim(self->_registry.win.cit.screen_color_test.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;

                                    default:
                                        break;
                                    }


                                    break;
                                
                                default:
                                    break;
                                }

                                if (code == LV_EVENT_GESTURE)
                                {
                                lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());

                                // 边缘检测以及左右滑动
                                if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                {
                                    self->set_vibration();
                                    self->init_win_cit_screen_color_test();

                                    lv_screen_load_anim(self->_registry.win.cit.screen_color_test.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);

                                    self->_edge_touch_flag = false;
                                }
                                } }, LV_EVENT_ALL, this);

        lv_obj_update_layout(_registry.win.cit.screen_color_test.start_color_test);
    }

    void System::init_win_cit_vibration_test(void)
    {
        // 主界面
        _registry.win.cit.vibration_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.vibration_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.vibration_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.vibration_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.vibration_test.root);
        lv_label_set_text(title_label, "Vibration");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.vibration_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建一个标签用于显示振动数据
        _registry.win.cit.vibration_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.vibration_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.vibration_test.data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.vibration_test.data_label, "vibration data:");
        lv_obj_align(_registry.win.cit.vibration_test.data_label, LV_ALIGN_CENTER, 0, -50);

        // 创建START F0按键
        lv_obj_t *start_button = lv_button_create(container);
        lv_obj_set_size(start_button, 200, 80);
        lv_obj_align(start_button, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_set_style_radius(start_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(start_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影
        lv_obj_set_style_bg_color(start_button, lv_color_hex(0xFF6A6A), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align_to(start_button, _registry.win.cit.vibration_test.data_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 50);

        lv_obj_t *start_label = lv_label_create(start_button);
        lv_obj_set_style_text_font(start_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(start_label, "START F0");
        lv_obj_center(start_label);

        lv_obj_add_event_cb(start_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:

                                    self->set_vibration(-1);//启动振动F0校验
                                    
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        add_win_cit_test_item_pass_fail_button(_registry.win.cit.vibration_test.root);

        add_event_cb_win_return_to_cit(_registry.win.cit.vibration_test.root);

        init_status_bar(_registry.win.cit.vibration_test.root);

        lv_obj_update_layout(_registry.win.cit.vibration_test.root);

        _current_win = Current_Win::CIT_VIBRATION_TEST;
    }

    void System::init_win_cit_speaker_test(void)
    {
        // 主界面
        _registry.win.cit.speaker_test = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.speaker_test, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.speaker_test, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.speaker_test, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.speaker_test);
        lv_label_set_text(title_label, "Speaker");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.speaker_test);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建START按键
        lv_obj_t *start_button = lv_button_create(container);
        lv_obj_set_size(start_button, 250, 80);
        lv_obj_align(start_button, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_set_style_radius(start_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(start_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影
        lv_obj_set_style_bg_color(start_button, lv_color_hex(0xFF6A6A), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align(start_button, LV_ALIGN_CENTER, 0, 0);

        lv_obj_t *start_label = lv_label_create(start_button);
        lv_obj_set_style_text_font(start_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(start_label, "START PLAY");
        lv_obj_center(start_label);

        lv_obj_add_event_cb(start_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_speaker_test();

                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        add_win_cit_test_item_pass_fail_button(_registry.win.cit.speaker_test);

        add_event_cb_win_return_to_cit(_registry.win.cit.speaker_test);

        init_status_bar(_registry.win.cit.speaker_test);

        lv_obj_update_layout(_registry.win.cit.speaker_test);
    }

    void System::init_win_cit_microphone_test(void)
    {
        // 主界面
        _registry.win.cit.microphone_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.microphone_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.microphone_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.microphone_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.microphone_test.root);
        lv_label_set_text(title_label, "Microphone");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.microphone_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建音量圆盘
        _registry.win.cit.microphone_test.scale_line = lv_scale_create(container);
        lv_obj_set_size(_registry.win.cit.microphone_test.scale_line, 400, 400);
        lv_scale_set_mode(_registry.win.cit.microphone_test.scale_line, LV_SCALE_MODE_ROUND_INNER);
        lv_obj_set_style_bg_opa(_registry.win.cit.microphone_test.scale_line, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(_registry.win.cit.microphone_test.scale_line, lv_color_white(), 0);
        lv_obj_set_style_radius(_registry.win.cit.microphone_test.scale_line, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_clip_corner(_registry.win.cit.microphone_test.scale_line, true, 0);
        lv_obj_align(_registry.win.cit.microphone_test.scale_line, LV_ALIGN_TOP_MID, 0, 100);

        lv_scale_set_label_show(_registry.win.cit.microphone_test.scale_line, true);
        lv_scale_set_total_tick_count(_registry.win.cit.microphone_test.scale_line, 51);
        lv_scale_set_major_tick_every(_registry.win.cit.microphone_test.scale_line, 5);

        lv_obj_set_style_length(_registry.win.cit.microphone_test.scale_line, 5, LV_PART_ITEMS);
        lv_obj_set_style_length(_registry.win.cit.microphone_test.scale_line, 10, LV_PART_INDICATOR);
        lv_scale_set_range(_registry.win.cit.microphone_test.scale_line, 0, 100);

        lv_scale_set_angle_range(_registry.win.cit.microphone_test.scale_line, 270);
        lv_scale_set_rotation(_registry.win.cit.microphone_test.scale_line, 135);

        _registry.win.cit.microphone_test.needle_line = lv_line_create(_registry.win.cit.microphone_test.scale_line);
        lv_obj_set_style_line_width(_registry.win.cit.microphone_test.needle_line, 3, (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_style_line_rounded(_registry.win.cit.microphone_test.needle_line, true, (lv_style_selector_t)LV_PART_MAIN);

        lv_scale_set_line_needle_value(_registry.win.cit.microphone_test.scale_line, _registry.win.cit.microphone_test.needle_line, 150, 0);

        // 创建一个标签用于显示麦克风数据
        _registry.win.cit.microphone_test.data.label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.microphone_test.data.label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.microphone_test.data.label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.microphone_test.data.label, "microphone data:");
        lv_obj_align(_registry.win.cit.microphone_test.data.label, LV_ALIGN_TOP_MID, 0, 500);

        lv_obj_t *adc_to_dac_label = lv_label_create(container);
        lv_label_set_text(adc_to_dac_label, "adc -> dac");
        lv_obj_set_style_text_font(adc_to_dac_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_color(adc_to_dac_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align_to(adc_to_dac_label, _registry.win.cit.microphone_test.data.label, LV_ALIGN_OUT_BOTTOM_MID, 0, 50);

        _registry.win.cit.microphone_test.adc_to_dac_switch = lv_switch_create(container);
        lv_obj_set_size(_registry.win.cit.microphone_test.adc_to_dac_switch, 90, 50);
        lv_obj_align_to(_registry.win.cit.microphone_test.adc_to_dac_switch, adc_to_dac_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);

        if (_registry.win.cit.microphone_test.adc_to_dac_switch_status == true)
        {
            lv_obj_add_state(_registry.win.cit.microphone_test.adc_to_dac_switch, LV_STATE_CHECKED);

            set_adc_to_dac_switch_status(true);
        }
        else
        {
            lv_obj_remove_state(_registry.win.cit.microphone_test.adc_to_dac_switch, LV_STATE_CHECKED);

            set_adc_to_dac_switch_status(false);
        }

        lv_obj_add_event_cb(_registry.win.cit.microphone_test.adc_to_dac_switch, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                self->_registry.win.cit.microphone_test.adc_to_dac_switch_status = lv_obj_has_state(self->_registry.win.cit.microphone_test.adc_to_dac_switch, LV_STATE_CHECKED);

                                if (self->_registry.win.cit.microphone_test.adc_to_dac_switch_status == true)
                                {
                                    self->set_adc_to_dac_switch_status(true);
                                }
                                else
                                {
                                    self->set_adc_to_dac_switch_status(false);
                                } }, LV_EVENT_VALUE_CHANGED, this);

        // 创建一个容器来存放两个按键
        lv_obj_t *button_container = lv_obj_create(_registry.win.cit.microphone_test.root);
        lv_obj_set_size(button_container, _width, 140);
        lv_obj_align(button_container, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(button_container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(button_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(button_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建PASS按键
        lv_obj_t *pass_button = lv_button_create(button_container);
        lv_obj_set_size(pass_button, 200, 60);
        lv_obj_align(pass_button, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_set_style_radius(pass_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(pass_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *pass_label = lv_label_create(pass_button);
        lv_obj_set_style_text_font(pass_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(pass_label, "PASS");
        lv_obj_center(pass_label);

        lv_obj_add_event_cb(pass_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_microphone_test(false);
                                    self->set_adc_to_dac_switch_status(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_OK;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0x008B45;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        // 创建FAIL按键
        lv_obj_t *fail_button = lv_button_create(button_container);
        lv_obj_set_size(fail_button, 200, 60);
        lv_obj_align(fail_button, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_set_style_radius(fail_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(fail_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *fail_label = lv_label_create(fail_button);
        lv_obj_set_style_text_font(fail_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(fail_label, "FAIL");
        lv_obj_center(fail_label);

        lv_obj_add_event_cb(fail_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_microphone_test(false);
                                    self->set_adc_to_dac_switch_status(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_CLOSE;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0xEE2C2C;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(_registry.win.cit.microphone_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {
                                            self->set_microphone_test(false);
                                            self->set_adc_to_dac_switch_status(false);
                                            
                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        init_status_bar(_registry.win.cit.microphone_test.root);

        lv_obj_update_layout(_registry.win.cit.microphone_test.root);

        set_microphone_test(true);
    }

    void System::init_win_cit_imu_test(void)
    {
        // 主界面
        _registry.win.cit.imu_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.imu_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.imu_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.imu_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.imu_test.root);
        lv_label_set_text(title_label, "Imu");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.imu_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建一个标签用于显示触摸点数据
        _registry.win.cit.imu_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.imu_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.imu_test.data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.imu_test.data_label, "imu data:");
        lv_obj_align(_registry.win.cit.imu_test.data_label, LV_ALIGN_CENTER, 0, 0);

        // 创建一个容器来存放两个按键
        lv_obj_t *button_container = lv_obj_create(_registry.win.cit.imu_test.root);
        lv_obj_set_size(button_container, _width, 140);
        lv_obj_align(button_container, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(button_container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(button_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(button_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建PASS按键
        lv_obj_t *pass_button = lv_button_create(button_container);
        lv_obj_set_size(pass_button, 200, 60);
        lv_obj_align(pass_button, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_set_style_radius(pass_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(pass_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *pass_label = lv_label_create(pass_button);
        lv_obj_set_style_text_font(pass_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(pass_label, "PASS");
        lv_obj_center(pass_label);

        lv_obj_add_event_cb(pass_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_imu_test(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_OK;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0x008B45;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        // 创建FAIL按键
        lv_obj_t *fail_button = lv_button_create(button_container);
        lv_obj_set_size(fail_button, 200, 60);
        lv_obj_align(fail_button, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_set_style_radius(fail_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(fail_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *fail_label = lv_label_create(fail_button);
        lv_obj_set_style_text_font(fail_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(fail_label, "FAIL");
        lv_obj_center(fail_label);

        lv_obj_add_event_cb(fail_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_imu_test(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_CLOSE;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0xEE2C2C;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(_registry.win.cit.imu_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {
                                            self->set_imu_test(false);
                                            
                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        init_status_bar(_registry.win.cit.imu_test.root);

        lv_obj_update_layout(_registry.win.cit.imu_test.root);

        set_imu_test(true);
    }

    void System::init_win_cit_battery_health_test(void)
    {
        // 主界面
        _registry.win.cit.battery_health_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.battery_health_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.battery_health_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.battery_health_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.battery_health_test.root);
        lv_label_set_text(title_label, "Battery Health");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.battery_health_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(container, LV_SCROLLBAR_MODE_ACTIVE);

        // 创建一个标签用于显示电池健康数据
        _registry.win.cit.battery_health_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.battery_health_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.battery_health_test.data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.battery_health_test.data_label, "battery health data:");
        lv_obj_align(_registry.win.cit.battery_health_test.data_label, LV_ALIGN_CENTER, 0, 0);

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD

        _registry.win.cit.battery_health_test.otg_label = lv_label_create(container);
        lv_label_set_text(_registry.win.cit.battery_health_test.otg_label, "OTG");
        lv_obj_set_style_text_font(_registry.win.cit.battery_health_test.otg_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_color(_registry.win.cit.battery_health_test.otg_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.cit.battery_health_test.otg_label, _registry.win.cit.battery_health_test.data_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);

        _registry.win.cit.battery_health_test.otg_switch = lv_switch_create(container);
        lv_obj_set_size(_registry.win.cit.battery_health_test.otg_switch, 90, 50);
        lv_obj_align_to(_registry.win.cit.battery_health_test.otg_switch, _registry.win.cit.battery_health_test.otg_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);

        if (_registry.win.cit.battery_health_test.otg_switch_status == true)
        {
            lv_obj_add_state(_registry.win.cit.battery_health_test.otg_switch, LV_STATE_CHECKED);

            set_otg_switch_status(true);
        }
        else
        {
            lv_obj_remove_state(_registry.win.cit.battery_health_test.otg_switch, LV_STATE_CHECKED);

            set_otg_switch_status(false);
        }

        lv_obj_add_flag(_registry.win.cit.battery_health_test.otg_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(_registry.win.cit.battery_health_test.otg_switch, LV_OBJ_FLAG_HIDDEN);

        lv_obj_add_event_cb(_registry.win.cit.battery_health_test.otg_switch, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                self->_registry.win.cit.battery_health_test.otg_switch_status = lv_obj_has_state(self->_registry.win.cit.battery_health_test.otg_switch, LV_STATE_CHECKED);

                                if (self->_registry.win.cit.battery_health_test.otg_switch_status == true)
                                {
                                    self->set_otg_switch_status(true);
                                }
                                else
                                {
                                    self->set_otg_switch_status(false);
                                } }, LV_EVENT_VALUE_CHANGED, this);

#endif

        lv_obj_add_event_cb(_registry.win.cit.battery_health_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {
                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        add_win_cit_test_item_pass_fail_button(_registry.win.cit.battery_health_test.root);

        init_status_bar(_registry.win.cit.battery_health_test.root);

        lv_obj_update_layout(_registry.win.cit.battery_health_test.root);

        _current_win = Current_Win::CIT_BATTERY_HEALTH_TEST;
    }

    void System::init_win_cit_gps_test(void)
    {
        // 主界面
        _registry.win.cit.gps_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.gps_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.gps_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.gps_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.gps_test.root);
        lv_label_set_text(title_label, "Gps");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.gps_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(container, LV_SCROLLBAR_MODE_ACTIVE);

        // 创建一个标签用于显示电池健康数据
        _registry.win.cit.gps_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.gps_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.gps_test.data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.gps_test.data_label, "gps data:");
        lv_obj_align(_registry.win.cit.gps_test.data_label, LV_ALIGN_CENTER, 0, 0);

        // 创建一个容器来存放两个按键
        lv_obj_t *button_container = lv_obj_create(_registry.win.cit.gps_test.root);
        lv_obj_set_size(button_container, _width, 140);
        lv_obj_align(button_container, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(button_container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(button_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(button_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建PASS按键
        lv_obj_t *pass_button = lv_button_create(button_container);
        lv_obj_set_size(pass_button, 200, 60);
        lv_obj_align(pass_button, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_set_style_radius(pass_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(pass_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *pass_label = lv_label_create(pass_button);
        lv_obj_set_style_text_font(pass_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(pass_label, "PASS");
        lv_obj_center(pass_label);

        lv_obj_add_event_cb(pass_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_gps_test(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_OK;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0x008B45;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        // 创建FAIL按键
        lv_obj_t *fail_button = lv_button_create(button_container);
        lv_obj_set_size(fail_button, 200, 60);
        lv_obj_align(fail_button, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_set_style_radius(fail_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(fail_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *fail_label = lv_label_create(fail_button);
        lv_obj_set_style_text_font(fail_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(fail_label, "FAIL");
        lv_obj_center(fail_label);

        lv_obj_add_event_cb(fail_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_gps_test(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_CLOSE;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0xEE2C2C;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(_registry.win.cit.gps_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {
                                            self->set_gps_test(false);
                                            
                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        init_status_bar(_registry.win.cit.gps_test.root);

        lv_obj_update_layout(_registry.win.cit.gps_test.root);

        set_gps_test(true);
    }

    void System::init_win_cit_ethernet_test(void)
    {
        // 主界面
        _registry.win.cit.ethernet_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.ethernet_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.ethernet_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.ethernet_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.ethernet_test.root);
        lv_label_set_text(title_label, "Ethernet");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.ethernet_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(container, LV_SCROLLBAR_MODE_ACTIVE);

        // 创建一个标签用于显示电池健康数据
        _registry.win.cit.ethernet_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.ethernet_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.ethernet_test.data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.ethernet_test.data_label, "ethernet data:");
        lv_obj_align(_registry.win.cit.ethernet_test.data_label, LV_ALIGN_CENTER, 0, 0);

        // 创建一个容器来存放两个按键
        lv_obj_t *button_container = lv_obj_create(_registry.win.cit.ethernet_test.root);
        lv_obj_set_size(button_container, _width, 140);
        lv_obj_align(button_container, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(button_container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(button_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(button_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建PASS按键
        lv_obj_t *pass_button = lv_button_create(button_container);
        lv_obj_set_size(pass_button, 200, 60);
        lv_obj_align(pass_button, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_set_style_radius(pass_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(pass_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *pass_label = lv_label_create(pass_button);
        lv_obj_set_style_text_font(pass_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(pass_label, "PASS");
        lv_obj_center(pass_label);

        lv_obj_add_event_cb(pass_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_ethernet_test(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_OK;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0x008B45;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        // 创建FAIL按键
        lv_obj_t *fail_button = lv_button_create(button_container);
        lv_obj_set_size(fail_button, 200, 60);
        lv_obj_align(fail_button, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_set_style_radius(fail_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(fail_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *fail_label = lv_label_create(fail_button);
        lv_obj_set_style_text_font(fail_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(fail_label, "FAIL");
        lv_obj_center(fail_label);

        lv_obj_add_event_cb(fail_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_ethernet_test(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_CLOSE;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0xEE2C2C;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(_registry.win.cit.ethernet_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {
                                            self->set_ethernet_test(false);
                                            
                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        init_status_bar(_registry.win.cit.ethernet_test.root);

        lv_obj_update_layout(_registry.win.cit.ethernet_test.root);

        set_ethernet_test(true);
    }

    void System::init_win_cit_rtc_test(void)
    {
        // 主界面
        _registry.win.cit.rtc_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.rtc_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.rtc_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.rtc_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.rtc_test.root);
        lv_label_set_text(title_label, "Rtc");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.rtc_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(container, LV_SCROLLBAR_MODE_ACTIVE);

        // 创建一个标签用于显示电池健康数据
        _registry.win.cit.rtc_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.rtc_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.rtc_test.data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.rtc_test.data_label, "rtc data:");
        lv_obj_align(_registry.win.cit.rtc_test.data_label, LV_ALIGN_CENTER, 0, 0);

        lv_obj_add_event_cb(_registry.win.cit.rtc_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {
                                            
                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        add_win_cit_test_item_pass_fail_button(_registry.win.cit.rtc_test.root);

        init_status_bar(_registry.win.cit.rtc_test.root);

        lv_obj_update_layout(_registry.win.cit.rtc_test.root);

        _current_win = Current_Win::CIT_RTC_TEST;
    }

    void System::init_win_cit_esp32c6_at_test(void)
    {
        // 主界面
        _registry.win.cit.esp32c6_at_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.esp32c6_at_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.esp32c6_at_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.esp32c6_at_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.esp32c6_at_test.root);
        lv_label_set_text(title_label, "ADS-B");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.esp32c6_at_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(container, LV_SCROLLBAR_MODE_ACTIVE);

        // 创建一个标签用于显示电池健康数据
        _registry.win.cit.esp32c6_at_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.esp32c6_at_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.esp32c6_at_test.data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.esp32c6_at_test.data_label, "ADS-B receiver status:");
        lv_obj_align(_registry.win.cit.esp32c6_at_test.data_label, LV_ALIGN_CENTER, 0, 0);

        // 创建一个容器来存放两个按键
        lv_obj_t *button_container = lv_obj_create(_registry.win.cit.esp32c6_at_test.root);
        lv_obj_set_size(button_container, _width, 140);
        lv_obj_align(button_container, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(button_container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(button_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(button_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建PASS按键
        lv_obj_t *pass_button = lv_button_create(button_container);
        lv_obj_set_size(pass_button, 200, 60);
        lv_obj_align(pass_button, LV_ALIGN_LEFT_MID, 10, 0);
        lv_obj_set_style_radius(pass_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(pass_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *pass_label = lv_label_create(pass_button);
        lv_obj_set_style_text_font(pass_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(pass_label, "PASS");
        lv_obj_center(pass_label);

        lv_obj_add_event_cb(pass_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_esp32c6_at_test(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_OK;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0x008B45;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        // 创建FAIL按键
        lv_obj_t *fail_button = lv_button_create(button_container);
        lv_obj_set_size(fail_button, 200, 60);
        lv_obj_align(fail_button, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_set_style_radius(fail_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(fail_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影

        lv_obj_t *fail_label = lv_label_create(fail_button);
        lv_obj_set_style_text_font(fail_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(fail_label, "FAIL");
        lv_obj_center(fail_label);

        lv_obj_add_event_cb(fail_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_esp32c6_at_test(false);

                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].symbol = LV_SYMBOL_CLOSE;
                                    _win_cit_test_item_list[self->_registry.win.cit.current_test_item_index].color = 0xEE2C2C;

                                    self->init_win_cit();

                                    lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                    break;
                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        lv_obj_add_event_cb(_registry.win.cit.esp32c6_at_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {
                                            self->set_esp32c6_at_test(false);
                                            
                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        init_status_bar(_registry.win.cit.esp32c6_at_test.root);

        lv_obj_update_layout(_registry.win.cit.esp32c6_at_test.root);

        set_esp32c6_at_test(true);
    }

    // void System::init_win_cit_sleep_test(void)
    // {
    //     // 主界面
    //     _registry.win.cit.sleep_test = lv_obj_create(NULL);
    //     lv_obj_set_style_bg_color(_registry.win.cit.sleep_test, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
    //     lv_obj_set_size(_registry.win.cit.sleep_test, _width, _height);
    //     lv_obj_set_scrollbar_mode(_registry.win.cit.sleep_test, LV_SCROLLBAR_MODE_OFF);

    //     // 创建标题
    //     lv_obj_t *title_label = lv_label_create(_registry.win.cit.sleep_test);
    //     lv_label_set_text(title_label, "Sleep");
    //     lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_obj_set_size(title_label, _width - 100, 40);
    //     lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

    //     // 创建容器
    //     lv_obj_t *container = lv_obj_create(_registry.win.cit.sleep_test);
    //     lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
    //     lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
    //     lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
    //     lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

    //     // 创建NORMAL_SLEEP按键
    //     lv_obj_t *light_sleep_button = lv_button_create(container);
    //     lv_obj_set_size(light_sleep_button, 250, 80);
    //     lv_obj_align(light_sleep_button, LV_ALIGN_RIGHT_MID, -10, 0);
    //     lv_obj_set_style_radius(light_sleep_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_obj_set_style_shadow_width(light_sleep_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影
    //     lv_obj_set_style_bg_color(light_sleep_button, lv_color_hex(0xFF6A6A), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_obj_align(light_sleep_button, LV_ALIGN_CENTER, 0, -50);

    //     lv_obj_t *light_sleep_label = lv_label_create(light_sleep_button);
    //     lv_obj_set_style_text_font(light_sleep_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_label_set_text(light_sleep_label, "NORMAL SLEEP");
    //     lv_obj_center(light_sleep_label);

    //     lv_obj_add_event_cb(light_sleep_button, [](lv_event_t *e)
    //                         {
    //                             System *self = static_cast<System *>(lv_event_get_user_data(e));
    //                             lv_event_code_t code = lv_event_get_code(e);

    //                             switch (code)
    //                             {
    //                             case LV_EVENT_CLICKED:

    //                                 break;
    //                             default:
    //                                 break;
    //                             } }, LV_EVENT_ALL, this);

    //     // 创建LIGHT_SLEEP按键
    //     lv_obj_t *deep_sleep_button = lv_button_create(container);
    //     lv_obj_set_size(deep_sleep_button, 250, 80);
    //     lv_obj_align(deep_sleep_button, LV_ALIGN_RIGHT_MID, -10, 0);
    //     lv_obj_set_style_radius(deep_sleep_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_obj_set_style_shadow_width(deep_sleep_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 移除阴影
    //     lv_obj_set_style_bg_color(deep_sleep_button, lv_color_hex(0xFF6A6A), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_obj_align(deep_sleep_button, LV_ALIGN_CENTER, 0, 50);

    //     lv_obj_t *deep_sleep_label = lv_label_create(deep_sleep_button);
    //     lv_obj_set_style_text_font(deep_sleep_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
    //     lv_label_set_text(deep_sleep_label, "LIGHT SLEEP");
    //     lv_obj_center(deep_sleep_label);

    //     lv_obj_add_event_cb(deep_sleep_button, [](lv_event_t *e)
    //                         {
    //                             System *self = static_cast<System *>(lv_event_get_user_data(e));
    //                             lv_event_code_t code = lv_event_get_code(e);

    //                             switch (code)
    //                             {
    //                             case LV_EVENT_CLICKED:
    //                             self->start_sleep_test(Sleep_Mode::LIGHT_SLEEP);

    //                                 break;
    //                             default:
    //                                 break;
    //                             } }, LV_EVENT_ALL, this);

    //     add_win_cit_test_item_pass_fail_button(_registry.win.cit.sleep_test);

    //     add_event_cb_win_return_to_cit(_registry.win.cit.sleep_test);

    //     init_status_bar(_registry.win.cit.sleep_test);

    //     lv_obj_update_layout(_registry.win.cit.sleep_test);
    // }

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
    void System::init_win_cit_keyboard_test(void)
    {
        // 主界面
        _registry.win.cit.keyboard_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.keyboard_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.keyboard_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.keyboard_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.keyboard_test.root);
        lv_label_set_text(title_label, "Keyboard");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.keyboard_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建一个标签用于显示键盘数据
        _registry.win.cit.keyboard_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.keyboard_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.keyboard_test.data_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.keyboard_test.data_label, "null");
        lv_obj_align(_registry.win.cit.keyboard_test.data_label, LV_ALIGN_TOP_LEFT, 0, 0);

        // 创建一个半透明文本框
        lv_obj_t *textarea = lv_textarea_create(container);
        lv_obj_set_width(textarea, 600);
        lv_obj_set_height(textarea, 200);
        lv_obj_set_style_text_font(textarea, &lv_font_montserrat_24, 0);
        lv_obj_center(textarea);

        lv_group_remove_all_objs(_registry.keyboard_group);
        lv_group_add_obj(_registry.keyboard_group, textarea);

        lv_obj_add_event_cb(_registry.win.cit.keyboard_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {
                                            lv_group_remove_all_objs(self->_registry.keyboard_group);
                                            
                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        add_win_cit_test_item_pass_fail_button(_registry.win.cit.keyboard_test.root);

        add_event_cb_win_return_to_cit(_registry.win.cit.keyboard_test.root);

        init_status_bar(_registry.win.cit.keyboard_test.root);

        lv_obj_update_layout(_registry.win.cit.keyboard_test.root);

        _current_win = Current_Win::CIT_KEYBOARD_TEST;
    }

    void System::set_nfc_test(bool status)
    {
        if (_win_cit_nfc_test_callback != nullptr)
        {
            _win_cit_nfc_test_callback(status);
        }
    }

    void System::init_win_cit_nfc_test(void)
    {
        // 主界面
        _registry.win.cit.nfc_test.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.cit.nfc_test.root, lv_color_hex(0xFF7F58), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.cit.nfc_test.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.cit.nfc_test.root, LV_SCROLLBAR_MODE_OFF);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.cit.nfc_test.root);
        lv_label_set_text(title_label, "Nfc");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 100, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20, 10 + 50);

        // 创建容器
        lv_obj_t *container = lv_obj_create(_registry.win.cit.nfc_test.root);
        lv_obj_set_size(container, _width, _height - 50 - 80 - 140);
        lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 50 + 80);
        lv_obj_set_style_bg_color(container, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为白色
        lv_obj_set_style_radius(container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框

        // 创建一个标签用于显示nfc数据
        _registry.win.cit.nfc_test.data_label = lv_label_create(container);
        lv_obj_set_style_text_color(_registry.win.cit.nfc_test.data_label, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.cit.nfc_test.data_label, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_label_set_text(_registry.win.cit.nfc_test.data_label, "1. Tap a tag to read its content");
        lv_obj_align(_registry.win.cit.nfc_test.data_label, LV_ALIGN_CENTER, 0, 0);

        lv_obj_add_event_cb(_registry.win.cit.nfc_test.root, [](lv_event_t *e)
                            {
                                    System *self = static_cast<System *>(lv_event_get_user_data(e));
                                    lv_event_code_t code = lv_event_get_code(e);
    
                                    if (code == LV_EVENT_GESTURE)
                                    {
                                        lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());
    
                                        // 边缘检测以及左右滑动
                                        if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                        {   
                                            self->set_nfc_test(false);

                                            self->set_vibration();
                                            self->init_win_cit();
                                            
                                            lv_screen_load_anim(self->_registry.win.cit.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
    
                                            self->_edge_touch_flag = false;
                                        }
                                    } }, LV_EVENT_ALL, this);

        add_win_cit_test_item_pass_fail_button(_registry.win.cit.nfc_test.root);

        add_event_cb_win_return_to_cit(_registry.win.cit.nfc_test.root);

        init_status_bar(_registry.win.cit.nfc_test.root);

        lv_obj_update_layout(_registry.win.cit.nfc_test.root);

        _current_win = Current_Win::CIT_NFC_TEST;

        set_nfc_test(true);
    }

    void System::set_otg_switch_status(bool status)
    {
        if (_win_cit_otg_switch_callback != nullptr)
        {
            _win_cit_otg_switch_callback(status);
        }
    }

#endif
} // namespace Lvgl_Ui
