#define _POSIX_C_SOURCE 200809L
/* exact_check.c — byte-exact regression dumper for the film pipeline.
 * Dumps full-render, tiled-render and streaming outputs across all shipped
 * profiles, synthesized profile variants, odd sizes and multiple seeds, so a
 * before/after diff proves an optimization kept every byte identical. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "src/image.h"
#include "src/color.h"
#include "src/film.h"
#include "src/profile_io.h"
#include "src/tile.h"

static const char *FILES[] = {
    "profiles/velvia50.film", "profiles/ultramax400.film", "profiles/trix400.film",
    "profiles/tmax3200.film", "profiles/superia400.film", "profiles/provia100f.film",
    "profiles/portra400.film", "profiles/portra160.film", "profiles/hp5plus.film",
    "profiles/gold200.film", "profiles/ektar100.film", "profiles/delta3200.film",
    "profiles/cinestill800t.film"
};
#define NFILES 13

static const int SIZES[][2] = {
    {1,1}, {3,2}, {5,7}, {63,47}, {64,64}, {129,97}, {256,128}, {640,480}
};
#define NSIZES 8
static const uint32_t SEEDS[3] = { 0u, 1u, 0xdeadbeefu };

static void fill(sl_image *img, uint32_t seed) {
    uint32_t st = seed * 2654435761u + 12345u;
    int n = img->w * img->h * 3, i;
    for (i = 0; i < n; i++) {
        st *= 1664525u; st += 1013904223u;
        img->data[i] = (uint8_t)(st >> 24);
    }
}

static int collect_emit(int y, const unsigned char *rgb, int width, void *user) {
    unsigned char **bufp = (unsigned char **)user;
    memcpy(*bufp + (size_t)y * width * 3, rgb, (size_t)width * 3);
    return 0;
}

int main(int argc, char **argv) {
    const char *outpath = argc > 1 ? argv[1] : "exact.out";
    FILE *out = fopen(outpath, "wb");
    sl_profile_t profs[NFILES + 6];
    int nprofs = 0, pi, si, ki;
    if (!out) { fprintf(stderr, "cannot open %s\n", outpath); return 1; }
    sl_color_init();

    for (pi = 0; pi < NFILES; pi++) {
        if (sl_profile_load_file(&profs[nprofs], FILES[pi]) != 0) {
            fprintf(stderr, "profile load failed: %s\n", FILES[pi]); return 1;
        }
        nprofs++;
    }
    /* synthesized variants exercising the conditional pipeline branches */
    sl_profile_defaults(&profs[nprofs]); strcpy(profs[nprofs].name, "push1stop");
    profs[nprofs].push_pull = FX_ONE; nprofs++;
    sl_profile_defaults(&profs[nprofs]); strcpy(profs[nprofs].name, "hue8");
    profs[nprofs].hue_shift = fx_from_num_den(1, 8); nprofs++;
    sl_profile_defaults(&profs[nprofs]); strcpy(profs[nprofs].name, "bw");
    profs[nprofs].is_bw = 1; nprofs++;
    sl_profile_defaults(&profs[nprofs]); strcpy(profs[nprofs].name, "coarsegrain");
    profs[nprofs].grain_intensity = fx_from_num_den(3, 4);
    profs[nprofs].grain_size = fx_from_int(4); nprofs++;
    sl_profile_defaults(&profs[nprofs]); strcpy(profs[nprofs].name, "big_halation");
    profs[nprofs].halation_intensity = fx_from_num_den(5, 8);
    profs[nprofs].halation_radius = fx_from_int(8);
    profs[nprofs].bloom = fx_from_num_den(1, 2); nprofs++;
    sl_profile_defaults(&profs[nprofs]); strcpy(profs[nprofs].name, "sat32");
    profs[nprofs].saturation = fx_from_num_den(3, 2);
    profs[nprofs].highlight_soft = 0; nprofs++;

    for (pi = 0; pi < nprofs; pi++) {
        sl_film_t f;
        sl_film_compile(&f, &profs[pi]);
        for (si = 0; si < NSIZES; si++) {
            int w = SIZES[si][0], h = SIZES[si][1];
            for (ki = 0; ki < 3; ki++) {
                uint32_t seed = SEEDS[ki];
                sl_image *img = sl_image_new(w, h);
                sl_image *t;
                sl_film_stream_t *sh, *sa;
                unsigned char *coll_h = NULL, *coll_a = NULL;
                size_t need;
                fill(img, seed ^ (uint32_t)(pi * 31 + si * 7 + ki));

                fprintf(out, "CASE prof=%s size=%dx%d seed=%u\n", profs[pi].name, w, h, seed);

                /* full render */
                sl_film_render_image(&f, img, seed);
                fwrite(img->data, 1, (size_t)w * h * 3, out);

                /* tiled(16) render — exercises the direct sl_film_pixel path */
                t = sl_image_clone(img);
                sl_film_render_image_tiled(&f, t, seed, 16);
                fwrite(t->data, 1, (size_t)w * h * 3, out);
                sl_image_free(t);

                /* streaming, heap-backed */
                sh = sl_film_stream_new(w, h, &f, seed, collect_emit, &coll_h);
                if (!sh) { fprintf(stderr, "stream_new failed %dx%d\n", w, h); return 1; }
                coll_h = (unsigned char *)malloc((size_t)w * h * 3);
                for (int y = 0; y < h; y++) {
                    unsigned char row[4096 * 3];
                    int x;
                    if (w > 4096) { fprintf(stderr, "width too big\n"); return 1; }
                    for (x = 0; x < w * 3; x++) row[x] = img->data[(size_t)y * w * 3 + x];
                    if (sl_film_stream_push(sh, y, row, w) != 0) { fprintf(stderr, "push failed\n"); return 1; }
                }
                if (sl_film_stream_finish(sh) != 0) { fprintf(stderr, "finish failed\n"); return 1; }
                fwrite(coll_h, 1, (size_t)w * h * 3, out);
                sl_film_stream_free(sh);
                free(coll_h);

                /* streaming, caller-memory arena of exactly the footprint */
                need = sl_film_stream_footprint(w, h, &f);
                {
                    void *mem = malloc(need ? need : 1);
                    sa = sl_film_stream_init(mem, need, w, h, &f, seed, collect_emit, &coll_a);
                    if (!sa) { fprintf(stderr, "stream_init failed %dx%d\n", w, h); return 1; }
                    coll_a = (unsigned char *)malloc((size_t)w * h * 3);
                    for (int y = 0; y < h; y++) {
                        unsigned char row[4096 * 3];
                        int x;
                        for (x = 0; x < w * 3; x++) row[x] = img->data[(size_t)y * w * 3 + x];
                        if (sl_film_stream_push(sa, y, row, w) != 0) { fprintf(stderr, "push failed\n"); return 1; }
                    }
                    if (sl_film_stream_finish(sa) != 0) { fprintf(stderr, "finish failed\n"); return 1; }
                    fwrite(coll_a, 1, (size_t)w * h * 3, out);
                    sl_film_stream_free(sa);
                    free(coll_a);
                    free(mem);
                }
                sl_image_free(img);
            }
        }
    }

    /* interleaved two-film case: per-pixel alternation + alternating streams */
    {
        sl_profile_t pa, pb; sl_film_t fa, fb;
        sl_image *img, *solo_a, *solo_b, *mix;
        sl_film_stream_t *sa, *sb;
        unsigned char *ca = NULL, *cb = NULL;
        int w = 64, h = 48, x, y, mismatches = 0;
        sl_profile_load_file(&pa, "profiles/portra400.film");
        sl_profile_load_file(&pb, "profiles/velvia50.film");
        sl_film_compile(&fa, &pa);
        sl_film_compile(&fb, &pb);
        img = sl_image_new(w, h);
        fill(img, 7u);
        solo_a = sl_image_clone(img); sl_film_render_image(&fa, solo_a, 7u);
        solo_b = sl_image_clone(img); sl_film_render_image(&fb, solo_b, 7u);
        mix = sl_image_clone(img);
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                int i3 = (y * w + x) * 3;
                fx_t r = sl_srgb8_to_linear(mix->data[i3+0]);
                fx_t g = sl_srgb8_to_linear(mix->data[i3+1]);
                fx_t b = sl_srgb8_to_linear(mix->data[i3+2]);
                if ((x + y) & 1) sl_film_pixel(&fb, &r, &g, &b);
                else             sl_film_pixel(&fa, &r, &g, &b);
                mix->data[i3+0] = sl_linear_to_srgb8(r);
                mix->data[i3+1] = sl_linear_to_srgb8(g);
                mix->data[i3+2] = sl_linear_to_srgb8(b);
            }
        }
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                int i3 = (y * w + x) * 3;
                const unsigned char *ref = ((x + y) & 1) ? solo_b->data : solo_a->data;
                if (mix->data[i3+0] != ref[i3+0] || mix->data[i3+1] != ref[i3+1] || mix->data[i3+2] != ref[i3+2])
                    mismatches++;
            }
        }
        sa = sl_film_stream_new(w, h, &fa, 7u, collect_emit, &ca);
        sb = sl_film_stream_new(w, h, &fb, 7u, collect_emit, &cb);
        ca = (unsigned char *)malloc((size_t)w * h * 3);
        cb = (unsigned char *)malloc((size_t)w * h * 3);
        memset(ca, 0, (size_t)w * h * 3);
        memset(cb, 0, (size_t)w * h * 3);
        /* both streams see every row in order: the halation profile exercises
         * the full ring pipeline plus the finish drain; velvia50 emits per push */
        for (y = 0; y < h; y++) {
            unsigned char row[64 * 3];
            memcpy(row, img->data + (size_t)y * w * 3, (size_t)w * 3);
            sl_film_stream_push(sa, y, row, w);
            sl_film_stream_push(sb, y, row, w);
        }
        sl_film_stream_finish(sa);
        sl_film_stream_finish(sb);
        fprintf(out, "CASE interleave mismatches=%d\n", mismatches);
        fwrite(ca, 1, (size_t)w * h * 3, out);
        fwrite(cb, 1, (size_t)w * h * 3, out);
        sl_film_stream_free(sa); sl_film_stream_free(sb);
        free(ca); free(cb);
        sl_image_free(img); sl_image_free(solo_a); sl_image_free(solo_b); sl_image_free(mix);
    }

    fclose(out);
    printf("wrote %s\n", outpath);
    return 0;
}