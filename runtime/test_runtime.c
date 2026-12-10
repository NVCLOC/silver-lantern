/* test_runtime.c -- host regression tests for the portable runtime on the SIMULATED platform.
 * Each behaviour is checked with a positive case and a control that must fail without it.
 * usage: test_runtime [scratch-root] (default /tmp/sl_rt_test). Host/POSIX only.
 * SL_TEST_CR2=<genuine 30D .CR2> adds the RAW job tests (the file stays outside Git).
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_runtime.h"
#include "sl_simpf.h"
#include "profile_io.h"
#include "raw_dev.h"
#include "denoise.h"
#include "image.h"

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
static sl_runtime_t rt;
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
    for (int i = 0; sl_rt_profile_file(i); i++) copy_profile(sl_rt_profile_file(i));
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
    while (steps < 100000 && (sim.script_pos < sim.script_len || !sl_rt_idle(&rt))) {
        if (sl_rt_step(&rt) != SL_OK) return -1;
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
    CHECK(sl_rt_init(NULL, &pf) == SL_ERR_INVALID_ARG);
    CHECK(sl_rt_init(&rt, NULL) == SL_ERR_INVALID_ARG);
    bad = pf; bad.file_sync = NULL;
    CHECK(sl_rt_init(&rt, &bad) == SL_ERR_INVALID_ARG);

    sim.minor = 1;                                   /* v0.1 platform */
    CHECK(sl_rt_init(&rt, &pf) == SL_ERR_UNSUPPORTED && !rt.running);
    sim.minor = 2;                                   /* control: v0.2 starts */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.running);
    CHECK(sl_rt_shutdown(&rt) == SL_OK && all_released());

    sim.drop_caps = SL_CAP_DISPLAY;
    CHECK(sl_rt_init(&rt, &pf) == SL_ERR_UNSUPPORTED && all_released());
    sim.drop_caps = SL_CAP_INPUT;
    CHECK(sl_rt_init(&rt, &pf) == SL_ERR_UNSUPPORTED && all_released());
    sim.drop_caps = 0;

    sim.ram_budget = 0;                              /* unknown budget */
    CHECK(sl_rt_init(&rt, &pf) == SL_ERR_NOMEM && all_released());
    sim.ram_budget = 4096;                           /* too small for the session */
    CHECK(sl_rt_init(&rt, &pf) == SL_ERR_NOMEM && all_released() && !rt.running);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);          /* safe on a stopped runtime */
    CHECK(sl_rt_step(&rt) == SL_ERR_INVALID_ARG);
}

static void test_input(void) {
    static sl_sim_control_t many[20];
    /* JUMP is unmapped: it reads as SL_INPUT_NONE, which also ends the step's input loop */
    static const sl_sim_control_t unmapped[] = {SIM_MAIN_CW, SIM_INFO, SIM_JUMP};
    static const sl_sim_control_t one_cw[] = {SIM_QCD_CW};
    for (int i = 0; i < 20; i++) many[i] = SIM_QCD_CW;

    new_sim(NULL, many, 20);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(sl_rt_step(&rt) == SL_OK);
    CHECK(sim.script_pos == SL_RT_EVENTS_PER_STEP && rt.events == SL_RT_EVENTS_PER_STEP);
    sl_rt_shutdown(&rt);

    new_sim(NULL, unmapped, 3);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(sl_rt_step(&rt) == SL_OK);
    CHECK(sim.script_pos == 3 && rt.events == 2 && rt.gui->home_focus == 0 && rt.gui->screen == SL_GUI_SCREEN_HOME && !rt.cfg_dirty);
    sl_rt_shutdown(&rt);

    new_sim(NULL, one_cw, 1);                        /* control: a mapped control moves focus */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(sl_rt_step(&rt) == SL_OK && rt.gui->home_focus == 1);
    sl_rt_shutdown(&rt);
}

static void test_display(void) {
    SlFrame f;
    uint8_t px[60] = {0};
    int differs = 0;
    new_sim(NULL, NULL, 0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(sl_rt_step(&rt) == SL_OK && rt.frames == 1);
    CHECK(sim.present_calls > 0 && sim.present_rejects == 0);
    for (size_t i = 3; i < sizeof(sim.fb); i++) differs |= sim.fb[i] != sim.fb[i % 3];
    CHECK(differs);                                  /* the GUI drew something */
    CHECK(sl_rt_step(&rt) == SL_OK && rt.frames == 1);   /* nothing changed: no redraw */

    f.pixels = px; f.width = 20; f.height = 1; f.stride_bytes = 60; f.format = SL_PIXEL_FMT_RGB888;
    CHECK(pf.display_present_rect(pf.ctx, &f, 300, 0, 20, 1) == SL_OK);
    CHECK(pf.display_present_rect(pf.ctx, &f, 310, 0, 20, 1) == SL_ERR_INVALID_ARG);  /* off-screen */
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 2) == SL_ERR_INVALID_ARG);    /* taller than frame */
    f.stride_bytes = 30;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_INVALID_ARG);    /* stride underflow */
    f.stride_bytes = 60; f.format = SL_PIXEL_FMT_YUV422;
    CHECK(pf.display_present_rect(pf.ctx, &f, 0, 0, 20, 1) == SL_ERR_UNSUPPORTED);    /* not advertised */
    CHECK(sim.present_rejects == 4);
    sl_rt_shutdown(&rt);
}

static void test_config(const char *root) {
    static const char junk[] = "this is not a config record";
    fresh_dir(root, "config");

    new_sim(g_dir, pick, pick_profile(3));
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 0 && rt.cfg_slot == -1);
    CHECK(run_idle() >= 0 && rt.cfg.profile_index == 3 && rt.cfg_dirty);
    CHECK(sl_rt_shutdown(&rt) == SL_OK && exists("SLCFG.A") && !exists("SLCFG.B"));

    new_sim(g_dir, pick, pick_profile(1));           /* 3 -> 4, then power fails mid-save */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 3 && rt.cfg_slot == 0);
    CHECK(run_idle() >= 0 && rt.cfg.profile_index == 4);
    sim.fail_write_after = 10;
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_IO && all_released());
    CHECK(fsize("SLCFG.B") == 10);                   /* the torn record exists... */

    new_sim(g_dir, NULL, 0);                         /* ...and is rejected: old config survives */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 3 && rt.cfg_slot == 0);
    sl_rt_shutdown(&rt);

    new_sim(g_dir, pick, pick_profile(1));           /* control: the same save without the fault */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(run_idle() >= 0 && sl_rt_shutdown(&rt) == SL_OK);
    new_sim(g_dir, NULL, 0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 4 && rt.cfg_slot == 1 &&
          rt.cfg.sequence == 2);
    sl_rt_shutdown(&rt);

    put_file("SLCFG.A", junk, sizeof(junk));
    put_file("SLCFG.B", junk, sizeof(junk));
    new_sim(g_dir, NULL, 0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 0 && rt.cfg_slot == -1);
    sl_rt_shutdown(&rt);
}

