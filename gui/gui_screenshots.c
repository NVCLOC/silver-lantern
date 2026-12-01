/* gui_screenshots.c - Generate Silver Lantern C GUI screenshots (PPM).
 *
 * Mirrors tools/gui_screenshots.py naming and scenario sequence.
 * Host-only verification utility.
 */
#include "sl_gui.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

static void ensure_dir(const char *path) {
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0755);
#endif
}

static int save(sl_gui_app_t *app, const char *out_dir, const char *name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", out_dir, name);
    if (sl_gui_render_ppm(app, path) != 0) {
        fprintf(stderr, "FAIL: %s\n", path);
        return -1;
    }
    printf("%s\n", path);
    return 0;
}

static void open_tile(sl_gui_app_t *app, int index) {
    sl_gui_init(app);
    app->home_focus = index;
    app->home_index = index;
    sl_gui_handle_event(app, SL_GUI_SET);
}

static void open_detail(sl_gui_app_t *app, int tile_index, int item_index) {
    sl_gui_tile_screen_t *sc;
    int i;
    open_tile(app, tile_index);
    sc = sl_gui_get_active_screen_mut(app);
    if (!sc) return;
    sc->selected = 0; sc->scroll = 0;
    for (i = 0; i < item_index; i++) sl_gui_handle_event(app, SL_GUI_DOWN);
    sl_gui_handle_event(app, SL_GUI_SET);
}

int main(int argc, char **argv) {
    const char *out_dir = (argc > 1) ? argv[1] : "../docs/evidence/gui_c";
    sl_gui_app_t app;
    int n = 0;

    ensure_dir(out_dir);

    sl_gui_init(&app); if (save(&app, out_dir, "01_home") == 0) n++;
    sl_gui_init(&app); {int i; for(i=0;i<6;i++) sl_gui_handle_event(&app, SL_GUI_DOWN);} if (save(&app, out_dir, "02_home_live_view_focused") == 0) n++;
    sl_gui_init(&app); {int i; for(i=0;i<6;i++) sl_gui_handle_event(&app, SL_GUI_DOWN);} sl_gui_handle_event(&app, SL_GUI_SET); if (save(&app, out_dir, "03_live_view_unavailable") == 0) n++;
    open_tile(&app, 0); if (save(&app, out_dir, "04_emulsion") == 0) n++;
    open_detail(&app, 0, 1); if (save(&app, out_dir, "05_emulsion_film_grain_help") == 0) n++;
    open_detail(&app, 0, 2); if (save(&app, out_dir, "06_emulsion_halation_help") == 0) n++;
    open_detail(&app, 0, 3); if (save(&app, out_dir, "07_emulsion_highlight_bloom_help") == 0) n++;
    open_detail(&app, 0, 4); sl_gui_handle_event(&app, SL_GUI_DOWN); if (save(&app, out_dir, "08_emulsion_push_pull_adjusted") == 0) n++;
    open_tile(&app, 1); if (save(&app, out_dir, "09_fusion_gated") == 0) n++;
    open_detail(&app, 1, 1); if (save(&app, out_dir, "10_fusion_super_resolution_unavailable") == 0) n++;
    open_detail(&app, 1, 2); if (save(&app, out_dir, "11_fusion_frame_alignment_unavailable") == 0) n++;
    open_tile(&app, 2); if (save(&app, out_dir, "12_exposure") == 0) n++;
    open_detail(&app, 2, 0); sl_gui_handle_event(&app, SL_GUI_DOWN); sl_gui_handle_event(&app, SL_GUI_DOWN); if (save(&app, out_dir, "13_exposure_ev_comp_adjusted") == 0) n++;
    open_detail(&app, 2, 3); if (save(&app, out_dir, "14_exposure_zebras_help") == 0) n++;
    open_tile(&app, 3); if (save(&app, out_dir, "15_low_light") == 0) n++;
    open_detail(&app, 3, 1); if (save(&app, out_dir, "16_low_light_chroma_nr_help") == 0) n++;
    open_detail(&app, 3, 3); if (save(&app, out_dir, "17_low_light_multi_frame_merge_help") == 0) n++;
    open_tile(&app, 4); if (save(&app, out_dir, "18_develop") == 0) n++;
    open_detail(&app, 4, 3); if (save(&app, out_dir, "19_develop_tone_curve_help") == 0) n++;
    open_detail(&app, 4, 0); sl_gui_handle_event(&app, SL_GUI_DOWN); sl_gui_handle_event(&app, SL_GUI_DOWN); if (save(&app, out_dir, "20_develop_white_balance_adjusted") == 0) n++;
    open_tile(&app, 5); if (save(&app, out_dir, "21_system") == 0) n++;
    open_detail(&app, 5, 4); if (save(&app, out_dir, "22_system_host_only_help") == 0) n++;
    open_detail(&app, 5, 2); if (save(&app, out_dir, "23_system_live_view_capability") == 0) n++;

    printf("generated %d screenshots\n", n);
    return (n == 23) ? 0 : 1;
}
