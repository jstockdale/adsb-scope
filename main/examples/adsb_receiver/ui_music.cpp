/*
 * ui_music.cpp — Music player screen and background album-art/scan worker (mechanically split from lvgl_ui.cpp).
 */
#include "ui_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "music_player.h"
#include "driver/jpeg_decode.h"
#include <atomic>

namespace Lvgl_Ui
{
    // ─── Album Art: HW JPEG decode + fallback ──────────────────────────────

    // Persistent decoded pixel buffer and LVGL image descriptor (allocated once, never freed)
    static uint8_t  *s_art_pixels = nullptr;     // PSRAM: decoded RGB565 pixels
    static size_t    s_art_pixels_alloc = 0;     // allocated size
    static lv_image_dsc_t s_art_dsc = {};        // LVGL image descriptor: what the widget shows (s_art_shown)
    static int       s_art_track_idx = -1;       // track index of current art (-1 = none)

    // ─── Music SD work off the LVGL task ───────────────────────────────────
    // Scanning /sdcard/music and loading + decoding album art read the card
    // (and a big APIC tag can take a while), so they run on music_io_task.
    // The LVGL task posts requests and, on the screen's timer, takes finished
    // results. The worker decodes into s_art_pixels (described by
    // s_art_work_dsc); the LVGL task copies a finished picture into
    // s_art_shown, the buffer the widget draws from, so the worker never
    // writes a buffer LVGL may be reading. Ownership of s_art_pixels passes
    // through s_art_ready: -2 the worker's, otherwise a picture for that track
    // waiting for the LVGL task, which hands the buffer back by setting -2.
    static lv_image_dsc_t s_art_work_dsc = {};   // the worker's result in s_art_pixels
    static uint8_t  *s_art_shown = nullptr;      // PSRAM: the picture on screen
    #define ART_SHOWN_MAX_BYTES (544 * 544 * 2)  // ART_DISPLAY_SIZE squared, RGB565
    static std::atomic<int>  s_art_want{-2};     // track whose art the screen wants (-2 none)
    static std::atomic<int>  s_art_ready{-2};    // track whose art waits in s_art_pixels (-2 none)
    // Taking a picture (the LVGL task), dropping it (the screen closing) and
    // publishing one (the worker) happen under s_art_lock, so s_art_ready
    // leaves a track number for -2 only there; the worker frees s_art_pixels
    // only while it is -2. The worker publishes nothing to a closed screen.
    static SemaphoreHandle_t s_art_lock = nullptr;
    static bool              s_art_screen_open = false;   // under s_art_lock
    static std::atomic<bool> s_music_scan_want{false};
    static std::atomic<bool> s_music_scanning{false};  // the track list is being rewritten
    static std::atomic<int>  s_music_scan_gen{0};      // count of finished scans
    static TaskHandle_t      s_music_io_task = nullptr;
    static void music_io_kick(void) { if (s_music_io_task) xTaskNotifyGive(s_music_io_task); }
    // The controls and the track list leave the list alone while it is rewritten
    static bool music_list_busy(void) { return s_music_scan_want.load() || s_music_scanning.load(); }

    // Max art pixel buffer: 1024x1024 (padded to 16) RGB565 = 2MB PSRAM.
    // Covers virtually all embedded album art. After decode, we downscale
    // in-place to display size (544x544) to minimize LVGL render cost.
    #define ART_PIXEL_MAX_W  1024   // max decode width
    #define ART_PIXEL_MAX_H  1024   // max decode height
    #define ART_PIXEL_BUF_SIZE (ART_PIXEL_MAX_W * ART_PIXEL_MAX_H * 2)
    #define ART_DISPLAY_SIZE 544    // target display size (padded to 16 for HW compat)

    // The HW JPEG decoder and the 2 MB decode buffer exist only while the
    // worker has art to make: art_ensure_resources() before a picture,
    // art_release_resources() once none is wanted (plan S4: they used to be
    // kept from the first open of the Music screen on, 2 MB of PSRAM).
    static jpeg_decoder_handle_t s_jpeg_decoder = NULL;

    static bool art_ensure_resources(void) {
        if (!s_art_pixels) {
            // Must use jpeg_alloc_decoder_mem for DMA-aligned output buffer
            jpeg_decode_memory_alloc_cfg_t mem_cfg = {
                .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER,
            };
            size_t actual_size = 0;
            s_art_pixels = (uint8_t *)jpeg_alloc_decoder_mem(ART_PIXEL_BUF_SIZE, &mem_cfg, &actual_size);
            s_art_pixels_alloc = s_art_pixels ? actual_size : 0;
            if (s_art_pixels)
                ESP_LOGI("ART", "Allocated %u bytes for art pixels (DMA-aligned, PSRAM)", (unsigned)actual_size);
            else
                ESP_LOGE("ART", "Failed to allocate art pixel buffer (%u bytes)", (unsigned)ART_PIXEL_BUF_SIZE);
        }
        if (!s_jpeg_decoder) {
            jpeg_decode_engine_cfg_t eng_cfg = {
                .intr_priority = 0,
                .timeout_ms = 1000,
            };
            esp_err_t err = jpeg_new_decoder_engine(&eng_cfg, &s_jpeg_decoder);
            if (err != ESP_OK || !s_jpeg_decoder) {
                ESP_LOGE("ART", "Failed to acquire JPEG decoder: 0x%x", err);
                s_jpeg_decoder = NULL;
            }
        }
        return s_art_pixels && s_jpeg_decoder;
    }

    // music_io_task only, while it owns s_art_pixels (s_art_ready is -2)
    static void art_release_resources(void) {
        if (s_art_pixels) {
            free(s_art_pixels);   // from jpeg_alloc_decoder_mem
            s_art_pixels = nullptr;
            s_art_pixels_alloc = 0;
            s_art_work_dsc.data = nullptr;
            ESP_LOGI("ART", "Released the art pixel buffer");
        }
        if (s_jpeg_decoder) {
            jpeg_del_decoder_engine(s_jpeg_decoder);
            s_jpeg_decoder = NULL;
        }
    }

