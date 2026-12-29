/*
 * harness/test_ui_router.c — Host tests for ui_router (pure-C11 screen registry,
 * navigation stack, lifecycle ordering, tick dispatch, and memory budget guard).
 */
#include "ui_router.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do {                                      \
    if (cond) {                                                    \
        g_pass++;                                                  \
    } else {                                                       \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
        g_fail++;                                                  \
    }                                                              \
} while (0)

/* ─── Event log to prove exact leave-before-enter ordering ─────── */
typedef struct {
    char events[64][32];
    int  count;
    int  tick_counts[UI_APP_MAX];
    uint32_t last_tick_arg[UI_APP_MAX];
    int  rotate_counts[UI_APP_MAX];
    uint8_t last_rot[UI_APP_MAX];
    bool fail_next_enter;
    /* Simulated system heap (KB) */
    uint32_t psram_kb;
    uint32_t internal_kb;
    /* Optional allocation/free simulation per screen */
    uint32_t alloc_psram_kb[UI_APP_MAX];
    uint32_t leak_psram_kb[UI_APP_MAX];
    /* Last mem log observation */
    char     last_mem_event[16];
    ui_app_id_t last_mem_app;
    int32_t  last_psram_delta;
    int32_t  last_internal_delta;
    int      mem_log_count;
} test_env_t;

static void env_push(test_env_t *e, const char *fmt_prefix, ui_app_id_t id)
{
    if (e->count < 64) {
        snprintf(e->events[e->count++], sizeof(e->events[0]), "%s:%s",
                 fmt_prefix, ui_router_app_name(id));
    }
}

typedef struct {
    test_env_t *env;
    ui_app_id_t id;
} app_ctx_t;

static bool cb_enter(void *parent_obj, void *ctx)
{
    (void)parent_obj;
    app_ctx_t *ac = (app_ctx_t *)ctx;
    test_env_t *e = ac->env;
    env_push(e, "enter", ac->id);
    if (e->fail_next_enter) {
        e->fail_next_enter = false;
        return false;
    }
    if (e->alloc_psram_kb[ac->id] <= e->psram_kb) {
        e->psram_kb -= e->alloc_psram_kb[ac->id];
    }
    return true;
}

static void cb_leave(void *ctx)
{
    app_ctx_t *ac = (app_ctx_t *)ctx;
    test_env_t *e = ac->env;
    env_push(e, "leave", ac->id);
    uint32_t freed = e->alloc_psram_kb[ac->id];
    if (freed >= e->leak_psram_kb[ac->id]) {
        freed -= e->leak_psram_kb[ac->id];
    }
    e->psram_kb += freed;
}

static void cb_tick(uint32_t now_ms, void *ctx)
{
    app_ctx_t *ac = (app_ctx_t *)ctx;
    ac->env->tick_counts[ac->id]++;
    ac->env->last_tick_arg[ac->id] = now_ms;
}

static void cb_rotate(uint8_t rot, void *ctx)
{
    app_ctx_t *ac = (app_ctx_t *)ctx;
    ac->env->rotate_counts[ac->id]++;
    ac->env->last_rot[ac->id] = rot;
}

static void mem_query(ui_mem_info_t *out, void *user)
{
    test_env_t *e = (test_env_t *)user;
    out->psram_free_kb = e->psram_kb;
    out->internal_free_kb = e->internal_kb;
}

static void mem_log(const char *event, ui_app_id_t app_id, const char *app_name,
                    const ui_mem_info_t *now, int32_t psram_delta_kb,
                    int32_t internal_delta_kb, void *user)
{
    (void)app_name;
    (void)now;
    test_env_t *e = (test_env_t *)user;
    snprintf(e->last_mem_event, sizeof(e->last_mem_event), "%s", event);
    e->last_mem_app = app_id;
    e->last_psram_delta = psram_delta_kb;
    e->last_internal_delta = internal_delta_kb;
    e->mem_log_count++;
}

static ui_app_t make_app(ui_app_id_t id, const char *name,
                         bool show_on_home, ui_home_slot_t slot, uint8_t order,
                         uint16_t tick_ms, uint32_t psram_kb, uint32_t int_kb,
                         app_ctx_t *ctx)
{
    ui_app_t a;
    memset(&a, 0, sizeof(a));
    a.id = id;
    a.name = name;
    a.show_on_home = show_on_home;
    a.tile.slot = slot;
    a.tile.order = order;
    a.tick_ms = tick_ms;
    a.budget_psram_kb = psram_kb;
    a.budget_internal_kb = int_kb;
    a.enter = cb_enter;
    a.tick = cb_tick;
    a.leave = cb_leave;
    a.on_rotate = cb_rotate;
    a.ctx = ctx;
    return a;
}