static void test_no_storage(void) {
    new_sim(NULL, pick, pick_profile(2));
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 0);
    CHECK(sl_rt_submit_develop(&rt, "IN.PPM", "OUT.JPG") == SL_ERR_UNSUPPORTED);
    CHECK(run_idle() >= 0 && rt.cfg_dirty);
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_UNSUPPORTED && all_released());
    CHECK(sim.file_calls == 0);                      /* no file access attempted at all */
}

static int develop(const char *in, const char *out) {
    int id = sl_rt_submit_develop(&rt, in, out);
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
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(develop("CHART.PPM", "P0.JPG") == SL_OK);  /* default profile 0 */
    sl_rt_shutdown(&rt);

    new_sim(g_dir, pick, pick_profile(3));
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && run_idle() >= 0);
    CHECK(sl_rt_submit_develop(&rt, "CHART.PPM", "P3.JPG") > 0);
    steps = run_idle();
    CHECK(rt.last_job_status == SL_OK && steps >= (40 + SL_RT_ROWS_PER_STEP - 1) / SL_RT_ROWS_PER_STEP);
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

    /* budget: a 3504-wide job needs ~110 KB, more than the 64 KB budget */
    put_ppm("WIDE.PPM", "P6", 3504, 2336, 2);
    CHECK(develop("WIDE.PPM", "WIDE.JPG") == SL_ERR_NOMEM && !exists("WIDE.JPG"));
    CHECK(sl_rt_step(&rt) == SL_OK);              /* UI unaffected */
    sl_rt_shutdown(&rt);
    new_sim(g_dir, NULL, 0);                         /* control: same job with 1 MB is admitted */
    sim.ram_budget = 1024u * 1024u;
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(develop("WIDE.PPM", "WIDE.JPG") == SL_ERR_CORRUPT && !exists("WIDE.JPG"));  /* truncated */
    sl_rt_shutdown(&rt);

    new_sim(g_dir, NULL, 0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    sim.fail_write_after = 600;                      /* storage fails mid-JPEG */
    CHECK(develop("CHART.PPM", "FAIL.JPG") == SL_ERR_IO && !exists("FAIL.JPG"));
    sim.fail_write_after = -1;
    put_ppm("SHORT.PPM", "P6", 64, 40, 10);
    CHECK(develop("SHORT.PPM", "SHORT.JPG") == SL_ERR_CORRUPT && !exists("SHORT.JPG"));
    put_ppm("ASCII.PPM", "P3", 8, 8, 0);
    CHECK(develop("ASCII.PPM", "ASCII.JPG") == SL_ERR_CORRUPT);
    CHECK(develop("NOPE.PPM", "NOPE.JPG") == SL_ERR_NOT_FOUND);
    CHECK(sl_rt_submit_develop(&rt, "../x", "Y.JPG") > 0 && run_idle() >= 0 &&
          rt.last_job_status == SL_ERR_INVALID_ARG);  /* platform path scope */
    CHECK(rt.cfg.profile_index == 3);                /* persisted by the earlier session */
    hp(p, sl_rt_profile_file(3));
    remove(p);
    CHECK(develop("CHART.PPM", "NOPROF.JPG") == SL_ERR_NOT_FOUND && !exists("NOPROF.JPG"));
    copy_profile(sl_rt_profile_file(3));
    CHECK(develop("CHART.PPM", "OK.JPG") == SL_OK);  /* control: profile restored */

    for (int i = 0; i < SL_RT_QUEUE; i++) CHECK(sl_rt_submit_develop(&rt, "CHART.PPM", "Q.JPG") > 0);
    CHECK(sl_rt_submit_develop(&rt, "CHART.PPM", "Q.JPG") == SL_ERR_BUSY);
    sl_rt_shutdown(&rt);
    CHECK(all_released() && !exists("Q.JPG"));       /* queued jobs dropped, nothing ran */

    new_sim(g_dir, NULL, 0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(sl_rt_submit_develop(&rt, "CHART.PPM", "ABORT.JPG") > 0);
    CHECK(sl_rt_step(&rt) == SL_OK && rt.job.active && rt.job.y == SL_RT_ROWS_PER_STEP);
    CHECK(sl_rt_shutdown(&rt) == SL_OK && rt.last_job_status == SL_ERR_BUSY);
    CHECK(all_released() && !exists("ABORT.JPG"));
}

/* Resident-budget boundary (docs/MEMORY_ARCHITECTURE.md): the runtime needs a fixed
 * session arena plus one job arena sized by the image width. At 3596 samples (the 30D CR2
 * width recorded in runtime/README.md) a PPM job needs 271,304 B on host since the planar
 * JPEG band and streaming NR were consolidated (9fed738; 147,584 B of it is the NR
 * workspace), so the platform peak is 9,664 + 271,304 = 280,968 B. A RAW job adds
 * sl_cr2src's 24,528 B, making the full-width CR2 requirement 305,496 B. The platform must
 * admit exactly the requirement, refuse one byte less, and return every byte at shutdown. */
static void test_budget_boundary(const char *root) {
    const size_t session_want = 9664, ppm_job_want = 310864, total_want = 320528;
    fresh_dir(root, "budget");
    put_ppm("WIDE8.PPM", "P6", 3596, 8, 8);

    new_sim(g_dir, NULL, 0);
    sim.ram_budget = total_want;
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(rt.session_bytes == session_want);
    CHECK(develop("WIDE8.PPM", "WIDE8.JPG") == SL_OK);
    CHECK(rt.job_bytes_peak == ppm_job_want);
    CHECK(sim.arena_peak == total_want);          /* session and job live together */
    CHECK(sl_cr2src_footprint(3596) == 24528 && total_want + 24528 == 345056);
    CHECK(sl_rt_shutdown(&rt) == SL_OK && all_released());

    new_sim(g_dir, NULL, 0);
    sim.ram_budget = total_want - 1;              /* one byte short: refused, no leak */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(develop("WIDE8.PPM", "WIDE8B.JPG") == SL_ERR_NOMEM && !exists("WIDE8B.JPG"));
    CHECK(sl_rt_shutdown(&rt) == SL_OK && all_released());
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
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    it = sl_gui_find_item(rt.gui, "emulsion", "profile");
    CHECK(it && it->option_count == 13 && sl_rt_profile_file(13) == NULL && sl_rt_profile_file(-1) == NULL);
    for (int i = 0; it && i < it->option_count; i++) {   /* "Tri-X 400" <-> "trix400.film" */
        char norm[64];
        const char *file = sl_rt_profile_file(i);
        size_t n = 0;
        for (const char *c = it->options[i]; *c && n < sizeof(norm) - 1; c++)
            if (isalnum((unsigned char)*c)) norm[n++] = (char)tolower((unsigned char)*c);
        norm[n] = '\0';
        CHECK(file && strncmp(file, norm, n) == 0 && strcmp(file + n, ".film") == 0);
    }
    sl_rt_shutdown(&rt);
}

/* ---- settings: GUI <-> config v2 ---- */

static int32_t label_value(const sl_rt_setting_t *s, const char *label) {
    if (strcmp(s->key, "ev_comp") == 0) return (int32_t)(atof(label) * 1000.0 + (atof(label) < 0 ? -0.5 : 0.5));
    if (strcmp(s->key, "nr_strength") == 0) {
        static const char *const names[] = {"Off", "Low", "Medium", "High"};
        static const int pct[] = {0, 25, 50, 80};       /* host_alpha's NR mapping */
        for (int i = 0; i < 4; i++) if (strcmp(label, names[i]) == 0) return fx_from_num_den(pct[i], 100);
        return -1;
    }
    if (isdigit((unsigned char)label[0]) || label[0] == '-' || label[0] == '+') return atoi(label);
    return -999;   /* a named option: its value is its index */
}

/* Each table entry names a GUI item, and its option -> value mapping matches the labels. */
static void test_settings_table(void) {
    new_sim(NULL, NULL, 0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(sl_rt_setting_count == 14);
    for (int k = 0; k < sl_rt_setting_count; k++) {
        const sl_rt_setting_t *s = &sl_rt_settings[k];
        const sl_gui_item_t *it = sl_gui_find_item(rt.gui, s->tile, s->key);
        int n;
        CHECK(it != NULL);
        if (!it) continue;
        n = it->kind == SL_GUI_ITEM_TOGGLE ? 2 : it->option_count;
        CHECK(n >= 2 && (!s->lut || s->lut_n == n));
        for (int i = 0; it->kind == SL_GUI_ITEM_CHOICE && i < n; i++) {
            int32_t want = label_value(s, it->options[i]), got = s->lut ? s->lut[i] : i + s->bias;
            if (want == -999) want = i;
            if (got != want) printf("  %s/%s option %d '%s': table %d, label %d\n", s->tile, s->key, i, it->options[i], got, want);
            CHECK(got == want);
        }
    }
    sl_rt_shutdown(&rt);
}

static const sl_sim_control_t menu1[] = {SIM_MENU};   /* home: no navigation, syncs GUI -> config */

static void set_all_nondefault(void) {
    for (int k = 0; k < sl_rt_setting_count; k++) {
        const sl_rt_setting_t *s = &sl_rt_settings[k];
        sl_gui_item_t *it = sl_gui_find_item_mut(rt.gui, s->tile, s->key);
        int n = it->kind == SL_GUI_ITEM_TOGGLE ? 2 : it->option_count;
        it->value_index = (it->value_index + 1) % n;
    }
}

static int32_t cfg_field(const sl_config_t *c, const sl_rt_setting_t *s) {
    return *(const int32_t *)(const void *)((const char *)c + s->offset);
}

static void test_settings_persist(const char *root) {
    int want[32], restored = 1, changed = 1;
    sl_config_t def;
    sl_config_defaults(&def);
    fresh_dir(root, "settings");

    new_sim(g_dir, menu1, 1);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    for (int k = 0; k < sl_rt_setting_count; k++) {   /* defaults are shown */
        const sl_rt_setting_t *s = &sl_rt_settings[k];
        const sl_gui_item_t *it = sl_gui_find_item(rt.gui, s->tile, s->key);
        CHECK((s->lut ? s->lut[it->value_index] : it->value_index + s->bias) == cfg_field(&def, s));
    }
    set_all_nondefault();
    for (int k = 0; k < sl_rt_setting_count; k++)
        want[k] = sl_gui_find_item(rt.gui, sl_rt_settings[k].tile, sl_rt_settings[k].key)->value_index;
    CHECK(run_idle() >= 0 && rt.cfg_dirty);
    for (int k = 0; k < sl_rt_setting_count; k++)
        changed &= cfg_field(&rt.cfg, &sl_rt_settings[k]) != cfg_field(&def, &sl_rt_settings[k]);
    CHECK(changed);                                  /* every setting reached the config */
    CHECK(sl_rt_shutdown(&rt) == SL_OK);

    new_sim(g_dir, NULL, 0);                         /* restart: every setting comes back */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == 0);
    for (int k = 0; k < sl_rt_setting_count; k++)
        restored &= sl_gui_find_item(rt.gui, sl_rt_settings[k].tile, sl_rt_settings[k].key)->value_index == want[k];
    CHECK(restored);
    CHECK(run_idle() >= 0 && !rt.cfg_dirty);         /* loading alone does not dirty the config */
    sl_rt_shutdown(&rt);

    fresh_dir(root, "settings_ctl");                 /* control: GUI edits without a sync event */
    new_sim(g_dir, NULL, 0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    set_all_nondefault();
    CHECK(run_idle() >= 0 && !rt.cfg_dirty && sl_rt_shutdown(&rt) == SL_OK && !exists("SLCFG.A"));
}

static int same_files(const char *a, const char *b) {
    char pa[512], pb[512];
    FILE *fa, *fb;
    int same, ca, cb;
    hp(pa, a);
    hp(pb, b);
    fa = fopen(pa, "rb");
    fb = fopen(pb, "rb");
    same = fa && fb;
    while (same) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same = 0; else if (ca == EOF) break; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return same;
}

static int file_equals(const char *name, const unsigned char *d, size_t n);
static void reference_denoise(sl_image *img, const sl_profile_t *p, int hot_pixel);

/* Reference for a P6 PPM: the engine's full-image NR filters in the runtime's gated order,
 * then the full-image film renderer (streaming and full-image are checked equal for every
 * profile by engine/tests/test_film_stream.c), then JPEG. */
static unsigned char *reference_ppm_jpeg(const char *name, const sl_config_t *cfg, size_t *len) {
    char p[512];
    FILE *f;
    int w = 0, h = 0, maxv = 0;
    unsigned char *rgb = NULL, *copy = NULL;
    sl_profile_t base, eff;
    sl_film_t film;
    sl_image *img = NULL;
    sl_jpeg_encoder_t *enc = NULL;
    const unsigned char *d;
    size_t n;
    hp(p, name);
    f = fopen(p, "rb");
    if (!f) return NULL;
    if (fscanf(f, "P6\n%d %d\n%d\n", &w, &h, &maxv) != 3 || maxv != 255 || w <= 0 || h <= 0) goto done;
    n = (size_t)w * (size_t)h * 3u;
    rgb = (unsigned char *)malloc(n);
    if (!rgb || fread(rgb, 1, n, f) != n) goto done;
    snprintf(p, sizeof(p), "%s/%s", PROFILE_DIR, sl_rt_profile_file(cfg->profile_index));
    if (sl_profile_load_file(&base, p) != 0) goto done;
    sl_config_build_effective_profile(cfg, &base, &eff);
    sl_film_compile(&film, &eff);
    img = sl_image_new(w, h);
    if (!img) goto done;
    memcpy(img->data, rgb, n);
    reference_denoise(img, &eff, cfg->hot_pixel);
    sl_film_render_image(&film, img, SL_RT_GRAIN_SEED);
    enc = sl_jpeg_begin(NULL, w, h, SL_RT_JPEG_QUALITY, NULL);
    if (!enc) goto done;
    sl_jpeg_rows(enc, img->data, w * 3, h);
    if (!sl_jpeg_end(enc)) goto done;
    d = sl_jpeg_data(enc, len);
    if (d && (copy = (unsigned char *)malloc(*len))) memcpy(copy, d, *len);
done:
    if (f) fclose(f);
    sl_image_free(img);
    sl_jpeg_free(enc);
    free(rgb);
    return copy;
}

static void test_spatial_output(const char *root) {
    unsigned char *ref;
    size_t ref_len = 0;
    sl_config_t cfg;
    fresh_dir(root, "spatial_out");
    put_ppm("SPAT.PPM", "P6", 96, 64, 64);

    new_sim(g_dir, menu1, 1);                        /* one event syncs GUI -> config */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    sl_gui_find_item_mut(rt.gui, "emulsion", "halation")->value_index = 1;
    sl_gui_find_item_mut(rt.gui, "emulsion", "bloom")->value_index = 1;
    CHECK(run_idle() >= 0 && rt.cfg.halation == 1 && rt.cfg.bloom == 1);
    CHECK(develop("SPAT.PPM", "SPAT.JPG") == SL_OK);
    cfg = rt.cfg;
    rt.cfg_dirty = 0;                                /* keep the control session at defaults */
    sl_rt_shutdown(&rt);

    ref = reference_ppm_jpeg("SPAT.PPM", &cfg, &ref_len);
    CHECK(ref != NULL);
    CHECK(ref && file_equals("SPAT.JPG", ref, ref_len));   /* == host engine */
    free(ref);

    new_sim(g_dir, NULL, 0);                         /* control: the effects matter */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(develop("SPAT.PPM", "SPAT0.JPG") == SL_OK);
    sl_rt_shutdown(&rt);
    CHECK(!same_files("SPAT.JPG", "SPAT0.JPG"));
}

/* Develop CHART.PPM with one GUI setting moved by `step` options (defaults stay stored). */
static int develop_with(const char *tile, const char *key, int step, const char *out) {
    sl_gui_item_t *it;
    int st;
    new_sim(g_dir, menu1, 1);
    if (sl_rt_init(&rt, &pf) != SL_OK) return -100;
    if (tile) {
        it = sl_gui_find_item_mut(rt.gui, tile, key);
        it->value_index = (it->value_index + step) % (it->kind == SL_GUI_ITEM_TOGGLE ? 2 : it->option_count);
    }
    st = run_idle() < 0 ? -101 : develop("CHART.PPM", out);
    rt.cfg_dirty = 0;
    sl_rt_shutdown(&rt);
    return st;
}

static void test_settings_output(const char *root) {
    static const struct { const char *tile, *key; int step; } fx[] = {
        {"develop", "contrast", 2}, {"develop", "saturation", 3}, {"develop", "white_balance", 3},
        {"develop", "tone_curve", 3}, {"emulsion", "push_pull", 1}, {"exposure", "ev_comp", 1},
        {"exposure", "highlight_tone", 1}, {"emulsion", "grain", 2},
        {"emulsion", "halation", 1}, {"emulsion", "bloom", 1},
    };
    char out[32];
    fresh_dir(root, "settings_out");
    put_ppm("CHART.PPM", "P6", 96, 64, 64);
    CHECK(develop_with(NULL, NULL, 0, "D1.JPG") == SL_OK);
    CHECK(develop_with(NULL, NULL, 0, "D2.JPG") == SL_OK);
    CHECK(same_files("D1.JPG", "D2.JPG"));           /* control: same settings, same bytes */
    for (size_t i = 0; i < sizeof(fx) / sizeof(fx[0]); i++) {
        int differs;
        snprintf(out, sizeof(out), "S%d.JPG", (int)i);
        CHECK(develop_with(fx[i].tile, fx[i].key, fx[i].step, out) == SL_OK);
        differs = !same_files("D1.JPG", out);
        if (!differs) printf("  setting %s/%s did not change the JPEG\n", fx[i].tile, fx[i].key);
        CHECK(differs);
    }
}

/* ---- bounded streaming NR: equivalence, output, memory ---- */

typedef struct { uint8_t *buf; int w; } eq_cap_t;
static int eq_emit(void *u, int y, uint8_t *rgb) {
    eq_cap_t *c = (eq_cap_t *)u;
    memcpy(c->buf + (size_t)y * (size_t)c->w * 3u, rgb, (size_t)c->w * 3u);
    return 0;
}

static void eq_fill(uint8_t *p, int w, int h) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int i = (y * w + x) * 3;
            p[i + 0] = (uint8_t)iclamp(x * 255 / (w > 1 ? w - 1 : 1) +
                                       (((x * 37 + y * 91 + x * y * 13) & 63) - 32), 0, 255);
            p[i + 1] = (uint8_t)iclamp(y * 255 / (h > 1 ? h - 1 : 1) +
                                       (((x * 53 + y * 29 + x * y * 7) & 63) - 32), 0, 255);
            p[i + 2] = (uint8_t)iclamp(128 + (((x * 11 + y * 67 + x * y * 17) & 63) - 32), 0, 255);
        }
    p[(2 * w + 2) * 3] = p[(2 * w + 2) * 3 + 1] = p[(2 * w + 2) * 3 + 2] = 255;
    p[(1 * w + 1) * 3] = p[(1 * w + 1) * 3 + 1] = p[(1 * w + 1) * 3 + 2] = 255;
    if (w > 4 && h > 5) {
        int i = ((h - 4) * w + (w - 3)) * 3;
        p[i] = p[i + 1] = p[i + 2] = 255;
    }
}

