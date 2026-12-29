/*
 * ui_rf.cpp — Legacy RF demo screens (mechanically split from lvgl_ui.cpp; slated for removal in S2c).
 */
#include "ui_internal.h"

namespace Lvgl_Ui
{
    void System::init_win_rf(void)
    {
        // 主界面
        _registry.win.rf.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.rf.root, lv_color_hex(0xA69CDB), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.rf.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.rf.root, LV_SCROLLBAR_MODE_OFF);

        // 添加 symbol list 图标
        lv_obj_t *symbol_icon = lv_label_create(_registry.win.rf.root);
        lv_label_set_text(symbol_icon, LV_SYMBOL_LIST);
        lv_obj_set_style_text_color(symbol_icon, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(symbol_icon, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align(symbol_icon, LV_ALIGN_TOP_RIGHT, -30, 15 + 50);

        // 设置标签为可点击
        lv_obj_add_flag(symbol_icon, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_add_event_cb(symbol_icon, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->set_rf_status_callback(false);
                                    self->init_win_rf_setings();

                                    lv_screen_load_anim(self->_registry.win.rf.setings.root, LV_SCR_LOAD_ANIM_MOVE_LEFT, 100, 0, true);
                                break;
                                default:
                                break;
                                } }, LV_EVENT_ALL, this);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.rf.root);
        lv_label_set_text(title_label, "Rf");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 300, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 30, 10 + 50);

        // 创建发送框容器
        _registry.win.rf.send_box_container = lv_obj_create(_registry.win.rf.root);
        lv_obj_set_size(_registry.win.rf.send_box_container, _width, 100);
        lv_obj_align(_registry.win.rf.send_box_container, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(_registry.win.rf.send_box_container, lv_color_hex(0xEEE9E9), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为灰色
        lv_obj_set_style_radius(_registry.win.rf.send_box_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(_registry.win.rf.send_box_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_remove_flag(_registry.win.rf.send_box_container, LV_OBJ_FLAG_SCROLLABLE);                          // 禁止滚动
        lv_obj_remove_flag(_registry.win.rf.send_box_container, LV_OBJ_FLAG_CLICKABLE);                           // 禁止触摸

        _registry.win.rf.chat_textarea = lv_textarea_create(_registry.win.rf.send_box_container);
        lv_textarea_set_one_line(_registry.win.rf.chat_textarea, true);
        lv_textarea_set_password_mode(_registry.win.rf.chat_textarea, false);
        lv_obj_set_style_pad_top(_registry.win.rf.chat_textarea, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.chat_textarea, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.chat_textarea, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.chat_textarea, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        // 设置初始内容为_registry.win.rf.chat_textarea_data
        lv_textarea_set_text(_registry.win.rf.chat_textarea, _registry.win.rf.chat_textarea_data.c_str());
        lv_obj_set_style_text_font(_registry.win.rf.chat_textarea, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.chat_textarea, _width - 20 - 150);
        lv_obj_align(_registry.win.rf.chat_textarea, LV_ALIGN_BOTTOM_LEFT, -20, 20); // 调整位置到底部往上一点点

        lv_obj_t *send_button = lv_button_create(_registry.win.rf.send_box_container);
        lv_obj_set_size(send_button, 120, 55);
        lv_obj_align_to(send_button, _registry.win.rf.chat_textarea, LV_ALIGN_OUT_RIGHT_MID, 15, 0);
        lv_obj_set_style_radius(send_button, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(send_button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_t *label = lv_label_create(send_button);
        lv_label_set_text(label, "send");
        lv_obj_set_style_text_font(label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(label);

        lv_obj_add_event_cb(send_button, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED)
                                {
                                // 获取当前输入框内容
                                std::string text = lv_textarea_get_text(self->_registry.win.rf.chat_textarea);

                                    //如果消息不为空
                                    if (!text.empty())
                                    {
                                        char buffer_time[15];
                                        snprintf(buffer_time, sizeof(buffer_time), "%02d:%02d:%02d", self->_time.hour , self-> _time.minute , self->_time.second);
        
                                        Win_Rf_Chat_Message wlcm =
                                        {
                                            .direction = Chat_Message_Direction::SEND,
                                            .time = buffer_time,
                                            .data = text,
                                        };
                                        self->_registry.win.rf.chat_message_data.push_back(wlcm);

                                        // 清空输入框
                                        lv_textarea_set_text(self->_registry.win.rf.chat_textarea, "");

                                        // 更新聊天容器
                                        self->win_rf_chat_message_data_update(self->_registry.win.rf.chat_message_data);

                                        //发送数据
                                        self->set_rf_send_data_callback(text);
                                    }
                                } }, LV_EVENT_ALL, this);

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
        create_keyboard(_registry.win.rf.root);

        lv_keyboard_set_textarea(_registry.keyboard, _registry.win.rf.chat_textarea);
        lv_textarea_set_accepted_chars(_registry.win.rf.chat_textarea, DEFAULT_KEYBOARD_ALLOWED_CHARS); // 只允许默认字符输入
#endif

        lv_obj_add_event_cb(_registry.win.rf.chat_textarea, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);
                                lv_obj_t *textarea = lv_event_get_target_obj(e);

                                switch (code)
                                {
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
                                case LV_EVENT_FOCUSED:
                                        lv_keyboard_set_textarea(self->_registry.keyboard, textarea);
                                        lv_textarea_set_accepted_chars(textarea, DEFAULT_KEYBOARD_ALLOWED_CHARS); // 只允许默认字符输入
                                        lv_obj_remove_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 显示键盘
                                        lv_obj_align(self->_registry.keyboard, LV_ALIGN_BOTTOM_MID, 0, 0); // 对齐到屏幕底部

                                        // 调整聊天框的大小
                                        lv_obj_set_size(self->_registry.win.rf.chat_message_container, self->_width, self->_height - 100 - 130 - lv_obj_get_height(self->_registry.keyboard));

                                        // 调整容器位置
                                        lv_obj_align_to(self->_registry.win.rf.send_box_container, self->_registry.keyboard, LV_ALIGN_OUT_TOP_MID, 0, 0);
                                        lv_obj_align_to(self->_registry.win.rf.chat_message_container, self->_registry.win.rf.send_box_container, LV_ALIGN_OUT_TOP_MID, 0, 0);
                                    break;
#elif defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
                                case LV_EVENT_PRESSED:
                                    lv_group_remove_all_objs(self->_registry.keyboard_group);
                                    lv_group_add_obj(self->_registry.keyboard_group, textarea);
                                    break;
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
                                // case LV_EVENT_DEFOCUSED:
                                    //     lv_obj_add_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 隐藏键盘

                                    //     // 调整聊天框的大小
                                    //     lv_obj_set_size(self->_registry.win.rf.chat_message_container, self->_width, self->_height - 100 - 130);
                                    //     // 恢复容器位置
                                    //     lv_obj_align(self->_registry.win.rf.send_box_container, LV_ALIGN_BOTTOM_MID, 0, 0);
                                    //     lv_obj_align_to(self->_registry.win.rf.chat_message_container, self->_registry.win.rf.send_box_container, LV_ALIGN_OUT_TOP_MID, 0, 0);
                                    // break;
                                case LV_EVENT_READY:
                                    {
                                        // printf("Ready, current text: %s", lv_textarea_get_text(textarea));

                                        // lv_obj_add_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 隐藏键盘

                                        // // 调整聊天框的大小
                                        // lv_obj_set_size(self->_registry.win.rf.chat_message_container, self->_width, self->_height - 100 - 130);
                                        // // 恢复容器位置
                                        // lv_obj_align(self->_registry.win.rf.send_box_container, LV_ALIGN_BOTTOM_MID, 0, 0);
                                        // lv_obj_align_to(self->_registry.win.rf.chat_message_container, self->_registry.win.rf.send_box_container, LV_ALIGN_OUT_TOP_MID, 0, 0);

                                        // 获取当前输入框内容
                                        std::string text = lv_textarea_get_text(textarea);

                                        //如果消息不为空
                                        if (!text.empty())
                                        {
                                            char buffer_time[15];
                                            snprintf(buffer_time, sizeof(buffer_time), "%02d:%02d:%02d", self->_time.hour , self-> _time.minute , self->_time.second);

                                            Win_Rf_Chat_Message wlcm =
                                            {
                                                .direction = Chat_Message_Direction::SEND,
                                                .time = buffer_time,
                                                .data = text,
                                            };
                                            self->_registry.win.rf.chat_message_data.push_back(wlcm);

                                            // 清空输入框
                                            lv_textarea_set_text(textarea, "");

                                            // 更新聊天容器
                                            self->win_rf_chat_message_data_update(self->_registry.win.rf.chat_message_data);

                                            //发送数据
                                            self->set_rf_send_data_callback(text);
                                        }
                                    }
                                    break;

                                default:
                                    break;
                                } }, LV_EVENT_ALL, this);

        // 创建聊天容器
        _registry.win.rf.chat_message_container = lv_obj_create(_registry.win.rf.root);
        lv_obj_set_size(_registry.win.rf.chat_message_container, _width, _height - 100 - 130);
        lv_obj_set_style_bg_color(_registry.win.rf.chat_message_container, lv_color_hex(0xEEE9E9), (lv_style_selector_t)LV_PART_MAIN); // 设置背景颜色为灰
        lv_obj_set_style_radius(_registry.win.rf.chat_message_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(_registry.win.rf.chat_message_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_align_to(_registry.win.rf.chat_message_container, _registry.win.rf.send_box_container, LV_ALIGN_OUT_TOP_MID, 0, 0);
        lv_obj_set_scrollbar_mode(_registry.win.rf.chat_message_container, LV_SCROLLBAR_MODE_ACTIVE);

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
        // 触摸聊天区域时隐藏键盘
        lv_obj_add_event_cb(_registry.win.rf.chat_message_container, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED)
                                {
                                lv_obj_add_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 隐藏键盘

                                // 调整聊天框的大小
                                lv_obj_set_size(self->_registry.win.rf.chat_message_container, self->_width, self->_height - 100 - 130);
                                // 恢复容器位置
                                lv_obj_align(self->_registry.win.rf.send_box_container, LV_ALIGN_BOTTOM_MID, 0, 0);
                                lv_obj_align_to(self->_registry.win.rf.chat_message_container, self->_registry.win.rf.send_box_container, LV_ALIGN_OUT_TOP_MID, 0, 0);
                                } }, LV_EVENT_ALL, this);
#elif defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
        lv_obj_add_event_cb(_registry.win.rf.chat_message_container, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED)
                                {
                                    lv_group_remove_obj(self->_registry.win.rf.chat_textarea);
                                } }, LV_EVENT_ALL, this);
#endif

        win_rf_chat_message_data_update(_registry.win.rf.chat_message_data);

        lv_obj_add_event_cb(_registry.win.rf.root, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_GESTURE)
                                {
                                    lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());

                                    // 边缘检测以及左右滑动
                                    if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                    {   
                                        self->set_rf_status_callback(false);
                                        self->_registry.win.rf.chat_textarea_data = lv_textarea_get_text(self->_registry.win.rf.chat_textarea);

                                        self->set_vibration();
                                        self->return_home();

                                        self->_edge_touch_flag = false;
                                    }
                                } }, LV_EVENT_ALL, this);

        init_status_bar(_registry.win.rf.root);

        lv_obj_update_layout(_registry.win.rf.root);

        set_rf_status_callback(true);

        _current_win = Current_Win::RF;
    }

    void System::win_rf_chat_message_data_update(std::vector<Win_Rf_Chat_Message> wlcm)
    {
        // 清空 _registry.win.rf.chat_message_container 的所有子对象
        lv_obj_clean(_registry.win.rf.chat_message_container);

        if (wlcm.size() > 100)
        {
            // 删除最早的数据直到只剩下100条
            wlcm.erase(wlcm.begin(), wlcm.begin() + (wlcm.size() - 100));
        }

        lv_obj_t *previous_message_btn = nullptr;
        for (uint8_t i = 0; i < wlcm.size(); i++)
        {
            // 聊天按钮
            lv_obj_t *message_btn = lv_button_create(_registry.win.rf.chat_message_container);
            lv_obj_set_width(message_btn, LV_SIZE_CONTENT);
            lv_obj_set_height(message_btn, LV_SIZE_CONTENT);
            lv_obj_set_style_pad_left(message_btn, 15, LV_PART_MAIN | LV_STATE_DEFAULT);
            lv_obj_set_style_pad_right(message_btn, 15, LV_PART_MAIN | LV_STATE_DEFAULT);
            lv_obj_set_style_pad_top(message_btn, 15, LV_PART_MAIN | LV_STATE_DEFAULT);
            lv_obj_set_style_pad_bottom(message_btn, 15, LV_PART_MAIN | LV_STATE_DEFAULT);
            lv_obj_set_style_shadow_width(message_btn, 0, LV_PART_MAIN | LV_STATE_DEFAULT); // 去除按钮阴影

            // 时间标签
            lv_obj_t *time_label = lv_label_create(_registry.win.rf.chat_message_container);
            lv_label_set_text(time_label, wlcm[i].time.c_str());
            lv_obj_set_style_text_font(time_label, &lv_font_montserrat_22, LV_PART_MAIN | LV_STATE_DEFAULT);
            lv_obj_set_style_text_color(time_label, lv_color_hex(0x888888), LV_PART_MAIN | LV_STATE_DEFAULT);

            // 设置按钮颜色和对齐
            if (wlcm[i].direction == Chat_Message_Direction::SEND)
            {
                lv_obj_set_style_bg_color(message_btn, lv_color_hex(0x4A90E2), LV_PART_MAIN | LV_STATE_DEFAULT); // 蓝色
                if (previous_message_btn != nullptr)
                {
                    lv_obj_update_layout(previous_message_btn); // 确保布局更新
                    lv_obj_align(message_btn, LV_ALIGN_TOP_RIGHT, 0, lv_obj_get_y(previous_message_btn) + lv_obj_get_height(previous_message_btn) + 40);
                }
                else
                {
                    lv_obj_align(message_btn, LV_ALIGN_TOP_RIGHT, 0, 20);
                }

                lv_obj_align_to(time_label, message_btn, LV_ALIGN_OUT_TOP_RIGHT, 0, -5);
            }
            else
            {
                // 数据信息标签
                lv_obj_t *data_info_label = lv_label_create(_registry.win.rf.chat_message_container);
                lv_label_set_text(data_info_label, wlcm[i].data_info.c_str());
                lv_obj_set_style_text_font(data_info_label, &lv_font_montserrat_22, LV_PART_MAIN | LV_STATE_DEFAULT);
                lv_obj_set_style_text_color(data_info_label, lv_color_hex(0x888888), LV_PART_MAIN | LV_STATE_DEFAULT);

                lv_obj_set_style_bg_color(message_btn, lv_color_white(), LV_PART_MAIN | LV_STATE_DEFAULT); // 白色

                if (previous_message_btn != nullptr)
                {
                    lv_obj_update_layout(previous_message_btn); // 确保布局更新
                    lv_obj_align(message_btn, LV_ALIGN_TOP_LEFT, 0, lv_obj_get_y(previous_message_btn) + lv_obj_get_height(previous_message_btn) + 70);
                }
                else
                {
                    lv_obj_align(message_btn, LV_ALIGN_TOP_LEFT, 0, 50);
                }

                lv_obj_align_to(data_info_label, message_btn, LV_ALIGN_OUT_TOP_LEFT, 0, -5);
                lv_obj_align_to(time_label, data_info_label, LV_ALIGN_OUT_TOP_LEFT, 0, 0);
            }

            // 判断 wlcm[i].data 的长度并插入换行符
            std::string message_text = wlcm[i].data;
#if defined SCREEN_ROTATION_DIRECTION_0
            if (wlcm[i].data.size() > 15)
            {
                for (size_t pos = 15; pos < message_text.length(); pos += 16)
                {
                    message_text.insert(pos, "\n");
                }
            }
#elif defined SCREEN_ROTATION_DIRECTION_90
            if (wlcm[i].data.size() > 30)
            {
                for (size_t pos = 30; pos < message_text.length(); pos += 31)
                {
                    message_text.insert(pos, "\n");
                }
            }
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

            // 消息内容
            lv_obj_t *message_label = lv_label_create(message_btn);
            lv_label_set_text(message_label, message_text.c_str());
            lv_obj_set_style_text_font(message_label, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
            lv_obj_set_style_text_color(message_label, lv_color_black(), LV_PART_MAIN | LV_STATE_DEFAULT);
            lv_obj_set_style_text_align(message_label, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN | LV_STATE_DEFAULT);

            previous_message_btn = message_btn;
        }

        lv_obj_update_layout(_registry.win.rf.chat_message_container); // 确保布局更新
        // 滚动到聊天容器的最底部
        lv_obj_scroll_to_y(_registry.win.rf.chat_message_container,
                           lv_obj_get_scroll_bottom(_registry.win.rf.chat_message_container), LV_ANIM_OFF);
    }

    void System::init_win_rf_setings(void)
    {
        // 主界面
        _registry.win.rf.setings.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.root, lv_color_hex(0xA69CDB), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.rf.setings.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.rf.setings.root, LV_SCROLLBAR_MODE_OFF);

        // 添加 symbol 退出图标
        lv_obj_t *symbol_icon = lv_label_create(_registry.win.rf.setings.root);
        lv_label_set_text(symbol_icon, LV_SYMBOL_LEFT);
        lv_obj_set_style_text_color(symbol_icon, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(symbol_icon, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_align(symbol_icon, LV_ALIGN_TOP_LEFT, 30, 15 + 50);

        // 设置标签为可点击
        lv_obj_add_flag(symbol_icon, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_add_event_cb(symbol_icon, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                    self->init_win_rf();

                                    lv_screen_load_anim(self->_registry.win.rf.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);
                                break;
                                default:
                                break;
                            } }, LV_EVENT_ALL, this);

        // 创建标题
        lv_obj_t *title_label = lv_label_create(_registry.win.rf.setings.root);
        lv_label_set_text(title_label, "Rf Setings");
        lv_obj_set_style_text_color(title_label, lv_color_white(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(title_label, &lv_font_montserrat_48, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(title_label, _width - 200, 40);
        lv_obj_align(title_label, LV_ALIGN_TOP_LEFT, 20 + 90, 10 + 50);

        // 创建列表
        lv_obj_t *list = lv_list_create(_registry.win.rf.setings.root);
        lv_obj_set_size(list, _width, _height - 130);
        lv_obj_align(list, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_pad_left(list, 20, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(list, 20, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(list, &lv_font_montserrat_24, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_border_width(list, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_radius(list, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);

        lv_obj_t *list_button_rf_chip_type = lv_list_add_button(list, NULL, "rf chip type");
        lv_obj_set_style_text_font(list_button_rf_chip_type, &lv_font_montserrat_30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);

        lv_obj_add_event_cb(list_button_rf_chip_type, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                {
                                    self->init_win_rf_setings_rf_chip_type_message_box();
                                }
                                    break;
                                default:
                                    break;
                            } }, LV_EVENT_ALL, this);

        lv_obj_t *list_button_config_rf_params = lv_list_add_button(list, NULL, "config rf params");
        lv_obj_set_style_text_font(list_button_config_rf_params, &lv_font_montserrat_30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);

        lv_obj_add_event_cb(list_button_config_rf_params, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                {
                                    switch (self->_rf_chip_type)
                                    {
                                    case Rf_Chip_Type::SX1262:
                                        self->init_win_rf_setings_config_sx1262_params_message_box();
                                        break;
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
                                    case Rf_Chip_Type::CC1101:
                                        self->init_win_rf_setings_config_cc1101_params_message_box();
                                        break;
                                    case Rf_Chip_Type::NRF24L01:
                                        self->init_win_rf_setings_config_nrf24l01_params_message_box();
                                        break;
#endif
                                    
                                    default:
                                        break;
                                    }

                                }
                                    break;
                                default:
                                    break;
                            } }, LV_EVENT_ALL, this);

        lv_obj_t *list_button_auto_send = lv_list_add_button(list, NULL, "auto send");
        lv_obj_set_style_text_font(list_button_auto_send, &lv_font_montserrat_30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);

        lv_obj_add_event_cb(list_button_auto_send, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                switch (code)
                                {
                                case LV_EVENT_CLICKED:
                                {
                                    self->init_win_rf_setings_auto_send_message_box();
                                }
                                    break;
                                default:
                                    break;
                            } }, LV_EVENT_ALL, this);

        // // 创建开关并添加到列表项中
        // lv_obj_t *sw = lv_switch_create(list_button);
        // lv_obj_set_size(sw, 80, 50);

        lv_obj_add_event_cb(_registry.win.rf.setings.root, [](lv_event_t *e)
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
                                        self->init_win_rf();
                                        
                                        lv_screen_load_anim(self->_registry.win.rf.root, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 100, 0, true);

                                        self->_edge_touch_flag = false;
                                    }
                                } }, LV_EVENT_ALL, this);

        init_status_bar(_registry.win.rf.setings.root);

        lv_obj_update_layout(_registry.win.rf.setings.root);

        _current_win = Current_Win::RF_SETINGS;
    }

    void System::init_win_rf_setings_keyboard_position_event_cb(lv_obj_t *parent)
    {
        lv_obj_add_event_cb(parent, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);
                                lv_obj_t *textarea = lv_event_get_target_obj(e); // 直接获取目标文本区域

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
                                switch (code)
                                {
                                case LV_EVENT_FOCUSED:
                                    lv_keyboard_set_textarea(self->_registry.keyboard, textarea);
                                    lv_textarea_set_accepted_chars(textarea, DEFAULT_KEYBOARD_ALLOWED_CHARS); // 只允许默认字符输入
                                    lv_obj_remove_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN);         // 显示键盘
                                    lv_obj_align(self->_registry.keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);        // 对齐到屏幕底部

                                    // 调整消息框的大小
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.root_container, 450, 800);
                                    lv_obj_align_to(self->_registry.win.rf.setings.message_box.root_container, self->_registry.keyboard, LV_ALIGN_OUT_TOP_MID, 0, 0);
                                    lv_obj_align(self->_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.parameter_container, 450, 680);
                                    lv_obj_align_to(self->_registry.win.rf.setings.message_box.parameter_container, self->_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);

                                    break;

                                // case LV_EVENT_DEFOCUSED:
                                //         lv_obj_add_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 隐藏键盘

                                //     break;
                                case LV_EVENT_READY:
                                    // printf("Ready, current text: %s", lv_textarea_get_text(textarea));

                                    lv_obj_add_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 隐藏键盘

                                    // 调整聊天框的大小
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.root_container, 450, self->_height * 0.7);
                                    lv_obj_center(self->_registry.win.rf.setings.message_box.root_container);

                                    break;

                                default:
                                    break;
                                }
