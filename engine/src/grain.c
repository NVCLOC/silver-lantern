/* grain.c — see grain.h. GPLv2. Part of Silver Lantern. */
#include "grain.h"
#include "image.h"
#include "color.h"
#include <stdlib.h>
#include <string.h>

/* cheap, deterministic per-coordinate hash PRNG (no global state, camera-safe) */
static uint32_t hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16; return x;
}
/* signed noise in [-127,127] from (x,y,seed) */
static int noise_at(int x, int y, uint32_t seed) {
    uint32_t h = hash32((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ seed);
    return (int)(h & 0xFF) - 128;
}

void sl_box_blur_plane(uint8_t *plane, int w, int h, int radius) {
    int x, y, k, sum;
    uint64_t M;
    int s;
    uint8_t *tmp;
    int *acc;
    if (radius < 1 || w < 1 || h < 1) return;
    tmp = (uint8_t *)malloc((size_t)w * h);
    if (!tmp) return;
    acc = (int *)malloc((size_t)w * sizeof(int));
    if (!acc) { free(tmp); return; }
    /* exact division by win for every window sum 0..255*win */
    fx_divrec((uint32_t)(2 * radius + 1), (uint32_t)(255 * (2 * radius + 1)), &M, &s);
    /* horizontal: sliding window, O(w) per row instead of O(w*(2r+1)) */
    for (y = 0; y < h; y++) {
        uint8_t *row = plane + (size_t)y * w;
        uint8_t *out = tmp + (size_t)y * w;
        sum = 0;
        for (k = -radius; k <= radius; k++) sum += row[iclamp(k, 0, w - 1)];
        out[0] = (uint8_t)((sum * M) >> s);
        for (x = 1; x < w; x++) {
            sum -= row[iclamp(x - 1 - radius, 0, w - 1)];
            sum += row[iclamp(x + radius, 0, w - 1)];
            out[x] = (uint8_t)((sum * M) >> s);
        }
    }
    /* vertical: per-column accumulators slide down the image */
    for (x = 0; x < w; x++) {
        int a = 0;
        for (k = -radius; k <= radius; k++) a += tmp[(size_t)iclamp(k, 0, h - 1) * w + x];
        acc[x] = a;
    }
    for (y = 0; y < h; y++) {
        uint8_t *out = plane + (size_t)y * w;
        for (x = 0; x < w; x++) out[x] = (uint8_t)((acc[x] * M) >> s);
        if (y + 1 < h) {
            const uint8_t *add_row = tmp + (size_t)iclamp(y + 1 + radius, 0, h - 1) * w;
            const uint8_t *sub_row = tmp + (size_t)iclamp(y - radius, 0, h - 1) * w;
            for (x = 0; x < w; x++) acc[x] += add_row[x] - sub_row[x];
        }
    }
    free(acc);
    free(tmp);
}

void sl_grain_apply(sl_image *img, const sl_profile_t *p, uint32_t seed) {
    int i, x, y, xb, gs;
    uint8_t *px = img->data;
    fx_t intensity = p->grain_intensity;
    if (intensity <= 0) return;
    gs = fx_to_int(p->grain_size);
    if (gs < 1) gs = 1;
    for (y = 0; y < img->h; y++) {
        int yg = y / gs;
        /* one noise sample per grain cell: every pixel of a cell shares nz */
        for (xb = 0; xb < img->w; xb += gs) {
            int nz = noise_at(xb / gs, yg, seed);
            int xe = xb + gs < img->w ? xb + gs : img->w;
            for (x = xb; x < xe; x++) {
                i = y * img->w + x;
                /* luminance weight: grain peaks in midtones (tent on luma) */
                int l = (px[3*i]*77 + px[3*i+1]*150 + px[3*i+2]*29) >> 8;
                int wgt = 255 - abs(2 * l - 255);          /* 0 at ends, 255 mid */
                /* amount = intensity * wgt * nz, intensity Q16 */
                int amt = (int)(((int64_t)((intensity * wgt) >> 16) * nz) / 255);
                px[3*i+0] = (uint8_t)iclamp(px[3*i+0] + amt, 0, 255);
                px[3*i+1] = (uint8_t)iclamp(px[3*i+1] + amt, 0, 255);
                px[3*i+2] = (uint8_t)iclamp(px[3*i+2] + amt, 0, 255);
            }
        }
    }
}

void sl_grain_halation(sl_image *img, const sl_profile_t *p) {
    int i, n = img->w * img->h, r;
    uint8_t *mask;
    fx_t hal = p->halation_intensity, blm = p->bloom;
    uint8_t *px = img->data;
    if (hal <= 0 && blm <= 0) return;
    mask = (uint8_t *)malloc((size_t)n);
    if (!mask) return;

    /* HALATION: mask = red-weighted highlight energy, blurred, added back to R (and a little G). */
    if (hal > 0) {
        for (i = 0; i < n; i++) {
            int l = (px[3*i]*77 + px[3*i+1]*150 + px[3*i+2]*29) >> 8;
            mask[i] = (uint8_t)(l > 200 ? (l - 200) * 255 / 55 : 0);
        }
        r = fx_to_int(p->halation_radius); if (r < 1) r = 1;
        sl_box_blur_plane(mask, img->w, img->h, r);
        for (i = 0; i < n; i++) {
            int add = fx_to_int(fx_mul(hal, fx_from_int(mask[i])));
            px[3*i+0] = (uint8_t)iclamp(px[3*i+0] + add, 0, 255);        /* red glow */
            px[3*i+1] = (uint8_t)iclamp(px[3*i+1] + (add >> 2), 0, 255); /* faint green */
        }
    }
    /* BLOOM: blurred highlight energy added to all channels (soft glow). */
    if (blm > 0) {
        for (i = 0; i < n; i++) {
            int l = (px[3*i]*77 + px[3*i+1]*150 + px[3*i+2]*29) >> 8;
            mask[i] = (uint8_t)(l > 180 ? (l - 180) * 255 / 75 : 0);
        }
        sl_box_blur_plane(mask, img->w, img->h, 4);
        for (i = 0; i < n; i++) {
            int add = fx_to_int(fx_mul(blm, fx_from_int(mask[i])));
            px[3*i+0] = (uint8_t)iclamp(px[3*i+0] + add, 0, 255);
            px[3*i+1] = (uint8_t)iclamp(px[3*i+1] + add, 0, 255);
            px[3*i+2] = (uint8_t)iclamp(px[3*i+2] + add, 0, 255);
        }
    }
    free(mask);
}
