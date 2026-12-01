/* camera_demo.c -- the unified runtime and the coexistence model on one SIMULATED camera.
 *
 * Session 1: power on, open the SIMULATED Canon menu, enter Silver Lantern, change the film
 * profile with the Quick Control Dial, leave the guest, shoot, and power off (saving the
 * configuration). Session 2: power on again, show the persisted setting, and power off from
 * inside the guest. Screenshots are written into the storage directory.
 *
 * Every Canon-side element -- LCD, storage, menu, shutter -- is SIMULATED. The Silver Lantern
 * runtime, GUI model and coexistence arbitration are the real portable components. Nothing
 * here is evidence of EOS 30D behaviour.
 *
 * usage: camera_demo <storage-dir>   (the dir must exist; GPLv2, part of Silver Lantern)
 */
#include "sl_camera.h"
#include "sl_simpf.h"

#include <stdio.h>
#include <string.h>

static int g_fail;

static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) g_fail = 1;
}

static void screenshot(sl_simpf_t *sim, const char *dir, const char *name) {
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    check(sl_simpf_write_ppm(sim, path) == 0, name);
}

/* Run the scripted physical controls, then any shutter phase, to completion. */
static int run(sl_camera_t *cam, const sl_sim_control_t *script, int n) {
    sl_simpf_t *sim = cam->sim;
    sim->script = script;
    sim->script_len = n;
    sim->script_pos = 0;
    for (int i = 0; i < 500; i++) {
        if (i > 0 && sim->script_pos >= sim->script_len &&
            cam->stock.shutter == SL_GUI_SHUTTER_IDLE)
            return 1;
        if (sl_camera_step(cam) != SL_OK) return 0;
    }
    return 0;
}

static int psize(const char *dir, const char *name) {
    char p[600];
    FILE *f;
    long n;
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    if (!(f = fopen(p, "rb"))) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return (int)n;
}