/* ─── Test 1: Registration validation & Home tile ordering ─────── */
static void test_registration_and_home_order(void)
{
    ui_router_t r;
    ui_router_init(&r);
    test_env_t env;
    memset(&env, 0, sizeof(env));

    app_ctx_t ctxs[UI_APP_MAX];
    for (int i = 0; i < UI_APP_MAX; i++) {
        ctxs[i].env = &env;
        ctxs[i].id = (ui_app_id_t)i;
    }

    /* Invalid registrations must fail */
    ui_app_t bad = make_app(UI_APP_NONE, "Bad", false, UI_HOME_NONE, 0, 0, 0, 0, &ctxs[0]);
    CHECK(!ui_router_register(&r, &bad), "reject UI_APP_NONE");
    bad.id = UI_APP_MAX;
    CHECK(!ui_router_register(&r, &bad), "reject UI_APP_MAX");
    bad.id = UI_APP_HOME;
    bad.name = NULL;
    CHECK(!ui_router_register(&r, &bad), "reject NULL name");
    bad.name = "";
    CHECK(!ui_router_register(&r, &bad), "reject empty name");
    bad.name = "Home";
    bad.enter = NULL;
    CHECK(!ui_router_register(&r, &bad), "reject NULL enter()");

    /* Register out of order to prove list_home() sorts deterministically */
    ui_app_t a_home  = make_app(UI_APP_HOME,     "Home",     false, UI_HOME_NONE,      0, 1000, 0,    0, &ctxs[UI_APP_HOME]);
    ui_app_t a_scope = make_app(UI_APP_SCOPE,    "Scope",    true,  UI_HOME_GRID_ROW1, 3, 100,  1500, 0, &ctxs[UI_APP_SCOPE]);
    ui_app_t a_music = make_app(UI_APP_MUSIC,    "Music",    true,  UI_HOME_GRID_ROW1, 0, 500,  2600, 0, &ctxs[UI_APP_MUSIC]);
    ui_app_t a_adsb  = make_app(UI_APP_ADSB,     "ADS-B",    true,  UI_HOME_GRID_ROW1, 2, 500,  64,   0, &ctxs[UI_APP_ADSB]);
    ui_app_t a_meshy = make_app(UI_APP_MESHY,    "Meshy",    true,  UI_HOME_GRID_ROW1, 1, 500,  1900, 0, &ctxs[UI_APP_MESHY]);
    ui_app_t a_diag  = make_app(UI_APP_DIAG,     "Cit",      true,  UI_HOME_GRID_ROW2, 0, 0,    0,    0, &ctxs[UI_APP_DIAG]);
    ui_app_t a_set   = make_app(UI_APP_SETTINGS, "Settings", true,  UI_HOME_DOCK,      1, 0,    64,   0, &ctxs[UI_APP_SETTINGS]);
    ui_app_t a_cam   = make_app(UI_APP_CAMERA,   "Camera",   true,  UI_HOME_DOCK,      0, 0,    8300, 16, &ctxs[UI_APP_CAMERA]);

    CHECK(ui_router_register(&r, &a_home),  "register Home");
    CHECK(!ui_router_register(&r, &a_home), "reject duplicate registration");
    CHECK(ui_router_register(&r, &a_scope), "register Scope");
    CHECK(ui_router_register(&r, &a_music), "register Music");
    CHECK(ui_router_register(&r, &a_adsb),  "register ADS-B");
    CHECK(ui_router_register(&r, &a_meshy), "register Meshy");
    CHECK(ui_router_register(&r, &a_diag),  "register Cit");
    CHECK(ui_router_register(&r, &a_set),   "register Settings");
    CHECK(ui_router_register(&r, &a_cam),   "register Camera");

    CHECK(ui_router_find(&r, UI_APP_SCOPE) != NULL, "find registered Scope");
    CHECK(ui_router_find(&r, UI_APP_GOES) == NULL,  "unregistered GOES returns NULL");

    const ui_app_t *row1[8];
    size_t n1 = ui_router_list_home(&r, UI_HOME_GRID_ROW1, row1, 8);
    CHECK(n1 == 4, "row1 has 4 apps");
    CHECK(row1[0]->id == UI_APP_MUSIC, "row1[0] == Music");
    CHECK(row1[1]->id == UI_APP_MESHY, "row1[1] == Meshy");
    CHECK(row1[2]->id == UI_APP_ADSB,  "row1[2] == ADS-B");
    CHECK(row1[3]->id == UI_APP_SCOPE, "row1[3] == Scope");

    const ui_app_t *row2[4];
    size_t n2 = ui_router_list_home(&r, UI_HOME_GRID_ROW2, row2, 4);
    CHECK(n2 == 1 && row2[0]->id == UI_APP_DIAG, "row2[0] == Cit");

    const ui_app_t *dock[4];
    size_t nd = ui_router_list_home(&r, UI_HOME_DOCK, dock, 4);
    CHECK(nd == 2, "dock has 2 apps");
    CHECK(dock[0]->id == UI_APP_CAMERA,   "dock[0] == Camera");
    CHECK(dock[1]->id == UI_APP_SETTINGS, "dock[1] == Settings");

    const ui_app_t *all[16];
    size_t na = ui_router_list_home(&r, UI_HOME_NONE, all, 16);
    CHECK(na == 7, "all Home tiles == 7 (Home itself excluded)");
}

