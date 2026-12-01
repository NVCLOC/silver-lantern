/* test_alpha.c -- host regression tests for the alpha runtime on the SIMULATED platform.
 * Each behaviour is checked with a positive case and a control that must fail without it.
 * usage: test_alpha [scratch-root] (default /tmp/sl_alpha_test). Host/POSIX only.
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_alpha.h"
#include "sl_simpf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifndef PROFILE_DIR
#define PROFILE_DIR "../engine/profiles"
#endif

static int g_pass, g_fail;
static char g_dir[512];
static sl_simpf_t sim;      /* static: holds the 225 KB simulated LCD */
static sl_alpha_t rt;
static sl_platform_t pf;

#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void hp(char *out, const char *name) {
    if (snprintf(out, 512, "%s/%s", g_dir, name) >= 512) { printf("path too long\n"); exit(2); }
}

static int exists(const char *name) {
    char p[512];
    FILE *f;
    hp(p, name);
    f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static long fsize(const char *name) {
    char p[512];
    FILE *f;
    long n;
    hp(p, name);
    if (!(f = fopen(p, "rb"))) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return n;
}

static void put_file(const char *name, const void *data, size_t n) {
    char p[512];
    FILE *f;
    hp(p, name);
    f = fopen(p, "wb");
    if (f) { fwrite(data, 1, n, f); fclose(f); }
}

static void copy_profile(const char *file) {
    char src[512], buf[4096];
    FILE *f;
    size_t n;
    snprintf(src, sizeof(src), "%s/%s", PROFILE_DIR, file);
    if (!(f = fopen(src, "rb"))) { printf("missing %s\n", src); exit(2); }
    n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    put_file(file, buf, n);
}

/* PPM with a header for w x h but only `rows` rows of gradient data. */
static void put_ppm(const char *name, const char *magic, int w, int h, int rows) {
    char p[512];
    FILE *f;
    hp(p, name);
    if (!(f = fopen(p, "wb"))) return;
    fprintf(f, "%s\n%d %d\n255\n", magic, w, h);
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < w; x++) {
            unsigned char px[3] = {(unsigned char)(x * 255 / w), (unsigned char)(y * 255 / h), 128};
            fwrite(px, 1, 3, f);
        }
    fclose(f);
}

static void fresh_dir(const char *root, const char *name) {
    char cmd[1100];
    snprintf(g_dir, sizeof(g_dir), "%s/%s", root, name);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", g_dir, g_dir);
    if (system(cmd) != 0) { printf("cannot create %s\n", g_dir); exit(2); }
    for (int i = 0; sl_alpha_profile_file(i); i++) copy_profile(sl_alpha_profile_file(i));
}

static void new_sim(const char *dir, const sl_sim_control_t *script, int n) {
    sl_simpf_init(&sim);
    sim.storage_dir = dir;
    sim.script = script;
    sim.script_len = n;
    pf = sl_simpf_platform(&sim);
}

static int run_idle(void) {
    int steps = 0;
    while (steps < 100000 && (sim.script_pos < sim.script_len || !sl_alpha_idle(&rt))) {
        if (sl_alpha_step(&rt) != SL_OK) return -1;
        steps++;
    }
    return steps;
}

static int all_released(void) { return sim.arenas_live == 0 && sim.arena_live == 0 && sl_simpf_open_files(&sim) == 0; }

/* SET, SET, QCD clockwise x k, MENU, MENU: select profile k from a fresh GUI. */
static sl_sim_control_t pick[16];
static int pick_profile(int k) {
    int n = 0;
    pick[n++] = SIM_SET;
    pick[n++] = SIM_SET;
    for (int i = 0; i < k; i++) pick[n++] = SIM_QCD_CW;
    pick[n++] = SIM_MENU;
    pick[n++] = SIM_MENU;
    return n;
}

/* ---- tests ---- */