/* The streaming stage must equal the engine's full-image filters, for every gating case. */
static void test_denoise_equivalence(void) {
    static const int sizes[][2] = {{5, 5}, {16, 12}, {33, 21}};
    static const fx_t strengths[] = {16384, 32768, FX_ONE};   /* 25%, 50%, 100% */
    int cases = 0;
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        int w = sizes[s][0], h = sizes[s][1];
        size_t n = (size_t)w * (size_t)h * 3u;
        uint8_t *in = (uint8_t *)malloc(n), *ref = (uint8_t *)malloc(n), *got = (uint8_t *)malloc(n);
        if (!in || !ref || !got) { free(in); free(ref); free(got); CHECK(0); continue; }
        eq_fill(in, w, h);
        for (int hp = 0; hp <= 1; hp++) {
            for (int ch_on = 0; ch_on <= 1; ch_on++) {
                for (size_t ci = 0; ci < sizeof(strengths) / sizeof(strengths[0]); ci++) {
                    for (int lu = 0; lu <= 1; lu++) {
                        fx_t ch = ch_on ? strengths[ci] : 0, lv = lu ? strengths[ci] : 0;
                        size_t wk_bytes;
                        void *wk;
                        eq_cap_t cap;
                        sl_denoise_stream_t *dn = NULL;
                        sl_image img;
                        int i, bad = 0;
                        if (!hp && ch == 0 && lv == 0) continue;   /* inactive: runtime bypasses the stage */
                        wk_bytes = sl_denoise_stream_workspace(w, h, hp, ch, lv);
                        wk = wk_bytes ? malloc(wk_bytes) : NULL;
                        memcpy(ref, in, n);
                        img.w = w; img.h = h; img.data = ref;
                        if (hp) sl_denoise_hotpixel(&img, 48);
                        if (ch > 0) sl_denoise_chroma(&img, ch);
                        if (lv > 0) sl_denoise_luma(&img, lv, 24);
                        cap.buf = got; cap.w = w;
                        if (wk) dn = sl_denoise_stream_init(wk, wk_bytes, w, h, hp, ch, lv, eq_emit, &cap);
                        CHECK(dn != NULL);
                        if (dn) {
                            for (i = 0; i < h; i++)
                                if (sl_denoise_stream_push(dn, i, in + (size_t)i * w * 3) != 0) break;
                            CHECK(i == h && sl_denoise_stream_finish(dn) == 0 && sl_denoise_stream_out_rows(dn) == h);
                        }
                        for (i = 0; i < (int)n; i++) if (got[i] != ref[i]) { bad = 1; break; }
                        if (bad) printf("  streaming NR differs from full image at byte %d (case %dx%d hp%d ch%d lu%d)\n",
                                        i, w, h, hp, ch, lv);
                        CHECK(!bad);
                        free(wk);
                        cases++;
                    }
                }
            }
        }
        free(in); free(ref); free(got);
    }
    printf("streaming NR equivalence: %d cases\n", cases);
}

