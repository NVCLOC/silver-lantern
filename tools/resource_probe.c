/* resource_probe.c -- host-only measurement helper for the offline resource report.
 *
 * Why this exists (SL-023): the arena requirement must be measured, not re-derived from
 * the formula in a document, and it must not be confused with the simulator's own memory.
 * This program drives the *real* portable runtime (runtime/sl_runtime.c) over the SIMULATED
 * platform (runtime/sl_simpf.c), grants the arenas the runtime asks for, and prints the
 * counters the runtime keeps (`session_bytes`, `job_bytes_peak`, the simulator's peak).
 * The job arena is measured by starting a develop job and taking one step: the grant
 * happens in `job_start` before the first row, so no full image has to be processed.
 *
 * Everything printed is host-only and labelled as such by the caller. It is not camera
 * evidence, and it makes no claim about free memory on a camera.
 *
 * Output: one `key=value` line per fact (see tools/resource_report.py).
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sl_runtime.h"
#include "sl_simpf.h"
#include "config.h"
#include "jpeg.h"
#include "film.h"
#include "sl_cr2src.h"
#include "sl_denoise_stream.h"
#include "sl_gui.h"

/* Row count used for the synthetic PPM files. The arena size depends on the image width
 * and (for the NR workspace) saturates at a few rows, so a 30D-height header with a few
 * written rows measures the same requirement without touching a 24 MB fixture. */
#define PROBE_HEIGHT 2336
#define PROBE_ROWS   32

static sl_simpf_t sim;
static sl_platform_t pf;
static sl_runtime_t rt;

static void put_ppm(const char *dir, const char *name, int w, int h, int rows) {
    char path[1024];
    FILE *f;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (!(f = fopen(path, "wb"))) {
        printf("error=open_ppm\n");
        exit(2);
    }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < w; x++) {
            unsigned char px[3] = {(unsigned char)(x * 255 / w), (unsigned char)(y * 7), 128};
            fwrite(px, 1, 3, f);
        }
    fclose(f);
}

static void init_runtime(const char *dir, size_t budget) {
    sl_simpf_init(&sim);
    sim.storage_dir = dir;
    sim.ram_budget = budget;
    pf = sl_simpf_platform(&sim);
    if (sl_rt_init(&rt, &pf) != SL_OK) {
        printf("error=rt_init\n");
        exit(2);
    }
}

static void print_session(void) {
    printf("session_bytes=%lu\n", (unsigned long)rt.session_bytes);
    printf("session_platform_peak=%lu\n", (unsigned long)sim.arena_peak);
}

static void print_components(const char *label) {
    int w = rt.job.w, h = rt.job.h;
    printf("component.%s.jpeg=%lu\n", label, (unsigned long)sl_jpeg_footprint(w));
    printf("component.%s.nr=%lu\n", label,
           (unsigned long)sl_denoise_stream_workspace(w, h, rt.cfg.hot_pixel,
                                                      sl_config_chroma_nr(&rt.cfg),
                                                      sl_config_luma_nr(&rt.cfg)));
    printf("component.%s.film_stream=%lu\n", label,
           (unsigned long)(rt.job.film
               ? sl_film_stream_footprint(w, h, rt.job.film) : 0));
    printf("component.%s.cr2src=%lu\n", label, (unsigned long)(rt.job.is_cr2
               ? sl_cr2src_footprint(&rt.job.cr2) : 0));
    printf("component.%s.row=%lu\n", label, (unsigned long)((size_t)w * 3u));
    printf("component.%s.profile_text=%u\n", label, (unsigned)SL_RT_PROFILE_MAX + 1u);
}

/* Start one job and take a single step. The job arena and the film-stream arena are
 * granted in job_start; the peak fields are set there. Abort afterwards. */