static void test_init_failures(void) {
    sl_platform_t bad;
    new_sim(NULL, NULL, 0);
    CHECK(sl_alpha_init(NULL, &pf) == SL_ERR_INVALID_ARG);
    CHECK(sl_alpha_init(&rt, NULL) == SL_ERR_INVALID_ARG);
    bad = pf; bad.file_sync = NULL;
    CHECK(sl_alpha_init(&rt, &bad) == SL_ERR_INVALID_ARG);

    sim.minor = 1;                                   /* v0.1 platform */
    CHECK(sl_alpha_init(&rt, &pf) == SL_ERR_UNSUPPORTED && !rt.running);
    sim.minor = 2;                                   /* control: v0.2 starts */
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK && rt.running);
    CHECK(sl_alpha_shutdown(&rt) == SL_OK && all_released());

    sim.drop_caps = SL_CAP_DISPLAY;
    CHECK(sl_alpha_init(&rt, &pf) == SL_ERR_UNSUPPORTED && all_released());
    sim.drop_caps = SL_CAP_INPUT;
    CHECK(sl_alpha_init(&rt, &pf) == SL_ERR_UNSUPPORTED && all_released());
    sim.drop_caps = 0;

    sim.ram_budget = 0;                              /* unknown budget */
    CHECK(sl_alpha_init(&rt, &pf) == SL_ERR_NOMEM && all_released());
    sim.ram_budget = 4096;                           /* too small for the session */
    CHECK(sl_alpha_init(&rt, &pf) == SL_ERR_NOMEM && all_released() && !rt.running);
    CHECK(sl_alpha_shutdown(&rt) == SL_OK);          /* safe on a stopped runtime */
    CHECK(sl_alpha_step(&rt) == SL_ERR_INVALID_ARG);
}

static void test_input(void) {
    static sl_sim_control_t many[20];
    /* JUMP is unmapped: it reads as SL_INPUT_NONE, which also ends the step's input loop */
    static const sl_sim_control_t unmapped[] = {SIM_MAIN_CW, SIM_INFO, SIM_JUMP};
    static const sl_sim_control_t one_cw[] = {SIM_QCD_CW};
    for (int i = 0; i < 20; i++) many[i] = SIM_QCD_CW;

    new_sim(NULL, many, 20);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    CHECK(sl_alpha_step(&rt) == SL_OK);
    CHECK(sim.script_pos == SL_ALPHA_EVENTS_PER_STEP && rt.events == SL_ALPHA_EVENTS_PER_STEP);
    sl_alpha_shutdown(&rt);

    new_sim(NULL, unmapped, 3);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    CHECK(sl_alpha_step(&rt) == SL_OK);
    CHECK(sim.script_pos == 3 && rt.events == 2 && rt.gui->home_focus == 0 && rt.gui->screen == SL_GUI_SCREEN_HOME && !rt.cfg_dirty);
    sl_alpha_shutdown(&rt);

    new_sim(NULL, one_cw, 1);                        /* control: a mapped control moves focus */
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    CHECK(sl_alpha_step(&rt) == SL_OK && rt.gui->home_focus == 1);
    sl_alpha_shutdown(&rt);
}

static void test_display(void) {
    SlFrame f;
    uint8_t px[60] = {0};
    int differs = 0;
    new_sim(NULL, NULL, 0);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    CHECK(sl_alpha_step(&rt) == SL_OK && rt.frames == 1);
    CHECK(sim.present_calls > 0 && sim.present_rejects == 0);
    for (size_t i = 3; i < sizeof(sim.fb); i++) differs |= sim.fb[i] != sim.fb[i % 3];
    CHECK(differs);                                  /* the GUI drew something */
    CHECK(sl_alpha_step(&rt) == SL_OK && rt.frames == 1);   /* nothing changed: no redraw */

    f.pixels = px; f.width = 20; f.height = 1; f.stride_bytes = 60; f.format = SL_PIXEL_FMT_RGB888;
    CHECK(pf.display_present_rect(pf.ctx, &f, 300, 0, 20, 1) == SL_OK);
    CHECK(pf.display_present_rect(pf.ctx, &f, 310, 0, 20, 1) == SL_ERR_INVALID_ARG);  /* off-screen */
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 2) == SL_ERR_INVALID_ARG);    /* taller than frame */
    f.stride_bytes = 30;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_INVALID_ARG);    /* stride underflow */
    f.stride_bytes = 60; f.format = SL_PIXEL_FMT_YUV422;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_UNSUPPORTED);    /* not advertised */
    CHECK(sim.present_rejects == 4);
    sl_alpha_shutdown(&rt);
}