/* Deterministic noisy chart with chroma speckle and isolated hot pixels. */
static void put_noisy_ppm(const char *name, int w, int h) {
    char p[512];
    FILE *f;
    hp(p, name);
    if (!(f = fopen(p, "wb"))) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int n0 = ((x * 37 + y * 91 + x * y * 13) & 63) - 32;
            int n1 = ((x * 53 + y * 29 + x * y * 7) & 63) - 32;
            int n2 = ((x * 11 + y * 67 + x * y * 17) & 63) - 32;
            unsigned char px[3];
            px[0] = (unsigned char)iclamp(x * 255 / (w > 1 ? w - 1 : 1) + n0 + ((x + y) % 5 == 0 ? 45 : 0), 0, 255);
            px[1] = (unsigned char)iclamp(y * 255 / (h > 1 ? h - 1 : 1) + n1, 0, 255);
            px[2] = (unsigned char)iclamp(128 + n2 + ((x + y) % 5 == 0 ? -45 : 0), 0, 255);
            if ((x == 5 && y == 5) || (x == w / 3 && y == h / 3) || (x == w - 6 && y == h - 4))
                px[0] = px[1] = px[2] = 255;
            fwrite(px, 1, 3, f);
        }
    fclose(f);
}

static int develop_nr(const char *in, const char *out, int nr_idx, int chroma, int hp, size_t *peak) {
    sl_gui_item_t *it;
    int st;
    new_sim(g_dir, menu1, 1);
    if (sl_rt_init(&rt, &pf) != SL_OK) return -100;
    it = sl_gui_find_item_mut(rt.gui, "low_light", "nr_strength"); if (it) it->value_index = nr_idx;
    it = sl_gui_find_item_mut(rt.gui, "low_light", "chroma_nr"); if (it) it->value_index = chroma;
    it = sl_gui_find_item_mut(rt.gui, "low_light", "hot_pixel"); if (it) it->value_index = hp;
    st = run_idle() < 0 ? -101 : develop(in, out);
    if (peak) *peak = rt.job_bytes_peak;
    rt.cfg_dirty = 0;
    sl_rt_shutdown(&rt);
    return st;
}

