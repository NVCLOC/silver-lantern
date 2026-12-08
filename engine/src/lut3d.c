/* lut3d.c — see lut3d.h. GPLv2. Part of Silver Lantern. */
#include "lut3d.h"
#ifndef SL_ENGINE_NO_HOST_IO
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
    size_t n;
    unsigned char hdr[4];
    if (!l || !path) return -1;
    f = fopen(path, "wb");
    if (!f) return -1;
    hdr[0] = (unsigned char)(l->n & 0xFF);
    hdr[1] = (unsigned char)((l->n >> 8) & 0xFF);
    hdr[2] = hdr[3] = 0;
    n = (size_t)l->n * l->n * l->n * 3;
    if (fwrite("SL3D", 1, 4, f) != 4 || fwrite(hdr, 1, 4, f) != 4 || fwrite(l->data, 1, n, f) != n) {
        fclose(f);
        return -1;
    }
    return fclose(f) == 0 ? 0 : -1;  /* fclose reports the flush of buffered data */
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

void sl_lut3d_apply_image(const sl_lut3d_t *l, sl_image *img) {
    sl_lut3d_rows rows;
    if (!l || !img || sl_lut3d_prepare_rows(&rows, l->data, (unsigned)l->n) != 0) return;
    for (int y = 0; y < img->h; ++y)
        sl_lut3d_apply_row(&rows, img->data + (size_t)y * img->w * 3u, (size_t)img->w);
}
#endif

int sl_lut3d_prepare_rows(sl_lut3d_rows *rows, const uint8_t *data, unsigned n) {
    if (!rows || !data || n < 2 || n > 65) return -1;
    rows->data = data;
    rows->step[0] = n * n * 3u;
    rows->step[1] = n * 3u;
    rows->step[2] = 3u;
    for (unsigned i = 0; i < 256; ++i) {
        unsigned pos = i * (n - 1u), cell = pos / 255u;
        if (cell == n - 1u) --cell;
        rows->weight[i] = (uint8_t)(pos - cell * 255u);
        for (unsigned c = 0; c < 3; ++c)
            rows->offset[c][i] = cell * rows->step[c];
    }
    return 0;
}

void sl_lut3d_apply_row(const sl_lut3d_rows *rows, uint8_t *rgb, size_t pixels) {
    unsigned rs = rows->step[0], gs = rows->step[1], bs = rows->step[2];
    while (pixels--) {
        unsigned r = rgb[0], g = rgb[1], b = rgb[2];
        unsigned dr = rows->weight[r], dg = rows->weight[g], db = rows->weight[b];
        const uint8_t *v0 = rows->data + rows->offset[0][r] + rows->offset[1][g] + rows->offset[2][b];
        const uint8_t *v1, *v2, *v3 = v0 + rs + gs + bs;
        unsigned first, second, third;
        if (dr >= dg) {
            if (dg >= db) {
                v1 = v0 + rs; v2 = v1 + gs;
                first = dr; second = dg; third = db;
            } else if (dr >= db) {
                v1 = v0 + rs; v2 = v1 + bs;
                first = dr; second = db; third = dg;
            } else {
                v1 = v0 + bs; v2 = v1 + rs;
                first = db; second = dr; third = dg;
            }
        } else if (dr >= db) {
            v1 = v0 + gs; v2 = v1 + rs;
            first = dg; second = dr; third = db;
        } else if (dg >= db) {
            v1 = v0 + gs; v2 = v1 + bs;
            first = dg; second = db; third = dr;
        } else {
            v1 = v0 + bs; v2 = v1 + gs;
            first = db; second = dg; third = dr;
        }
        unsigned a = 255u - first, c = second - third;
        unsigned d = first - second;
        for (unsigned ch = 0; ch < 3; ++ch) {
            unsigned v = a * v0[ch] + d * v1[ch] + c * v2[ch] + third * v3[ch];
            /* Exact floor(v / 255) for the weighted byte range 0..65025. */
            rgb[ch] = (uint8_t)((v + 1u + (v >> 8)) >> 8);
        }
        rgb += 3;
    }
}
