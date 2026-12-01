/* lut3d.c — see lut3d.h. GPLv2. Part of Silver Lantern. */
#include "lut3d.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

sl_lut3d_t *sl_lut3d_new(int n) {
    sl_lut3d_t *l;
    if (n < 2 || n > 65) return NULL;
    l = (sl_lut3d_t *)malloc(sizeof *l);
    if (!l) return NULL;
    l->n = n;
    l->data = (uint8_t *)calloc((size_t)n * n * n * 3, 1);
    if (!l->data) { free(l); return NULL; }
    return l;
}

void sl_lut3d_free(sl_lut3d_t *l) {
    if (!l) return;
    free(l->data);
    free(l);
}

void sl_lut3d_identity(sl_lut3d_t *l) {
    int i, n;
    if (!l) return;
    n = l->n;
    for (i = 0; i < n*n*n; i++) {
        /* map index -> r,g,b */
        int tmp = i;
        int b = tmp % n; tmp /= n;
        int g = tmp % n; tmp /= n;
        int r = tmp % n;
        l->data[3*i+0] = (uint8_t)(r * 255 / (n-1));
        l->data[3*i+1] = (uint8_t)(g * 255 / (n-1));
        l->data[3*i+2] = (uint8_t)(b * 255 / (n-1));
    }
}

int sl_lut3d_save_file(const sl_lut3d_t *l, const char *path) {
    FILE *f;
    if (!l || !path) return -1;
    f = fopen(path, "wb");
    if (!f) return -1;
    fwrite("SL3D", 1, 4, f);
    {
        unsigned char hdr[4];
        hdr[0] = (unsigned char)(l->n & 0xFF);
        hdr[1] = (unsigned char)((l->n >> 8) & 0xFF);
        hdr[2] = hdr[3] = 0;
        fwrite(hdr, 1, 4, f);
    }
    fwrite(l->data, 1, (size_t)l->n * l->n * l->n * 3, f);
    fclose(f);
    return 0;
}

int sl_lut3d_load_file(sl_lut3d_t **out, const char *path) {
    FILE *f; char magic[4]; unsigned char hdr[4]; int n; sl_lut3d_t *l;
    if (!out || !path) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    if (fread(magic,1,4,f) != 4 || memcmp(magic,"SL3D",4) != 0) { fclose(f); return -1; }
    if (fread(hdr,1,4,f) != 4) { fclose(f); return -1; }
    n = hdr[0] | (hdr[1] << 8);
    l = sl_lut3d_new(n);
    if (!l) { fclose(f); return -1; }
    if (fread(l->data,1,(size_t)n*n*n*3,f) != (size_t)n*n*n*3) { sl_lut3d_free(l); fclose(f); return -1; }
    fclose(f);
    *out = l;
    return 0;
}

/* Tetrahedral interpolation (M-Film style). */
void sl_lut3d_apply_image(const sl_lut3d_t *l, sl_image *img) {
    int x, y, i, n;
    if (!l || !img) return;
    n = l->n;
    for (y = 0; y < img->h; y++) {
        for (x = 0; x < img->w; x++) {
            int idx = (y * img->w + x) * 3;
            /* normalize 0..255 -> 0..(n-1) in Q16 */
            int r = img->data[idx+0], g = img->data[idx+1], b = img->data[idx+2];
            /* We work in units of 1/(n-1) of channel range: idx0 = r*(n-1)/255 */
            int r0 = r * (n - 1) / 255;
            int g0 = g * (n - 1) / 255;
            int b0 = b * (n - 1) / 255;
            int r1 = r0 + 1; if (r1 >= n) r1 = n - 1;
            int g1 = g0 + 1; if (g1 >= n) g1 = n - 1;
            int b1 = b0 + 1; if (b1 >= n) b1 = n - 1;
            /* remainders */
            int dr = (r * (n - 1)) - (r0 * 255);
            int dg = (g * (n - 1)) - (g0 * 255);
            int db = (b * (n - 1)) - (b0 * 255);
            /* clamp remainders 0..255 */
            if (dr < 0) dr = 0; if (dr > 255) dr = 255;
            if (dg < 0) dg = 0; if (dg > 255) dg = 255;
            if (db < 0) db = 0; if (db > 255) db = 255;
            /* tetrahedral: choose diagonal order by remainders */
            int c0, c1, c2, c3;
            /* vertex 0: (r0,g0,b0) */
            /* vertex 1,2,3 depend on ordering */
            int i0 = (r0 * n * n + g0 * n + b0) * 3;
            int i1, i2, i3;
            /* sort remainders */
            if (dr >= dg && dg >= db) {
                i1 = (r1 * n * n + g0 * n + b0) * 3;
                i2 = (r1 * n * n + g1 * n + b0) * 3;
                i3 = (r1 * n * n + g1 * n + b1) * 3;
                /* weights */
                c0 = 255 - dr;
                c1 = dr - dg;
                c2 = dg - db;
                c3 = db;
            } else if (dr >= db && db >= dg) {
                i1 = (r1 * n * n + g0 * n + b0) * 3;
                i2 = (r1 * n * n + g0 * n + b1) * 3;
                i3 = (r1 * n * n + g1 * n + b1) * 3;
                c0 = 255 - dr;
                c1 = dr - db;
                c2 = db - dg;
                c3 = dg;
            } else if (dg >= dr && dr >= db) {
                i1 = (r0 * n * n + g1 * n + b0) * 3;
                i2 = (r1 * n * n + g1 * n + b0) * 3;
                i3 = (r1 * n * n + g1 * n + b1) * 3;
                c0 = 255 - dg;
                c1 = dg - dr;
                c2 = dr - db;
                c3 = db;
            } else if (dg >= db && db >= dr) {
                i1 = (r0 * n * n + g1 * n + b0) * 3;
                i2 = (r0 * n * n + g1 * n + b1) * 3;
                i3 = (r1 * n * n + g1 * n + b1) * 3;
                c0 = 255 - dg;
                c1 = dg - db;
                c2 = db - dr;
                c3 = dr;
            } else if (db >= dr && dr >= dg) {
                i1 = (r0 * n * n + g0 * n + b1) * 3;
                i2 = (r1 * n * n + g0 * n + b1) * 3;
                i3 = (r1 * n * n + g1 * n + b1) * 3;
                c0 = 255 - db;
                c1 = db - dr;
                c2 = dr - dg;
                c3 = dg;
            } else {
                i1 = (r0 * n * n + g0 * n + b1) * 3;
                i2 = (r0 * n * n + g1 * n + b1) * 3;
                i3 = (r1 * n * n + g1 * n + b1) * 3;
                c0 = 255 - db;
                c1 = db - dg;
                c2 = dg - dr;
                c3 = dr;
            }
            for (i = 0; i < 3; i++) {
                int v = (l->data[i0+i]*c0 + l->data[i1+i]*c1 + l->data[i2+i]*c2 + l->data[i3+i]*c3) / 255;
                if (v < 0) v = 0; if (v > 255) v = 255;
                img->data[idx+i] = (uint8_t)v;
            }
        }
    }
}