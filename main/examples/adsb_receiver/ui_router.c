/*
 * ui_router.c — Pure-C11 screen registry, navigation stack, and memory guard.
 */
#include "ui_router.h"

#include <string.h>

static bool id_valid(ui_app_id_t id)
{
    return (int)id > (int)UI_APP_NONE && (int)id < (int)UI_APP_MAX;
}

void ui_router_init(ui_router_t *r)
{
    if (!r) return;
    memset(r, 0, sizeof(*r));
}

void ui_router_set_mem_hooks(ui_router_t *r,
                             ui_mem_query_fn query_fn,
                             ui_mem_log_fn log_fn,
                             void *user)
{
    if (!r) return;
    r->mem_query = query_fn;
    r->mem_log = log_fn;
    r->mem_user = user;
}

bool ui_router_register(ui_router_t *r, const ui_app_t *app)
{
    if (!r || !app) return false;
    if (!id_valid(app->id)) return false;
    if (!app->name || app->name[0] == '\0') return false;
    if (!app->enter) return false;
    if (r->registered[app->id]) return false;

    r->apps[app->id] = *app;
    r->registered[app->id] = true;
    return true;
}

const ui_app_t *ui_router_find(const ui_router_t *r, ui_app_id_t id)
{
    if (!r || !id_valid(id) || !r->registered[id]) return NULL;
    return &r->apps[id];
}

static bool app_tile_less(const ui_app_t *a, const ui_app_t *b)
{
    if (a->tile.slot != b->tile.slot)
        return (int)a->tile.slot < (int)b->tile.slot;
    if (a->tile.order != b->tile.order)
        return a->tile.order < b->tile.order;
    return (int)a->id < (int)b->id;
}

size_t ui_router_list_home(const ui_router_t *r,
                           ui_home_slot_t slot,
                           const ui_app_t **out,
                           size_t max_out)
{
    if (!r || !out || max_out == 0) return 0;

    const ui_app_t *tmp[UI_APP_MAX];
    size_t n = 0;

    for (int i = (int)UI_APP_NONE + 1; i < (int)UI_APP_MAX; i++) {
        if (!r->registered[i]) continue;
        const ui_app_t *a = &r->apps[i];
        if (!a->show_on_home) continue;
        if (slot != UI_HOME_NONE && a->tile.slot != slot) continue;
        tmp[n++] = a;
    }

    /* Insertion sort (at most UI_APP_MAX entries) */
    for (size_t i = 1; i < n; i++) {
        const ui_app_t *key = tmp[i];
        size_t j = i;
        while (j > 0 && app_tile_less(key, tmp[j - 1])) {
            tmp[j] = tmp[j - 1];
            j--;
        }
        tmp[j] = key;
    }

    size_t copy = n < max_out ? n : max_out;
    for (size_t i = 0; i < copy; i++) {
        out[i] = tmp[i];
    }
    return copy;
}

static ui_nav_result_t check_budget(const ui_router_t *r,
                                    const ui_app_t *target,
                                    ui_mem_info_t *mem_out)
{
    ui_mem_info_t mem = {0, 0};
    if (r->mem_query) {
        r->mem_query(&mem, r->mem_user);
        if (target->budget_psram_kb > 0 && mem.psram_free_kb < target->budget_psram_kb) {
            if (mem_out) *mem_out = mem;
            return UI_NAV_LOW_PSRAM;
        }
        if (target->budget_internal_kb > 0 && mem.internal_free_kb < target->budget_internal_kb) {
            if (mem_out) *mem_out = mem;
            return UI_NAV_LOW_INTERNAL;
        }
    }
    if (mem_out) *mem_out = mem;
    return UI_NAV_OK;
}

static void leave_current(ui_router_t *r)
{
    if (!r->top_active) return;
    ui_app_id_t cur_id = ui_router_current(r);
    if (!id_valid(cur_id) || !r->registered[cur_id]) return;

    r->top_active = false;
    const ui_app_t *cur = &r->apps[cur_id];
    if (cur->leave) {
        cur->leave(cur->ctx);
    }

    if (r->mem_query && r->mem_log) {
        ui_mem_info_t now = {0, 0};
        r->mem_query(&now, r->mem_user);
        int32_t psram_delta = r->has_enter_mem
            ? (int32_t)now.psram_free_kb - (int32_t)r->enter_mem.psram_free_kb
            : 0;
        int32_t internal_delta = r->has_enter_mem
            ? (int32_t)now.internal_free_kb - (int32_t)r->enter_mem.internal_free_kb
            : 0;
        r->mem_log("leave", cur->id, cur->name, &now,
                   psram_delta, internal_delta, r->mem_user);
    }
    r->has_enter_mem = false;
}

static ui_nav_result_t enter_target(ui_router_t *r,
                                    const ui_app_t *target,
                                    void *parent_obj,
                                    uint8_t new_depth)
{
    ui_mem_info_t mem = {0, 0};
    ui_nav_result_t budget_res = check_budget(r, target, &mem);
    if (budget_res != UI_NAV_OK) {
        return budget_res;
    }

    if (r->mem_query) {
        r->enter_mem = mem;
        r->has_enter_mem = true;
        if (r->mem_log) {
            r->mem_log("enter", target->id, target->name, &mem, 0, 0, r->mem_user);
        }
    }

    r->stack[new_depth - 1] = target->id;
    r->depth = new_depth;
    r->top_active = true;
    r->has_ticked = false;
    r->last_tick_ms = 0;

    if (!target->enter(parent_obj, target->ctx)) {
        r->depth = (uint8_t)(new_depth - 1);
        r->stack[new_depth - 1] = UI_APP_NONE;
        r->top_active = false;
        r->has_enter_mem = false;
        return UI_NAV_ENTER_FAILED;
    }

    return UI_NAV_OK;
}

