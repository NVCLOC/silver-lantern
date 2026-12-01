/* tile.c — see tile.h. GPLv2. Part of Silver Lantern. */
#include "tile.h"
#include "color.h"
#include "grain.h"
#include <stdlib.h>
#include <string.h>

int sl_tile_height_for_ram(int w, size_t free_ram, int bytes_per_pixel) {
    int tile_pixels;
    if (w <= 0 || bytes_per_pixel <= 0) return 1;
    tile_pixels = (int)(free_ram / (size_t)(bytes_per_pixel * (w > 0 ? w : 1)));
    if (tile_pixels < w) tile_pixels = w;          /* at least one row */
    {
        int th = tile_pixels / w;
        if (th < 1) th = 1;
        if (th > 256) th = 256;
        return th;
    }
}

int sl_film_render_image_tiled(const sl_film_t *f, sl_image *img, uint32_t seed, int tile_h) {
    int y, h, th;
    if (!f || !img) return -1;
    if (tile_h < 1) tile_h = 16;
    h = img->h;
    for (y = 0; y < h; y += tile_h) {
        int yend = y + tile_h;
        int x, yy;
        if (yend > h) yend = h;
        for (yy = y; yy < yend; yy++) {
            for (x = 0; x < img->w; x++) {
                int idx = (yy * img->w + x) * 3;
                fx_t r = sl_srgb8_to_linear(img->data[idx+0]);
                fx_t g = sl_srgb8_to_linear(img->data[idx+1]);
                fx_t b = sl_srgb8_to_linear(img->data[idx+2]);
                sl_film_pixel(f, &r, &g, &b);
                img->data[idx+0] = sl_linear_to_srgb8(r);
                img->data[idx+1] = sl_linear_to_srgb8(g);
                img->data[idx+2] = sl_linear_to_srgb8(b);
            }
        }
    }
    /* spatial pass operates on the full encoded buffer (same as whole-image path) */
    sl_grain_halation(img, f->p);
    sl_grain_apply(img, f->p, seed);
    (void)th;
    return 0;
}

int sl_me_composite_tiled(sl_image *out, sl_image **ins, int n, sl_blend_t mode,
                          fx_t intensity, int tile_h) {
    int y, h, npix_row, i, px;
    fx_t *acc, *buf;
    if (!out || !ins || n < 1 || tile_h < 1) return -1;
    for (i = 0; i < n; i++)
        if (!ins[i] || ins[i]->w != out->w || ins[i]->h != out->h) return -1;
    npix_row = out->w * tile_h;
    acc = (fx_t *)malloc(sizeof(fx_t) * 3 * npix_row);
    buf = (fx_t *)malloc(sizeof(fx_t) * 3 * npix_row);
    if (!acc || !buf) { free(acc); free(buf); return -1; }
    h = out->h;
    for (y = 0; y < h; y += tile_h) {
        int th = (y + tile_h > h) ? (h - y) : tile_h;
        int rows = th;
        int npix = out->w * rows;
        sl_expo_t e;
        /* init accumulator */
        sl_expo_init(&e, acc, npix, mode);
        if (mode == SL_BLEND_WEIGHTED) sl_expo_set_weight(&e, intensity);
        if (mode == SL_BLEND_ADD) sl_expo_set_gain(&e, intensity);
        else sl_expo_set_gain(&e, FX_ONE);
        /* fold each input tile */
        for (i = 0; i < n; i++) {
            for (px = 0; px < 3 * npix; px++) {
                int src_idx = ((y * out->w) + (px / 3)) * 3 + (px % 3);
                /* map px to src row-major within tile */
                (void)src_idx;
            }
            /* simpler: build buf */
            for (px = 0; px < npix; px++) {
                int gi = ((y + (px / out->w)) * ins[i]->w + (px % out->w)) * 3;
                buf[3*px+0] = sl_srgb8_to_linear(ins[i]->data[gi+0]);
                buf[3*px+1] = sl_srgb8_to_linear(ins[i]->data[gi+1]);
                buf[3*px+2] = sl_srgb8_to_linear(ins[i]->data[gi+2]);
            }
            sl_expo_add_frame(&e, buf);
        }
        sl_expo_finalize(&e);
        for (px = 0; px < 3 * npix; px++) {
            int di = ((y * out->w) + (px / 3)) * 3 + (px % 3);
            out->data[di] = sl_linear_to_srgb8(acc[px]);
        }
        (void)rows;
    }
    free(acc); free(buf);
    return 0;
}