static void measure_job(const char *name, const char *label) {
    int id = sl_rt_submit_develop(&rt, name, "PROBE.JPG");
    if (id <= 0) {
        printf("error=submit_%s_%d\n", label, id);
        exit(2);
    }
    if (sl_rt_step(&rt) != SL_OK) {
        printf("error=step_%s\n", label);
        exit(2);
    }
    printf("job.%s.peak=%lu\n", label, (unsigned long)rt.job_bytes_peak);
    printf("job.%s.platform_peak=%lu\n", label, (unsigned long)sim.arena_peak);
    printf("job.%s.w=%d\n", label, rt.job.w);
    printf("job.%s.h=%d\n", label, rt.job.h);
    printf("job.%s.is_cr2=%d\n", label, rt.job.is_cr2);
    if (rt.job.is_cr2 && rt.job.cr2.slice_width)
        printf("job.%s.slice_work_units=%d\n", label, 2 * rt.job.cr2.meta.height);
    printf("job.%s.rows_done=%d\n", label, rt.job.y);
    if (rt.job.w > 0) print_components(label);
    sl_rt_shutdown(&rt);   /* aborts the in-flight job and returns every arena */
}

/* Copy the private RAW fixture into the simulated card directory, if one was given. */
static int stage_fixture(const char *dir, const char *fixture) {
    char dst[1024];
    char buf[65536];
    FILE *in, *out;
    size_t n;
    if (!fixture || !*fixture) return 0;
    snprintf(dst, sizeof dst, "%s/SAMPLE.CR2", dir);
    if (!(in = fopen(fixture, "rb"))) return 0;
    if (!(out = fopen(dst, "wb"))) { fclose(in); return 0; }
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        if (fwrite(buf, 1, n, out) != n) { fclose(in); fclose(out); return 0; }
    fclose(in);
    fclose(out);
    return 1;
}

int main(int argc, char **argv) {
    static const int widths[] = {3504, 3596, 8192};
    const char *dir = argc > 1 ? argv[1] : ".";
    const char *fixture = argc > 2 ? argv[2] : NULL;
    char name[64];

    printf("probe.version=1\n");
    printf("sizeof.sl_gui_app_t=%lu\n", (unsigned long)sizeof(sl_gui_app_t));
    printf("sizeof.sl_film_t=%lu\n", (unsigned long)sizeof(sl_film_t));
    printf("sizeof.sl_profile_t=%lu\n", (unsigned long)sizeof(sl_profile_t));
    printf("gui.width=%d\n", SL_GUI_WIDTH);
    printf("gui.row_bytes=%d\n", SL_GUI_WIDTH * 3);
    printf("config.max_bytes=%u\n", (unsigned)SL_CONFIG_MAX_BYTES);
    printf("rt.rows_per_step=%d\n", SL_RT_ROWS_PER_STEP);
    printf("rt.events_per_step=%d\n", SL_RT_EVENTS_PER_STEP);
    printf("rt.queue=%d\n", SL_RT_QUEUE);
    printf("rt.max_dim=%d\n", SL_RT_MAX_DIM);

    /* Menu-only: the session arena is the only dynamic memory a camera needs to show and
     * navigate the GUI. No develop job is started. */
    init_runtime(dir, 4u * 1024u * 1024u);
    print_session();
    sl_rt_shutdown(&rt);

    for (size_t i = 0; i < sizeof widths / sizeof widths[0]; i++) {
        int w = widths[i];
        char label[32];
        snprintf(label, sizeof label, "ppm%d", w);
        snprintf(name, sizeof name, "W%d.PPM", w);
        put_ppm(dir, name, w, PROBE_HEIGHT, PROBE_ROWS);
        init_runtime(dir, 4u * 1024u * 1024u);
        measure_job(name, label);
    }

    if (stage_fixture(dir, fixture)) {
        init_runtime(dir, 4u * 1024u * 1024u);
        measure_job("SAMPLE.CR2", "cr2");
        init_runtime(dir, 4u * 1024u * 1024u);
        rt.cfg.halation = 1;
        rt.cfg.bloom = 1;
        measure_job("SAMPLE.CR2", "cr2spatial");
        printf("cr2.measured=1\n");
    } else {
        printf("cr2.measured=0\n");
    }
    if (sl_simpf_open_files(&sim) != 0) printf("error=files_left_open\n");
    return 0;
}