/* ─── Test 2: Lifecycle order, idempotence, and enter failure ──── */
static void test_lifecycle_and_idempotence(void)
{
    ui_router_t r;
    ui_router_init(&r);
    test_env_t env;
    memset(&env, 0, sizeof(env));

    app_ctx_t c_home  = {&env, UI_APP_HOME};
    app_ctx_t c_adsb  = {&env, UI_APP_ADSB};
    app_ctx_t c_scope = {&env, UI_APP_SCOPE};

    ui_app_t a_home  = make_app(UI_APP_HOME,  "Home",  false, UI_HOME_NONE,      0, 0, 0, 0, &c_home);
    ui_app_t a_adsb  = make_app(UI_APP_ADSB,  "ADS-B", true,  UI_HOME_GRID_ROW1, 2, 0, 0, 0, &c_adsb);
    ui_app_t a_scope = make_app(UI_APP_SCOPE, "Scope", true,  UI_HOME_GRID_ROW1, 3, 0, 0, 0, &c_scope);

    ui_router_register(&r, &a_home);
    ui_router_register(&r, &a_adsb);
    ui_router_register(&r, &a_scope);

    CHECK(ui_router_current(&r) == UI_APP_NONE, "starts at UI_APP_NONE");
    CHECK(ui_router_depth(&r) == 0, "starts with depth 0");
    CHECK(ui_router_open(&r, UI_APP_GOES, NULL) == UI_NAV_NOT_FOUND, "open unregistered -> NOT_FOUND");

    CHECK(ui_router_open(&r, UI_APP_HOME, NULL) == UI_NAV_OK, "open Home");
    CHECK(ui_router_current(&r) == UI_APP_HOME, "current == Home");
    CHECK(ui_router_open(&r, UI_APP_HOME, NULL) == UI_NAV_NOOP, "duplicate open Home -> NOOP");
    CHECK(env.count == 1 && strcmp(env.events[0], "enter:home") == 0, "only one enter:home");

    CHECK(ui_router_open(&r, UI_APP_ADSB, NULL) == UI_NAV_OK, "open ADS-B");
    CHECK(ui_router_open(&r, UI_APP_ADSB, NULL) == UI_NAV_NOOP, "duplicate open ADS-B -> NOOP");
    CHECK(ui_router_open(&r, UI_APP_SCOPE, NULL) == UI_NAV_OK, "open Scope");

    CHECK(env.count == 5, "exact 5 lifecycle events");
    CHECK(strcmp(env.events[0], "enter:home")  == 0, "ev0 enter:home");
    CHECK(strcmp(env.events[1], "leave:home")  == 0, "ev1 leave:home before enter:adsb");
    CHECK(strcmp(env.events[2], "enter:adsb")  == 0, "ev2 enter:adsb");
    CHECK(strcmp(env.events[3], "leave:adsb")  == 0, "ev3 leave:adsb before enter:scope");
    CHECK(strcmp(env.events[4], "enter:scope") == 0, "ev4 enter:scope");

    /* Failing enter() must not leave broken app as current */
    env.fail_next_enter = true;
    CHECK(ui_router_open(&r, UI_APP_HOME, NULL) == UI_NAV_ENTER_FAILED, "enter() false -> ENTER_FAILED");
    CHECK(ui_router_current(&r) == UI_APP_NONE, "current cleared on failed enter");
    CHECK(ui_router_depth(&r) == 0, "depth 0 on failed enter");
}