#elif defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
                                switch (code)
                                {
                                case LV_EVENT_PRESSED:
                                    lv_group_remove_all_objs(self->_registry.keyboard_group);
                                    lv_group_add_obj(self->_registry.keyboard_group, textarea);
                                    break;
                                case LV_EVENT_READY:
                                    // printf("Ready, current text: %s", lv_textarea_get_text(textarea));

                                    lv_group_remove_obj(textarea);
                                    break;

                                default:
                                    break;
                                }
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
                            },
                            LV_EVENT_ALL, this);
    }

    void System::init_win_rf_setings_rf_chip_type_message_box(void)
    {
        // 创建全屏灰色透明遮罩
        _registry.win.rf.setings.message_box.root = lv_obj_create(_registry.win.rf.setings.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root, _width, _height);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.rf.setings.message_box.root, LV_OPA_30, LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_align(_registry.win.rf.setings.message_box.root, LV_ALIGN_CENTER, 0, 0);
        lv_obj_add_flag(_registry.win.rf.setings.message_box.root, LV_OBJ_FLAG_CLICKABLE); // 添加触摸标志来禁止其他界面触摸

        _registry.win.rf.setings.message_box.root_container = lv_obj_create(_registry.win.rf.setings.message_box.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root_container, 450, _height * 0.7);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root_container, 15, LV_PART_MAIN);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root_container, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root_container, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(_registry.win.rf.setings.message_box.root_container, 16, LV_PART_MAIN);
        lv_obj_center(_registry.win.rf.setings.message_box.root_container);

        _registry.win.rf.setings.message_box.btn_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.btn_container, 450, 110);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_align(_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);

        lv_obj_t *btn_cancel = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_cancel, 150, 60);
        lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 40, -30);
        lv_obj_set_style_radius(btn_cancel, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_cancel, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_cancel_label = lv_label_create(btn_cancel);
        lv_label_set_text(btn_cancel_label, "cancel");
        lv_obj_set_style_text_font(btn_cancel_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_cancel_label);

        // cancel 按钮回调
        lv_obj_add_event_cb(btn_cancel, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

        lv_obj_t *btn_apply = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_apply, 150, 60);
        lv_obj_align(btn_apply, LV_ALIGN_BOTTOM_RIGHT, -40, -30);
        lv_obj_set_style_radius(btn_apply, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_apply, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_apply_label = lv_label_create(btn_apply);
        lv_label_set_text(btn_apply_label, "apply");
        lv_obj_set_style_text_font(btn_apply_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_apply_label);

        // apply 按钮回调
        lv_obj_add_event_cb(btn_apply, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));

                                self->_rf_chip_type = static_cast<Rf_Chip_Type>(
                                                            lv_dropdown_get_selected(self->_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip));

                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
        create_keyboard(_registry.win.rf.setings.message_box.root);
#endif

        _registry.win.rf.setings.message_box.parameter_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.6);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.5);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.parameter_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(_registry.win.rf.setings.message_box.parameter_container, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_align_to(_registry.win.rf.setings.message_box.parameter_container, _registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);

        // 触摸设置消息框区域时隐藏键盘
        lv_obj_add_event_cb(_registry.win.rf.setings.message_box.parameter_container, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED)
                                {
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
                                    lv_obj_add_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 隐藏键盘

                                    // 调整聊天框的大小
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.root_container, 450, self->_height * 0.7);
                                    lv_obj_center(self->_registry.win.rf.setings.message_box.root_container);
                                    lv_obj_align(self->_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.parameter_container, 450, self->_height * 0.6);
                                    lv_obj_align_to(self->_registry.win.rf.setings.message_box.parameter_container, self->_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);
#elif defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
                                    lv_group_remove_all_objs(self->_registry.keyboard_group);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
                                } }, LV_EVENT_ALL, this);

        lv_obj_t *msgbox_rf_chip_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_rf_chip_text, "rf chip");
        lv_obj_set_size(msgbox_rf_chip_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_rf_chip_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align(msgbox_rf_chip_text, LV_ALIGN_TOP_LEFT, 0, 0);

        _registry.win.rf.setings.rf_chip_type.dropdown.rf_chip = lv_dropdown_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_dropdown_set_dir(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, LV_DIR_BOTTOM);
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
        lv_dropdown_set_options(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, "sx1262");
#elif defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
        lv_dropdown_set_options(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, "sx1262\n"
                                                                                        "cc1101\n"
                                                                                        "nrf24l01");
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_dropdown_set_selected(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, static_cast<uint32_t>(_rf_chip_type));
        lv_obj_set_style_pad_top(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_min_width(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, 200, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_min_height(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, 30, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);  // 输入框字体
        lv_obj_set_style_text_font(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT); // 下拉列表字体
        lv_obj_align_to(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, msgbox_rf_chip_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        lv_obj_add_event_cb(_registry.win.rf.setings.rf_chip_type.dropdown.rf_chip, [](lv_event_t *e)
                            {
                                lv_obj_t *dropdown = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);
                                
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    // // 强制下拉列表向下打开
                                    // lv_dropdown_set_dir(dropdown, LV_DIR_BOTTOM);
                                    // 获取弹出的下拉列表对象
                                    lv_obj_t *list = lv_dropdown_get_list(dropdown);
                                    // // 设置下拉列表最多显示100高度
                                    // lv_obj_set_height(list, 300);

                                    lv_obj_set_style_bg_color(list, lv_color_hex(0xEEE9E9), LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
                                    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT);
                                } }, LV_EVENT_ALL, NULL);
    }

    void System::init_win_rf_setings_config_sx1262_params_message_box(void)
    {
        // 创建全屏灰色透明遮罩
        _registry.win.rf.setings.message_box.root = lv_obj_create(_registry.win.rf.setings.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root, _width, _height);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.rf.setings.message_box.root, LV_OPA_30, LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_align(_registry.win.rf.setings.message_box.root, LV_ALIGN_CENTER, 0, 0);
        lv_obj_add_flag(_registry.win.rf.setings.message_box.root, LV_OBJ_FLAG_CLICKABLE); // 添加触摸标志来禁止其他界面触摸

        _registry.win.rf.setings.message_box.root_container = lv_obj_create(_registry.win.rf.setings.message_box.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root_container, 450, _height * 0.7);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root_container, 15, LV_PART_MAIN);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root_container, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root_container, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(_registry.win.rf.setings.message_box.root_container, 16, LV_PART_MAIN);
        lv_obj_center(_registry.win.rf.setings.message_box.root_container);

        _registry.win.rf.setings.message_box.btn_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.btn_container, 450, 110);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_align(_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);

        lv_obj_t *btn_cancel = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_cancel, 150, 60);
        lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 40, -30);
        lv_obj_set_style_radius(btn_cancel, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_cancel, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_cancel_label = lv_label_create(btn_cancel);
        lv_label_set_text(btn_cancel_label, "cancel");
        lv_obj_set_style_text_font(btn_cancel_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_cancel_label);

        // cancel 按钮回调
        lv_obj_add_event_cb(btn_cancel, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

        lv_obj_t *btn_apply = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_apply, 150, 60);
        lv_obj_align(btn_apply, LV_ALIGN_BOTTOM_RIGHT, -40, -30);
        lv_obj_set_style_radius(btn_apply, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_apply, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_apply_label = lv_label_create(btn_apply);
        lv_label_set_text(btn_apply_label, "apply");
        lv_obj_set_style_text_font(btn_apply_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_apply_label);

        // apply 按钮回调
        lv_obj_add_event_cb(btn_apply, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));

                                Device_Sx1262 ds;

                                ds.params.rf_switch = static_cast<bool>(lv_dropdown_get_selected(self->_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch));

                                const char* freq_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq);
                                if (freq_text != nullptr && freq_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    double buffer = std::stod(freq_text, nullptr);  

                                    // 限制范围
                                    if(buffer <= 150.0)
                                    {
                                        ds.params.freq = 150.0;
                                    }
                                    else if(buffer <= 960.0)
                                    {
                                        ds.params.freq = buffer;
                                    }
                                    else
                                    {
                                        ds.params.freq = 960.0;
                                    }
                                }

                                uint32_t bandwidth_buffer_index = lv_dropdown_get_selected(self->_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth);
                                if(bandwidth_buffer_index > 6)
                                {
                                    bandwidth_buffer_index++;
                                }
                                ds.params.bandwidth = static_cast<Sx126x::Lora_Bw>(bandwidth_buffer_index);

                                const char* current_limit_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit);
                                if (current_limit_text != nullptr && current_limit_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    float buffer = std::stof(current_limit_text, nullptr);  

                                    // 限制范围
                                    if(buffer <= 0)
                                    {
                                        ds.params.current_limit = 0;
                                    }
                                    else if(buffer <= 140.0)
                                    {
                                        ds.params.current_limit = buffer;
                                    }
                                    else
                                    {
                                        ds.params.current_limit = 140.0;
                                    }
                                }

                                const char* power_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.sx1262.textarea.power);
                                if (power_text != nullptr && power_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    int8_t buffer = std::stoi(power_text);  

                                    // 限制范围
                                    if(buffer <= -9)
                                    {
                                        ds.params.power = -9;
                                    }
                                    else if(buffer <= 22)
                                    {
                                        ds.params.power = buffer;
                                    }
                                    else
                                    {
                                        ds.params.power = 22;
                                    }
                                }

                                ds.params.sf = static_cast<Sx126x::Sf>(
                                                            lv_dropdown_get_selected(self->_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor) + 5);

                                ds.params.cr = static_cast<Sx126x::Cr>(
                                                            lv_dropdown_get_selected(self->_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate) + 1);

                                ds.params.crc_type = static_cast<Sx126x::Lora_Crc_Type>(
                                                            lv_dropdown_get_selected(self->_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type));

                                const char* preamble_length_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length);
                                if (preamble_length_text != nullptr && preamble_length_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    ds.params.preamble_length = std::stoi(preamble_length_text);  
                                }

                                const char* sync_word_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word);
                                if (sync_word_text != nullptr && sync_word_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    ds.params.sync_word = std::stoi(sync_word_text);  
                                }

                                if(self->set_config_rf_params(ds) == true)
                                {
                                    self->_device_sx1262.params = ds.params;
                                }

                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
        create_keyboard(_registry.win.rf.setings.message_box.root);