ui_nav_result_t ui_router_open(ui_router_t *r, ui_app_id_t id, void *parent_obj)
{
    if (!r) return UI_NAV_NOT_FOUND;
    const ui_app_t *target = ui_router_find(r, id);
    if (!target) return UI_NAV_NOT_FOUND;

    ui_app_id_t cur_id = ui_router_current(r);
    if (cur_id == id) return UI_NAV_NOOP;

    /*
     * If we are on Home and Home has no leave() to free memory, check budget
     * before disturbing the active Home screen so a low-RAM refusal leaves
     * Home intact.
     */
    if (cur_id == UI_APP_HOME && r->registered[UI_APP_HOME] && !r->apps[UI_APP_HOME].leave) {
        ui_nav_result_t pre = check_budget(r, target, NULL);
        if (pre != UI_NAV_OK) return pre;
    }

    if (cur_id != UI_APP_NONE) {
        leave_current(r);
    }

    /* Reset stack before entering target */
    memset(r->stack, 0, sizeof(r->stack));
    r->depth = 0;

    return enter_target(r, target, parent_obj, 1);
}

ui_nav_result_t ui_router_push(ui_router_t *r, ui_app_id_t id, void *parent_obj)
{
    if (!r) return UI_NAV_NOT_FOUND;
    const ui_app_t *target = ui_router_find(r, id);
    if (!target) return UI_NAV_NOT_FOUND;

    ui_app_id_t cur_id = ui_router_current(r);
    if (cur_id == id) return UI_NAV_NOOP;
    if (r->depth >= UI_ROUTER_MAX_DEPTH) return UI_NAV_STACK_FULL;

    if (cur_id == UI_APP_HOME && r->registered[UI_APP_HOME] && !r->apps[UI_APP_HOME].leave) {
        ui_nav_result_t pre = check_budget(r, target, NULL);
        if (pre != UI_NAV_OK) return pre;
    }

    if (cur_id != UI_APP_NONE) {
        leave_current(r);
    }

    uint8_t next_depth = (uint8_t)(r->depth + 1);
    return enter_target(r, target, parent_obj, next_depth);
}

ui_nav_result_t ui_router_back(ui_router_t *r, void *parent_obj)
{
    if (!r) return UI_NAV_STACK_EMPTY;
    if (r->depth == 0) return UI_NAV_STACK_EMPTY;

    /* If top frame was left by a failed push(), re-enter stack[depth - 1]. */
    if (!r->top_active) {
        ui_app_id_t resume_id = r->stack[r->depth - 1];
        const ui_app_t *resume = ui_router_find(r, resume_id);
        if (!resume) return UI_NAV_NOT_FOUND;
        return enter_target(r, resume, parent_obj, r->depth);
    }

    if (r->depth <= 1) return UI_NAV_STACK_EMPTY;

    ui_app_id_t prev_id = r->stack[r->depth - 2];
    const ui_app_t *prev = ui_router_find(r, prev_id);
    if (!prev) return UI_NAV_NOT_FOUND;

    leave_current(r);
    r->stack[r->depth - 1] = UI_APP_NONE;
    r->depth--;

    return enter_target(r, prev, parent_obj, r->depth);
}

void ui_router_tick(ui_router_t *r, uint32_t now_ms)
{
    if (!r) return;
    ui_app_id_t cur_id = ui_router_current(r);
    if (!id_valid(cur_id) || !r->registered[cur_id]) return;

    const ui_app_t *cur = &r->apps[cur_id];
    if (!cur->tick) return;

    if (r->has_ticked && cur->tick_ms > 0) {
        uint32_t elapsed = now_ms - r->last_tick_ms;
        if (elapsed < cur->tick_ms) return;
    }

    r->last_tick_ms = now_ms;
    r->has_ticked = true;
    cur->tick(now_ms, cur->ctx);
}

void ui_router_rotate(ui_router_t *r, uint8_t rot)
{
    if (!r) return;
    ui_app_id_t cur_id = ui_router_current(r);
    if (!id_valid(cur_id) || !r->registered[cur_id]) return;

    const ui_app_t *cur = &r->apps[cur_id];
    if (cur->on_rotate) {
        cur->on_rotate(rot, cur->ctx);
    }
}

ui_app_id_t ui_router_current(const ui_router_t *r)
{
    if (!r || !r->top_active || r->depth == 0) return UI_APP_NONE;
    return r->stack[r->depth - 1];
}

uint8_t ui_router_depth(const ui_router_t *r)
{
    if (!r) return 0;
    return r->depth;
}

const char *ui_router_app_name(ui_app_id_t id)
{
    switch (id) {
    case UI_APP_NONE:     return "none";
    case UI_APP_HOME:     return "home";
    case UI_APP_ADSB:     return "adsb";
    case UI_APP_SCOPE:    return "scope";
    case UI_APP_MESHY:    return "meshy";
    case UI_APP_MUSIC:    return "music";
    case UI_APP_CAMERA:   return "camera";
    case UI_APP_DIAG:     return "diag";
    case UI_APP_SETTINGS: return "settings";
    case UI_APP_GOES:     return "goes";
    case UI_APP_HORIZON:  return "horizon";
    default:              return "unknown";
    }
}