/* ─── Test 3: Sub-screen stack push / back & depth limit ───────── */
static void test_subscreen_stack(void)
{
    ui_router_t r;
    ui_router_init(&r);
    test_env_t env;
    memset(&env, 0, sizeof(env));

    app_ctx_t c_home = {&env, UI_APP_HOME};
    app_ctx_t c_diag = {&env, UI_APP_DIAG};
    app_ctx_t c_set  = {&env, UI_APP_SETTINGS};
    app_ctx_t c_cam  = {&env, UI_APP_CAMERA};
    app_ctx_t c_adsb = {&env, UI_APP_ADSB};

    ui_app_t a_home = make_app(UI_APP_HOME,     "Home",     false, UI_HOME_NONE,      0, 0, 0, 0, &c_home);
    ui_app_t a_diag = make_app(UI_APP_DIAG,     "Cit",      true,  UI_HOME_GRID_ROW2, 0, 0, 0, 0, &c_diag);
    ui_app_t a_set  = make_app(UI_APP_SETTINGS, "Settings", true,  UI_HOME_DOCK,      1, 0, 0, 0, &c_set);
    ui_app_t a_cam  = make_app(UI_APP_CAMERA,   "Camera",   true,  UI_HOME_DOCK,      0, 0, 0, 0, &c_cam);
    ui_app_t a_adsb = make_app(UI_APP_ADSB,     "ADS-B",    true,  UI_HOME_GRID_ROW1, 2, 0, 0, 0, &c_adsb);

    ui_router_register(&r, &a_home);
    ui_router_register(&r, &a_diag);
    ui_router_register(&r, &a_set);
    ui_router_register(&r, &a_cam);
    ui_router_register(&r, &a_adsb);

    CHECK(ui_router_back(&r, NULL) == UI_NAV_STACK_EMPTY, "back on empty stack -> STACK_EMPTY");

    CHECK(ui_router_open(&r, UI_APP_HOME, NULL) == UI_NAV_OK, "open Home (depth 1)");
    CHECK(ui_router_back(&r, NULL) == UI_NAV_STACK_EMPTY, "back at depth 1 -> STACK_EMPTY");

    CHECK(ui_router_push(&r, UI_APP_DIAG, NULL) == UI_NAV_OK, "push Diag (depth 2)");
    CHECK(ui_router_push(&r, UI_APP_DIAG, NULL) == UI_NAV_NOOP, "duplicate push -> NOOP");
    CHECK(ui_router_push(&r, UI_APP_SETTINGS, NULL) == UI_NAV_OK, "push Settings (depth 3)");
    CHECK(ui_router_push(&r, UI_APP_CAMERA, NULL) == UI_NAV_OK, "push Camera (depth 4)");
    CHECK(ui_router_depth(&r) == UI_ROUTER_MAX_DEPTH, "at max depth 4");
    CHECK(ui_router_push(&r, UI_APP_ADSB, NULL) == UI_NAV_STACK_FULL, "push past max -> STACK_FULL");
    CHECK(ui_router_current(&r) == UI_APP_CAMERA, "still on Camera after STACK_FULL");

    CHECK(ui_router_back(&r, NULL) == UI_NAV_OK, "back -> Settings");
    CHECK(ui_router_current(&r) == UI_APP_SETTINGS && ui_router_depth(&r) == 3, "depth 3 Settings");
    CHECK(ui_router_back(&r, NULL) == UI_NAV_OK, "back -> Diag");
    CHECK(ui_router_current(&r) == UI_APP_DIAG && ui_router_depth(&r) == 2, "depth 2 Diag");
    CHECK(ui_router_back(&r, NULL) == UI_NAV_OK, "back -> Home");
    CHECK(ui_router_current(&r) == UI_APP_HOME && ui_router_depth(&r) == 1, "depth 1 Home");
    CHECK(ui_router_back(&r, NULL) == UI_NAV_STACK_EMPTY, "back at Home -> STACK_EMPTY");
}