static void test_nr_output(const char *root) {
    fresh_dir(root, "nr_out");
    put_noisy_ppm("NOISY.PPM", 96, 64);
    CHECK(develop_nr("NOISY.PPM", "OFF1.JPG", 0, 0, 0, NULL) == SL_OK);
    CHECK(develop_nr("NOISY.PPM", "OFF2.JPG", 0, 0, 0, NULL) == SL_OK);
    CHECK(same_files("OFF1.JPG", "OFF2.JPG"));          /* control: identical settings, identical bytes */
    CHECK(develop_nr("NOISY.PPM", "HP.JPG", 0, 0, 1, NULL) == SL_OK);   /* hot-pixel only */
    CHECK(develop_nr("NOISY.PPM", "LUMA.JPG", 2, 0, 0, NULL) == SL_OK); /* luma only */
    CHECK(develop_nr("NOISY.PPM", "CHROMA.JPG", 2, 1, 0, NULL) == SL_OK); /* luma + chroma */
    CHECK(develop_nr("NOISY.PPM", "FULL.JPG", 2, 1, 1, NULL) == SL_OK);   /* default */
    CHECK(!same_files("OFF1.JPG", "HP.JPG"));      /* hot-pixel toggle renders */
    CHECK(!same_files("OFF1.JPG", "LUMA.JPG"));    /* luma NR renders */
    CHECK(!same_files("LUMA.JPG", "CHROMA.JPG"));  /* chroma toggle renders */
    CHECK(!same_files("CHROMA.JPG", "FULL.JPG"));  /* hot-pixel toggle renders with NR on */
}

