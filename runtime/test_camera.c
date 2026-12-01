/* test_camera.c -- integration tests for the simulated camera platform.
 *
 * The Canon side is SIMULATED (sl_simpf services, stock menu/shutter); the runtime and GUI
 * are the real portable components. These are [HOST] checks and say nothing about a camera.
 *
 * Covered: startup and stock ownership, the stock menu, entry through the stock item, guest
 * navigation of the shared GUI, configuration sync, orderly guest exit with stock state
 * preserved, shutter half/full transitions, busy entry, MENU ignored while exposing,
 * display and input gating, a completed simulated capture, shutdown, restart with persisted
 * configuration, and the caller-owned GUI entry points of the runtime.
 *
 * usage: test_camera [scratch-root]   (host/POSIX; GPLv2, part of Silver Lantern)
 */
#include "sl_camera.h"
#include "sl_simpf.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

static int g_pass, g_fail;
static char g_root[512];

#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void hp(char *out, size_t cap, const char *dir, const char *name) {
    snprintf(out, cap, "%s/%s", dir, name);
}

static long fsize(const char *dir, const char *name) {
    char p[600];
    FILE *f;
    long n;
    hp(p, sizeof(p), dir, name);
    if (!(f = fopen(p, "rb"))) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return n;
}

static void rm(const char *dir, const char *name) {
    char p[600];
    hp(p, sizeof(p), dir, name);
    remove(p);
}

static void make_dir(const char *dir) {
    mkdir(dir, 0777);   /* EEXIST is fine */
}

static int step(sl_camera_t *cam) { return sl_camera_step(cam) == SL_OK; }

static uint8_t ref[SL_GUI_FB_SIZE];   /* SL reference rendering */
static uint8_t shot_screen[SIM_FB_W * SIM_FB_H * 3];
static uint8_t menu_screen[SIM_FB_W * SIM_FB_H * 3];
static uint8_t detail_screen[SIM_FB_W * SIM_FB_H * 3];
static sl_simpf_t sim;
static sl_camera_t cam;

static void test_start(const char *dir) {
    printf("startup\n");
    sl_simpf_init(&sim);
    sim.storage_dir = dir;
    sim.ram_budget = 64 * 1024;
    CHECK(sl_camera_start(&cam, &sim) == SL_OK);
    CHECK(cam.running && cam.rt.running);
    CHECK(cam.rt.gui == &cam.coexist.app);        /* one GUI, shared with the arbiter */
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK);
    CHECK(!cam.stock.menu.open);
    CHECK(cam.stock.shutter == SL_GUI_SHUTTER_IDLE);
    CHECK(sim.arena_live > 0 && sim.arenas_live == 1);
    CHECK(sl_simpf_open_files(&sim) == 0);

    CHECK(step(&cam));                            /* stock screen */
    CHECK(cam.stock_frames == 1 && cam.rt.frames == 0);
    CHECK(cam.refused_presents == 0);
    memcpy(shot_screen, sim.fb, sizeof(shot_screen));

    /* Stock ownership refuses a guest render and never touches the LCD. */
    memset(ref, 0x5A, sizeof(ref));
    CHECK(sl_gui_coexist_render_rgb(&cam.coexist, ref) == 0);
    CHECK(ref[0] == 0x5A && ref[SL_GUI_FB_SIZE - 1] == 0x5A);

    /* The runtime cannot poll Canon controls itself; the camera arbitrates them. */
    {
        static const sl_sim_control_t pending[] = { SIM_QCD_CW };
        SlInputEvent ev = SL_INPUT_UP;
        sim.script = pending;
        sim.script_len = 1;
        sim.script_pos = 0;
        CHECK(cam.pf.poll_input_event(cam.pf.ctx, &ev, NULL) == SL_OK);
        CHECK(ev == SL_INPUT_NONE);
        CHECK(sim.script_pos == 0);             /* the runtime did not consume Canon's control */
        sim.script = NULL;
        sim.script_len = 0;
        sim.script_pos = 0;
    }

    /* A present while stock owns the LCD is clamped and counted. */
    {
        uint8_t row[3] = {1, 2, 3};
        SlFrame f = {row, 1, 1, 3, SL_PIXEL_FMT_RGB888};
        unsigned long refused = cam.refused_presents;
        CHECK(cam.pf.display_present_rect(cam.pf.ctx, &f, 0, 0, 1, 1) == SL_OK);
        CHECK(cam.refused_presents == refused + 1);
        CHECK(sim.fb[0] == shot_screen[0] && sim.fb[1] == shot_screen[1]);
    }
}