/* ─── Test 4: PSRAM & internal SRAM budget guard + leak deltas ─── */
static void test_memory_budget_and_deltas(void)
{
    ui_router_t r;
    ui_router_init(&r);
    test_env_t env;
    memset(&env, 0, sizeof(env));
    env.psram_kb = 10000;
    env.internal_kb = 132;
    env.alloc_psram_kb[UI_APP_SCOPE] = 1500;
    env.alloc_psram_kb[UI_APP_MESHY] = 2000;
    env.leak_psram_kb[UI_APP_MESHY] = 64; /* simulate 64 KB leak on Meshy */

    ui_router_set_mem_hooks(&r, mem_query, mem_log, &env);

    app_ctx_t c_home  = {&env, UI_APP_HOME};
    app_ctx_t c_scope = {&env, UI_APP_SCOPE};
    app_ctx_t c_meshy = {&env, UI_APP_MESHY};
    app_ctx_t c_cam   = {&env, UI_APP_CAMERA};

    ui_app_t a_home  = make_app(UI_APP_HOME,   "Home",   false, UI_HOME_NONE,      0, 0, 0,     0,   &c_home);
    a_home.leave = NULL; /* Home has no leave(): refusal from Home must keep Home active */
    ui_app_t a_scope = make_app(UI_APP_SCOPE,  "Scope",  true,  UI_HOME_GRID_ROW1, 3, 0, 1500,  0,   &c_scope);
    ui_app_t a_meshy = make_app(UI_APP_MESHY,  "Meshy",  true,  UI_HOME_GRID_ROW1, 1, 0, 2000,  0,   &c_meshy);
    ui_app_t a_cam   = make_app(UI_APP_CAMERA, "Camera", true,  UI_HOME_DOCK,      0, 0, 12000, 16,  &c_cam);

    ui_router_register(&r, &a_home);
    ui_router_register(&r, &a_scope);
    ui_router_register(&r, &a_meshy);
    ui_router_register(&r, &a_cam);

    CHECK(ui_router_open(&r, UI_APP_HOME, NULL) == UI_NAV_OK, "enter Home");

    /* Camera needs 12000 KB PSRAM, only 10000 KB free -> refused, Home stays intact */
    CHECK(ui_router_open(&r, UI_APP_CAMERA, NULL) == UI_NAV_LOW_PSRAM, "refuse Camera on low PSRAM");
    CHECK(ui_router_current(&r) == UI_APP_HOME, "Home stays active after low-PSRAM refusal");

    /* Give enough PSRAM, starve internal SRAM -> refused */
    env.psram_kb = 24000;
    env.internal_kb = 8;
    CHECK(ui_router_open(&r, UI_APP_CAMERA, NULL) == UI_NAV_LOW_INTERNAL, "refuse Camera on low internal SRAM");
    CHECK(ui_router_current(&r) == UI_APP_HOME, "Home stays active after low-internal refusal");

    /* Normal clean Scope open/close -> delta == 0 */
    env.internal_kb = 132;
    CHECK(ui_router_open(&r, UI_APP_SCOPE, NULL) == UI_NAV_OK, "open Scope");
    CHECK(env.psram_kb == 22500, "Scope allocated 1500 KB");
    CHECK(ui_router_open(&r, UI_APP_HOME, NULL) == UI_NAV_OK, "return Home from Scope");
    CHECK(env.psram_kb == 24000, "Scope freed all 1500 KB");
    /* Wait: mem_log last event is enter:home; test Meshy leave delta directly by checking leave before enter fails */
    CHECK(ui_router_open(&r, UI_APP_MESHY, NULL) == UI_NAV_OK, "open Meshy");
    CHECK(env.psram_kb == 22000, "Meshy allocated 2000 KB");
    /* Make Home budget impossible briefly or fail next enter to inspect leave delta */
    env.fail_next_enter = true;
    CHECK(ui_router_open(&r, UI_APP_HOME, NULL) == UI_NAV_ENTER_FAILED, "fail Home enter to verify leave ran first");
    CHECK(env.psram_kb == 23936, "Meshy leaked 64 KB (24000 - 64)");
    /* Leave log recorded -64 KB delta before enter log */
    /* Re-test leave delta cleanly by checking a non-entering transition (low PSRAM after leave) */
    env.psram_kb = 10000;
    CHECK(ui_router_open(&r, UI_APP_MESHY, NULL) == UI_NAV_OK, "re-open Meshy");
    CHECK(ui_router_open(&r, UI_APP_CAMERA, NULL) == UI_NAV_LOW_PSRAM, "Scope/Meshy->Camera low PSRAM after leave");
    CHECK(strcmp(env.last_mem_event, "leave") == 0, "last mem log was leave");
    CHECK(env.last_mem_app == UI_APP_MESHY, "leave logged for Meshy");
    CHECK(env.last_psram_delta == -64, "leave delta caught -64 KB leak");

    /* Failed push() after leave() must not double-leave, and back() resumes parent */
    env.psram_kb = 10000;
    env.count = 0;
    CHECK(ui_router_open(&r, UI_APP_SCOPE, NULL) == UI_NAV_OK, "open Scope before failed push");
    CHECK(ui_router_push(&r, UI_APP_CAMERA, NULL) == UI_NAV_LOW_PSRAM, "push Camera fails on low PSRAM");
    CHECK(ui_router_current(&r) == UI_APP_NONE, "current is NONE after failed push");
    CHECK(ui_router_back(&r, NULL) == UI_NAV_OK, "back() resumes Scope without double-leave");
    CHECK(ui_router_current(&r) == UI_APP_SCOPE, "Scope resumed");
    CHECK(env.count == 3, "exact 3 events: enter:scope, leave:scope, enter:scope");
    CHECK(strcmp(env.events[0], "enter:scope") == 0 &&
          strcmp(env.events[1], "leave:scope") == 0 &&
          strcmp(env.events[2], "enter:scope") == 0, "no double leave on failed push");
}

