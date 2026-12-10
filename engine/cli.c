/* cli.c — host driver for the Silver Lantern engine.
 *
 *   sl film   <profile.film> <in.ppm> <out.ppm> [--denoise]
 *   sl expo   <mode> <out.ppm> <a.ppm> <b.ppm> [c.ppm ...]   (2..9 inputs)
 *   sl merge  <out.ppm> <frame1.ppm> <frame2.ppm> ...        (multi-frame NR, 2..16)
 *
 * mode = add|avg|lighten|darken|weighted. This is the offline bench and the
 * visual-comparison generator; the same engine source runs on the camera.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "src/image.h"
#include "src/color.h"
#include "src/film.h"
#include "src/profile_io.h"
#include "src/expo.h"
#include "src/denoise.h"

static int do_film(int argc, char **argv) {
    sl_profile_t p; sl_film_t f; sl_image *img;
    if (argc < 5) { fprintf(stderr, "usage: sl film <profile> <in.ppm> <out.ppm> [--denoise]\n"); return 2; }
    if (sl_profile_load_file(&p, argv[2]) != 0) { fprintf(stderr, "bad profile %s\n", argv[2]); return 1; }
    img = sl_image_read_ppm(argv[3]);
    if (!img) { fprintf(stderr, "bad ppm %s\n", argv[3]); return 1; }
    if (argc >= 6 && strcmp(argv[5], "--denoise") == 0) sl_denoise_apply(img, &p);
    sl_film_compile(&f, &p);
    sl_film_render_image(&f, img, 0x5177a1u);
    if (sl_image_write_ppm(img, argv[4]) != 0) { fprintf(stderr, "write failed\n"); sl_image_free(img); return 1; }
    printf("film '%s' -> %s (%dx%d)\n", p.name, argv[4], img->w, img->h);
    sl_image_free(img);
    return 0;
}

static sl_blend_t parse_mode(const char *s) {
    if (!strcmp(s, "add")) return SL_BLEND_ADD;
    if (!strcmp(s, "avg")) return SL_BLEND_AVG;
    if (!strcmp(s, "lighten")) return SL_BLEND_LIGHTEN;
    if (!strcmp(s, "darken")) return SL_BLEND_DARKEN;
    return SL_BLEND_WEIGHTED;
}

/* composite 2..N encoded PPMs in LINEAR light, write encoded result */
static int composite(const char *out, sl_blend_t mode, int nin, char **ins) {
    sl_image *first = sl_image_read_ppm(ins[0]);
    int i, px, n; fx_t *acc; sl_expo_t e; sl_image *res;
    if (!first) { fprintf(stderr, "bad ppm %s\n", ins[0]); return 1; }
    n = first->w * first->h;
    acc = (fx_t *)malloc(sizeof(fx_t) * 3 * n);
    if (!acc) { sl_image_free(first); return 1; }
    sl_expo_init(&e, acc, n, mode);
    for (i = 0; i < nin; i++) {
        sl_image *im = (i == 0) ? first : sl_image_read_ppm(ins[i]);
        fx_t *buf;
        if (!im || im->w != first->w || im->h != first->h) {
            fprintf(stderr, "size mismatch / bad %s\n", ins[i]);
            if (im && im != first) sl_image_free(im); sl_image_free(first); free(acc); return 1;
        }
        buf = (fx_t *)malloc(sizeof(fx_t) * 3 * n);
        if (!buf) {
            fprintf(stderr, "out of memory\n");
            if (im != first) sl_image_free(im); sl_image_free(first); free(acc); return 1;
        }
        for (px = 0; px < 3 * n; px++) buf[px] = sl_srgb8_to_linear(im->data[px]);
        sl_expo_add_frame(&e, buf);
        free(buf);
        if (im != first) sl_image_free(im);
    }
    sl_expo_finalize(&e);
    res = sl_image_new(first->w, first->h);
    if (!res) {
        fprintf(stderr, "out of memory\n");
        sl_image_free(first); free(acc); return 1;
    }
    for (px = 0; px < 3 * n; px++) res->data[px] = sl_linear_to_srgb8(acc[px]);
    if (sl_image_write_ppm(res, out) != 0) {
        fprintf(stderr, "write failed %s\n", out);
        sl_image_free(first); sl_image_free(res); free(acc); return 1;
    }
    printf("composite %d frames -> %s\n", nin, out);
    sl_image_free(first); sl_image_free(res); free(acc);
    return 0;
}

int main(int argc, char **argv) {
    sl_color_init();
    if (argc < 2) { fprintf(stderr, "usage: sl <film|expo|merge> ...\n"); return 2; }
    if (!strcmp(argv[1], "film")) return do_film(argc, argv);
    if (!strcmp(argv[1], "expo")) {
        if (argc < 5) { fprintf(stderr, "usage: sl expo <mode> <out> <a> <b> [..]\n"); return 2; }
        return composite(argv[3], parse_mode(argv[2]), argc - 4, argv + 4);
    }
    if (!strcmp(argv[1], "merge")) {
        if (argc < 4) { fprintf(stderr, "usage: sl merge <out> <f1> <f2> [..]\n"); return 2; }
        return composite(argv[2], SL_BLEND_AVG, argc - 3, argv + 3);
    }
    fprintf(stderr, "unknown command %s\n", argv[1]);
    return 2;
}
