/* bench_fx.c — throughput and tile-consistency bench for the experimental film
 * look engine. [HOST] only; numbers are for this machine, not DIGIC II. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sl_fx.h"
#include "../../src/color.h"
#include "../../src/image.h"

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1000000.0;
}

static void fill(sl_image *img, int seed) {
    int x, y;
    for (y = 0; y < img->h; y++)
        for (x = 0; x < img->w; x++) {
            int i = (y * img->w + x) * 3;
            int l = (x * 255 / (img->w > 1 ? img->w - 1 : 1));
            img->data[i+0] = (unsigned char)((l + seed * 13) & 0xFF);
            img->data[i+1] = (unsigned char)((l * 3 / 4 + y * 2) & 0xFF);
            img->data[i+2] = (unsigned char)((255 - l + seed * 7) & 0xFF);
        }
}

static sl_image *run(const sl_fx_t *f, const sl_image *src, int tile) {
    sl_image *dst = sl_image_new(src->w, src->h);
    if (!dst) return NULL;
    if (tile <= 0) {
        sl_fx_render_rect(f, src, dst, 0x5177A1u, 0, 0, src->w, src->h);
    } else {
        int x, y;
        for (y = 0; y < src->h; y += tile)
            for (x = 0; x < src->w; x += tile)
                sl_fx_render_rect(f, src, dst, 0x5177A1u, x, y,
                                  (x + tile > src->w ? src->w - x : tile),
                                  (y + tile > src->h ? src->h - y : tile));
    }
    return dst;
}

int main(void) {
    static const int sizes[][2] = {{320,240},{640,480},{1000,1500}};
    sl_fx_params_t p;
    sl_fx_t f;
    int i;

    sl_color_init();
    sl_fx_defaults(&p);
    p.contrast = (fx_t)(1.08 * FX_ONE + 0.5);
    p.toe = (fx_t)(0.2 * FX_ONE + 0.5);
    p.shoulder = (fx_t)(0.7 * FX_ONE + 0.5);
    p.halation_intensity = (fx_t)(0.3 * FX_ONE + 0.5);
    p.halation_radius = fx_from_int(4);
    p.bloom_intensity = (fx_t)(0.25 * FX_ONE + 0.5);
    p.bloom_radius = fx_from_int(5);
    p.bloom_veil = (fx_t)(0.15 * FX_ONE + 0.5);
    p.grain_intensity = (fx_t)(0.35 * FX_ONE + 0.5);
    p.grain_shadow_boost = (fx_t)(0.6 * FX_ONE + 0.5);
    p.grain_highlight_falloff = (fx_t)(0.7 * FX_ONE + 0.5);
    sl_fx_compile(&f, &p);

    printf("experimental film fx bench [HOST] (whole image vs 64x64 tiles)\n");
    printf("%-11s %10s %10s %10s %10s\n", "size", "whole ms", "tiled ms", "MP/s", "identical");
    for (i = 0; i < (int)(sizeof sizes / sizeof sizes[0]); i++) {
        sl_image *src = sl_image_new(sizes[i][0], sizes[i][1]);
        sl_image *a, *b;
        double t0, t1, t2;
        int same;
        char label[24];
        if (!src) return 1;
        fill(src, i + 1);
        t0 = now_ms();
        a = run(&f, src, 0);
        t1 = now_ms();
        b = run(&f, src, 64);
        t2 = now_ms();
        if (!a || !b) { sl_image_free(a); sl_image_free(b); sl_image_free(src); return 1; }
        same = memcmp(a->data, b->data, (size_t)src->w * src->h * 3u) == 0;
        snprintf(label, sizeof label, "%dx%d", src->w, src->h);
        printf("%-11s %10.1f %10.1f %10.2f %10s\n", label, t1 - t0, t2 - t1,
               (double)src->w * src->h / 1e6 / ((t1 - t0) / 1000.0),
               same ? "yes" : "NO");
        sl_image_free(a);
        sl_image_free(b);
        sl_image_free(src);
    }
    return 0;
}