static void test_nr_memory(const char *root) {
    sl_config_t c;
    size_t off_peak = 0, on_peak = 0, dn_bytes;
    fresh_dir(root, "nr_mem");
    put_noisy_ppm("NOISY.PPM", 96, 64);
    sl_config_defaults(&c);
    dn_bytes = sl_denoise_stream_workspace(96, 64, c.hot_pixel,
                                           sl_config_chroma_nr(&c), sl_config_luma_nr(&c));
    CHECK(develop_nr("NOISY.PPM", "M0.JPG", 0, 0, 0, &off_peak) == SL_OK);
    CHECK(develop_nr("NOISY.PPM", "M1.JPG", 2, 1, 1, &on_peak) == SL_OK);
    printf("NR memory: job arena off %lu B, on %lu B (+%lu B; streaming workspace %lu B)\n",
           (unsigned long)off_peak, (unsigned long)on_peak,
           (unsigned long)(on_peak - off_peak), (unsigned long)dn_bytes);
    CHECK(dn_bytes > 0);
    CHECK(on_peak > off_peak);
    CHECK(on_peak - off_peak >= dn_bytes && on_peak - off_peak <= dn_bytes + 16);
    CHECK(sim.arena_peak <= sim.ram_budget);
}

/* ---- 30D MPU key messages through the hardware-tested decoder ---- */

static uint8_t ref_fb[SL_GUI_FB_SIZE];
static int lcd_shows_model(void) {
    sl_gui_render_rgb(rt.gui, ref_fb);
    return memcmp(ref_fb, sim.fb, sizeof(ref_fb)) == 0;
}

static void test_keys(void) {
    int f0;
    new_sim(NULL, NULL, 0);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && sl_rt_step(&rt) == SL_OK && lcd_shows_model());
    f0 = rt.gui->home_focus;
    sl_simpf_key(&sim, 0xAA, 0x02);                  /* Quick Control Dial: 2 detents CW -> DOWN x2 */
    CHECK(sl_rt_step(&rt) == SL_OK && rt.gui->home_focus == f0 + 2 && lcd_shows_model());
    sl_simpf_key(&sim, 0xAA, 0xFF);                  /* 1 detent CCW -> UP */
    CHECK(sl_rt_step(&rt) == SL_OK && rt.gui->home_focus == f0 + 1 && lcd_shows_model());
    sl_simpf_key(&sim, 0xA6, 0x00);                  /* SET opens the focused tile */
    CHECK(sl_rt_step(&rt) == SL_OK && rt.gui->screen == SL_GUI_SCREEN_TILE && lcd_shows_model());
    sl_simpf_key(&sim, 0xB0, 0x01);                  /* control: an unrelayed code does nothing */
    CHECK(sim.keyq_len == 0 && sl_rt_step(&rt) == SL_OK && rt.gui->screen == SL_GUI_SCREEN_TILE);
    sl_rt_shutdown(&rt);
}