/* ─── Test 5: tick() cadence & active-only dispatch + rotate() ─── */
static void test_tick_and_rotate(void)
{
    ui_router_t r;
    ui_router_init(&r);
    test_env_t env;
    memset(&env, 0, sizeof(env));

    app_ctx_t c_adsb  = {&env, UI_APP_ADSB};
    app_ctx_t c_scope = {&env, UI_APP_SCOPE};

    ui_app_t a_adsb  = make_app(UI_APP_ADSB,  "ADS-B", true, UI_HOME_GRID_ROW1, 2, 500, 0, 0, &c_adsb);
    ui_app_t a_scope = make_app(UI_APP_SCOPE, "Scope", true, UI_HOME_GRID_ROW1, 3, 100, 0, 0, &c_scope);

    ui_router_register(&r, &a_adsb);
    ui_router_register(&r, &a_scope);

    /* Ticking with no active app is safe */
    ui_router_tick(&r, 1000);
    ui_router_rotate(&r, 1);
    CHECK(env.tick_counts[UI_APP_ADSB] == 0 && env.tick_counts[UI_APP_SCOPE] == 0, "no tick when NONE");

    ui_router_open(&r, UI_APP_ADSB, NULL);
    ui_router_tick(&r, 1000); /* first tick runs immediately */
    ui_router_tick(&r, 1200); /* +200ms < 500ms -> throttled */
    ui_router_tick(&r, 1499); /* +499ms < 500ms -> throttled */
    ui_router_tick(&r, 1500); /* +500ms -> fires */
    CHECK(env.tick_counts[UI_APP_ADSB] == 2, "ADS-B ticked twice at 500ms cadence");
    CHECK(env.tick_counts[UI_APP_SCOPE] == 0, "inactive Scope never ticked");
    CHECK(env.last_tick_arg[UI_APP_ADSB] == 1500, "last tick timestamp == 1500");

    /* Switch to Scope -> ADS-B stops ticking, Scope ticks at 100ms cadence */
    ui_router_open(&r, UI_APP_SCOPE, NULL);
    ui_router_tick(&r, 1510);
    ui_router_tick(&r, 1550);
    ui_router_tick(&r, 1610);
    CHECK(env.tick_counts[UI_APP_ADSB] == 2, "ADS-B stopped ticking after switch");
    CHECK(env.tick_counts[UI_APP_SCOPE] == 2, "Scope ticked twice at 100ms cadence");

    /* uint32_t wraparound safety on tick_ms */
    ui_router_open(&r, UI_APP_ADSB, NULL);
    ui_router_tick(&r, 0xFFFFFF00u);
    ui_router_tick(&r, 0xFFFFFFF0u); /* +240ms -> throttled */
    ui_router_tick(&r, 0x00000100u); /* +512ms across wrap -> fires */
    CHECK(env.tick_counts[UI_APP_ADSB] == 4, "tick cadence handles uint32_t wraparound");

    /* Rotate dispatches only to active app */
    ui_router_rotate(&r, 2);
    CHECK(env.rotate_counts[UI_APP_ADSB] == 1 && env.last_rot[UI_APP_ADSB] == 2, "rotate sent to ADS-B");
    CHECK(env.rotate_counts[UI_APP_SCOPE] == 0, "rotate not sent to inactive Scope");
}

int main(void)
{
    test_registration_and_home_order();
    test_lifecycle_and_idempotence();
    test_subscreen_stack();
    test_memory_budget_and_deltas();
    test_tick_and_rotate();

    printf("test_ui_router: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
