/*
 * ui_camera.cpp — Camera preview screen (mechanically split from lvgl_ui.cpp).
 */
#include "ui_internal.h"

namespace Lvgl_Ui
{
    void System::set_camera_status(bool status)
    {
        if (_win_camera_status_callback != nullptr)
        {
            _win_camera_status_callback(status);
        }
    }

    void System::init_win_camera(void)
    {
        // 主界面
        _registry.win.camera.root = lv_obj_create(NULL);

        lv_obj_set_style_bg_color(_registry.win.camera.root, lv_color_black(), (lv_style_selector_t)LV_PART_MAIN);
        lv_obj_set_size(_registry.win.camera.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.camera.root, LV_SCROLLBAR_MODE_OFF);

        // // 创建画布来显示摄像头数据
        // _registry.win.camera.canvas = lv_canvas_create(_registry.win.camera.root);
        // lv_canvas_set_buffer(_registry.win.camera.canvas, _lv_color_win_draw_buf.get(), _width, _height, LVGL_COLOR_FORMAT);
        // lv_canvas_fill_bg(_registry.win.camera.canvas, lv_color_black(), LV_OPA_COVER);
        // lv_obj_center(_registry.win.camera.canvas);

        lv_obj_add_event_cb(_registry.win.camera.root, [](lv_event_t *e)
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

        init_status_bar(_registry.win.camera.root);

        lv_obj_update_layout(_registry.win.camera.root);

        set_camera_status(true);

        _current_win = Current_Win::CAMERA;
    }

} // namespace Lvgl_Ui
