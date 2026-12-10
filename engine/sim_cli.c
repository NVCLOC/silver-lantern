/* sim_cli.c — interactive host-side simulator for Silver Lantern. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "src/image.h"
#include "src/color.h"
#include "src/film.h"
#include "src/profile_io.h"
#include "src/platform.h"
#include "src/platform_host.h"
#include "src/preview.h"
#include "src/simulator.h"

static const char *PROFILE_FILES[13] = {
    "profiles/portra160.film","profiles/portra400.film","profiles/ektar100.film",
    "profiles/velvia50.film","profiles/provia100f.film","profiles/superia400.film",
    "profiles/gold200.film","profiles/ultramax400.film","profiles/cinestill800t.film",
    "profiles/trix400.film","profiles/hp5plus.film","profiles/tmax3200.film",
    "profiles/delta3200.film"
};

static sl_profile_t PROFILES[13];
static sl_film_t FILMS[13];
static int NPROF = 0;

static sl_simulator_t SIM;
static sl_image *BASE = NULL, *SECOND = NULL;
static sl_preview_opts_t OPTS;

static sl_blend_t parse_mode_str(const char *s) {
    if (!strcmp(s,"add")) return SL_BLEND_ADD;
    if (!strcmp(s,"avg")) return SL_BLEND_AVG;
    if (!strcmp(s,"lighten")) return SL_BLEND_LIGHTEN;
    if (!strcmp(s,"darken")) return SL_BLEND_DARKEN;
    return SL_BLEND_WEIGHTED;
}

static const char *mode_name(sl_blend_t m) {
    switch (m) { case SL_BLEND_ADD: return "add"; case SL_BLEND_AVG: return "avg";
    case SL_BLEND_LIGHTEN: return "lighten"; case SL_BLEND_DARKEN: return "darken";
    default: return "weighted"; }
}

static void load_profiles(void) {
    int i;
    for (i = 0; i < 13; i++) {
        if (sl_profile_load_file(&PROFILES[NPROF], PROFILE_FILES[i]) == 0) {
            sl_film_compile(&FILMS[NPROF], &PROFILES[NPROF]);
            NPROF++;
        }
    }
    if (NPROF == 0) fprintf(stderr, "no profiles found (run from engine/)\n");
}

static void print_status(void) {
    int pidx = sl_sim_profile_index(&SIM);
    printf("profiles=%d  active=%d (%s)\n", NPROF, pidx + 1,
           (NPROF && pidx < NPROF) ? PROFILES[pidx].name : "?");
    printf("mode=%s frames=%d iso_push=+%d nr=%d%% raw=%d quality=%d hist=%d downscale=%d\n",
           mode_name(sl_sim_blend_mode(&SIM)), sl_sim_me_frames(&SIM),
           sl_sim_extended_iso_stops(&SIM),
           (int)(sl_sim_nr_strength(&SIM) * 100 / FX_ONE),
           sl_sim_raw_preserve(&SIM), sl_sim_output_quality(&SIM),
           sl_sim_show_histogram(&SIM), OPTS.downscale_mode);
    printf("base=%s second=%s\n", BASE ? "loaded" : "none", SECOND ? "loaded" : "none");
}

static void do_render(const char *outpath) {
    sl_image *frames[8];
    sl_image *out;
    int n = 1, i, rc;
    int pidx = sl_sim_profile_index(&SIM);
    if (NPROF == 0) { fprintf(stderr, "no profiles loaded\n"); return; }
    if (pidx >= NPROF) pidx = 0;
    if (!BASE) { fprintf(stderr, "no base image loaded (load <ppm>)\n"); return; }
    if (sl_sim_me_frames(&SIM) > 1 && SECOND) {
        n = sl_sim_me_frames(&SIM);
        if (n > 8) n = 8;
        for (i = 0; i < n; i++) frames[i] = (i % 2 == 0) ? BASE : SECOND;
    } else {
        frames[0] = BASE; n = 1;
    }
    out = sl_image_new(320, 240);
    if (!out) { fprintf(stderr, "oom\n"); return; }
    rc = sl_preview_render(out, frames, n, sl_sim_blend_mode(&SIM), &FILMS[pidx], &OPTS,
                           100 << sl_sim_extended_iso_stops(&SIM), 1000, 28, 5500, 0x5eedu);
    if (rc != 0) { fprintf(stderr, "render failed %d\n", rc); sl_image_free(out); return; }
    if (sl_image_write_ppm(out, outpath) != 0) fprintf(stderr, "write failed\n");
    else printf("rendered %s (320x240)\n", outpath);
    sl_image_free(out);
}

static void help(void) {
    printf("commands:\n"
           "  help\n  load <ppm>          load base photograph\n  load2 <ppm>        load secondary for ME\n"
           "  profile <1..N>      select film profile\n  mode <add|avg|lighten|darken|weighted>\n"
           "  frames <1..8>      ME frame count\n  iso <0..3>         extended ISO push (stops)\n"
           "  nr <0..100>        NR strength %%\n  raw <0|1>          RAW preservation flag\n"
           "  quality <0..2>     output quality\n  hist <0|1>         histogram overlay\n"
           "  downscale <0|1|2>  0 nearest 1 bilinear 2 area\n  render <out.ppm>   render preview\n"
           "  status\n  quit\n");
}

int main(void) {
    char line[512];
    sl_color_init();
    platform_host_reset();
    load_profiles();
    sl_sim_init(&SIM, NPROF > 0 ? NPROF : 1);
    OPTS.show_histogram = 1; OPTS.show_exposure = 1; OPTS.show_profile = 1;
    OPTS.blend_intensity = FX_ONE; OPTS.downscale_mode = 2;
    printf("Silver Lantern simulator (%d profiles). Type 'help'.\n", NPROF);
    for (;;) {
        printf("> ");
        if (!fgets(line, sizeof line, stdin)) break;
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "quit") || !strcmp(line, "exit")) break;
        if (!strcmp(line, "help")) { help(); continue; }
        if (!strcmp(line, "status")) { print_status(); continue; }
        if (!strncmp(line, "load2 ", 6)) {
            if (SECOND) sl_image_free(SECOND);
            SECOND = sl_image_read_ppm(line + 6);
            printf(SECOND ? "loaded secondary %dx%d\n" : "load failed\n", SECOND?SECOND->w:0, SECOND?SECOND->h:0);
            continue;
        }
        if (!strncmp(line, "load ", 5)) {
            if (BASE) sl_image_free(BASE);
            BASE = sl_image_read_ppm(line + 5);
            printf(BASE ? "loaded base %dx%d\n" : "load failed\n", BASE?BASE->w:0, BASE?BASE->h:0);
            continue;
        }
        if (!strncmp(line, "profile ", 8)) {
            sl_sim_set_profile_index(&SIM, atoi(line + 8) - 1);
            continue;
        }
        if (!strncmp(line, "mode ", 5)) {
            sl_sim_set_blend_mode(&SIM, parse_mode_str(line + 5));
            continue;
        }
        if (!strncmp(line, "frames ", 7)) {
            sl_sim_set_me_frames(&SIM, atoi(line + 7));
            continue;
        }
        if (!strncmp(line, "iso ", 4)) {
            sl_sim_set_extended_iso(&SIM, atoi(line + 4));
            continue;
        }
        if (!strncmp(line, "nr ", 3)) {
            sl_sim_set_nr_strength(&SIM, fx_from_num_den(atoi(line + 3), 100));
            continue;
        }
        if (!strncmp(line, "raw ", 4)) {
            sl_sim_set_raw_preserve(&SIM, atoi(line + 4));
            continue;
        }
        if (!strncmp(line, "quality ", 8)) {
            sl_sim_set_output_quality(&SIM, atoi(line + 8));
            continue;
        }
        if (!strncmp(line, "hist ", 5)) {
            sl_sim_set_show_histogram(&SIM, atoi(line + 5));
            OPTS.show_histogram = sl_sim_show_histogram(&SIM);
            continue;
        }
        if (!strncmp(line, "downscale ", 10)) {
            OPTS.downscale_mode = atoi(line + 10);
            if (OPTS.downscale_mode < 0 || OPTS.downscale_mode > 2) OPTS.downscale_mode = 0;
            continue;
        }
        if (!strncmp(line, "render ", 7)) { do_render(line + 7); continue; }
        printf("unknown command. Type 'help'.\n");
    }
    if (BASE) sl_image_free(BASE);
    if (SECOND) sl_image_free(SECOND);
    return 0;
}