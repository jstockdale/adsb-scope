/*
 * ui_internal.h — Shared internal declarations for the per-screen UI units
 * (lvgl_ui.cpp and ui_*.cpp).
 *
 * NOTE: Keep emoji_draw.h scoped to ui_meshy.cpp only (holds static PSRAM
 * cache/pool handles for Meshy's emoji blitter).
 */
#pragma once

#include "lvgl_ui.h"
#include "device_settings.h"
#include "screen_detect.h"
#include "t_display_p4_driver.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern "C" {
    extern void adsb_set_sort(int col, bool ascending);

    extern bool sd_msc_enter_fn(void);
    extern void sd_msc_exit_fn(void);
    extern bool sd_msc_is_active_fn(void);
    extern void sd_msc_get_stats_fn(uint64_t *, uint64_t *);

    extern void time_manager_set_ntp_config_fn(const char *, int32_t);

    extern void haptic_tick(void);
}