    // In-place box downscale RGB565 pixels in a buffer.
    // Safe because output is always smaller — we write rows we've already read.
    static void downscale_rgb565_inplace(uint8_t *buf, int src_w, int src_h, int dst_w, int dst_h) {
        uint16_t *src = (uint16_t *)buf;
        uint16_t *dst = (uint16_t *)buf;

        for (int dy = 0; dy < dst_h; dy++) {
            int sy0 = (dy * src_h) / dst_h;
            int sy1 = ((dy + 1) * src_h) / dst_h;
            if (sy1 <= sy0) sy1 = sy0 + 1;

            for (int dx = 0; dx < dst_w; dx++) {
                int sx0 = (dx * src_w) / dst_w;
                int sx1 = ((dx + 1) * src_w) / dst_w;
                if (sx1 <= sx0) sx1 = sx0 + 1;

                // Box filter: average all source pixels in this cell
                uint32_t r_acc = 0, g_acc = 0, b_acc = 0;
                int count = 0;
                for (int sy = sy0; sy < sy1 && sy < src_h; sy++) {
                    for (int sx = sx0; sx < sx1 && sx < src_w; sx++) {
                        uint16_t px = src[sy * src_w + sx];
                        r_acc += (px >> 11) & 0x1F;
                        g_acc += (px >> 5) & 0x3F;
                        b_acc += px & 0x1F;
                        count++;
                    }
                }
                if (count > 0) {
                    dst[dy * dst_w + dx] = ((r_acc / count) << 11) |
                                           ((g_acc / count) << 5) |
                                           (b_acc / count);
                }
            }
        }
    }

    // Fallback: generate a gradient image for tracks without embedded art.
    // Uses a simple color derived from the track title hash.
    // Writes directly into persistent s_art_pixels (no allocation).
    static void generate_fallback_art(int width, int height) {
        if (!s_art_pixels) return;
        size_t needed = width * height * 2;  // RGB565
        if (needed > s_art_pixels_alloc) return;  // shouldn't happen with 270x270

        // Hash track title for color seed
        music_player_info_t info = music_player_get_info();
        uint32_t hash = 0x811c9dc5;
        if (info.title) {
            for (const char *p = info.title; *p; p++)
                hash = (hash ^ (uint8_t)*p) * 0x01000193;
        }

        // Two complementary colors from hash
        uint8_t r1 = (hash >> 0) & 0x7F;   // darker tones
        uint8_t g1 = (hash >> 8) & 0x7F;
        uint8_t b1 = (hash >> 16) & 0x7F;
        uint8_t r2 = 0x40 + ((hash >> 4) & 0x3F);
        uint8_t g2 = 0x40 + ((hash >> 12) & 0x3F);
        uint8_t b2 = 0x40 + ((hash >> 20) & 0x3F);

        uint16_t *px = (uint16_t *)s_art_pixels;
        for (int y = 0; y < height; y++) {
            int t = (y * 255) / (height - 1);  // 0..255 vertical gradient
            uint8_t r = r1 + ((r2 - r1) * t) / 255;
            uint8_t g = g1 + ((g2 - g1) * t) / 255;
            uint8_t b = b1 + ((b2 - b1) * t) / 255;
            uint16_t rgb565 = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
            for (int x = 0; x < width; x++) {
                px[y * width + x] = rgb565;
            }
        }

        s_art_work_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_art_work_dsc.header.w = width;
        s_art_work_dsc.header.h = height;
        s_art_work_dsc.data_size = needed;
        s_art_work_dsc.data = s_art_pixels;
    }

    // Decode JPEG album art using ESP32-P4 hardware JPEG decoder.
    // Uses persistent s_art_pixels buffer and s_jpeg_decoder engine.
    // If the decoded image is larger than ART_DISPLAY_SIZE, downscales in-place.
    // Returns true if decode succeeded and s_art_dsc is ready for LVGL.
    static bool decode_album_art_jpeg(void) {
        size_t jpeg_size = 0;
        const uint8_t *jpeg_data = music_player_get_album_art(&jpeg_size);
        if (!jpeg_data || jpeg_size < 100) return false;
        if (!s_art_pixels || !s_jpeg_decoder) return false;

        // Get image dimensions
        jpeg_decode_picture_info_t pic_info = {};
        esp_err_t err = jpeg_decoder_get_info(jpeg_data, jpeg_size, &pic_info);
        if (err != ESP_OK) {
            ESP_LOGW("ART", "JPEG get_info failed: 0x%x", err);
            return false;
        }

        ESP_LOGI("ART", "JPEG: %lux%lu", (unsigned long)pic_info.width, (unsigned long)pic_info.height);

        // HW decoder pads output to multiples of 16
        uint32_t out_w = (pic_info.width + 15) & ~15;
        uint32_t out_h = (pic_info.height + 15) & ~15;
        size_t needed = out_w * out_h * 2;  // RGB565

        // Check if decoded image fits in our pre-allocated buffer
        if (needed > s_art_pixels_alloc) {
            ESP_LOGW("ART", "JPEG %lux%lu too large for buffer (%u > %u)",
                     (unsigned long)out_w, (unsigned long)out_h,
                     (unsigned)needed, (unsigned)s_art_pixels_alloc);
            return false;
        }

        // Decode to RGB565 using persistent HW decoder
        jpeg_decode_cfg_t dec_cfg = {
            .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
            .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,  // LVGL expects BGR565
            .conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
        };

        uint32_t out_size = 0;
        err = jpeg_decoder_process(s_jpeg_decoder, &dec_cfg, jpeg_data, jpeg_size,
                                   s_art_pixels, s_art_pixels_alloc, &out_size);

        if (err != ESP_OK) {
            ESP_LOGW("ART", "JPEG decode failed: 0x%x", err);
            return false;
        }

        // Downscale in-place if larger than display size.
        // Box filter averages source pixels — no extra allocation.
        uint32_t final_w = out_w;
        uint32_t final_h = out_h;
        if (out_w > ART_DISPLAY_SIZE || out_h > ART_DISPLAY_SIZE) {
            // Scale proportionally to fit ART_DISPLAY_SIZE, pad to 16
            float scale = (float)ART_DISPLAY_SIZE / (out_w > out_h ? out_w : out_h);
            final_w = ((uint32_t)(out_w * scale) + 15) & ~15;
            final_h = ((uint32_t)(out_h * scale) + 15) & ~15;
            if (final_w < 16) final_w = 16;
            if (final_h < 16) final_h = 16;

            ESP_LOGI("ART", "Downscaling %lux%lu → %lux%lu",
                     (unsigned long)out_w, (unsigned long)out_h,
                     (unsigned long)final_w, (unsigned long)final_h);
            downscale_rgb565_inplace(s_art_pixels, out_w, out_h, final_w, final_h);
        }

        ESP_LOGI("ART", "Art ready: %lux%lu RGB565", (unsigned long)final_w, (unsigned long)final_h);

        s_art_work_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_art_work_dsc.header.w = final_w;
        s_art_work_dsc.header.h = final_h;
        s_art_work_dsc.data_size = final_w * final_h * 2;
        s_art_work_dsc.data = s_art_pixels;

        return true;
    }