int main(int argc, char **argv) {
    static sl_simpf_t sim;
    static sl_camera_t cam;
    const char *dir = argc > 1 ? argv[1] : "camera_storage";
    static const sl_sim_control_t open_menu[] = {
        SIM_MENU, SIM_QCD_CW, SIM_QCD_CW, SIM_QCD_CW, SIM_QCD_CW, SIM_QCD_CW
    };
    static const sl_sim_control_t enter_sl[] = { SIM_SET };
    static const sl_sim_control_t edit_profile[] = {
        SIM_SET, SIM_SET, SIM_QCD_CW, SIM_QCD_CW, SIM_QCD_CW
    };
    static const sl_sim_control_t enter_sl_again[] = {
        SIM_MENU, SIM_QCD_CW, SIM_QCD_CW, SIM_QCD_CW, SIM_QCD_CW, SIM_QCD_CW, SIM_SET
    };
    char cfg[600];
    const sl_gui_item_t *item;
    int st;

    printf("Silver Lantern simulated camera platform\n");
    printf("  Silver Lantern: unified runtime, GUI model, coexistence arbitration (real)\n");
    printf("  Canon side:     LCD, storage, menu, shutter, controls -- SIMULATED\n\n");

    printf("session 1: power on, default configuration\n");
    snprintf(cfg, sizeof(cfg), "%s/SLCFG.A", dir);
    remove(cfg);
    snprintf(cfg, sizeof(cfg), "%s/SLCFG.B", dir);
    remove(cfg);
    sl_simpf_init(&sim);
    sim.storage_dir = dir;
    sim.ram_budget = 64 * 1024;
    sim.verbose = 1;
    check(sl_camera_start(&cam, &sim) == SL_OK, "camera started on the SIMULATED body");
    check(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK,
          "stock Canon UI owns the LCD");
    check(cam.rt.cfg.profile_index == 0, "default profile is Provia 100F");
    run(&cam, NULL, 0);
    screenshot(&sim, dir, "SIMULATED_01_STARTUP.PPM");

    printf("\nstock menu: the Quick Control Dial moves Canon's cursor\n");
    check(run(&cam, open_menu, 6), "menu opened and cursor moved");
    check(cam.stock.menu.open && cam.stock.menu.cursor == SL_GUI_STOCK_SL_ITEM,
          "stock cursor is on the Silver Lantern item");
    screenshot(&sim, dir, "SIMULATED_02_STOCK_MENU.PPM");

    printf("\nentry: SET on the stock item hands the LCD to Silver Lantern\n");
    check(run(&cam, enter_sl, 1), "stock SET arbitrated");
    check(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_SL && cam.coexist.entries == 1,
          "Silver Lantern owns the LCD, Canon menu remembered");
    screenshot(&sim, dir, "SIMULATED_03_SL_HOME.PPM");

    printf("\ncustom menu: Emulsion > Profile, dial to Portra 400\n");
    check(run(&cam, edit_profile, 5), "guest navigation delivered to the shared GUI");
    item = sl_gui_get_detail_item(&cam.coexist.app);
    check(cam.coexist.app.screen == SL_GUI_SCREEN_DETAIL && item &&
          item->value_index == 3, "GUI shows Portra 400");
    check(cam.rt.cfg.profile_index == 3 && cam.rt.cfg_dirty,
          "runtime configuration follows the GUI");
    screenshot(&sim, dir, "SIMULATED_04_SL_PROFILE.PPM");

    printf("\nreturn: BACK to Home, BACK again releases the LCD to Canon\n");
    check(sl_camera_guest_back(&cam) == SL_OK && sl_camera_guest_back(&cam) == SL_OK,
          "logical BACK returns to Home (no physical control yet)");
    check(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_SL,
          "still in Silver Lantern at Home");
    check(sl_camera_guest_back(&cam) == SL_OK &&
          sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK,
          "orderly guest exit returns the LCD to stock");
    check(cam.stock.menu.open && cam.stock.menu.cursor == SL_GUI_STOCK_SL_ITEM,
          "Canon menu still open at its old cursor");
    check(sl_camera_step(&cam) == SL_OK, "stock screen redrawn");
    screenshot(&sim, dir, "SIMULATED_05_STOCK_RETURN.PPM");
    check(sl_camera_input(&cam, SL_INPUT_MENU) == SL_OK && !cam.stock.menu.open,
          "MENU closes the Canon menu (shooting)");
    check(sl_camera_step(&cam) == SL_OK, "shooting screen redrawn");

    printf("\nshooting: half press, full press, expose, write, idle\n");
    check(sl_camera_input(&cam, SL_INPUT_SHUTTER_HALF) == SL_OK && cam.stock.half_pressed,
          "half press focuses (SIMULATED)");
    check(sl_camera_input(&cam, SL_INPUT_SHUTTER_FULL) == SL_OK &&
          cam.stock.shutter == SL_GUI_SHUTTER_EXPOSING,
          "full press closes the menu and starts the SIMULATED exposure");
    check(sl_gui_coexist_enter(&cam.coexist, &cam.stock) == SL_GUI_COEX_BUSY,
          "guest entry is refused while the shutter is busy");
    check(run(&cam, NULL, 0), "exposure and card write completed");
    check(cam.stock.shutter == SL_GUI_SHUTTER_IDLE && cam.stock.shots == 1,
          "shutter idle, one SIMULATED capture recorded");
    check(psize(dir, "SIMULATED_SHOT_0001.PPM") > 1000, "capture written to SIMULATED storage");
    screenshot(&sim, dir, "SIMULATED_06_AFTER_SHOT.PPM");

    printf("\npower off: orderly shutdown\n");
    st = sl_camera_shutdown(&cam);
    check(st == SL_OK, "runtime stopped");
    check(sim.arenas_live == 0 && sl_simpf_open_files(&sim) == 0,
          "all arenas and files released");
    check(psize(dir, "SLCFG.A") > 0 || psize(dir, "SLCFG.B") > 0,
          "configuration saved");

    printf("\nsession 2: power on, load the persisted configuration\n");
    sl_simpf_init(&sim);
    sim.storage_dir = dir;
    sim.ram_budget = 64 * 1024;
    sim.verbose = 1;
    check(sl_camera_start(&cam, &sim) == SL_OK, "camera restarted");
    check(cam.rt.cfg.profile_index == 3, "Portra 400 loaded from SIMULATED storage");
    item = sl_gui_find_item(&cam.coexist.app, "emulsion", "profile");
    check(item && item->value_index == 3, "the persisted setting is shown in the GUI");
    run(&cam, NULL, 0);
    screenshot(&sim, dir, "SIMULATED_07_RESTART.PPM");
    check(run(&cam, enter_sl_again, 7), "stock menu and guest entry repeated");
    check(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_SL, "guest owns the LCD again");
    screenshot(&sim, dir, "SIMULATED_08_SESSION2_SL.PPM");
    check(sl_camera_shutdown(&cam) == SL_OK, "power off from inside the guest");
    check(sl_gui_coexist_owner(&cam.coexist) == SL_GUI_OWNER_STOCK,
          "LCD returned to stock before shutdown");
    check(sim.arenas_live == 0 && sl_simpf_open_files(&sim) == 0,
          "all arenas and files released");

    printf("\nresults\n");
    check(g_fail == 0, "startup, navigation, shooting, persistence, shutdown");
    printf(g_fail ? "CAMERA DEMO FAILED\n" : "CAMERA DEMO OK\n");
    return g_fail;
}