static void test_stock_menu_and_entry(const char *dir) {
    const char *status;
    (void)dir;
    printf("stock menu and guest entry\n");

    CHECK(sl_camera_input(&cam, SL_INPUT_INFO) == SL_OK);   /* no role: ignored */
    CHECK(cam.stock.menu.input_count == 0);
    CHECK(sl_camera_input(&cam, SL_INPUT_MENU) == SL_OK);
    CHECK(cam.stock.menu.open && cam.stock.menu.cursor == 0);
    for (int i = 0; i < 5; i++) CHECK(sl_camera_input(&cam, SL_INPUT_DOWN) == SL_OK);
    CHECK(cam.stock.menu.cursor == SL_GUI_STOCK_SL_ITEM);
    CHECK(step(&cam));
    memcpy(menu_screen, sim.fb, sizeof(menu_screen));
    CHECK(memcmp(menu_screen, shot_screen, sizeof(menu_screen)) != 0);
    CHECK(cam.stock_frames == 2);

    CHECK(sl_camera_input(&cam, SL_INPUT_SET) == SL_OK);
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_SL);
    CHECK(cam.coexist.entries == 1);
    CHECK(cam.coexist.app.screen == SL_GUI_SCREEN_HOME);
    CHECK(step(&cam));
    CHECK(cam.rt.frames == 1);
    CHECK(sl_gui_coexist_render_rgb(&cam.coexist, ref) == 1);
    CHECK(memcmp(sim.fb, ref, sizeof(ref)) == 0);          /* runtime drew the shared GUI */
    CHECK(memcmp(sim.fb, menu_screen, sizeof(ref)) != 0);
    status = cam.coexist.status;
    CHECK(status && status[0]);
}

static void test_guest_navigation(void) {
    const sl_gui_item_t *it;
    unsigned stock_inputs = cam.stock.menu.input_count;
    printf("guest navigation and configuration\n");

    CHECK(sl_camera_input(&cam, SL_INPUT_SET) == SL_OK);   /* open Emulsion */
    CHECK(cam.coexist.app.screen == SL_GUI_SCREEN_TILE);
    CHECK(cam.coexist.app.active_tile == 0);
    CHECK(sl_camera_input(&cam, SL_INPUT_SET) == SL_OK);   /* open Profile */
    CHECK(cam.coexist.app.screen == SL_GUI_SCREEN_DETAIL);
    it = sl_gui_get_detail_item(&cam.coexist.app);
    CHECK(it && it->key && strcmp(it->key, "profile") == 0);

    for (int i = 0; i < 3; i++) CHECK(sl_camera_input(&cam, SL_INPUT_DOWN) == SL_OK);
    CHECK(cam.coexist.app.screen == SL_GUI_SCREEN_DETAIL);
    CHECK(it && it->value_index == 3);                     /* Portra 400 */
    CHECK(cam.rt.cfg.profile_index == 3);
    CHECK(cam.rt.cfg_dirty);
    CHECK(step(&cam));
    CHECK(sl_gui_coexist_render_rgb(&cam.coexist, ref) == 1);
    CHECK(memcmp(sim.fb, ref, sizeof(ref)) == 0);
    memcpy(detail_screen, sim.fb, sizeof(detail_screen));

    /* Guest navigation never reached the stock handler. */
    CHECK(cam.stock.menu.input_count == stock_inputs);

    CHECK(sl_camera_guest_back(&cam) == SL_OK);            /* detail -> tile */
    CHECK(cam.coexist.app.screen == SL_GUI_SCREEN_TILE);
    CHECK(step(&cam) && memcmp(sim.fb, detail_screen, sizeof(ref)) != 0);
    CHECK(sl_camera_guest_back(&cam) == SL_OK);            /* tile -> home */
    CHECK(cam.coexist.app.screen == SL_GUI_SCREEN_HOME);
    CHECK(step(&cam));
    CHECK(sl_camera_guest_back(&cam) == SL_OK);            /* home: orderly exit */
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK);
    CHECK(cam.coexist.forced_exits == 0);
    CHECK(cam.stock.menu.open && cam.stock.menu.cursor == SL_GUI_STOCK_SL_ITEM);
    CHECK(step(&cam));
    CHECK(cam.stock_frames == 3);
    CHECK(memcmp(sim.fb, menu_screen, sizeof(menu_screen)) == 0);  /* stock screen remembered */
}