static void test_config(const char *root) {
    static const char junk[] = "this is not a config record";
    fresh_dir(root, "config");

    new_sim(g_dir, pick, pick_profile(3));
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 0 && rt.cfg_slot == -1);
    CHECK(run_idle() >= 0 && rt.cfg.profile_index == 3 && rt.cfg_dirty);
    CHECK(sl_alpha_shutdown(&rt) == SL_OK && exists("SLCFG.A") && !exists("SLCFG.B"));

    new_sim(g_dir, pick, pick_profile(1));           /* 3 -> 4, then power fails mid-save */
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 3 && rt.cfg_slot == 0);
    CHECK(run_idle() >= 0 && rt.cfg.profile_index == 4);
    sim.fail_write_after = 10;
    CHECK(sl_alpha_shutdown(&rt) == SL_ERR_IO && all_released());
    CHECK(fsize("SLCFG.B") == 10);                   /* the torn record exists... */

    new_sim(g_dir, NULL, 0);                         /* ...and is rejected: old config survives */
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 3 && rt.cfg_slot == 0);
    sl_alpha_shutdown(&rt);

    new_sim(g_dir, pick, pick_profile(1));           /* control: the same save without the fault */
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    CHECK(run_idle() >= 0 && sl_alpha_shutdown(&rt) == SL_OK);
    new_sim(g_dir, NULL, 0);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 4 && rt.cfg_slot == 1 &&
          rt.cfg.sequence == 2);
    sl_alpha_shutdown(&rt);

    put_file("SLCFG.A", junk, sizeof(junk));
    put_file("SLCFG.B", junk, sizeof(junk));
    new_sim(g_dir, NULL, 0);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 0 && rt.cfg_slot == -1);
    sl_alpha_shutdown(&rt);
}

static void test_no_storage(void) {
    new_sim(NULL, pick, pick_profile(2));
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 0);
    CHECK(sl_alpha_submit_develop(&rt, "IN.PPM", "OUT.JPG") == SL_ERR_UNSUPPORTED);
    CHECK(run_idle() >= 0 && rt.cfg_dirty);
    CHECK(sl_alpha_shutdown(&rt) == SL_ERR_UNSUPPORTED && all_released());
    CHECK(sim.file_calls == 0);                      /* no file access attempted at all */
}

static int develop(const char *in, const char *out) {
    int id = sl_alpha_submit_develop(&rt, in, out);
    if (id <= 0) return id;
    if (run_idle() < 0 || rt.last_job_id != id) return -100;
    return rt.last_job_status;
}

