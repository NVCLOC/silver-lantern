/* runtime_demo.c -- demonstration of the portable runtime on the SIMULATED v0.2 platform.
 *
 * Session 1: simulated Quick Control Dial / SET / MENU input picks the Portra 400 profile
 * in the GUI, a develop job turns SIMULATED_CHART.PPM into a JPEG, and shutdown persists
 * the configuration. Session 2 starts fresh, loads that configuration, and develops the
 * chart again; identical JPEGs show the setting travelled GUI -> config -> storage ->
 * photography. Given a CR2 in the storage dir, session 2 also develops it (genuine RAW through
 * the contract) under a SIMULATED 512 KB budget. Everything is simulated: no camera, no firmware.
 *
 * usage: runtime_demo <storage-dir> [cr2-name]   (the dir must hold the engine/profiles .film files)
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_runtime.h"
#include "sl_simpf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *g_dir;
static int g_fail;

static void check(int ok, const char *what) {
    printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) g_fail = 1;
}

static void host_path(char *out, size_t cap, const char *name) { snprintf(out, cap, "%s/%s", g_dir, name); }

static int write_chart(void) {
    char p[512];
    FILE *f;
    host_path(p, sizeof(p), "SIMULATED_CHART.PPM");
    if (!(f = fopen(p, "wb"))) return -1;
    fprintf(f, "P6\n320 240\n255\n");
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++) {
            static const unsigned char bars[8][3] = {
                {235,235,235},{235,235,16},{16,235,235},{16,235,16},
                {235,16,235},{235,16,16},{16,16,235},{16,16,16}};
            unsigned char px[3];
            if (y < 120) memcpy(px, bars[x / 40], 3);
            else px[0] = px[1] = px[2] = (unsigned char)(x * 255 / 319);
            fwrite(px, 1, 3, f);
        }
    return fclose(f) == 0 ? 0 : -1;
}

static long file_size(const char *name, unsigned char *head2) {
    char p[512];
    FILE *f;
    long n;
    host_path(p, sizeof(p), name);
    if (!(f = fopen(p, "rb"))) return -1;
    if (head2 && fread(head2, 1, 2, f) != 2) head2[0] = head2[1] = 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return n;
}

static int same_file(const char *a, const char *b) {
    char pa[512], pb[512];
    FILE *fa, *fb;
    int same = 1, ca, cb;
    host_path(pa, sizeof(pa), a);
    host_path(pb, sizeof(pb), b);
    fa = fopen(pa, "rb");
    fb = fopen(pb, "rb");
    if (!fa || !fb) same = 0;
    while (same) {
        ca = fgetc(fa);
        cb = fgetc(fb);
        if (ca != cb) same = 0;
        else if (ca == EOF) break;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return same;
}

static void run_until_idle(sl_runtime_t *rt, sl_simpf_t *s) {
    for (int i = 0; i < 10000 && (s->script_pos < s->script_len || !sl_rt_idle(rt)); i++)
        if (sl_rt_step(rt) != SL_OK) { check(0, "step returned an error"); return; }
}

static void report(const char *tag, const sl_runtime_t *rt, const sl_simpf_t *s) {
    printf("  %s: steps %lu, events %lu, frames %lu, present %lu (rejected %lu)\n", tag,
           rt->steps, rt->events, rt->frames, s->present_calls, s->present_rejects);
    printf("  %s: RAM budget %lu B, session arena %lu B, job arena peak %lu B, platform peak %lu B\n",
           tag, (unsigned long)s->ram_budget, (unsigned long)rt->session_bytes,
           (unsigned long)rt->job_bytes_peak, (unsigned long)s->arena_peak);
}

int main(int argc, char **argv) {
    static sl_simpf_t sim;   /* holds the 225 KB simulated LCD: keep it off the stack */
    static sl_runtime_t rt;
    static const sl_sim_control_t script[] = {
        SIM_SET,                            /* open Emulsion */
        SIM_SET,                            /* open Profile */
        SIM_QCD_CW, SIM_QCD_CW, SIM_QCD_CW, /* Provia -> Velvia -> Portra 160 -> Portra 400 */
        SIM_MENU, SIM_MENU,                 /* back to home */
        SIM_JUMP                            /* unmapped control: ignored */
    };
    static const char *const cleanup[] = {"SLCFG.A", "SLCFG.B", "SIMULATED_CHART_S1.JPG", "SIMULATED_CHART_S2.JPG", "RAW_S2.JPG"};
    sl_platform_t pf;
    unsigned char head[2];
    char p[512];
    sl_status_t st;
    int id;

    const char *cr2 = argc > 2 ? argv[2] : NULL;
    g_dir = argc > 1 ? argv[1] : "runtime_storage";
    for (size_t i = 0; i < sizeof(cleanup) / sizeof(cleanup[0]); i++) { host_path(p, sizeof(p), cleanup[i]); remove(p); }
    if (write_chart() != 0) { fprintf(stderr, "cannot write chart into %s\n", g_dir); return 2; }

    printf("Silver Lantern runtime demo -- SIMULATED platform, contract v%d.%d\n",
           SL_CONTRACT_MAJOR, SL_CONTRACT_MINOR);

    printf("session 1\n");
    sl_simpf_init(&sim);
    sim.storage_dir = g_dir;
    sim.script = script;
    sim.script_len = (int)(sizeof(script) / sizeof(script[0]));
    sim.verbose = 1;
    pf = sl_simpf_platform(&sim);
    check(sl_rt_init(&rt, &pf) == SL_OK, "init on a fresh card: default configuration");
    run_until_idle(&rt, &sim);
    check(rt.cfg.profile_index == 3 && rt.cfg_dirty, "dial input selected Portra 400");
    id = sl_rt_submit_develop(&rt, "SIMULATED_CHART.PPM", "SIMULATED_CHART_S1.JPG");
    run_until_idle(&rt, &sim);
    check(id > 0 && rt.last_job_id == id && rt.last_job_status == SL_OK, "develop job 1 completed");
    host_path(p, sizeof(p), "SIMULATED_GUI.ppm");
    check(sl_simpf_write_ppm(&sim, p) == 0, "simulated LCD saved as SIMULATED_GUI.ppm");
    report("session 1", &rt, &sim);
    st = sl_rt_shutdown(&rt);
    check(st == SL_OK && sim.arenas_live == 0 && sl_simpf_open_files(&sim) == 0,
          "shutdown saved config, released all arenas and files");

    printf("session 2\n");
    sl_simpf_init(&sim);
    sim.storage_dir = g_dir;
    sim.verbose = 1;
    if (cr2) sim.ram_budget = 512u * 1024u;   /* a RAW job does not fit the 64 KB target (R-24) */
    pf = sl_simpf_platform(&sim);
    check(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 3, "restart loaded Portra 400 from storage");
    id = sl_rt_submit_develop(&rt, "SIMULATED_CHART.PPM", "SIMULATED_CHART_S2.JPG");
    run_until_idle(&rt, &sim);
    check(rt.last_job_id == id && rt.last_job_status == SL_OK, "develop job 2 completed");
    if (cr2) {
        /* The GUI toggle path is covered by test_runtime; this shortcut exercises the same
         * config -> effective profile -> streaming halation/bloom path at full RAW size. */
        rt.cfg.halation = 1;
        rt.cfg.bloom = 1;
        id = sl_rt_submit_develop(&rt, cr2, "RAW_S2.JPG");
        run_until_idle(&rt, &sim);
        check(rt.last_job_id == id && rt.last_job_status == SL_OK,
              "RAW job: CR2 -> Portra 400 + halation/bloom -> RAW_S2.JPG");
        check(file_size("RAW_S2.JPG", head) > 100000 && head[0] == 0xFF && head[1] == 0xD8, "RAW_S2.JPG is a JPEG");
    }
    report("session 2", &rt, &sim);
    check(sl_rt_shutdown(&rt) == SL_OK && sim.arenas_live == 0 && sl_simpf_open_files(&sim) == 0,
          "shutdown released everything");

    printf("results\n");
    check(file_size("SIMULATED_CHART_S1.JPG", head) > 1000 && head[0] == 0xFF && head[1] == 0xD8,
          "SIMULATED_CHART_S1.JPG is a JPEG");
    check(same_file("SIMULATED_CHART_S1.JPG", "SIMULATED_CHART_S2.JPG"),
          "both sessions produced identical JPEGs (persisted profile used)");
    printf(g_fail ? "DEMO FAILED\n" : "DEMO OK\n");
    return g_fail;
}