static void test_stock_priority(void) {
    printf("stock priority\n");

    CHECK(sl_camera_input(&cam, SL_INPUT_SET) == SL_OK);       /* re-enter */
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_SL && cam.coexist.entries == 2);
    CHECK(step(&cam));

    /* MENU while the guest owns the LCD: stock reclaims and consumes it once. */
    CHECK(sl_camera_input(&cam, SL_INPUT_MENU) == SL_OK);
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK);
    CHECK(!cam.stock.menu.open);                               /* MENU toggled Canon's menu */
    CHECK(cam.stock.menu.cursor == SL_GUI_STOCK_SL_ITEM);
    CHECK(cam.coexist.forced_exits == 1);
    CHECK(step(&cam));

    CHECK(sl_camera_input(&cam, SL_INPUT_MENU) == SL_OK);       /* reopen Canon's menu */
    CHECK(cam.stock.menu.open && cam.stock.menu.cursor == SL_GUI_STOCK_SL_ITEM);
    CHECK(step(&cam));
    CHECK(sl_camera_input(&cam, SL_INPUT_SET) == SL_OK);        /* enter again */
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_SL && cam.coexist.entries == 3);
    CHECK(step(&cam));
    CHECK(sl_camera_guest_back(&cam) == SL_OK);                 /* orderly exit at Home */
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK);
    CHECK(cam.stock.menu.open && cam.stock.menu.cursor == SL_GUI_STOCK_SL_ITEM);
    CHECK(step(&cam));
}

static void test_shooting(const char *dir) {
    sl_gui_platform_t snap;
    int busy;
    printf("stock shooting transitions\n");

    CHECK(sl_camera_input(&cam, SL_INPUT_SHUTTER_HALF) == SL_OK);
    CHECK(cam.stock.half_pressed == 1);
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK);
    CHECK(step(&cam));

    CHECK(sl_camera_input(&cam, SL_INPUT_SHUTTER_FULL) == SL_OK);
    CHECK(cam.stock.half_pressed == 0 && !cam.stock.menu.open);
    CHECK(cam.stock.shutter == SL_GUI_SHUTTER_EXPOSING);
    CHECK(cam.phase_left == SL_CAM_EXPOSE_STEPS);

    /* Entry is refused while the shutter is busy, and nothing changes. */
    snap = cam.stock;
    busy = sl_gui_coexist_enter(&cam.coexist, &cam.stock);
    CHECK(busy == SL_GUI_COEX_BUSY);
    CHECK(memcmp(&snap, &cam.stock, sizeof(snap)) == 0);
    CHECK(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK);

    /* MENU is consumed by stock but ignored while exposing. */
    CHECK(sl_camera_input(&cam, SL_INPUT_MENU) == SL_OK);
    CHECK(!cam.stock.menu.open);
    CHECK(cam.stock.menu.last_input == SL_GUI_COEX_MENU);

    CHECK(step(&cam));
    CHECK(cam.stock.shutter == SL_GUI_SHUTTER_EXPOSING);
    CHECK(step(&cam));
    CHECK(cam.stock.shutter == SL_GUI_SHUTTER_WRITING);
    CHECK(cam.phase_left == SL_CAM_WRITE_STEPS);
    CHECK(step(&cam));
    CHECK(cam.stock.shutter == SL_GUI_SHUTTER_WRITING);
    CHECK(step(&cam));
    CHECK(cam.stock.shutter == SL_GUI_SHUTTER_IDLE);
    CHECK(cam.stock.shots == 1 && cam.captures == 1);
    CHECK(fsize(dir, "SIMULATED_SHOT_0001.PPM") > 1000);
    CHECK(memcmp(sim.fb, shot_screen, sizeof(shot_screen)) != 0);  /* capture pip drawn */

    CHECK(sl_camera_shutdown(&cam) == SL_OK);
    CHECK(!cam.running && !cam.rt.running);
    CHECK(sim.arena_live == 0 && sim.arenas_live == 0);
    CHECK(sl_simpf_open_files(&sim) == 0);
    CHECK(fsize(dir, "SLCFG.A") > 0 || fsize(dir, "SLCFG.B") > 0);
    CHECK(sl_camera_shutdown(&cam) == SL_OK);              /* idempotent */
}

static void test_restart(const char *dir) {
    const sl_gui_item_t *it;
    static sl_simpf_t sim2;
    static sl_camera_t cam2;
    printf("restart and persistence\n");

    sl_simpf_init(&sim2);
    sim2.storage_dir = dir;
    sim2.ram_budget = 64 * 1024;
    CHECK(sl_camera_start(&cam2, &sim2) == SL_OK);
    CHECK(cam2.rt.cfg.profile_index == 3);
    CHECK(!cam2.rt.cfg_dirty);
    it = sl_gui_find_item(&cam2.coexist.app, "emulsion", "profile");
    CHECK(it && it->value_index == 3);                    /* configuration shown on restart */

    CHECK(sl_camera_input(&cam2, SL_INPUT_MENU) == SL_OK);
    for (int i = 0; i < 5; i++) CHECK(sl_camera_input(&cam2, SL_INPUT_DOWN) == SL_OK);
    CHECK(sl_camera_input(&cam2, SL_INPUT_SET) == SL_OK);
    CHECK(sl_gui_coexist_owner(&cam2.coexist) == SL_GUI_OWNER_SL);
    CHECK(step(&cam2));
    CHECK(sl_gui_coexist_render_rgb(&cam2.coexist, ref) == 1);
    CHECK(memcmp(sim2.fb, ref, sizeof(ref)) == 0);

    CHECK(sl_camera_shutdown(&cam2) == SL_OK);            /* power off while in the guest */
    CHECK(sl_gui_coexist_owner(&cam2.coexist) == SL_GUI_OWNER_STOCK);
    CHECK(sim2.arenas_live == 0);
    CHECK(sl_simpf_open_files(&sim2) == 0);
    CHECK(fsize(dir, "SLCFG.A") > 0 || fsize(dir, "SLCFG.B") > 0);
}