/* The simulator's key queue and file errors report what happened (N-078). */
static void test_sim_platform(const char *root) {
    char store[1100];
    SlInputEvent ev;
    unsigned char b[4] = {1, 2, 3, 4};
    size_t n;
    sl_file_t fd;
    new_sim(NULL, NULL, 0);
    for (int i = 0; i <= SIM_KEYQ; i++) {            /* a drained queue takes new keys */
        sl_simpf_key(&sim, 0xA6, 0x00);
        CHECK(pf.poll_input_event(pf.ctx, &ev, NULL) == SL_OK && ev == SL_INPUT_SET);
    }
    snprintf(store, sizeof(store), "%s/simpf_missing", root);
    new_sim(store, NULL, 0);
    CHECK(pf.file_open(pf.ctx, "NEW.BIN", SL_FILE_CREATE_EXCL) == SL_ERR_IO);   /* no dir: not EXISTS */
    CHECK(pf.file_remove(pf.ctx, "NEW.BIN") == SL_ERR_NOT_FOUND);
    fresh_dir(root, "simpf/SUB/X");
    snprintf(store, sizeof(store), "%s/simpf", root);
    new_sim(store, NULL, 0);
    CHECK(pf.file_remove(pf.ctx, "SUB") == SL_ERR_IO);                        /* non-empty dir: not NOT_FOUND */
    fd = pf.file_open(pf.ctx, "W.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0 && pf.file_write(pf.ctx, fd, b, 4, &n) == SL_OK && n == 4);
    CHECK(fd >= 0 && pf.file_read_at(pf.ctx, fd, 0, b, 4, &n) == SL_ERR_IO);  /* write-only stream */
    CHECK(fd >= 0 && ftell(sim.files[fd]) == 4);                               /* position restored */
    if (fd >= 0) pf.file_close(pf.ctx, fd);
}

/* ---- genuine CR2 RAW jobs (SL_TEST_CR2) ---- */

typedef struct { uint8_t *buf; int w, h; } ref_cap_t;
static int ref_capture(int y, const unsigned char *rgb, int w, void *u) {
    ref_cap_t *c = (ref_cap_t *)u;
    if (y < 0 || y >= c->h || w != c->w) return -1;
    memcpy(c->buf + (size_t)y * w * 3, rgb, (size_t)w * 3);
    return 0;
}
static int ref_emit(int y, const unsigned char *rgb, int w, void *u) {
    (void)y;
    sl_jpeg_rows((sl_jpeg_encoder_t *)u, rgb, w * 3, 1);
    return 0;
}

/* The full-image reference for the streaming NR: the same gated sequence the runtime runs
 * (hot-pixel if enabled, then chroma, then luma), using the engine's own filters. */
static void reference_denoise(sl_image *img, const sl_profile_t *p, int hot_pixel) {
    if (hot_pixel) sl_denoise_hotpixel(img, 48);
    if (p->chroma_nr > 0) sl_denoise_chroma(img, p->chroma_nr);
    if (p->luma_nr > 0) sl_denoise_luma(img, p->luma_nr, 24);
}

/* The engine's own stdio pipeline: sl_raw_develop_stream (captured) -> [NR] ->
 * sl_film_stream (film + grain) -> memory JPEG, with the profile file plus the cfg
 * settings (apply 0: the bare profile, without the config's NR). */
static unsigned char *reference_jpeg(const char *cr2, int profile, const sl_config_t *cfg, int apply, size_t *len) {
    sl_cr2_meta_t m;
    sl_profile_t base, eff;
    sl_film_t film;
    sl_jpeg_encoder_t *enc = NULL;
    sl_film_stream_t *fs = NULL;
    unsigned char *full = NULL, *copy = NULL;
    ref_cap_t cap;
    char p[512];
    const unsigned char *d;
    int w, y;
    if (sl_cr2_parse_metadata(cr2, &m) != 0) return NULL;
    w = m.width * m.ljpeg.components;
    snprintf(p, sizeof(p), "%s/%s", PROFILE_DIR, sl_rt_profile_file(profile));
    if (sl_profile_load_file(&base, p) != 0) return NULL;
    if (apply) sl_config_build_effective_profile(cfg, &base, &eff); else eff = base;
    sl_film_compile(&film, &eff);
    full = (unsigned char *)malloc((size_t)w * (size_t)m.height * 3u);
    if (!full) return NULL;
    cap.buf = full; cap.w = w; cap.h = m.height;
    if (sl_raw_develop_stream(cr2, ref_capture, &cap) == 0) {
        if (apply) {
            sl_image img;
            img.w = w; img.h = m.height; img.data = full;
            reference_denoise(&img, &eff, cfg->hot_pixel);
        }
        enc = sl_jpeg_begin(NULL, w, m.height, SL_RT_JPEG_QUALITY, NULL);
        fs = sl_film_stream_new(w, m.height, &film, SL_RT_GRAIN_SEED, ref_emit, enc);
        if (enc && fs) {
            for (y = 0; y < m.height; y++)
                if (sl_film_stream_push(fs, y, full + (size_t)y * w * 3, w) != 0) break;
            if (y == m.height && sl_film_stream_finish(fs) == 0 && sl_jpeg_end(enc) &&
                (d = sl_jpeg_data(enc, len)) && (copy = malloc(*len)))
                memcpy(copy, d, *len);
        }
    }
    free(full);
    sl_film_stream_free(fs);
    sl_jpeg_free(enc);
    return copy;
}

static int file_equals(const char *name, const unsigned char *d, size_t n) {
    char p[512];
    FILE *f;
    int same = 1, c;
    size_t i = 0;
    hp(p, name);
    if (!d || !(f = fopen(p, "rb"))) return 0;
    while (same && (c = fgetc(f)) != EOF) same = i < n && c == d[i++];
    fclose(f);
    return same && i == n;
}

static void copy_host_file(const char *src, const char *name, long max) {
    char p[512], buf[65536];
    FILE *in = fopen(src, "rb"), *out;
    size_t n;
    long done = 0;
    hp(p, name);
    out = fopen(p, "wb");
    while (in && out && (max < 0 || done < max) && (n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (max >= 0 && done + (long)n > max) n = (size_t)(max - done);
        fwrite(buf, 1, n, out);
        done += (long)n;
    }
    if (in) fclose(in);
    if (out) fclose(out);
}

static void test_cr2(const char *root, const char *cr2) {
    sl_cr2_meta_t m;
    sl_config_t cfg;
    unsigned char *ref, *bare;
    size_t ref_len = 0, bare_len = 0;
    int id, f0;
    const size_t budget = 512u * 1024u;   /* SIMULATED: above the unmeasured 64 KB target (R-24) */

    CHECK(sl_cr2_parse_metadata(cr2, &m) == 0 && m.width > 0);
    printf("CR2 %s: %s, %dx%d x%d comps, %d bits\n", cr2, m.model, m.width, m.height,
           m.ljpeg.components, m.ljpeg.bits);
    fresh_dir(root, "cr2");
    copy_host_file(cr2, "SAMPLE.CR2", -1);
    copy_host_file(cr2, "CUT.CR2", (long)m.raw_offset + (long)m.raw_length / 2);   /* ends mid-raw */

    new_sim(g_dir, NULL, 0);                         /* the 64 KB target cannot hold a RAW job */
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(develop("SAMPLE.CR2", "SMALL.JPG") == SL_ERR_NOMEM && !exists("SMALL.JPG") && sl_rt_step(&rt) == SL_OK);
    sl_rt_shutdown(&rt);

    new_sim(g_dir, NULL, 0);
    sim.ram_budget = budget;
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    id = sl_rt_submit_develop(&rt, "SAMPLE.CR2", "RAW1.JPG");
    f0 = rt.gui->home_focus;
    sl_simpf_key(&sim, 0xAA, 0x01);                  /* input arrives while the job runs */
    CHECK(id > 0 && sl_rt_step(&rt) == SL_OK && rt.job.active && rt.job.is_cr2);
    CHECK(rt.job.y == SL_RT_ROWS_PER_STEP && rt.gui->home_focus == f0 + 1);   /* cooperative */
    CHECK(rt.job.w == m.width * m.ljpeg.components && rt.job.h == m.height);
    CHECK(run_idle() >= 0 && rt.last_job_id == id && rt.last_job_status == SL_OK);
    printf("CR2 job: arena %lu B, platform peak %lu B of %lu, %lu steps\n", (unsigned long)rt.job_bytes_peak,
           (unsigned long)sim.arena_peak, (unsigned long)budget, rt.steps);
    printf("CR2 streaming NR workspace: %lu B\n",
           (unsigned long)sl_denoise_stream_workspace(m.width * m.ljpeg.components, m.height,
               rt.cfg.hot_pixel, sl_config_chroma_nr(&rt.cfg), sl_config_luma_nr(&rt.cfg)));
    CHECK(sl_jpeg_footprint(m.width * m.ljpeg.components) <= 110000);
    /* Combined memory gate: planar JPEG band (<=110 KB) + streaming NR workspace
     * (~147.6 KB) + film stream (~11.3 KB) in the two per-job arenas. Measured 295832 B
     * on host; the parts are additive, so a regression in any stage trips this. */
    CHECK(rt.job_bytes_peak <= 304000);
    CHECK(sim.arena_peak <= budget && sim.arenas_live == 1 && sl_simpf_open_files(&sim) == 0);
    sl_rt_shutdown(&rt);

    sl_config_defaults(&cfg);
    ref = reference_jpeg(cr2, 0, &cfg, 1, &ref_len);
    bare = reference_jpeg(cr2, 0, &cfg, 0, &bare_len);
    CHECK(ref && file_equals("RAW1.JPG", ref, ref_len));       /* == the engine's stdio pipeline */
    CHECK(bare && !file_equals("RAW1.JPG", bare, bare_len));   /* control: the settings matter */
    free(ref);
    free(bare);

    /* Velvia 50 + contrast +2 + Filmic tone chosen in the GUI, persisted, then developed */
    new_sim(g_dir, pick, pick_profile(1));
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    sl_gui_find_item_mut(rt.gui, "develop", "contrast")->value_index = 4;
    sl_gui_find_item_mut(rt.gui, "develop", "tone_curve")->value_index = 3;
    CHECK(run_idle() >= 0 && rt.cfg.profile_index == 1 && rt.cfg.contrast_step == 2 && rt.cfg.tone_curve == 3);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    new_sim(g_dir, NULL, 0);
    sim.ram_budget = budget;
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && develop("SAMPLE.CR2", "RAW2.JPG") == SL_OK);
    cfg = rt.cfg;
    ref = reference_jpeg(cr2, 1, &cfg, 1, &ref_len);
    CHECK(ref && file_equals("RAW2.JPG", ref, ref_len));
    CHECK(!same_files("RAW1.JPG", "RAW2.JPG"));
    free(ref);

    /* Streaming halation + bloom at full 30D dimensions: parity and bounded memory. */
    new_sim(g_dir, NULL, 0);
    sim.ram_budget = budget;
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    sl_config_defaults(&rt.cfg);
    rt.cfg.halation = 1;
    rt.cfg.bloom = 1;
    rt.cfg_dirty = 0;
    CHECK(develop("SAMPLE.CR2", "RAWSPAT.JPG") == SL_OK);
    cfg = rt.cfg;
    printf("CR2 halation+bloom: job arena %lu B, platform peak %lu B of %lu\n",
           (unsigned long)rt.job_bytes_peak, (unsigned long)sim.arena_peak, (unsigned long)budget);
    /* Same gate with both spatial stages: the effects arena adds O(width*radius). */
    CHECK(rt.job_bytes_peak <= 466000);
    CHECK(sim.arena_peak <= budget && sim.arenas_live == 1 && sl_simpf_open_files(&sim) == 0);
    CHECK(develop("CUT.CR2", "CUT.JPG") == SL_ERR_CORRUPT && !exists("CUT.JPG"));   /* truncated RAW */
    CHECK(sim.arenas_live == 1 && sl_simpf_open_files(&sim) == 0);
    sl_rt_shutdown(&rt);
    ref = reference_jpeg(cr2, 0, &cfg, 1, &ref_len);
    CHECK(ref && file_equals("RAWSPAT.JPG", ref, ref_len));   /* == engine streaming pipeline */
    CHECK(!same_files("RAWSPAT.JPG", "RAW1.JPG"));           /* control: effects change output */
    free(ref);

    new_sim(g_dir, NULL, 0);                         /* no positional reads: RAW refused, PPM still fine */
    sim.ram_budget = budget;
    sim.drop_caps = SL_CAP_FILE_READ_AT;
    put_ppm("CHART.PPM", "P6", 64, 40, 40);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    CHECK(develop("SAMPLE.CR2", "NORA.JPG") == SL_ERR_UNSUPPORTED && !exists("NORA.JPG"));
    CHECK(develop("CHART.PPM", "PPM.JPG") == SL_OK);
    CHECK(sl_rt_shutdown(&rt) == SL_OK && all_released());
}

int main(int argc, char **argv) {
    const char *root = argc > 1 ? argv[1] : "/tmp/sl_rt_test";
    const char *cr2 = getenv("SL_TEST_CR2");
    test_init_failures();
    test_input();
    test_display();
    test_config(root);
    test_no_storage();
    test_jobs(root);
    test_budget_boundary(root);
    test_jpeg_sink();
    test_profile_table();
    test_settings_table();
    test_settings_persist(root);
    test_spatial_output(root);
    test_settings_output(root);
    test_denoise_equivalence();
    test_nr_output(root);
    test_nr_memory(root);
    test_keys();
    test_sim_platform(root);
    if (cr2 && *cr2) test_cr2(root, cr2);
    else printf("SL_TEST_CR2 not set: genuine RAW job tests skipped\n");
    printf("test_runtime: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