static void test_jobs(const char *root) {
    char p[512];
    FILE *f;
    unsigned char a[4], b[2];
    int steps;
    fresh_dir(root, "jobs");
    put_ppm("CHART.PPM", "P6", 64, 40, 40);

    new_sim(g_dir, NULL, 0);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    CHECK(develop("CHART.PPM", "P0.JPG") == SL_OK);  /* default profile 0 */
    sl_alpha_shutdown(&rt);

    new_sim(g_dir, pick, pick_profile(3));
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK && run_idle() >= 0);
    CHECK(sl_alpha_submit_develop(&rt, "CHART.PPM", "P3.JPG") > 0);
    steps = run_idle();
    CHECK(rt.last_job_status == SL_OK && steps >= (40 + SL_ALPHA_ROWS_PER_STEP - 1) / SL_ALPHA_ROWS_PER_STEP);
    CHECK(sim.arenas_live == 1 && sl_simpf_open_files(&sim) == 0);   /* job arena released */
    CHECK(rt.job_bytes_peak > 0 && sim.arena_peak <= sim.ram_budget);
    hp(p, "P3.JPG");
    f = fopen(p, "rb");
    CHECK(f && fread(a, 1, 2, f) == 2 && a[0] == 0xFF && a[1] == 0xD8);
    if (f) { fseek(f, -2, SEEK_END); CHECK(fread(b, 1, 2, f) == 2 && b[0] == 0xFF && b[1] == 0xD9); fclose(f); }
    CHECK(fsize("P0.JPG") > 0 && fsize("P3.JPG") > 0);
    {   /* control: the profile changes the pixels */
        char p0[512];
        FILE *f0, *f3;
        int same = 1, c0, c3;
        hp(p0, "P0.JPG");
        f0 = fopen(p0, "rb");
        f3 = fopen(p, "rb");
        while (f0 && f3 && same) { c0 = fgetc(f0); c3 = fgetc(f3); if (c0 != c3) same = 0; else if (c0 == EOF) break; }
        if (f0) fclose(f0);
        if (f3) fclose(f3);
        CHECK(!same);
    }

    /* never overwrite */
    CHECK(develop("CHART.PPM", "P3.JPG") == SL_ERR_EXISTS && fsize("P3.JPG") > 0);

    /* budget: a 3504-wide job needs ~190 KB, more than the 64 KB budget */
    put_ppm("WIDE.PPM", "P6", 3504, 2336, 2);
    CHECK(develop("WIDE.PPM", "WIDE.JPG") == SL_ERR_NOMEM && !exists("WIDE.JPG"));
    CHECK(sl_alpha_step(&rt) == SL_OK);              /* UI unaffected */
    sl_alpha_shutdown(&rt);
    new_sim(g_dir, NULL, 0);                         /* control: same job with 1 MB is admitted */
    sim.ram_budget = 1024u * 1024u;
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    CHECK(develop("WIDE.PPM", "WIDE.JPG") == SL_ERR_CORRUPT && !exists("WIDE.JPG"));  /* truncated */
    sl_alpha_shutdown(&rt);

    new_sim(g_dir, NULL, 0);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    sim.fail_write_after = 600;                      /* storage fails mid-JPEG */
    CHECK(develop("CHART.PPM", "FAIL.JPG") == SL_ERR_IO && !exists("FAIL.JPG"));
    sim.fail_write_after = -1;
    put_ppm("SHORT.PPM", "P6", 64, 40, 10);
    CHECK(develop("SHORT.PPM", "SHORT.JPG") == SL_ERR_CORRUPT && !exists("SHORT.JPG"));
    put_ppm("ASCII.PPM", "P3", 8, 8, 0);
    CHECK(develop("ASCII.PPM", "ASCII.JPG") == SL_ERR_CORRUPT);
    CHECK(develop("NOPE.PPM", "NOPE.JPG") == SL_ERR_NOT_FOUND);
    CHECK(sl_alpha_submit_develop(&rt, "../x", "Y.JPG") > 0 && run_idle() >= 0 &&
          rt.last_job_status == SL_ERR_INVALID_ARG);  /* platform path scope */
    CHECK(rt.cfg.profile_index == 3);                /* persisted by the earlier session */
    hp(p, sl_alpha_profile_file(3));
    remove(p);
    CHECK(develop("CHART.PPM", "NOPROF.JPG") == SL_ERR_NOT_FOUND && !exists("NOPROF.JPG"));
    copy_profile(sl_alpha_profile_file(3));
    CHECK(develop("CHART.PPM", "OK.JPG") == SL_OK);  /* control: profile restored */

    for (int i = 0; i < SL_ALPHA_QUEUE; i++) CHECK(sl_alpha_submit_develop(&rt, "CHART.PPM", "Q.JPG") > 0);
    CHECK(sl_alpha_submit_develop(&rt, "CHART.PPM", "Q.JPG") == SL_ERR_BUSY);
    sl_alpha_shutdown(&rt);
    CHECK(all_released() && !exists("Q.JPG"));       /* queued jobs dropped, nothing ran */

    new_sim(g_dir, NULL, 0);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    CHECK(sl_alpha_submit_develop(&rt, "CHART.PPM", "ABORT.JPG") > 0);
    CHECK(sl_alpha_step(&rt) == SL_OK && rt.job.active && rt.job.y == SL_ALPHA_ROWS_PER_STEP);
    CHECK(sl_alpha_shutdown(&rt) == SL_OK && rt.last_job_status == SL_ERR_BUSY);
    CHECK(all_released() && !exists("ABORT.JPG"));
}

