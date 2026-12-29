/*
 * ui_router.h — Pure-C11 screen registry, navigation stack, and memory guard.
 *
 * Zero LVGL or ESP-IDF headers so the navigation state machine compiles and
 * runs natively on the host in harness/test_ui_router.c.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UI_ROUTER_MAX_DEPTH 4

typedef enum {
    UI_APP_NONE = 0,
    UI_APP_HOME,
    UI_APP_ADSB,
    UI_APP_SCOPE,
    UI_APP_MESHY,
    UI_APP_MUSIC,
    UI_APP_CAMERA,
    UI_APP_DIAG,          /* CIT / diagnostics */
    UI_APP_SETTINGS,
    UI_APP_GOES,          /* reserved for G1 */
    UI_APP_HORIZON,       /* reserved for future IMU virtual horizon */
    UI_APP_MAX
} ui_app_id_t;

typedef enum {
    UI_HOME_NONE = 0,
    UI_HOME_GRID_ROW1,    /* top row of Home grid */
    UI_HOME_GRID_ROW2,    /* second row of Home grid */
    UI_HOME_DOCK          /* bottom fixed dock */
} ui_home_slot_t;

typedef struct {
    ui_home_slot_t slot;
    uint8_t        order;            /* ascending order within slot */
    const void    *icon;             /* const lv_image_dsc_t * (NULL = styled symbol tile) */
    const char    *symbol;           /* UTF-8 icon glyph when icon == NULL */
    uint32_t       bg_hex;           /* primary tile background RGB hex */
    uint32_t       grad_hex;         /* vertical gradient RGB hex (0 = solid) */
    uint32_t       pressed_hex;      /* pressed tile background RGB hex */
    uint32_t       fg_hex;           /* glyph RGB hex (0 = white 0xFFFFFF) */
    bool           vibrate_on_open;  /* haptic tick when tapped on Home */
} ui_home_tile_t;

typedef struct {
    ui_app_id_t    id;
    const char    *name;                /* Home tile label & log name */
    bool           show_on_home;
    ui_home_tile_t tile;
    uint16_t       tick_ms;             /* periodic tick cadence (0 = every tick) */
    uint32_t       budget_psram_kb;     /* minimum free PSRAM required to enter (0 = unchecked) */
    uint32_t       budget_internal_kb;  /* minimum free internal SRAM required to enter (0 = unchecked) */

    /* Lifecycle callbacks (invoked strictly on lvgl_ui_task) */
    bool (*enter)(void *parent_obj, void *ctx);
    void (*tick)(uint32_t now_ms, void *ctx);
    void (*leave)(void *ctx);
    void (*on_rotate)(uint8_t rot, void *ctx);
    void *ctx;
} ui_app_t;

typedef struct {
    uint32_t psram_free_kb;
    uint32_t internal_free_kb;
} ui_mem_info_t;

typedef void (*ui_mem_query_fn)(ui_mem_info_t *out, void *user);
typedef void (*ui_mem_log_fn)(const char *event,
                              ui_app_id_t app_id,
                              const char *app_name,
                              const ui_mem_info_t *now,
                              int32_t psram_delta_kb,
                              int32_t internal_delta_kb,
                              void *user);

typedef enum {
    UI_NAV_OK = 0,
    UI_NAV_NOOP,          /* already on requested app_id */
    UI_NAV_NOT_FOUND,     /* invalid or unregistered app_id */
    UI_NAV_LOW_PSRAM,     /* free PSRAM below target budget_psram_kb */
    UI_NAV_LOW_INTERNAL,  /* free internal SRAM below target budget_internal_kb */
    UI_NAV_STACK_FULL,    /* push() at UI_ROUTER_MAX_DEPTH */
    UI_NAV_STACK_EMPTY,   /* back() with depth <= 1 */
    UI_NAV_ENTER_FAILED   /* target enter() returned false */
} ui_nav_result_t;

typedef struct {
    ui_app_t        apps[UI_APP_MAX];
    bool            registered[UI_APP_MAX];

    ui_app_id_t     stack[UI_ROUTER_MAX_DEPTH];
    uint8_t         depth;
    bool            top_active;

    ui_mem_query_fn mem_query;
    ui_mem_log_fn   mem_log;
    void           *mem_user;
    ui_mem_info_t   enter_mem;
    bool            has_enter_mem;

    uint32_t        last_tick_ms;
    bool            has_ticked;
} ui_router_t;

void ui_router_init(ui_router_t *r);

void ui_router_set_mem_hooks(ui_router_t *r,
                             ui_mem_query_fn query_fn,
                             ui_mem_log_fn log_fn,
                             void *user);

bool ui_router_register(ui_router_t *r, const ui_app_t *app);

const ui_app_t *ui_router_find(const ui_router_t *r, ui_app_id_t id);

/*
 * List Home-visible apps sorted ascending by (slot, order, id).
 * Pass slot == UI_HOME_NONE to list all show_on_home apps across slots,
 * or a specific ui_home_slot_t to filter to that slot.
 * Returns the number of entries written to out (up to max_out).
 */
size_t ui_router_list_home(const ui_router_t *r,
                           ui_home_slot_t slot,
                           const ui_app_t **out,
                           size_t max_out);

/* Replace navigation stack with [id]. */
ui_nav_result_t ui_router_open(ui_router_t *r, ui_app_id_t id, void *parent_obj);

/* Push id onto navigation stack (max UI_ROUTER_MAX_DEPTH). */
ui_nav_result_t ui_router_push(ui_router_t *r, ui_app_id_t id, void *parent_obj);

/* Pop top frame and re-enter the previous frame on the stack. */
ui_nav_result_t ui_router_back(ui_router_t *r, void *parent_obj);

/* Dispatch tick() to the currently active screen only, respecting tick_ms. */
void ui_router_tick(ui_router_t *r, uint32_t now_ms);

/* Dispatch on_rotate() to the currently active screen only. */
void ui_router_rotate(ui_router_t *r, uint8_t rot);

ui_app_id_t ui_router_current(const ui_router_t *r);
uint8_t     ui_router_depth(const ui_router_t *r);

const char *ui_router_app_name(ui_app_id_t id);

#ifdef __cplusplus
}
#endif