    // The worker: card scans and album art, one request at a time.
    static void music_io_task(void *arg) {
        (void)arg;
        for (;;) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            if (s_music_scan_want.load()) {
                // Busy is never seen clear while the list changes: scanning is
                // set before the request is taken, and cleared only after the
                // finished scan is counted.
                s_music_scanning = true;
                s_music_scan_want = false;
                // Only while stopped, as before: playback reads the track list
                if (music_player_get_info().state == MUSIC_STATE_STOPPED) music_player_scan();
                s_art_want = -2;        // a track number from before the scan may mean another track now
                s_music_scan_gen++;
                s_music_scanning = false;
            }
            if (s_art_ready.load() != -2) continue;   // the last picture is not taken yet
            const int idx = s_art_want.exchange(-2);
            if (idx == -2) {
                // Nothing to make: the picture was taken (the screen keeps its
                // own copy) or dropped. Give the decode memory back.
                art_release_resources();
                continue;
            }
            if (!art_ensure_resources()) {
                ESP_LOGW("ART", "Art resources unavailable");
                art_release_resources();   // whichever half was had
                continue;
            }
            bool has_art = idx >= 0 && music_player_load_album_art(idx) && decode_album_art_jpeg();
            if (!has_art) {
                ESP_LOGI("ART", "No embedded art for track %d, using gradient", idx);
                generate_fallback_art(270, 270);  // half-size, LVGL will scale up to 540
            }
            xSemaphoreTake(s_art_lock, portMAX_DELAY);
            if (s_art_screen_open && s_art_work_dsc.data && s_art_work_dsc.data_size <= ART_SHOWN_MAX_BYTES)
                s_art_ready = idx;
            const bool published = s_art_ready.load() != -2;
            xSemaphoreGive(s_art_lock);
            if (!published) xTaskNotifyGive(s_music_io_task);   // come round once more, to free
        }
    }

    static bool music_io_start(void) {
        if (s_music_io_task) return true;
        if (!s_art_lock) s_art_lock = xSemaphoreCreateMutex();
        if (!s_art_lock) return false;
        if (xTaskCreateWithCaps(music_io_task, "music_io", 6 * 1024, nullptr, 2, &s_music_io_task,
                                MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE("ART", "music_io task not started - no scans or album art");
            s_music_io_task = nullptr;
            return false;
        }
        return true;
    }

    // LVGL task: show a finished picture, then ask for the given track's art
    // if that is not the one shown or on its way. Called from init_win_music
    // and the screen's timer.
    static void refresh_album_art(lv_obj_t *art_widget, int track_idx) {
        if (!art_widget || !s_art_lock) return;   // no worker, no art
        xSemaphoreTake(s_art_lock, portMAX_DELAY);
        const int ready = s_art_ready.load();
        if (ready != -2) {
            if (!s_art_shown)
                s_art_shown = (uint8_t *)heap_caps_malloc(ART_SHOWN_MAX_BYTES, MALLOC_CAP_SPIRAM);
            if (s_art_shown) {
                memcpy(s_art_shown, s_art_work_dsc.data, s_art_work_dsc.data_size);
                s_art_dsc = s_art_work_dsc;
                s_art_dsc.data = s_art_shown;
                s_art_track_idx = ready;
                lv_image_set_src(art_widget, &s_art_dsc);
                lv_obj_set_size(art_widget, 540, 540);
                lv_image_set_inner_align(art_widget, LV_IMAGE_ALIGN_STRETCH);
                // Force redraw - same &s_art_dsc pointer but different pixel data
                lv_obj_invalidate(art_widget);
            }
            s_art_ready = -2;     // s_art_pixels is the worker's again
            xSemaphoreGive(s_art_lock);
            music_io_kick();      // it may have a newer request waiting
        } else {
            xSemaphoreGive(s_art_lock);
        }
        if (track_idx != s_art_track_idx && track_idx != s_art_want.load()) {
            s_art_want = track_idx;
            music_io_kick();
        }
    }

    void System::init_win_music(void)
    {
        // Re-scan SD card for tracks every time window opens.
        // Handles: SD card inserted/removed, files added/deleted since boot.
        // Only scan if not currently playing — avoids overwriting track data mid-playback.
        // The scan runs on music_io_task; the timer below finishes opening the
        // screen (track list, auto-play) once it is done.
        music_player_info_t pre_info = music_player_get_info();
        static int s_scan_gen_seen = 0;
        static bool s_autoplay_pending = false;
        const bool io_up = music_io_start();
        if (io_up) {
            xSemaphoreTake(s_art_lock, portMAX_DELAY);
            s_art_screen_open = true;
            xSemaphoreGive(s_art_lock);
        }
        s_autoplay_pending = false;   // a scan left unfinished by an earlier visit does not count
        if (pre_info.state == MUSIC_STATE_STOPPED && io_up) {
            s_scan_gen_seen = s_music_scan_gen.load();
            s_autoplay_pending = true;
            s_music_scan_want = true;
            music_io_kick();
        }

        // 主界面
        _registry.win.music.root = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(_registry.win.music.root, lv_color_hex(0xE0DFDE), (lv_style_selector_t)LV_PART_MAIN);

        lv_obj_t *album_cover_img = lv_image_create(_registry.win.music.root);
        _registry.win.music.album_art = album_cover_img;
        lv_obj_set_size(album_cover_img, 540, 540);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_align(album_cover_img, LV_ALIGN_TOP_MID, 0, 50);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_align(album_cover_img, LV_ALIGN_TOP_MID, -330, 20);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        // Load album art for current track (HW JPEG decode or fallback gradient)
        {
            music_player_info_t minfo_art = music_player_get_info();
            s_art_track_idx = -1;  // force refresh
            refresh_album_art(album_cover_img, minfo_art.track_index);
        }

        lv_obj_set_size(_registry.win.music.root, _width, _height);
        lv_obj_set_scrollbar_mode(_registry.win.music.root, LV_SCROLLBAR_MODE_OFF);

        // ─── Close button (upper right) ────────────────────────────────
        {
            lv_obj_t *close_btn = lv_button_create(_registry.win.music.root);
            lv_obj_set_size(close_btn, 50, 50);
            lv_obj_set_style_bg_color(close_btn, lv_color_black(), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(close_btn, 120, LV_PART_MAIN);
            lv_obj_set_style_shadow_width(close_btn, 0, LV_PART_MAIN);
            lv_obj_set_style_border_width(close_btn, 0, LV_PART_MAIN);
            lv_obj_set_style_radius(close_btn, 25, LV_PART_MAIN);  // circle
#if defined SCREEN_ROTATION_DIRECTION_0
            lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, -15, 55);
#elif defined SCREEN_ROTATION_DIRECTION_90
            lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, -15, 25);
#endif
            lv_obj_t *close_lbl = lv_label_create(close_btn);
            lv_label_set_text(close_lbl, LV_SYMBOL_CLOSE);
            lv_obj_set_style_text_color(close_lbl, lv_color_white(), LV_PART_MAIN);
            lv_obj_center(close_lbl);

            lv_obj_add_event_cb(close_btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                self->set_vibration();
                self->return_home();
                self->_edge_touch_flag = false;
            }, LV_EVENT_ALL, this);
        }

        lv_obj_t *song_name_btn = lv_button_create(_registry.win.music.root);
        lv_obj_set_size(song_name_btn, 460, 60);
        lv_obj_set_style_radius(song_name_btn, LV_RADIUS_CIRCLE, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(song_name_btn, lv_color_black(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(song_name_btn, 60, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(song_name_btn, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_align(song_name_btn, LV_ALIGN_TOP_MID, 0, 600);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_align(song_name_btn, LV_ALIGN_TOP_LEFT, 560, 70);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

        lv_obj_t *song_name_label = lv_label_create(song_name_btn);
        music_player_info_t minfo = music_player_get_info();
        lv_label_set_text(song_name_label, minfo.title);
        lv_label_set_long_mode(song_name_label, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_width(song_name_label, 420);
        _registry.win.music.label.song_name = song_name_label;
        lv_obj_set_style_text_color(song_name_label, lv_color_white(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(song_name_label, &lvgl_font_misans_bold_27, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(song_name_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_center(song_name_label);

        lv_obj_t *artist_btn = lv_button_create(_registry.win.music.root);
        lv_obj_set_size(artist_btn, 300, 50);
        lv_obj_set_style_radius(artist_btn, LV_RADIUS_CIRCLE, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_bg_color(artist_btn, lv_color_black(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_bg_opa(artist_btn, 60, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(artist_btn, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_align_to(artist_btn, song_name_btn, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);

        lv_obj_t *artist_label = lv_label_create(artist_btn);
        lv_label_set_text(artist_label, minfo.artist);
        _registry.win.music.label.artist = artist_label;
        lv_obj_set_style_text_color(artist_label, lv_color_white(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(artist_label, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_align(artist_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_center(artist_label);

        // 创建播放按键图片按钮
        _registry.win.music.imagebutton.play = lv_imagebutton_create(_registry.win.music.root);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.play, LV_IMAGEBUTTON_STATE_RELEASED, NULL, &win_music_play_start_1_140x140px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.play, LV_IMAGEBUTTON_STATE_PRESSED, NULL, &win_music_play_start_2_140x140px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.play, LV_IMAGEBUTTON_STATE_DISABLED, NULL, &win_music_play_start_1_140x140px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.play, LV_IMAGEBUTTON_STATE_CHECKED_RELEASED, NULL, &win_music_play_pause_1_117x117px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.play, LV_IMAGEBUTTON_STATE_CHECKED_PRESSED, NULL, &win_music_play_pause_2_117x117px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.play, LV_IMAGEBUTTON_STATE_CHECKED_DISABLED, NULL, &win_music_play_pause_1_117x117px_rgb565a8, NULL);
        // 设置按钮大小和位置
        // lv_obj_set_size(_registry.win.music.imagebutton.play, 140, 140);
        // lv_obj_align(_registry.win.music.imagebutton.play, LV_ALIGN_BOTTOM_MID, 0, -120);

        // 添加点击事件切换播放/暂停状态
        lv_obj_add_event_cb(_registry.win.music.imagebutton.play, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_obj_t *btn = lv_event_get_target_obj(e);
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_CLICKED && music_list_busy())
                                {
                                    // The track list is being rewritten: undo the toggle
                                    if (lv_obj_has_state(btn, LV_STATE_CHECKED)) lv_obj_remove_state(btn, LV_STATE_CHECKED);
                                    else lv_obj_add_state(btn, LV_STATE_CHECKED);
                                    return;
                                }
                                if (code == LV_EVENT_CLICKED) 
                                {
                                    if (lv_obj_has_state(btn, LV_STATE_CHECKED)) 
                                    {
                                        self->_registry.win.music.play_flag = false;

                                        self->set_win_music_play_imagebutton_status(self->_registry.win.music.play_flag);

                                        // Actually pause the music player
                                        music_player_pause();
                                    }
                                    else // 按键点击 切换为播放模式
                                    {
                                        self->_registry.win.music.play_flag = true;

                                        self->set_win_music_play_imagebutton_status(self->_registry.win.music.play_flag);

                                        // Resume if paused, or start if stopped
                                        music_player_info_t pinfo = music_player_get_info();
                                        if (pinfo.state == MUSIC_STATE_PAUSED) {
                                            music_player_resume();
                                        } else {
                                            self->set_music_start_end(true);
                                        }
                                    }
                                } }, LV_EVENT_ALL, this);

        // 创建左切换按键图片按钮
        _registry.win.music.imagebutton.switch_left = lv_imagebutton_create(_registry.win.music.root);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.switch_left, LV_IMAGEBUTTON_STATE_RELEASED, NULL, &win_music_play_switch_left_1_95x95px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.switch_left, LV_IMAGEBUTTON_STATE_PRESSED, NULL, &win_music_play_switch_left_2_95x95px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.switch_left, LV_IMAGEBUTTON_STATE_DISABLED, NULL, &win_music_play_switch_left_1_95x95px_rgb565a8, NULL);
        // 设置按钮大小和位置
        lv_obj_set_size(_registry.win.music.imagebutton.switch_left, 95, 95);
        // lv_obj_align_to(_registry.win.music.imagebutton.switch_left, _registry.win.music.imagebutton.play, LV_ALIGN_OUT_LEFT_MID, -10, 0);

        // Previous track callback
        lv_obj_add_event_cb(_registry.win.music.imagebutton.switch_left, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            if (music_list_busy()) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            music_player_prev();
            // Update labels
            music_player_info_t info = music_player_get_info();
            if (self->_registry.win.music.label.song_name)
                lv_label_set_text(self->_registry.win.music.label.song_name, info.title);
            if (self->_registry.win.music.label.artist)
                lv_label_set_text(self->_registry.win.music.label.artist, info.artist);
        }, LV_EVENT_ALL, this);

        // 创建右切换按键图片按钮
        _registry.win.music.imagebutton.switch_right = lv_imagebutton_create(_registry.win.music.root);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.switch_right, LV_IMAGEBUTTON_STATE_RELEASED, NULL, &win_music_play_switch_right_1_95x95px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.switch_right, LV_IMAGEBUTTON_STATE_PRESSED, NULL, &win_music_play_switch_right_2_95x95px_rgb565a8, NULL);
        lv_imagebutton_set_src(_registry.win.music.imagebutton.switch_right, LV_IMAGEBUTTON_STATE_DISABLED, NULL, &win_music_play_switch_right_1_95x95px_rgb565a8, NULL);
        // 设置按钮大小和位置
        lv_obj_set_size(_registry.win.music.imagebutton.switch_right, 95, 95);
        // lv_obj_align_to(_registry.win.music.imagebutton.switch_right, _registry.win.music.imagebutton.play, LV_ALIGN_OUT_RIGHT_MID, 10, 0);

        // Next track callback
        lv_obj_add_event_cb(_registry.win.music.imagebutton.switch_right, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            if (music_list_busy()) return;
            System *self = static_cast<System *>(lv_event_get_user_data(e));
            music_player_next();
            // Update labels
            music_player_info_t info = music_player_get_info();
            if (self->_registry.win.music.label.song_name)
                lv_label_set_text(self->_registry.win.music.label.song_name, info.title);
            if (self->_registry.win.music.label.artist)
                lv_label_set_text(self->_registry.win.music.label.artist, info.artist);
        }, LV_EVENT_ALL, this);

        // 创建左侧当前播放时间按钮
        lv_obj_t *current_time_btn = lv_button_create(_registry.win.music.root);
        lv_obj_set_size(current_time_btn, 90, 40);
        lv_obj_set_style_bg_color(current_time_btn, lv_color_black(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_radius(current_time_btn, LV_RADIUS_CIRCLE, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(current_time_btn, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_align(current_time_btn, LV_ALIGN_TOP_LEFT, 30, 795);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_align(current_time_btn, LV_ALIGN_TOP_LEFT, 560, 210);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

        _registry.win.music.label.current_time = lv_label_create(current_time_btn);
        // lv_label_set_text(_registry.win.music.label.current_time, "00:00");
        lv_obj_set_style_text_color(_registry.win.music.label.current_time, lv_color_white(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.music.label.current_time, &lv_font_montserrat_22, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_center(_registry.win.music.label.current_time);

        // 创建右侧总时长按钮
        lv_obj_t *total_time_btn = lv_button_create(_registry.win.music.root);
        lv_obj_set_size(total_time_btn, 90, 40);
        lv_obj_set_style_bg_color(total_time_btn, lv_color_black(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_radius(total_time_btn, LV_RADIUS_CIRCLE, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(total_time_btn, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_align(total_time_btn, LV_ALIGN_TOP_RIGHT, -30, 795);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_align(total_time_btn, LV_ALIGN_TOP_RIGHT, -30, 210);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

        _registry.win.music.label.total_time = lv_label_create(total_time_btn);
        // lv_label_set_text(_registry.win.music.label.total_time, "04:20");
        lv_obj_set_style_text_color(_registry.win.music.label.total_time, lv_color_white(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(_registry.win.music.label.total_time, &lv_font_montserrat_22, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_center(_registry.win.music.label.total_time);

        // 创建音乐滚动条
        static lv_style_t style_indic;
        lv_style_init(&style_indic);
        lv_style_set_bg_color(&style_indic, lv_color_white());
        lv_style_set_bg_grad_color(&style_indic, lv_color_white());
        lv_style_set_bg_grad_dir(&style_indic, LV_GRAD_DIR_HOR);

        static lv_style_t style_indic_pr;
        lv_style_init(&style_indic_pr);
        lv_style_set_shadow_color(&style_indic_pr, lv_color_white());
        lv_style_set_shadow_width(&style_indic_pr, 4);
        lv_style_set_shadow_spread(&style_indic_pr, 3);

        _registry.win.music.slider = lv_slider_create(_registry.win.music.root);
        lv_obj_set_style_bg_color(_registry.win.music.slider, lv_color_black(), LV_PART_MAIN); // 设置进度条背景（未填充部分）为灰色
        // 去除蓝色圆形按钮
        lv_obj_set_style_pad_left(_registry.win.music.slider, 0, LV_PART_KNOB);
        lv_obj_set_style_pad_right(_registry.win.music.slider, 0, LV_PART_KNOB);
        lv_obj_set_style_bg_opa(_registry.win.music.slider, LV_OPA_COVER, LV_PART_KNOB);
        lv_obj_set_style_bg_color(_registry.win.music.slider, lv_color_white(), LV_PART_KNOB);
        lv_obj_set_style_radius(_registry.win.music.slider, 50, LV_PART_KNOB);
        lv_obj_set_style_width(_registry.win.music.slider, 8, LV_PART_KNOB);
        lv_obj_set_style_height(_registry.win.music.slider, 8, LV_PART_KNOB);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_set_size(_registry.win.music.slider, 460, 8);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_set_size(_registry.win.music.slider, 640, 8);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
        lv_obj_add_style(_registry.win.music.slider, &style_indic, LV_PART_INDICATOR);
        lv_obj_add_style(_registry.win.music.slider, &style_indic_pr, LV_PART_INDICATOR | LV_STATE_PRESSED);
// lv_slider_set_value(_registry.win.music.slider, 0, LV_ANIM_OFF);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_align(_registry.win.music.slider, LV_ALIGN_TOP_LEFT, 40, 860);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_align(_registry.win.music.slider, LV_ALIGN_TOP_LEFT, 560, 270);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

        lv_obj_add_event_cb(_registry.win.music.slider, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_RELEASED)
                                {
                                    int32_t  percent = lv_slider_get_value(self->_registry.win.music.slider);
                                    // printf("slider percent: %d\n", percent);

                                    double set_current_time_s = self->_registry.win.music.total_time_s * (static_cast<double>(percent) / 100.0);

                                    self->set_music_current_time_s(set_current_time_s);

                                    self->set_win_music_current_total_time(set_current_time_s, self->_registry.win.music.total_time_s);
                                } }, LV_EVENT_ALL, this);

        // ─── Volume slider ──────────────────────────────────────────────────
        {
            // Volume icon (speaker symbol)
            lv_obj_t *vol_icon = lv_label_create(_registry.win.music.root);
            lv_label_set_text(vol_icon, LV_SYMBOL_VOLUME_MID);
            lv_obj_set_style_text_color(vol_icon, lv_color_hex(0x555555), LV_PART_MAIN);
            lv_obj_set_style_text_font(vol_icon, &lv_font_montserrat_22, LV_PART_MAIN);
#if defined SCREEN_ROTATION_DIRECTION_0
            lv_obj_align(vol_icon, LV_ALIGN_BOTTOM_LEFT, 30, -128);
#elif defined SCREEN_ROTATION_DIRECTION_90
            lv_obj_align(vol_icon, LV_ALIGN_BOTTOM_LEFT, 560, -128);
#endif

            lv_obj_t *vol_slider = lv_slider_create(_registry.win.music.root);
            lv_slider_set_range(vol_slider, 0, 100);
            lv_slider_set_value(vol_slider, (int32_t)g_settings.volume, LV_ANIM_OFF);
            lv_obj_set_style_bg_color(vol_slider, lv_color_hex(0x999999), LV_PART_MAIN);
            lv_obj_set_style_bg_color(vol_slider, lv_color_white(), LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(vol_slider, lv_color_white(), LV_PART_KNOB);
            lv_obj_set_style_radius(vol_slider, 4, LV_PART_MAIN);
            lv_obj_set_style_radius(vol_slider, 4, LV_PART_INDICATOR);
            lv_obj_set_style_radius(vol_slider, 50, LV_PART_KNOB);
            lv_obj_set_style_pad_left(vol_slider, 0, LV_PART_KNOB);
            lv_obj_set_style_pad_right(vol_slider, 0, LV_PART_KNOB);
            lv_obj_set_style_width(vol_slider, 10, LV_PART_KNOB);
            lv_obj_set_style_height(vol_slider, 10, LV_PART_KNOB);
#if defined SCREEN_ROTATION_DIRECTION_0
            lv_obj_set_size(vol_slider, 380, 6);
            lv_obj_align(vol_slider, LV_ALIGN_BOTTOM_MID, 20, -133);
#elif defined SCREEN_ROTATION_DIRECTION_90
            lv_obj_set_size(vol_slider, 540, 6);
            lv_obj_align(vol_slider, LV_ALIGN_BOTTOM_MID, 280, -133);
#endif

            lv_obj_add_event_cb(vol_slider, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
                System *self = static_cast<System *>(lv_event_get_user_data(e));
                g_settings.volume = (uint8_t)lv_slider_get_value(lv_event_get_target_obj(e));
                if (self->_device_volume_callback)
                    self->_device_volume_callback(g_settings.volume);
            }, LV_EVENT_ALL, this);
            lv_obj_add_event_cb(vol_slider, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_RELEASED) return;
                settings_save();
            }, LV_EVENT_ALL, nullptr);
        }

        // 创建底部黑色长条按钮
        lv_obj_t *bottom_bar_btn = lv_button_create(_registry.win.music.root);
        lv_obj_set_style_bg_color(bottom_bar_btn, lv_color_black(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_radius(bottom_bar_btn, 20, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_shadow_width(bottom_bar_btn, 0, LV_PART_MAIN | LV_STATE_DEFAULT);
#if defined SCREEN_ROTATION_DIRECTION_0
        lv_obj_set_size(bottom_bar_btn, _width - 60, 70);
        lv_obj_align(bottom_bar_btn, LV_ALIGN_BOTTOM_MID, 0, -30);
#elif defined SCREEN_ROTATION_DIRECTION_90
        lv_obj_set_size(bottom_bar_btn, _width / 2 + 20, 70);
        lv_obj_align(bottom_bar_btn, LV_ALIGN_BOTTOM_MID, 260, -30);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif

        // 长条按钮添加一个标签
        lv_obj_t *bottom_bar_label = lv_label_create(bottom_bar_btn);
        lv_label_set_text(bottom_bar_label, "Music");
        lv_obj_set_style_text_color(bottom_bar_label, lv_color_white(), LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_set_style_text_font(bottom_bar_label, &lv_font_montserrat_26, LV_PART_MAIN | LV_STATE_DEFAULT);
        lv_obj_center(bottom_bar_label);

        // ─── Playlist panel (hidden, shown on bottom bar tap) ──────────
        // Full-screen overlay with scrollable track list
        lv_obj_t *playlist_panel = lv_obj_create(_registry.win.music.root);
        lv_obj_set_size(playlist_panel, _width, _height - 50);
        lv_obj_align(playlist_panel, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(playlist_panel, lv_color_hex(0x1A1A1A), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(playlist_panel, 240, LV_PART_MAIN);
        lv_obj_set_style_radius(playlist_panel, 20, LV_PART_MAIN);
        lv_obj_set_style_border_width(playlist_panel, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(playlist_panel, 15, LV_PART_MAIN);
        lv_obj_set_style_pad_row(playlist_panel, 8, LV_PART_MAIN);
        lv_obj_set_scrollbar_mode(playlist_panel, LV_SCROLLBAR_MODE_AUTO);
        lv_obj_set_flex_flow(playlist_panel, LV_FLEX_FLOW_COLUMN);
        lv_obj_add_flag(playlist_panel, LV_OBJ_FLAG_HIDDEN);  // start hidden

        // Static refs for rebuild from callbacks
        static lv_obj_t *s_playlist_panel = nullptr;
        static System *s_playlist_self = nullptr;
        static int32_t s_playlist_width = 0;
        static void (*s_rebuild_fn)(void) = nullptr;
        s_playlist_panel = playlist_panel;
        s_playlist_self = this;
        s_playlist_width = _width;

        // Rebuild playlist contents — called on open and after track selection
        s_rebuild_fn = []() {
            if (!s_playlist_panel || !s_playlist_self) return;

            // Delete all children and rebuild
            lv_obj_clean(s_playlist_panel);

            // Header
            lv_obj_t *pl_header = lv_label_create(s_playlist_panel);
            lv_label_set_text(pl_header, "Up Next");
            lv_obj_set_style_text_color(pl_header, lv_color_hex(0xAAAAAA), LV_PART_MAIN);
            lv_obj_set_style_text_font(pl_header, &lv_font_montserrat_22, LV_PART_MAIN);
            lv_obj_set_style_pad_bottom(pl_header, 8, LV_PART_MAIN);

            music_player_info_t pl_info = music_player_get_info();
            int count = music_list_busy() ? 0 : music_player_track_count();   // shown when the scan is done

            for (int i = 0; i < count; i++) {
                const music_track_t *trk = music_player_get_track(i);
                if (!trk) continue;

                lv_obj_t *row_btn = lv_button_create(s_playlist_panel);
                lv_obj_set_size(row_btn, s_playlist_width - 60, 65);
                lv_obj_set_style_radius(row_btn, 12, LV_PART_MAIN);
                lv_obj_set_style_shadow_width(row_btn, 0, LV_PART_MAIN);
                lv_obj_set_style_border_width(row_btn, 0, LV_PART_MAIN);
                lv_obj_set_style_pad_left(row_btn, 15, LV_PART_MAIN);
                lv_obj_set_style_pad_ver(row_btn, 8, LV_PART_MAIN);

                bool is_current = (i == pl_info.track_index);
                lv_obj_set_style_bg_color(row_btn, is_current ? lv_color_hex(0x333333) : lv_color_hex(0x222222), LV_PART_MAIN);

                // Track number
                lv_obj_t *num_lbl = lv_label_create(row_btn);
                char num_str[12];
                snprintf(num_str, sizeof(num_str), "%d.", i + 1);
                lv_label_set_text(num_lbl, num_str);
                lv_obj_set_style_text_color(num_lbl, is_current ? lv_color_hex(0x4dabf7) : lv_color_hex(0x888888), LV_PART_MAIN);
                lv_obj_set_style_text_font(num_lbl, &lv_font_montserrat_22, LV_PART_MAIN);
                lv_obj_align(num_lbl, LV_ALIGN_LEFT_MID, 0, 0);

                // Title
                lv_obj_t *title_lbl = lv_label_create(row_btn);
                lv_label_set_text(title_lbl, trk->title);
                lv_label_set_long_mode(title_lbl, LV_LABEL_LONG_DOT);
                lv_obj_set_width(title_lbl, s_playlist_width - 160);
                lv_obj_set_style_text_color(title_lbl, is_current ? lv_color_white() : lv_color_hex(0xCCCCCC), LV_PART_MAIN);
                lv_obj_set_style_text_font(title_lbl, &lv_font_montserrat_22, LV_PART_MAIN);
                lv_obj_align(title_lbl, LV_ALIGN_LEFT_MID, 35, 0);

                // Now-playing indicator
                if (is_current) {
                    lv_obj_t *now_lbl = lv_label_create(row_btn);
                    lv_label_set_text(now_lbl, LV_SYMBOL_PLAY);
                    lv_obj_set_style_text_color(now_lbl, lv_color_hex(0x4dabf7), LV_PART_MAIN);
                    lv_obj_align(now_lbl, LV_ALIGN_RIGHT_MID, -5, 0);
                }

                // Tap to jump to track — stays open, rebuilds to show new highlight
                lv_obj_add_event_cb(row_btn, [](lv_event_t *e) {
                    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                    if (music_list_busy()) return;
                    int idx = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e));

                    int cnt = music_player_track_count();
                    if (cnt > 0) {
                        music_player_set_track((idx - 1 + cnt) % cnt);
                        music_player_next();
                    }

                    // Update labels
                    music_player_info_t info = music_player_get_info();
                    if (s_playlist_self->_registry.win.music.label.song_name)
                        lv_label_set_text(s_playlist_self->_registry.win.music.label.song_name, info.title);
                    if (s_playlist_self->_registry.win.music.label.artist)
                        lv_label_set_text(s_playlist_self->_registry.win.music.label.artist, info.artist);

                    // Rebuild playlist to refresh highlights (panel stays open)
                    // Use lv_async to avoid modifying tree during event processing
                    lv_async_call([](void *) {
                        if (s_rebuild_fn) s_rebuild_fn();
                    }, nullptr);
                }, LV_EVENT_ALL, s_playlist_self);
                lv_obj_set_user_data(row_btn, (void *)(intptr_t)i);
            }

            // Close button at bottom
            lv_obj_t *close_pl_btn = lv_button_create(s_playlist_panel);
            lv_obj_set_size(close_pl_btn, s_playlist_width - 60, 55);
            lv_obj_set_style_bg_color(close_pl_btn, lv_color_hex(0x333333), LV_PART_MAIN);
            lv_obj_set_style_radius(close_pl_btn, 12, LV_PART_MAIN);
            lv_obj_set_style_shadow_width(close_pl_btn, 0, LV_PART_MAIN);
            lv_obj_set_style_border_width(close_pl_btn, 0, LV_PART_MAIN);
            lv_obj_t *close_pl_lbl = lv_label_create(close_pl_btn);
            lv_label_set_text(close_pl_lbl, LV_SYMBOL_DOWN "  Close");
            lv_obj_set_style_text_color(close_pl_lbl, lv_color_white(), LV_PART_MAIN);
            lv_obj_set_style_text_font(close_pl_lbl, &lv_font_montserrat_22, LV_PART_MAIN);
            lv_obj_center(close_pl_lbl);
            lv_obj_add_event_cb(close_pl_btn, [](lv_event_t *e) {
                if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
                if (s_playlist_panel)
                    lv_obj_add_flag(s_playlist_panel, LV_OBJ_FLAG_HIDDEN);
            }, LV_EVENT_ALL, nullptr);
        };

        // Build initial playlist content
        s_rebuild_fn();

        // Bottom bar: toggle playlist on tap, rebuild on show
        lv_obj_add_event_cb(bottom_bar_btn, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
            if (!s_playlist_panel) return;
            if (lv_obj_has_flag(s_playlist_panel, LV_OBJ_FLAG_HIDDEN)) {
                s_rebuild_fn();  // refresh highlights before showing
                lv_obj_remove_flag(s_playlist_panel, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_playlist_panel, LV_OBJ_FLAG_HIDDEN);
            }
        }, LV_EVENT_ALL, nullptr);

        set_win_music_play_imagebutton_status(_registry.win.music.play_flag);

        set_win_music_current_total_time(_registry.win.music.current_time_s, _registry.win.music.total_time_s);

        // Periodic timer to update UI from music_player state (position, track info)
        static lv_timer_t *s_music_timer = nullptr;
        if (s_music_timer) { lv_timer_delete(s_music_timer); s_music_timer = nullptr; }
        s_music_timer = lv_timer_create([](lv_timer_t *t) {
            System *self = static_cast<System *>(lv_timer_get_user_data(t));
            if (self->_current_win != Current_Win::MUSIC) return;
            if (music_list_busy()) return;   // the track list is being rewritten
            if (s_music_scan_gen.load() != s_scan_gen_seen) {
                // A scan finished: show the new list, then auto-play as opening does
                s_scan_gen_seen = s_music_scan_gen.load();
                s_art_track_idx = -1;   // the same track number may be another track now
                if (s_rebuild_fn) s_rebuild_fn();
                if (s_autoplay_pending) {
                    s_autoplay_pending = false;
                    if (music_player_track_count() > 0) {
                        self->_registry.win.music.play_flag = true;
                        self->set_win_music_play_imagebutton_status(true);
                        self->set_music_start_end(true);
                    } else {
                        if (self->_registry.win.music.label.song_name)
                            lv_label_set_text(self->_registry.win.music.label.song_name, "No mp3s found in");
                        if (self->_registry.win.music.label.artist)
                            lv_label_set_text(self->_registry.win.music.label.artist, "/sdcard/music/");
                        return;
                    }
                }
            }
            music_player_info_t info = music_player_get_info();
            if (info.state == MUSIC_STATE_PLAYING || info.state == MUSIC_STATE_PAUSED) {
                self->set_win_music_current_total_time(info.position_s, info.duration_s);
            }
            // Update song/artist if track changed
            if (self->_registry.win.music.label.song_name)
                lv_label_set_text(self->_registry.win.music.label.song_name, info.title);
            if (self->_registry.win.music.label.artist)
                lv_label_set_text(self->_registry.win.music.label.artist, info.artist);
            // Refresh album art if track changed
            refresh_album_art(self->_registry.win.music.album_art, info.track_index);
        }, 500, this);

        lv_obj_add_event_cb(_registry.win.music.root, [](lv_event_t *e)
                            {
                                System *self = static_cast<System *>(lv_event_get_user_data(e));
                                lv_event_code_t code = lv_event_get_code(e);

                                if (code == LV_EVENT_GESTURE)
                                {
                                    lv_dir_t gesture_dir = lv_indev_get_gesture_dir(lv_indev_active());

                                    // 边缘检测以及左右滑动
                                    if ((gesture_dir == LV_DIR_LEFT || gesture_dir == LV_DIR_RIGHT)&&(self->_edge_touch_flag == true))
                                    {   
                                        // self->set_music_start_end(false);
                                        self->set_vibration();
                                        self->return_home();

                                        self->_edge_touch_flag = false;
                                    }
                                } }, LV_EVENT_ALL, this);

        // ─── Cleanup on screen destroy ─────────────────────────────────
        // When navigating away, lv_screen_load_anim(..., true) destroys
        // this screen. Null all statics to prevent use-after-free from
        // queued lv_async_call or lingering timer callbacks.
        lv_obj_add_event_cb(_registry.win.music.root, [](lv_event_t *e) {
            if (lv_event_get_code(e) != LV_EVENT_DELETE) return;
            // Kill the timer before its next tick can touch deleted widgets
            if (s_music_timer) {
                lv_timer_delete(s_music_timer);
                s_music_timer = nullptr;
            }
            // Null all statics that point into the destroyed screen tree
            s_playlist_panel = nullptr;
            s_playlist_self = nullptr;
            s_rebuild_fn = nullptr;
            // Reset art track index so next open forces a refresh
            s_art_track_idx = -1;
            // The picture on screen goes with the screen (plan S4, 579 KiB);
            // the image widget is gone, so nothing draws from it. A picture
            // not yet taken, or a request not yet made, is dropped, and the
            // worker then frees its decode memory.
            s_art_want = -2;
            if (s_art_shown) {
                lv_image_cache_drop(&s_art_dsc);
                heap_caps_free(s_art_shown);
                s_art_shown = nullptr;
                s_art_dsc.data = nullptr;
            }
            if (s_art_lock) {
                xSemaphoreTake(s_art_lock, portMAX_DELAY);
                s_art_screen_open = false;
                s_art_ready = -2;
                xSemaphoreGive(s_art_lock);
            }
            music_io_kick();
        }, LV_EVENT_DELETE, nullptr);

        init_status_bar(_registry.win.music.root);

        lv_obj_update_layout(_registry.win.music.root);

        // Auto-play if tracks available. While the scan runs, the timer does it
        // when the scan is done.
        if (s_autoplay_pending) {
            if (_registry.win.music.label.song_name)
                lv_label_set_text(_registry.win.music.label.song_name, "Scanning");
            if (_registry.win.music.label.artist)
                lv_label_set_text(_registry.win.music.label.artist, "/sdcard/music/");
        } else if (music_player_track_count() > 0) {
            _registry.win.music.play_flag = true;
            set_win_music_play_imagebutton_status(true);
            set_music_start_end(true);
        } else {
            // No tracks — show instructions
            if (_registry.win.music.label.song_name)
                lv_label_set_text(_registry.win.music.label.song_name, "No mp3s found in");
            if (_registry.win.music.label.artist)
                lv_label_set_text(_registry.win.music.label.artist, "/sdcard/music/");
        }

        _current_win = Current_Win::MUSIC;
    }

    void System::set_win_music_play_imagebutton_status(bool status)
    {
        if (status == false)
        {
            lv_obj_remove_state(_registry.win.music.imagebutton.play, LV_STATE_CHECKED);

            lv_obj_set_size(_registry.win.music.imagebutton.play, 140, 140);
#if defined SCREEN_ROTATION_DIRECTION_0
            lv_obj_align(_registry.win.music.imagebutton.play, LV_ALIGN_BOTTOM_MID, 0, -165);
#elif defined SCREEN_ROTATION_DIRECTION_90
            lv_obj_align(_registry.win.music.imagebutton.play, LV_ALIGN_BOTTOM_MID, 260, -165);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
            lv_obj_align_to(_registry.win.music.imagebutton.switch_left, _registry.win.music.imagebutton.play, LV_ALIGN_OUT_LEFT_MID, -10, 0);
            lv_obj_align_to(_registry.win.music.imagebutton.switch_right, _registry.win.music.imagebutton.play, LV_ALIGN_OUT_RIGHT_MID, 10, 0);
        }
        else
        {
            lv_obj_add_state(_registry.win.music.imagebutton.play, LV_STATE_CHECKED);

            lv_obj_set_size(_registry.win.music.imagebutton.play, 117, 117);
#if defined SCREEN_ROTATION_DIRECTION_0
            lv_obj_align(_registry.win.music.imagebutton.play, LV_ALIGN_BOTTOM_MID, 0, -177);
#elif defined SCREEN_ROTATION_DIRECTION_90
            lv_obj_align(_registry.win.music.imagebutton.play, LV_ALIGN_BOTTOM_MID, 260, -177);
#else
#error "unknown macro definition, please select the correct macro definition."
#endif
            lv_obj_align_to(_registry.win.music.imagebutton.switch_left, _registry.win.music.imagebutton.play, LV_ALIGN_OUT_LEFT_MID, -10, 0);
            lv_obj_align_to(_registry.win.music.imagebutton.switch_right, _registry.win.music.imagebutton.play, LV_ALIGN_OUT_RIGHT_MID, 10, 0);
        }
    }

    void System::set_win_music_current_total_time(double current_time_s, double total_time_s)
    {
        uint8_t sliding_percentage = 0;

        if (current_time_s == 0)
        {
            sliding_percentage = 0;
            _registry.win.music.current_time_s = 0;
            _registry.win.music.total_time_s = total_time_s;
        }
        else if (current_time_s > total_time_s)
        {
            sliding_percentage = 100;
            _registry.win.music.current_time_s = total_time_s;
            _registry.win.music.total_time_s = total_time_s;
        }
        else
        {
            sliding_percentage = (current_time_s / total_time_s) * 100;
            _registry.win.music.current_time_s = current_time_s;
            _registry.win.music.total_time_s = total_time_s;
        }

        // 格式化 current_time_s 和 total_time_s 格式
        char current_time_s_str[20];
        char total_time_s_str[20];
        snprintf(current_time_s_str, sizeof(current_time_s_str), "%ld:%02ld", static_cast<uint32_t>(_registry.win.music.current_time_s) / 60,
                 static_cast<uint32_t>(_registry.win.music.current_time_s) % 60);
        snprintf(total_time_s_str, sizeof(total_time_s_str), "%ld:%02ld", static_cast<uint32_t>(_registry.win.music.total_time_s) / 60,
                 static_cast<uint32_t>(_registry.win.music.total_time_s) % 60);

        lv_label_set_text(_registry.win.music.label.current_time, current_time_s_str);
        lv_label_set_text(_registry.win.music.label.total_time, total_time_s_str);
        lv_slider_set_value(_registry.win.music.slider, sliding_percentage, LV_ANIM_OFF);
    }

    void System::set_music_current_time_s(double current_time_s)
    {
        if (_set_music_current_time_s_callback != nullptr)
        {
            _set_music_current_time_s_callback(current_time_s);
        }
    }

    void System::set_music_start_end(bool status)
    {
        if (_win_music_start_end_callback != nullptr)
        {
            _win_music_start_end_callback(status);
        }
    }

} // namespace Lvgl_Ui