static unsigned char sinkbuf[65536];
static size_t sinklen;
static int sink(void *u, const unsigned char *d, size_t n) {
    (void)u;
    if (sinklen + n > sizeof(sinkbuf)) return -1;
    memcpy(sinkbuf + sinklen, d, n);
    sinklen += n;
    return 0;
}

static void test_jpeg_sink(void) {
    static unsigned char rgb[21][37 * 3];
    static uint64_t mem[8192];
    sl_jpeg_encoder_t *m, *s;
    const unsigned char *md;
    size_t mlen = 0, need = sl_jpeg_footprint(37);
    for (int y = 0; y < 21; y++)
        for (int x = 0; x < 37 * 3; x++) rgb[y][x] = (unsigned char)(x * 7 + y * 13);
    CHECK(need > 0 && need <= sizeof(mem) && sl_jpeg_footprint(0) == 0);

    m = sl_jpeg_begin(NULL, 37, 21, 85, NULL);
    sl_jpeg_rows(m, &rgb[0][0], 37 * 3, 21);
    CHECK(sl_jpeg_end(m));
    md = sl_jpeg_data(m, &mlen);
    s = sl_jpeg_begin_sink(mem, need, sink, NULL, 37, 21, 85);
    CHECK(s != NULL);
    sl_jpeg_rows(s, &rgb[0][0], 37 * 3, 21);
    CHECK(sl_jpeg_end(s));
    CHECK(md && sinklen == mlen && memcmp(sinkbuf, md, mlen) == 0);   /* byte-identical to memory mode */
    sl_jpeg_free(s);                                  /* no-op: caller memory */
    sl_jpeg_free(m);

    CHECK(sl_jpeg_begin_sink(mem, need - 1, sink, NULL, 37, 21, 85) == NULL);
    CHECK(sl_jpeg_begin_sink((unsigned char *)mem + 1, need, sink, NULL, 37, 21, 85) == NULL);
    CHECK(sl_jpeg_begin_sink(mem, need, NULL, NULL, 37, 21, 85) == NULL);
}

static void test_profile_table(void) {
    const sl_gui_item_t *it;
    new_sim(NULL, NULL, 0);
    CHECK(sl_alpha_init(&rt, &pf) == SL_OK);
    it = sl_gui_find_item(rt.gui, "emulsion", "profile");
    CHECK(it && it->option_count == 13 && sl_alpha_profile_file(13) == NULL && sl_alpha_profile_file(-1) == NULL);
    for (int i = 0; it && i < it->option_count; i++) {   /* "Tri-X 400" <-> "trix400.film" */
        char norm[64];
        const char *file = sl_alpha_profile_file(i);
        size_t n = 0;
        for (const char *c = it->options[i]; *c && n < sizeof(norm) - 1; c++)
            if (isalnum((unsigned char)*c)) norm[n++] = (char)tolower((unsigned char)*c);
        norm[n] = '\0';
        CHECK(file && strncmp(file, norm, n) == 0 && strcmp(file + n, ".film") == 0);
    }
    sl_alpha_shutdown(&rt);
}

int main(int argc, char **argv) {
    const char *root = argc > 1 ? argv[1] : "/tmp/sl_alpha_test";
    test_init_failures();
    test_input();
    test_display();
    test_config(root);
    test_no_storage();
    test_jobs(root);
    test_jpeg_sink();
    test_profile_table();
    printf("test_alpha: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