#endif

        _registry.win.rf.setings.message_box.parameter_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.6);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.5);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.parameter_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(_registry.win.rf.setings.message_box.parameter_container, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_align_to(_registry.win.rf.setings.message_box.parameter_container, _registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);

        // 触摸设置消息框区域时隐藏键盘
        lv_obj_add_event_cb(_registry.win.rf.setings.message_box.parameter_container, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED)
                                {
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
                                    lv_obj_add_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 隐藏键盘

                                    // 调整聊天框的大小
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.root_container, 450, self->_height * 0.7);
                                    lv_obj_center(self->_registry.win.rf.setings.message_box.root_container);
                                    lv_obj_align(self->_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.parameter_container, 450, self->_height * 0.6);
                                    lv_obj_align_to(self->_registry.win.rf.setings.message_box.parameter_container, self->_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);
#elif defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
                                    lv_group_remove_all_objs(self->_registry.keyboard_group);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
                                } }, LV_EVENT_ALL, this);

        lv_obj_t *msgbox_rf_switch_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_rf_switch_text, "rf switch");
        lv_obj_set_size(msgbox_rf_switch_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_rf_switch_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align(msgbox_rf_switch_text, LV_ALIGN_TOP_LEFT, 0, 0);

        _registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch = lv_dropdown_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_dropdown_set_dir(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, LV_DIR_BOTTOM);
        lv_dropdown_set_options(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, "RF1\n"
                                                                                                     "RF2");
        lv_dropdown_set_selected(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, static_cast<uint32_t>(_device_sx1262.params.rf_switch));
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_min_width(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, 200, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_min_height(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, 30, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);  // 输入框字体
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT); // 下拉列表字体
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, msgbox_rf_switch_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        lv_obj_add_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, [](lv_event_t *e)
                            {
                                lv_obj_t *dropdown = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);
                                
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    // // 强制下拉列表向下打开
                                    // lv_dropdown_set_dir(dropdown, LV_DIR_BOTTOM);
                                    // 获取弹出的下拉列表对象
                                    lv_obj_t *list = lv_dropdown_get_list(dropdown);
                                    // // 设置下拉列表最多显示100高度
                                    // lv_obj_set_height(list, 300);

                                    lv_obj_set_style_bg_color(list, lv_color_hex(0xEEE9E9), LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
                                    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT);
                                } }, LV_EVENT_ALL, NULL);

        lv_obj_t *msgbox_freq_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_freq_text, "freq");
        lv_obj_set_size(msgbox_freq_text, 100, 40);
        lv_obj_set_style_text_font(msgbox_freq_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_freq_text, _registry.win.rf.setings.config_rf_params.sx1262.dropdown.rf_switch, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.textarea.freq = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, "0123456789."); // 只允许输入数字和小数点
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, true);
        char freq_str[15];
        snprintf(freq_str, sizeof(freq_str), "%.6f", _device_sx1262.params.freq);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, freq_str);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, msgbox_freq_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.textarea.freq);

        lv_obj_t *freq_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(freq_unit_text, "mhz");
        lv_obj_set_size(freq_unit_text, 70, 40);
        lv_obj_set_style_text_font(freq_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(freq_unit_text, _registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_bandwidth_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_bandwidth_text, "bandwidth");
        lv_obj_set_size(msgbox_bandwidth_text, 200, 40);
        lv_obj_set_style_text_font(msgbox_bandwidth_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_bandwidth_text, _registry.win.rf.setings.config_rf_params.sx1262.textarea.freq, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth = lv_dropdown_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_dropdown_set_dir(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, LV_DIR_BOTTOM);
        lv_dropdown_set_options(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, "BW_7810\n"
                                                                                                     "BW_15630\n"
                                                                                                     "BW_31250\n"
                                                                                                     "BW_62500\n"
                                                                                                     "BW_125000\n"
                                                                                                     "BW_250000\n"
                                                                                                     "BW_500000\n"
                                                                                                     "BW_10420\n"
                                                                                                     "BW_20830\n"
                                                                                                     "BW_41670");
        uint32_t buffer_index = static_cast<uint32_t>(_device_sx1262.params.bandwidth);
        if (buffer_index > 6)
        {
            buffer_index--;
        }
        lv_dropdown_set_selected(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, buffer_index);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_min_width(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, 200, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_min_height(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, 30, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);  // 输入框字体
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT); // 下拉列表字体
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, msgbox_bandwidth_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        lv_obj_add_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, [](lv_event_t *e)
                            {
                                lv_obj_t *dropdown = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);
                                
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    // // 强制下拉列表向下打开
                                    // lv_dropdown_set_dir(dropdown, LV_DIR_BOTTOM);
                                    // 获取弹出的下拉列表对象
                                    lv_obj_t *list = lv_dropdown_get_list(dropdown);
                                    // // 设置下拉列表最多显示100高度
                                    // lv_obj_set_height(list, 300);
                                    lv_obj_set_style_bg_color(list, lv_color_hex(0xEEE9E9), LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
                                    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT);
                                } }, LV_EVENT_ALL, NULL);

        lv_obj_t *bandwidth_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(bandwidth_unit_text, "hz");
        lv_obj_set_size(bandwidth_unit_text, 70, 40);
        lv_obj_set_style_text_font(bandwidth_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(bandwidth_unit_text, _registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_current_limit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_current_limit_text, "current limit");
        lv_obj_set_size(msgbox_current_limit_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_current_limit_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_current_limit_text, _registry.win.rf.setings.config_rf_params.sx1262.dropdown.bandwidth, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, "0123456789."); // 只允许输入数字和小数点
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, true);
        char current_limit_str[10];
        snprintf(current_limit_str, sizeof(current_limit_str), "%.1f", _device_sx1262.params.current_limit);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, current_limit_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, msgbox_current_limit_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit);

        lv_obj_t *current_limit_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(current_limit_unit_text, "ma");
        lv_obj_set_size(current_limit_unit_text, 70, 40);
        lv_obj_set_style_text_font(current_limit_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(current_limit_unit_text, _registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_power_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_power_text, "power");
        lv_obj_set_size(msgbox_power_text, 100, 40);
        lv_obj_set_style_text_font(msgbox_power_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_power_text, _registry.win.rf.setings.config_rf_params.sx1262.textarea.current_limit, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.textarea.power = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, "0123456789-"); // 只允许输入数字和负号
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, true);
        char power_str[10];
        snprintf(power_str, sizeof(power_str), "%d", _device_sx1262.params.power);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, power_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power, msgbox_power_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.textarea.power);

        lv_obj_t *power_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(power_unit_text, "dbm");
        lv_obj_set_size(power_unit_text, 70, 40);
        lv_obj_set_style_text_font(power_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(power_unit_text, _registry.win.rf.setings.config_rf_params.sx1262.textarea.power, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_spreading_factor_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_spreading_factor_text, "spreading factor");
        lv_obj_set_size(msgbox_spreading_factor_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_spreading_factor_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_spreading_factor_text, _registry.win.rf.setings.config_rf_params.sx1262.textarea.power, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor = lv_dropdown_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_dropdown_set_dir(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, LV_DIR_BOTTOM);
        lv_dropdown_set_options(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, "SF5\n"
                                                                                                            "SF6\n"
                                                                                                            "SF7\n"
                                                                                                            "SF8\n"
                                                                                                            "SF9\n"
                                                                                                            "SF10\n"
                                                                                                            "SF11\n"
                                                                                                            "SF12");
        lv_dropdown_set_selected(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, static_cast<uint32_t>(_device_sx1262.params.sf) - 5);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_min_width(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, 200, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_min_height(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, 30, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);  // 输入框字体
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT); // 下拉列表字体
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, msgbox_spreading_factor_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        lv_obj_add_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, [](lv_event_t *e)
                            {
                                lv_obj_t *dropdown = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);
                                
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    // // 强制下拉列表向下打开
                                    // lv_dropdown_set_dir(dropdown, LV_DIR_BOTTOM);
                                    // 获取弹出的下拉列表对象
                                    lv_obj_t *list = lv_dropdown_get_list(dropdown);
                                    // // 设置下拉列表最多显示100高度
                                    // lv_obj_set_height(list, 300);

                                    lv_obj_set_style_bg_color(list, lv_color_hex(0xEEE9E9), LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
                                    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT);
                                } }, LV_EVENT_ALL, NULL);

        lv_obj_t *msgbox_coding_rate_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_coding_rate_text, "coding rate");
        lv_obj_set_size(msgbox_coding_rate_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_coding_rate_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_coding_rate_text, _registry.win.rf.setings.config_rf_params.sx1262.dropdown.spreading_factor, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate = lv_dropdown_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_dropdown_set_dir(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, LV_DIR_BOTTOM);
        lv_dropdown_set_options(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, "CR_4_5\n"
                                                                                                       "CR_4_6\n"
                                                                                                       "CR_4_7\n"
                                                                                                       "CR_4_8");
        lv_dropdown_set_selected(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, static_cast<uint32_t>(_device_sx1262.params.cr) - 1);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_min_width(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, 200, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_min_height(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, 30, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);  // 输入框字体
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT); // 下拉列表字体
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, msgbox_coding_rate_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        lv_obj_add_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, [](lv_event_t *e)
                            {
                                lv_obj_t *dropdown = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);
                                
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    // // 强制下拉列表向下打开
                                    // lv_dropdown_set_dir(dropdown, LV_DIR_BOTTOM);
                                    // 获取弹出的下拉列表对象
                                    lv_obj_t *list = lv_dropdown_get_list(dropdown);
                                    // // 设置下拉列表最多显示100高度
                                    // lv_obj_set_height(list, 300);

                                    lv_obj_set_style_bg_color(list, lv_color_hex(0xEEE9E9), LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
                                    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT);
                                } }, LV_EVENT_ALL, NULL);

        lv_obj_t *msgbox_crc_type_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_crc_type_text, "crc type");
        lv_obj_set_size(msgbox_crc_type_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_crc_type_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_crc_type_text, _registry.win.rf.setings.config_rf_params.sx1262.dropdown.coding_rate, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type = lv_dropdown_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_dropdown_set_dir(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, LV_DIR_BOTTOM);
        lv_dropdown_set_options(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, "OFF\n"
                                                                                                    "ON");
        lv_dropdown_set_selected(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, static_cast<uint32_t>(_device_sx1262.params.crc_type));
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_min_width(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, 200, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_min_height(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, 30, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);  // 输入框字体
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT); // 下拉列表字体
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, msgbox_crc_type_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        lv_obj_add_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, [](lv_event_t *e)
                            {
                                lv_obj_t *dropdown = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);
                                
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    // // 强制下拉列表向下打开
                                    // lv_dropdown_set_dir(dropdown, LV_DIR_BOTTOM);
                                    // 获取弹出的下拉列表对象
                                    lv_obj_t *list = lv_dropdown_get_list(dropdown);
                                    // // 设置下拉列表最多显示100高度
                                    // lv_obj_set_height(list, 300);

                                    lv_obj_set_style_bg_color(list, lv_color_hex(0xEEE9E9), LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
                                    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT);
                                } }, LV_EVENT_ALL, NULL);

        lv_obj_t *msgbox_preamble_length = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_preamble_length, "preamble length");
        lv_obj_set_size(msgbox_preamble_length, 300, 40);
        lv_obj_set_style_text_font(msgbox_preamble_length, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_preamble_length, _registry.win.rf.setings.config_rf_params.sx1262.dropdown.crc_type, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, "0123456789"); // 只允许输入数字
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, true);
        char preamble_length_str[10];
        snprintf(preamble_length_str, sizeof(preamble_length_str), "%d", _device_sx1262.params.preamble_length);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, preamble_length_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, msgbox_preamble_length, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length);

        lv_obj_t *msgbox_sync_word = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_sync_word, "sync word");
        lv_obj_set_size(msgbox_sync_word, 300, 40);
        lv_obj_set_style_text_font(msgbox_sync_word, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_sync_word, _registry.win.rf.setings.config_rf_params.sx1262.textarea.preamble_length, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, "0123456789"); // 只允许输入数字
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, true);
        char sync_word_str[10];
        snprintf(sync_word_str, sizeof(sync_word_str), "%d", _device_sx1262.params.sync_word);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, sync_word_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word, msgbox_sync_word, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.sx1262.textarea.sync_word);
    }

    void System::init_win_rf_setings_auto_send_message_box(void)
    {
        // 创建全屏灰色透明遮罩
        _registry.win.rf.setings.message_box.root = lv_obj_create(_registry.win.rf.setings.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root, _width, _height);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.rf.setings.message_box.root, LV_OPA_30, LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_align(_registry.win.rf.setings.message_box.root, LV_ALIGN_CENTER, 0, 0);
        lv_obj_add_flag(_registry.win.rf.setings.message_box.root, LV_OBJ_FLAG_CLICKABLE); // 添加触摸标志来禁止其他界面触摸

        _registry.win.rf.setings.message_box.root_container = lv_obj_create(_registry.win.rf.setings.message_box.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root_container, 450, _height * 0.7);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root_container, 15, LV_PART_MAIN);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root_container, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root_container, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(_registry.win.rf.setings.message_box.root_container, 16, LV_PART_MAIN);
        lv_obj_center(_registry.win.rf.setings.message_box.root_container);

        _registry.win.rf.setings.message_box.btn_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.btn_container, 450, 110);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_align(_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);

        lv_obj_t *btn_cancel = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_cancel, 150, 60);
        lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 40, -30);
        lv_obj_set_style_radius(btn_cancel, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_cancel, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_cancel_label = lv_label_create(btn_cancel);
        lv_label_set_text(btn_cancel_label, "cancel");
        lv_obj_set_style_text_font(btn_cancel_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_cancel_label);

        // cancel 按钮回调
        lv_obj_add_event_cb(btn_cancel, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

        lv_obj_t *btn_apply = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_apply, 150, 60);
        lv_obj_align(btn_apply, LV_ALIGN_BOTTOM_RIGHT, -40, -30);
        lv_obj_set_style_radius(btn_apply, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_apply, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_apply_label = lv_label_create(btn_apply);
        lv_label_set_text(btn_apply_label, "apply");
        lv_obj_set_style_text_font(btn_apply_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_apply_label);

        // apply 按钮回调
        lv_obj_add_event_cb(btn_apply, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));

                                switch (self->_rf_chip_type)
                                {
                                case Rf_Chip_Type::SX1262:
                                    {
                                        self->_device_sx1262.auto_send.flag = lv_obj_has_state(self->_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
                                    
                                        const char* auto_send_text = lv_textarea_get_text(self->_registry.win.rf.setings.auto_send.textarea.auto_send_text);
                                        if((auto_send_text != nullptr) && (auto_send_text[0] != '\0'))  // 同时检查NULL和空字符串
                                        {
                                            self->_device_sx1262.auto_send.text = auto_send_text;
                                        }

                                        const char* auto_send_interval_text = lv_textarea_get_text(self->_registry.win.rf.setings.auto_send.textarea.auto_send_interval);
                                        if (auto_send_interval_text != nullptr && auto_send_interval_text[0] != '\0') // 同时检查NULL和空字符串
                                        {  
                                            uint32_t buffer = std::stoi(auto_send_interval_text);  

                                            // 限制范围
                                            if((buffer >= 1) && (buffer <= 1000000))
                                            {
                                                self->_device_sx1262.auto_send.interval = buffer;
                                            }
                                        }
                                    }
                                break;
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
                                case Rf_Chip_Type::CC1101:
                                    {
                                        self->_device_cc1101.auto_send.flag = lv_obj_has_state(self->_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
                                        
                                        const char* auto_send_text = lv_textarea_get_text(self->_registry.win.rf.setings.auto_send.textarea.auto_send_text);
                                        if((auto_send_text != nullptr) && (auto_send_text[0] != '\0'))  // 同时检查NULL和空字符串
                                        {
                                            self->_device_cc1101.auto_send.text = auto_send_text;
                                        }

                                        const char* auto_send_interval_text = lv_textarea_get_text(self->_registry.win.rf.setings.auto_send.textarea.auto_send_interval);
                                        if (auto_send_interval_text != nullptr && auto_send_interval_text[0] != '\0') // 同时检查NULL和空字符串
                                        {  
                                            uint32_t buffer = std::stoi(auto_send_interval_text);  

                                            // 限制范围
                                            if((buffer >= 1) && (buffer <= 1000000))
                                            {
                                                self->_device_cc1101.auto_send.interval = buffer;
                                            }
                                        }
                                    }
                                    break;
                                case Rf_Chip_Type::NRF24L01:
                                    {
                                        self->_device_nrf24l01.auto_send.flag = lv_obj_has_state(self->_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
                                        
                                        const char* auto_send_text = lv_textarea_get_text(self->_registry.win.rf.setings.auto_send.textarea.auto_send_text);
                                        if((auto_send_text != nullptr) && (auto_send_text[0] != '\0'))  // 同时检查NULL和空字符串
                                        {
                                            self->_device_nrf24l01.auto_send.text = auto_send_text;
                                        }

                                        const char* auto_send_interval_text = lv_textarea_get_text(self->_registry.win.rf.setings.auto_send.textarea.auto_send_interval);
                                        if (auto_send_interval_text != nullptr && auto_send_interval_text[0] != '\0') // 同时检查NULL和空字符串
                                        {  
                                            uint32_t buffer = std::stoi(auto_send_interval_text);  

                                            // 限制范围
                                            if((buffer >= 1) && (buffer <= 1000000))
                                            {
                                                self->_device_nrf24l01.auto_send.interval = buffer;
                                            }
                                        }
                                    }
                                    break;
#endif

                            default:
                                break;
                            }

                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
        create_keyboard(_registry.win.rf.setings.message_box.root);
#endif

        _registry.win.rf.setings.message_box.parameter_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.6);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.5);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.parameter_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(_registry.win.rf.setings.message_box.parameter_container, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_align_to(_registry.win.rf.setings.message_box.parameter_container, _registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);

        // 触摸设置消息框区域时隐藏键盘
        lv_obj_add_event_cb(_registry.win.rf.setings.message_box.parameter_container, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED)
                                {
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4
                                    lv_obj_add_flag(self->_registry.keyboard, LV_OBJ_FLAG_HIDDEN); // 隐藏键盘

                                    // 调整聊天框的大小
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.root_container, 450, self->_height * 0.7);
                                    lv_obj_center(self->_registry.win.rf.setings.message_box.root_container);
                                    lv_obj_align(self->_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);
                                    lv_obj_set_size(self->_registry.win.rf.setings.message_box.parameter_container, 450, self->_height * 0.6);
                                    lv_obj_align_to(self->_registry.win.rf.setings.message_box.parameter_container, self->_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);
#elif defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
                                    lv_group_remove_all_objs(self->_registry.keyboard_group);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
                                } }, LV_EVENT_ALL, this);

        lv_obj_t *msgbox_auto_send_control_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_auto_send_control_text, "auto send control");
        lv_obj_set_size(msgbox_auto_send_control_text, 280, 30);
        lv_obj_set_style_text_font(msgbox_auto_send_control_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align(msgbox_auto_send_control_text, LV_ALIGN_TOP_LEFT, 0, 0);

        _registry.win.rf.setings.auto_send.control_switch = lv_switch_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_obj_set_size(_registry.win.rf.setings.auto_send.control_switch, 90, 50);
        lv_obj_align_to(_registry.win.rf.setings.auto_send.control_switch, msgbox_auto_send_control_text, LV_ALIGN_OUT_RIGHT_MID, 10, 0);

        switch (_rf_chip_type)
        {
        case Rf_Chip_Type::SX1262:
            if (_device_sx1262.auto_send.flag == true)
            {
                lv_obj_add_state(_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
            }
            else
            {
                lv_obj_remove_state(_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
            }
            break;
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
        case Rf_Chip_Type::CC1101:
            if (_device_cc1101.auto_send.flag == true)
            {
                lv_obj_add_state(_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
            }
            else
            {
                lv_obj_remove_state(_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
            }
            break;
        case Rf_Chip_Type::NRF24L01:
            if (_device_nrf24l01.auto_send.flag == true)
            {
                lv_obj_add_state(_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
            }
            else
            {
                lv_obj_remove_state(_registry.win.rf.setings.auto_send.control_switch, LV_STATE_CHECKED);
            }
            break;
#endif

        default:
            break;
        }

        lv_obj_t *msgbox_auto_send_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_auto_send_text, "auto send text");
        lv_obj_set_size(msgbox_auto_send_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_auto_send_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_auto_send_text, msgbox_auto_send_control_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 30);

        _registry.win.rf.setings.auto_send.textarea.auto_send_text = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.auto_send.textarea.auto_send_text, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.auto_send.textarea.auto_send_text, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.auto_send.textarea.auto_send_text, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.auto_send.textarea.auto_send_text, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.auto_send.textarea.auto_send_text, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.auto_send.textarea.auto_send_text, true);

        switch (_rf_chip_type)
        {
        case Rf_Chip_Type::SX1262:
            lv_textarea_set_text(_registry.win.rf.setings.auto_send.textarea.auto_send_text, _device_sx1262.auto_send.text.c_str()); // 设置初始内容
            break;
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
        case Rf_Chip_Type::CC1101:
            lv_textarea_set_text(_registry.win.rf.setings.auto_send.textarea.auto_send_text, _device_cc1101.auto_send.text.c_str()); // 设置初始内容
            break;
        case Rf_Chip_Type::NRF24L01:
            lv_textarea_set_text(_registry.win.rf.setings.auto_send.textarea.auto_send_text, _device_nrf24l01.auto_send.text.c_str()); // 设置初始内容
            break;
#endif

        default:
            break;
        }

        lv_obj_set_style_text_font(_registry.win.rf.setings.auto_send.textarea.auto_send_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.auto_send.textarea.auto_send_text, msgbox_auto_send_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.auto_send.textarea.auto_send_text);

        lv_obj_t *msgbox_auto_send_interval = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_auto_send_interval, "auto send interval");
        lv_obj_set_size(msgbox_auto_send_interval, 300, 40);
        lv_obj_set_style_text_font(msgbox_auto_send_interval, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_auto_send_interval, _registry.win.rf.setings.auto_send.textarea.auto_send_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.auto_send.textarea.auto_send_interval = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, "0123456789"); // 只允许输入数字
        lv_obj_set_style_pad_top(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, true);
        char auto_send_interval_str[10];

        switch (_rf_chip_type)
        {
        case Rf_Chip_Type::SX1262:
            snprintf(auto_send_interval_str, sizeof(auto_send_interval_str), "%ld", _device_sx1262.auto_send.interval);
            break;
#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
        case Rf_Chip_Type::CC1101:
            snprintf(auto_send_interval_str, sizeof(auto_send_interval_str), "%ld", _device_cc1101.auto_send.interval);
            break;
        case Rf_Chip_Type::NRF24L01:
            snprintf(auto_send_interval_str, sizeof(auto_send_interval_str), "%ld", _device_nrf24l01.auto_send.interval);
            break;
#endif

        default:
            break;
        }

        lv_textarea_set_text(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, auto_send_interval_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.auto_send.textarea.auto_send_interval, msgbox_auto_send_interval, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.auto_send.textarea.auto_send_interval);

        lv_obj_t *auto_send_interval_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(auto_send_interval_unit_text, "ms");
        lv_obj_set_size(auto_send_interval_unit_text, 70, 40);
        lv_obj_set_style_text_font(auto_send_interval_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(auto_send_interval_unit_text, _registry.win.rf.setings.auto_send.textarea.auto_send_interval, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);
    }

    bool System::set_config_rf_params(Device_Sx1262 device_sx1262)
    {
        if (_win_rf_config_sx1262_params_callback != nullptr)
        {
            if (_win_rf_config_sx1262_params_callback(device_sx1262) == true)
            {
                return true;
            }
        }

        return false;
    }

    void System::set_rf_send_data_callback(std::string data)
    {
        if (_win_rf_send_data_callback != nullptr)
        {
            _win_rf_send_data_callback(data);
        }
    }

    void System::set_rf_status_callback(bool status)
    {
        if (_win_rf_status_callback != nullptr)
        {
            _win_rf_status_callback(status);
        }
    }

#if defined CONFIG_BOARD_TYPE_T_DISPLAY_P4_KEYBOARD
    void System::init_win_rf_setings_config_cc1101_params_message_box(void)
    {
        // 创建全屏灰色透明遮罩
        _registry.win.rf.setings.message_box.root = lv_obj_create(_registry.win.rf.setings.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root, _width, _height);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.rf.setings.message_box.root, LV_OPA_30, LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_align(_registry.win.rf.setings.message_box.root, LV_ALIGN_CENTER, 0, 0);
        lv_obj_add_flag(_registry.win.rf.setings.message_box.root, LV_OBJ_FLAG_CLICKABLE); // 添加触摸标志来禁止其他界面触摸

        _registry.win.rf.setings.message_box.root_container = lv_obj_create(_registry.win.rf.setings.message_box.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root_container, 450, _height * 0.7);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root_container, 15, LV_PART_MAIN);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root_container, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root_container, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(_registry.win.rf.setings.message_box.root_container, 16, LV_PART_MAIN);
        lv_obj_center(_registry.win.rf.setings.message_box.root_container);

        _registry.win.rf.setings.message_box.btn_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.btn_container, 450, 110);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_align(_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);

        lv_obj_t *btn_cancel = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_cancel, 150, 60);
        lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 40, -30);
        lv_obj_set_style_radius(btn_cancel, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_cancel, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_cancel_label = lv_label_create(btn_cancel);
        lv_label_set_text(btn_cancel_label, "cancel");
        lv_obj_set_style_text_font(btn_cancel_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_cancel_label);

        // cancel 按钮回调
        lv_obj_add_event_cb(btn_cancel, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

        lv_obj_t *btn_apply = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_apply, 150, 60);
        lv_obj_align(btn_apply, LV_ALIGN_BOTTOM_RIGHT, -40, -30);
        lv_obj_set_style_radius(btn_apply, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_apply, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_apply_label = lv_label_create(btn_apply);
        lv_label_set_text(btn_apply_label, "apply");
        lv_obj_set_style_text_font(btn_apply_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_apply_label);

        // apply 按钮回调
        lv_obj_add_event_cb(btn_apply, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));

                                Device_Cc1101 dc;

                                dc.params.rf_switch = static_cast<uint8_t>(lv_dropdown_get_selected(self->_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch));

                                const char* freq_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq);
                                if (freq_text != nullptr && freq_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    double buffer = std::stod(freq_text, nullptr);  

                                    // 限制范围
                                    if (buffer <= 300.0) 
                                    {
                                        dc.params.freq = 300.0;
                                    } 
                                    else if (buffer <= 348.0) 
                                    {
                                        dc.params.freq = buffer;
                                    } 
                                    else if (buffer < 387.0) 
                                    {
                                        dc.params.freq = 348.0;
                                    } 
                                    else if (buffer <= 464.0) 
                                    {
                                        dc.params.freq = buffer;
                                    } 
                                    else if (buffer < 779.0)
                                    {
                                        dc.params.freq = 464.0;
                                    } 
                                    else if (buffer <= 928.0) 
                                    {
                                        dc.params.freq = buffer;
                                    } 
                                    else 
                                    {
                                        dc.params.freq = 928.0;
                                    }
                                }

                                uint32_t bandwidth_buffer_index = lv_dropdown_get_selected(self->_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth);
                                dc.params.bandwidth = static_cast<Cc1101_Bw>(bandwidth_buffer_index);

                                const char* bit_rate_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate);
                                if (bit_rate_text != nullptr && bit_rate_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    float buffer = std::stof(bit_rate_text, nullptr);  

                                    // 限制范围
                                    if(buffer <= 0.025)
                                    {
                                        dc.params.bit_rate = 0.025;
                                    }
                                    else if(buffer <= 600.0)
                                    {
                                        dc.params.bit_rate = buffer;
                                    }
                                    else
                                    {
                                        dc.params.bit_rate = 600.0;
                                    }
                                }

                                const char* freq_deviation_khz_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz);
                                if (freq_deviation_khz_text != nullptr && freq_deviation_khz_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    float buffer = std::stof(freq_deviation_khz_text, nullptr);  

                                    // 限制范围
                                    if(buffer <= 1.587)
                                    {
                                        dc.params.freq_deviation_khz = 1.587;
                                    }
                                    else if(buffer <= 380.8)
                                    {
                                        dc.params.freq_deviation_khz = buffer;
                                    }
                                    else
                                    {
                                        dc.params.freq_deviation_khz = 380.8;
                                    }
                                }

                                const char* power_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.cc1101.textarea.power);
                                if (power_text != nullptr && power_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    int8_t buffer = std::stoi(power_text);  

                                    // 限制范围
                                    // 如果在范围内，选择最接近的较大允许值
                                    // 允许的值：-30, -20, -15, -10, 0, 5, 7, 10
                                    if(buffer <= -30) 
                                    {
                                        dc.params.power = -30;
                                    }
                                    else if(buffer <= -20) 
                                    {
                                        dc.params.power = -20;
                                    }
                                    else if(buffer <= -15) 
                                    {
                                        dc.params.power = -15;
                                    }
                                    else if(buffer <= -10) 
                                    {
                                        dc.params.power = -10;
                                    }
                                    else if(buffer <= 0) 
                                    {
                                        dc.params.power = 0;
                                    }
                                    else if(buffer <= 5) 
                                    {
                                        dc.params.power = 5;
                                    }
                                    else if(buffer <= 7) 
                                    {
                                        dc.params.power = 7;
                                    }
                                    else 
                                    {
                                        dc.params.power = 10;
                                    }
                                }

                                const char* preamble_length_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length);
                                if (preamble_length_text != nullptr && preamble_length_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    dc.params.preamble_length = std::stoi(preamble_length_text);  
                                }

                                const char* sync_word_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word);
                                if (sync_word_text != nullptr && sync_word_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    dc.params.sync_word = std::stoi(sync_word_text);  
                                }

                                if(self->set_config_rf_params(dc) == true)
                                {
                                    self->_device_cc1101.params = dc.params;
                                }

                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

        _registry.win.rf.setings.message_box.parameter_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.6);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.5);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.parameter_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(_registry.win.rf.setings.message_box.parameter_container, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_align_to(_registry.win.rf.setings.message_box.parameter_container, _registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);

        // 触摸设置消息框区域时隐藏键盘
        lv_obj_add_event_cb(_registry.win.rf.setings.message_box.parameter_container, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED)
                                {
                                    lv_group_remove_all_objs(self->_registry.keyboard_group);
                                } }, LV_EVENT_ALL, this);

        lv_obj_t *msgbox_rf_switch_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_rf_switch_text, "rf switch");
        lv_obj_set_size(msgbox_rf_switch_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_rf_switch_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align(msgbox_rf_switch_text, LV_ALIGN_TOP_LEFT, 0, 0);

        _registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch = lv_dropdown_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_dropdown_set_dir(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, LV_DIR_BOTTOM);
        lv_dropdown_set_options(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, "RF_315MHZ\n"
                                                                                                     "RF_434MHZ\n"
                                                                                                     "RF_868_915MHZ");
        lv_dropdown_set_selected(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, static_cast<uint32_t>(_device_cc1101.params.rf_switch));
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_min_width(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, 200, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_min_height(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, 30, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);  // 输入框字体
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT); // 下拉列表字体
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, msgbox_rf_switch_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        lv_obj_add_event_cb(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, [](lv_event_t *e)
                            {
                                lv_obj_t *dropdown = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);
                                
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    // // 强制下拉列表向下打开
                                    // lv_dropdown_set_dir(dropdown, LV_DIR_BOTTOM);
                                    // 获取弹出的下拉列表对象
                                    lv_obj_t *list = lv_dropdown_get_list(dropdown);
                                    // // 设置下拉列表最多显示100高度
                                    // lv_obj_set_height(list, 300);

                                    lv_obj_set_style_bg_color(list, lv_color_hex(0xEEE9E9), LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
                                    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT);
                                } }, LV_EVENT_ALL, NULL);

        lv_obj_t *msgbox_freq_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_freq_text, "freq");
        lv_obj_set_size(msgbox_freq_text, 100, 40);
        lv_obj_set_style_text_font(msgbox_freq_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_freq_text, _registry.win.rf.setings.config_rf_params.cc1101.dropdown.rf_switch, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.cc1101.textarea.freq = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, "0123456789."); // 只允许输入数字和小数点
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, true);
        char freq_str[15];
        snprintf(freq_str, sizeof(freq_str), "%.6f", _device_cc1101.params.freq);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, freq_str);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, msgbox_freq_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq);

        lv_obj_t *freq_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(freq_unit_text, "mhz");
        lv_obj_set_size(freq_unit_text, 70, 40);
        lv_obj_set_style_text_font(freq_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(freq_unit_text, _registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_bandwidth_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_bandwidth_text, "bandwidth");
        lv_obj_set_size(msgbox_bandwidth_text, 200, 40);
        lv_obj_set_style_text_font(msgbox_bandwidth_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_bandwidth_text, _registry.win.rf.setings.config_rf_params.cc1101.textarea.freq, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth = lv_dropdown_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_dropdown_set_dir(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, LV_DIR_BOTTOM);
        lv_dropdown_set_options(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, "BW_58\n"
                                                                                                     "BW_68\n"
                                                                                                     "BW_81\n"
                                                                                                     "BW_102\n"
                                                                                                     "BW_116\n"
                                                                                                     "BW_135\n"
                                                                                                     "BW_162\n"
                                                                                                     "BW_203\n"
                                                                                                     "BW_232\n"
                                                                                                     "BW_270\n"
                                                                                                     "BW_325\n"
                                                                                                     "BW_406\n"
                                                                                                     "BW_464\n"
                                                                                                     "BW_541\n"
                                                                                                     "BW_650\n"
                                                                                                     "BW_812");
        uint32_t buffer_index = static_cast<uint32_t>(_device_cc1101.params.bandwidth);
        lv_dropdown_set_selected(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, buffer_index);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_min_width(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, 200, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_min_height(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, 30, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);  // 输入框字体
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT); // 下拉列表字体
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, msgbox_bandwidth_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        lv_obj_add_event_cb(_registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, [](lv_event_t *e)
                            {
                                lv_obj_t *dropdown = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);
                                
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    // // 强制下拉列表向下打开
                                    // lv_dropdown_set_dir(dropdown, LV_DIR_BOTTOM);
                                    // 获取弹出的下拉列表对象
                                    lv_obj_t *list = lv_dropdown_get_list(dropdown);
                                    // // 设置下拉列表最多显示100高度
                                    // lv_obj_set_height(list, 300);
                                    lv_obj_set_style_bg_color(list, lv_color_hex(0xEEE9E9), LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_ACTIVE);
                                    lv_obj_set_style_border_width(list, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
                                    lv_obj_set_style_text_font(list, &lv_font_montserrat_24, LV_PART_ITEMS | LV_STATE_DEFAULT);
                                } }, LV_EVENT_ALL, NULL);

        lv_obj_t *bandwidth_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(bandwidth_unit_text, "khz");
        lv_obj_set_size(bandwidth_unit_text, 70, 40);
        lv_obj_set_style_text_font(bandwidth_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(bandwidth_unit_text, _registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_current_limit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_current_limit_text, "bit rate");
        lv_obj_set_size(msgbox_current_limit_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_current_limit_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_current_limit_text, _registry.win.rf.setings.config_rf_params.cc1101.dropdown.bandwidth, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, "0123456789."); // 只允许输入数字和小数点
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, true);
        char bit_rate_str[10];
        snprintf(bit_rate_str, sizeof(bit_rate_str), "%.3f", _device_cc1101.params.bit_rate);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, bit_rate_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, msgbox_current_limit_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate);

        lv_obj_t *msgbox_freq_deviation_khz_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_freq_deviation_khz_text, "freq deviation");
        lv_obj_set_size(msgbox_freq_deviation_khz_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_freq_deviation_khz_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_freq_deviation_khz_text, _registry.win.rf.setings.config_rf_params.cc1101.textarea.bit_rate, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, "0123456789."); // 只允许输入数字和小数点
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, true);
        char freq_deviation_khz_str[15];
        snprintf(freq_deviation_khz_str, sizeof(freq_deviation_khz_str), "%.6f", _device_cc1101.params.freq_deviation_khz);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, freq_deviation_khz_str);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, msgbox_freq_deviation_khz_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz);

        lv_obj_t *freq_deviation_khz_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(freq_deviation_khz_unit_text, "khz");
        lv_obj_set_size(freq_deviation_khz_unit_text, 70, 40);
        lv_obj_set_style_text_font(freq_deviation_khz_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(freq_deviation_khz_unit_text, _registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_power_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_power_text, "power");
        lv_obj_set_size(msgbox_power_text, 100, 40);
        lv_obj_set_style_text_font(msgbox_power_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_power_text, _registry.win.rf.setings.config_rf_params.cc1101.textarea.freq_deviation_khz, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.cc1101.textarea.power = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, "0123456789-"); // 只允许输入数字和负号
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, true);
        char power_str[10];
        snprintf(power_str, sizeof(power_str), "%d", _device_cc1101.params.power);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, power_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power, msgbox_power_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.cc1101.textarea.power);

        lv_obj_t *power_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(power_unit_text, "dbm");
        lv_obj_set_size(power_unit_text, 70, 40);
        lv_obj_set_style_text_font(power_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(power_unit_text, _registry.win.rf.setings.config_rf_params.cc1101.textarea.power, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_preamble_length = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_preamble_length, "preamble length");
        lv_obj_set_size(msgbox_preamble_length, 300, 40);
        lv_obj_set_style_text_font(msgbox_preamble_length, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_preamble_length, _registry.win.rf.setings.config_rf_params.cc1101.textarea.power, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, "0123456789"); // 只允许输入数字
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, true);
        char preamble_length_str[10];
        snprintf(preamble_length_str, sizeof(preamble_length_str), "%d", _device_cc1101.params.preamble_length);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, preamble_length_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, msgbox_preamble_length, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length);

        lv_obj_t *msgbox_sync_word = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_sync_word, "sync word");
        lv_obj_set_size(msgbox_sync_word, 300, 40);
        lv_obj_set_style_text_font(msgbox_sync_word, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_sync_word, _registry.win.rf.setings.config_rf_params.cc1101.textarea.preamble_length, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, "0123456789"); // 只允许输入数字
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, true);
        char sync_word_str[10];
        snprintf(sync_word_str, sizeof(sync_word_str), "%d", _device_cc1101.params.sync_word);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, sync_word_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word, msgbox_sync_word, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.cc1101.textarea.sync_word);
    }

    void System::init_win_rf_setings_config_nrf24l01_params_message_box(void)
    {
        // 创建全屏灰色透明遮罩
        _registry.win.rf.setings.message_box.root = lv_obj_create(_registry.win.rf.setings.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root, _width, _height);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(_registry.win.rf.setings.message_box.root, LV_OPA_30, LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root, 0, LV_PART_MAIN);
        lv_obj_align(_registry.win.rf.setings.message_box.root, LV_ALIGN_CENTER, 0, 0);
        lv_obj_add_flag(_registry.win.rf.setings.message_box.root, LV_OBJ_FLAG_CLICKABLE); // 添加触摸标志来禁止其他界面触摸

        _registry.win.rf.setings.message_box.root_container = lv_obj_create(_registry.win.rf.setings.message_box.root);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.root_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.root_container, 450, _height * 0.7);
        lv_obj_set_style_radius(_registry.win.rf.setings.message_box.root_container, 15, LV_PART_MAIN);
        lv_obj_set_style_bg_color(_registry.win.rf.setings.message_box.root_container, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.root_container, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(_registry.win.rf.setings.message_box.root_container, 16, LV_PART_MAIN);
        lv_obj_center(_registry.win.rf.setings.message_box.root_container);

        _registry.win.rf.setings.message_box.btn_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_size(_registry.win.rf.setings.message_box.btn_container, 450, 110);
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.btn_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_align(_registry.win.rf.setings.message_box.btn_container, LV_ALIGN_BOTTOM_MID, 0, 0);

        lv_obj_t *btn_cancel = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_cancel, 150, 60);
        lv_obj_align(btn_cancel, LV_ALIGN_BOTTOM_LEFT, 40, -30);
        lv_obj_set_style_radius(btn_cancel, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_cancel, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_cancel_label = lv_label_create(btn_cancel);
        lv_label_set_text(btn_cancel_label, "cancel");
        lv_obj_set_style_text_font(btn_cancel_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_cancel_label);

        // cancel 按钮回调
        lv_obj_add_event_cb(btn_cancel, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

        lv_obj_t *btn_apply = lv_button_create(_registry.win.rf.setings.message_box.btn_container);
        lv_obj_set_size(btn_apply, 150, 60);
        lv_obj_align(btn_apply, LV_ALIGN_BOTTOM_RIGHT, -40, -30);
        lv_obj_set_style_radius(btn_apply, 10, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(btn_apply, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT); // 去除按钮阴影
        lv_obj_t *btn_apply_label = lv_label_create(btn_apply);
        lv_label_set_text(btn_apply_label, "apply");
        lv_obj_set_style_text_font(btn_apply_label, &lv_font_montserrat_26, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_center(btn_apply_label);

        // apply 按钮回调
        lv_obj_add_event_cb(btn_apply, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));

                                Device_Nrf24l01 dn;

                                const char* freq_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq);
                                if (freq_text != nullptr && freq_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    double buffer = std::stod(freq_text, nullptr);  

                                    // 限制范围
                                    if(buffer <= 2400.0)
                                    {
                                        dn.params.freq = 2400.0;
                                    }
                                    else if(buffer <= 2525.0)
                                    {
                                        dn.params.freq = buffer;
                                    }
                                    else
                                    {
                                        dn.params.freq = 2525.0;
                                    }
                                }

                                const char* bit_rate_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate);
                                if (bit_rate_text != nullptr && bit_rate_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    float buffer = std::stof(bit_rate_text, nullptr);  

                                    // 限制范围
                                    // 如果在范围内，选择最接近的较大允许值
                                    // 允许的值：250, 1000, 2000
                                    if(buffer <= 250) 
                                    {
                                        dn.params.bit_rate = 250;
                                    }
                                    else if(buffer <= 1000) 
                                    {
                                        dn.params.bit_rate = 1000;
                                    }
                                    else
                                    {
                                        dn.params.bit_rate = 2000;
                                    }
                                }

                                const char* power_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power);
                                if (power_text != nullptr && power_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    int8_t buffer = std::stoi(power_text);  

                                    // 限制范围
                                    // 如果在范围内，选择最接近的较大允许值
                                    // 允许的值：-18, -12, -6, 0
                                    if(buffer <= -18) 
                                    {
                                        dn.params.power = -18;
                                    }
                                    else if(buffer <= -12) 
                                    {
                                        dn.params.power = -12;
                                    }
                                    else if(buffer <= -6) 
                                    {
                                        dn.params.power = -6;
                                    }
                                    else 
                                    {
                                        dn.params.power = 0;
                                    }
                                }

                                const char* address_width_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width);
                                if (address_width_text != nullptr && address_width_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    uint8_t buffer = std::stoi(address_width_text);  

                                    // 限制范围
                                    // 如果在范围内，选择最接近的较大允许值
                                    // 允许的值：3, 4, 5
                                    if(buffer <= 3) 
                                    {
                                        dn.params.address_width = 3;
                                    }
                                    else if(buffer <= 4) 
                                    {
                                        dn.params.address_width = 4;
                                    }
                                    else 
                                    {
                                        dn.params.address_width = 5;
                                    }
                                }

                                const char* address_text = lv_textarea_get_text(self->_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address);
                                if (address_text != nullptr && address_text[0] != '\0') // 同时检查NULL和空字符串
                                {  
                                    dn.params.address = std::stoull(address_text);  
                                }

                                if(self->set_config_rf_params(dn) == true)
                                {
                                    self->_device_nrf24l01.params = dn.params;
                                }

                                lv_obj_delete(self->_registry.win.rf.setings.message_box.root); }, LV_EVENT_CLICKED, this);

        _registry.win.rf.setings.message_box.parameter_container = lv_obj_create(_registry.win.rf.setings.message_box.root_container);
        lv_obj_set_style_pad_top(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.message_box.parameter_container, 30, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.6);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_set_size(_registry.win.rf.setings.message_box.parameter_container, 450, _height * 0.5);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_obj_set_style_border_width(_registry.win.rf.setings.message_box.parameter_container, 0, (lv_style_selector_t)LV_PART_MAIN); // 移除边框
        lv_obj_set_scrollbar_mode(_registry.win.rf.setings.message_box.parameter_container, LV_SCROLLBAR_MODE_ACTIVE);
        lv_obj_align_to(_registry.win.rf.setings.message_box.parameter_container, _registry.win.rf.setings.message_box.btn_container, LV_ALIGN_OUT_TOP_MID, 0, 0);

        // 触摸设置消息框区域时隐藏键盘
        lv_obj_add_event_cb(_registry.win.rf.setings.message_box.parameter_container, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED)
                                {
                                    lv_group_remove_all_objs(self->_registry.keyboard_group);
                                } }, LV_EVENT_ALL, this);

        lv_obj_t *msgbox_freq_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_freq_text, "freq");
        lv_obj_set_size(msgbox_freq_text, 100, 40);
        lv_obj_set_style_text_font(msgbox_freq_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align(msgbox_freq_text, LV_ALIGN_TOP_LEFT, 0, 0);

        _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, "0123456789."); // 只允许输入数字和小数点
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, true);
        char freq_str[15];
        snprintf(freq_str, sizeof(freq_str), "%.6f", _device_nrf24l01.params.freq);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, freq_str);
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, msgbox_freq_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq);

        lv_obj_t *freq_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(freq_unit_text, "mhz");
        lv_obj_set_size(freq_unit_text, 70, 40);
        lv_obj_set_style_text_font(freq_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(freq_unit_text, _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_current_limit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_current_limit_text, "bit rate");
        lv_obj_set_size(msgbox_current_limit_text, 300, 40);
        lv_obj_set_style_text_font(msgbox_current_limit_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_current_limit_text, _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.freq, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, "0123456789."); // 只允许输入数字和小数点
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, true);
        char bit_rate_str[10];
        snprintf(bit_rate_str, sizeof(bit_rate_str), "%.1f", _device_nrf24l01.params.bit_rate);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, bit_rate_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, msgbox_current_limit_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate);

        lv_obj_t *msgbox_power_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_power_text, "power");
        lv_obj_set_size(msgbox_power_text, 100, 40);
        lv_obj_set_style_text_font(msgbox_power_text, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_power_text, _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.bit_rate, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, "0123456789-"); // 只允许输入数字和负号
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, true);
        char power_str[10];
        snprintf(power_str, sizeof(power_str), "%d", _device_nrf24l01.params.power);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, power_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, msgbox_power_text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power);

        lv_obj_t *power_unit_text = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(power_unit_text, "dbm");
        lv_obj_set_size(power_unit_text, 70, 40);
        lv_obj_set_style_text_font(power_unit_text, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(power_unit_text, _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, LV_ALIGN_OUT_RIGHT_BOTTOM, 10, 0);

        lv_obj_t *msgbox_address_width = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_address_width, "address width");
        lv_obj_set_size(msgbox_address_width, 300, 40);
        lv_obj_set_style_text_font(msgbox_address_width, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_address_width, _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.power, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, "0123456789"); // 只允许输入数字
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, true);
        char address_width_str[10];
        snprintf(address_width_str, sizeof(address_width_str), "%d", _device_nrf24l01.params.address_width);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, address_width_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, msgbox_address_width, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width);

        lv_obj_t *msgbox_address = lv_label_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_label_set_text(msgbox_address, "address");
        lv_obj_set_size(msgbox_address, 300, 40);
        lv_obj_set_style_text_font(msgbox_address, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(msgbox_address, _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address_width, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 10);

        _registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address = lv_textarea_create(_registry.win.rf.setings.message_box.parameter_container);
        lv_textarea_set_accepted_chars(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, "0123456789"); // 只允许输入数字
        lv_obj_set_style_pad_top(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_bottom(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_left(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_style_pad_right(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, 15, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DEFAULT);
        lv_obj_set_width(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, 300);
        lv_textarea_set_one_line(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, true);
        char address_str[20];
        snprintf(address_str, sizeof(address_str), "%lld", _device_nrf24l01.params.address);
        lv_textarea_set_text(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, address_str); // 设置初始内容
        lv_obj_set_style_text_font(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, &lv_font_montserrat_24, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address, msgbox_address, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 0);

        init_win_rf_setings_keyboard_position_event_cb(_registry.win.rf.setings.config_rf_params.nrf24l01.textarea.address);
    }

    bool System::set_config_rf_params(Device_Cc1101 device_cc1101)
    {
        if (_win_rf_config_cc1101_params_callback != nullptr)
        {
            if (_win_rf_config_cc1101_params_callback(device_cc1101) == true)
            {
                return true;
            }
        }

        return false;
    }

    bool System::set_config_rf_params(Device_Nrf24l01 device_nrf24l01)
    {
        if (_win_rf_config_nrf24l01_params_callback != nullptr)
        {
            if (_win_rf_config_nrf24l01_params_callback(device_nrf24l01) == true)
            {
                return true;
            }
        }

        return false;
    }

#endif
} // namespace Lvgl_Ui