static void test_caller_owned_gui(const char *dir) {
    static sl_simpf_t s;
    static sl_gui_app_t app;
    static sl_runtime_t rt;
    static sl_runtime_t ref_rt;
    sl_platform_t pf;
    sl_gui_item_t *it;
    size_t with_app, without_app;
    char ext[600];
    printf("caller-owned GUI\n");

    make_dir(dir);
    snprintf(ext, sizeof(ext), "%s/ext", dir);
    make_dir(ext);
    rm(ext, "SLCFG.A");
    rm(ext, "SLCFG.B");

    sl_simpf_init(&s);
    s.storage_dir = ext;
    s.ram_budget = 64 * 1024;
    pf = sl_simpf_platform(&s);
    sl_gui_init(&app);
    CHECK(sl_rt_init_gui(&rt, &pf, &app) == SL_OK);
    CHECK(rt.running && rt.gui == &app);
    with_app = rt.session_bytes;
    CHECK(sl_rt_shutdown(&rt) == SL_OK);

    /* Control: the same platform without a caller-owned app allocates one in the arena. */
    sl_simpf_init(&s);
    s.storage_dir = ext;
    s.ram_budget = 64 * 1024;
    pf = sl_simpf_platform(&s);
    CHECK(sl_rt_init(&ref_rt, &pf) == SL_OK);
    without_app = ref_rt.session_bytes;
    CHECK(without_app > with_app);                        /* the app really came from the caller */
    CHECK(ref_rt.gui != NULL && ref_rt.gui != &app);
    CHECK(sl_rt_shutdown(&ref_rt) == SL_OK);

    /* A second session picks up the saved configuration and applies it to the caller's app. */
    sl_simpf_init(&s);
    s.storage_dir = ext;
    s.ram_budget = 64 * 1024;
    pf = sl_simpf_platform(&s);
    sl_gui_init(&app);
    it = sl_gui_find_item_mut(&app, "emulsion", "profile");
    CHECK(it != NULL);
    if (!it) return;
    it->value_index = 0;
    CHECK(sl_rt_init_gui(&rt, &pf, &app) == SL_OK);
    CHECK(!rt.cfg_dirty);
    CHECK(it->value_index == rt.cfg.profile_index);

    /* Sync picks up a caller-driven change; an unchanged app stays clean. */
    sl_rt_sync_gui(&rt);
    CHECK(!rt.cfg_dirty);
    it->value_index = 4;                                  /* Ektar 100 */
    sl_rt_sync_gui(&rt);
    CHECK(rt.cfg.profile_index == 4 && rt.cfg_dirty);
    CHECK(SL_OK == sl_rt_shutdown(&rt));
    CHECK(fsize(ext, "SLCFG.A") > 0 || fsize(ext, "SLCFG.B") > 0);

    /* Invalid arguments: a NULL platform fails without touching the caller's app. */
    CHECK(sl_rt_init_gui(&rt, NULL, &app) == SL_ERR_INVALID_ARG);
    CHECK(!rt.running);
    sl_rt_sync_gui(&rt);                                  /* safe when not running */
    CHECK(!rt.running);
}

int main(int argc, char **argv) {
    const char *root = argc > 1 ? argv[1] : "/tmp/sl_camera_test";
    int n;
    snprintf(g_root, sizeof(g_root), "%s", root);
    make_dir(g_root);

    for (n = 1; n <= 4; n++) {
        char name[32];
        snprintf(name, sizeof(name), "SIMULATED_SHOT_%04d.PPM", n);
        rm(g_root, name);
    }
    rm(g_root, "SLCFG.A");
    rm(g_root, "SLCFG.B");

    test_start(g_root);
    test_stock_menu_and_entry(g_root);
    test_guest_navigation();
    test_stock_priority();
    test_shooting(g_root);
    test_restart(g_root);
    test_caller_owned_gui(g_root);

    printf("test_camera: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
