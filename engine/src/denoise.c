/* denoise.c — see denoise.h. GPLv2. Part of Silver Lantern. */
#include "denoise.h"
#include "image.h"
#include "color.h"
#include <stdlib.h>
#include <string.h>

static int med5(int a, int b, int c, int d, int e) {
    /* median of 5 via partial sort */
    int v[5] = {a,b,c,d,e}, i, j, t;
    for (i = 0; i < 5; i++) for (j = i+1; j < 5; j++)
        if (v[j] < v[i]) { t = v[i]; v[i] = v[j]; v[j] = t; }
    return v[2];
}

void sl_denoise_hotpixel(sl_image *img, int thresh) {
    int x, y, ch, w = img->w, h = img->h;
    size_t rb = (size_t)w * 3;
    uint8_t *prev, *cur, *next;
    if (w < 3 || h < 3) return;
    prev = (uint8_t *)malloc(rb); cur = (uint8_t *)malloc(rb); next = (uint8_t *)malloc(rb);
    if (!prev || !cur || !next) { free(prev); free(cur); free(next); return; }
    memcpy(prev, img->data, rb);
    memcpy(cur, img->data + rb, rb);          /* row 1: the loop's first centre */
    memcpy(next, img->data + 2u * rb, rb);    /* row 2 (h >= 3 here) */
    for (y = 1; y < h - 1; y++) {
        for (x = 1; x < w - 1; x++) {
            int i = (y * w + x) * 3;
            for (ch = 0; ch < 3; ch++) {
                int c  = cur[x*3 + ch];
                int up = prev[x*3 + ch];
                int dn = next[x*3 + ch];
                int lf = cur[(x-1)*3 + ch];
                int rt = cur[(x+1)*3 + ch];
                int m  = med5(c, up, dn, lf, rt);
                if (abs(c - m) > thresh)
                    img->data[i + ch] = (uint8_t)m;
            }
        }
        /* slide */
        { uint8_t *t = prev; prev = cur; cur = next; next = t; }
        {
            int ny = y + 2;
            if (ny >= h) ny = h - 1;
            memcpy(next, img->data + (size_t)ny * rb, rb);
        }
    }
    free(prev); free(cur); free(next);
}

/* R-Y and B-Y span -255..255, so chroma is stored with a 256 bias in 16 bits
   (an 8-bit +128 clamp clipped saturated colours). */
#define CHROMA_BIAS 256

/* Same kernel as sl_box_blur_plane (grain.c) but on 16-bit planes. Values are
   never negative here, so integer division matches that kernel. */
static void blur_u16_plane(uint16_t *p, uint16_t *tmp, int w, int h, int r) {
    int x, y, i, sum, win = 2 * r + 1;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            sum = 0;
            for (i = -r; i <= r; i++) sum += p[y*w + iclamp(x + i, 0, w - 1)];
            tmp[y*w + x] = (uint16_t)(sum / win);
        }
    for (x = 0; x < w; x++)
        for (y = 0; y < h; y++) {
            sum = 0;
            for (i = -r; i <= r; i++) sum += tmp[iclamp(y + i, 0, h - 1)*w + x];
            p[y*w + x] = (uint16_t)(sum / win);
        }
}

/* work in Y / (R-Y) / (B-Y); blur the chroma planes only. */
void sl_denoise_chroma(sl_image *img, fx_t strength) {
    int i, n = img->w * img->h, radius;
    uint16_t *cr, *cb, *tmp;
    uint8_t *y;
    if (strength <= 0) return;
    radius = 1 + fx_to_int(fx_mul(strength, fx_from_int(3)));  /* 1..4 */
    y   = (uint8_t *)malloc((size_t)n);
    cr  = (uint16_t *)malloc((size_t)n * sizeof(uint16_t));
    cb  = (uint16_t *)malloc((size_t)n * sizeof(uint16_t));
    tmp = (uint16_t *)malloc((size_t)n * sizeof(uint16_t));
    if (!y || !cr || !cb || !tmp) { free(y); free(cr); free(cb); free(tmp); return; }
    for (i = 0; i < n; i++) {
        int R = img->data[3*i], G = img->data[3*i+1], B = img->data[3*i+2];
        int Y = (R*77 + G*150 + B*29) >> 8;
        y[i]  = (uint8_t)Y;
        cr[i] = (uint16_t)(R - Y + CHROMA_BIAS);
        cb[i] = (uint16_t)(B - Y + CHROMA_BIAS);
    }
    blur_u16_plane(cr, tmp, img->w, img->h, radius);
    blur_u16_plane(cb, tmp, img->w, img->h, radius);
    for (i = 0; i < n; i++) {
        int Y = y[i];
        int R = Y + ((int)cr[i] - CHROMA_BIAS);
        int B = Y + ((int)cb[i] - CHROMA_BIAS);
        int G = (int)((256 * Y - 77 * R - 29 * B) / 150); /* invert luma eq */
        /* blend toward denoised by strength */
        int R0 = img->data[3*i], G0 = img->data[3*i+1], B0 = img->data[3*i+2];
        img->data[3*i+0] = (uint8_t)iclamp(R0 + fx_to_int(fx_mul(strength, fx_from_int(iclamp(R,0,255)-R0))), 0, 255);
        img->data[3*i+1] = (uint8_t)iclamp(G0 + fx_to_int(fx_mul(strength, fx_from_int(iclamp(G,0,255)-G0))), 0, 255);
        img->data[3*i+2] = (uint8_t)iclamp(B0 + fx_to_int(fx_mul(strength, fx_from_int(iclamp(B,0,255)-B0))), 0, 255);
    }
    free(y); free(cr); free(cb); free(tmp);
}

void sl_denoise_luma(sl_image *img, fx_t strength, int edge) {
    int x, y, ch, w = img->w, h = img->h;
    size_t rb = (size_t)w * 3;
    uint8_t *prev, *cur, *next;
    if (strength <= 0 || w < 1 || h < 1) return;
    prev = (uint8_t *)malloc(rb); cur = (uint8_t *)malloc(rb); next = (uint8_t *)malloc(rb);
    if (!prev || !cur || !next) { free(prev); free(cur); free(next); return; }
    memcpy(prev, img->data, rb);
    memcpy(cur, img->data, rb);
    if (h > 1) memcpy(next, img->data + rb, rb); else memcpy(next, img->data, rb);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            int idx = (y * w + x) * 3;
            uint8_t *rows[3] = { prev, cur, next };
            int cl = (cur[x*3]*77 + cur[x*3+1]*150 + cur[x*3+2]*29) >> 8;
            for (ch = 0; ch < 3; ch++) {
                int sum = 0, cnt = 0, c = cur[x*3 + ch];
                int j, i;
                for (j = -1; j <= 1; j++) for (i = -1; i <= 1; i++) {
                    int xx = iclamp(x + i, 0, w - 1);
                    int rowi = j < 0 ? 0 : (j == 0 ? 1 : 2);
                    uint8_t *row = rows[rowi];
                    int nl = (row[xx*3]*77 + row[xx*3+1]*150 + row[xx*3+2]*29) >> 8;
                    if (abs(nl - cl) <= edge) { sum += row[xx*3 + ch]; cnt++; }
                }
                if (cnt > 0) {
                    int avg = sum / cnt;
                    img->data[idx+ch] = (uint8_t)iclamp(
                        c + fx_to_int(fx_mul(strength, fx_from_int(avg - c))), 0, 255);
                }
            }
        }
        /* slide */
        { uint8_t *t = prev; prev = cur; cur = next; next = t; }
        {
            int ny = y + 2;
            if (ny >= h) ny = h - 1;
            memcpy(next, img->data + (size_t)ny * rb, rb);
        }
    }
    free(prev); free(cur); free(next);
}

void sl_denoise_fpn(sl_image *img, fx_t strength) {
    int x, y, w = img->w, h = img->h, ch;
    if (strength <= 0 || !img) return;
    /* estimate per-column mean for each channel, subtract deviation */
    for (ch = 0; ch < 3; ch++) {
        int colmean[4096]; /* enough for up to 4096 width */
        int k;
        if (w > 4096) return;
        for (x = 0; x < w; x++) {
            long s = 0;
            for (y = 0; y < h; y++) s += img->data[(y*w+x)*3+ch];
            colmean[x] = (int)(s / (h > 0 ? h : 1));
        }
        {
            long gsum = 0;
            for (x = 0; x < w; x++) gsum += colmean[x];
            {
                int gmean = (int)(gsum / (w > 0 ? w : 1));
                for (x = 0; x < w; x++) {
                    int dev = colmean[x] - gmean;
                    int adj = (int)(dev * strength / FX_ONE);
                    for (y = 0; y < h; y++) {
                        int idx = (y*w+x)*3+ch;
                        int v = img->data[idx] - adj;
                        if (v < 0) v = 0;
                        if (v > 255) v = 255;
                        img->data[idx] = (uint8_t)v;
                    }
                }
            }
        }
        (void)k;
    }
}

void sl_denoise_banding(sl_image *img, fx_t strength) {
    int x, y, w = img->w, h = img->h, ch;
    if (strength <= 0 || !img) return;
    /* horizontal banding: per-row mean deviation */
    for (ch = 0; ch < 3; ch++) {
        int rowmean;
        long long gsum = 0;
        /* compute global mean */
        {
            long long s = 0;
            for (y = 0; y < h; y++) for (x = 0; x < w; x++) s += img->data[(y*w+x)*3+ch];
            gsum = s / (w*h > 0 ? w*h : 1);
        }
        for (y = 0; y < h; y++) {
            long s = 0;
            for (x = 0; x < w; x++) s += img->data[(y*w+x)*3+ch];
            rowmean = (int)(s / (w > 0 ? w : 1));
            {
                int dev = rowmean - (int)gsum;
                int adj = (int)(dev * strength / FX_ONE);
                for (x = 0; x < w; x++) {
                    int idx = (y*w+x)*3+ch;
                    int v = img->data[idx] - adj;
                    if (v < 0) v = 0;
                    if (v > 255) v = 255;
                    img->data[idx] = (uint8_t)v;
                }
            }
        }
    }
}

void sl_denoise_sharpen(sl_image *img, fx_t amount, int edge) {
    int x, y, w = img->w, h = img->h, ch;
    uint8_t *src;
    if (amount <= 0 || !img) return;
    src = (uint8_t *)malloc((size_t)w*h*3);
    if (!src) return;
    memcpy(src, img->data, (size_t)w*h*3);
    for (y = 1; y < h-1; y++) {
        for (x = 1; x < w-1; x++) {
            for (ch = 0; ch < 3; ch++) {
                int idx = (y*w+x)*3+ch;
                int c = src[idx];
                int lap = 4*c - src[idx-3] - src[idx+3] - src[idx-w*3] - src[idx+w*3];
                /* edge gate: only sharpen where neighbour luma close */
                {
                    int cl = (src[idx]*77 + src[idx+1]*150 + src[idx+2]*29) >> 8;
                    int nl = (src[idx-w*3]*77 + src[idx-w*3+1]*150 + src[idx-w*3+2]*29) >> 8;
                    if (abs(nl - cl) <= edge) {
                        int v = c + (int)(lap * amount / (FX_ONE * 4));
                        if (v < 0) v = 0;
                        if (v > 255) v = 255;
                        img->data[idx] = (uint8_t)v;
                    }
                }
            }
        }
    }
    free(src);
}

void sl_denoise_apply_ex(sl_image *img, const sl_profile_t *p, int iso) {
    int push = iso > 100 ? (iso / 100) : 1; /* crude effective push */
    fx_t strength = p ? p->luma_nr : 0;
    if (push > 1) {
        fx_t extra = fx_from_num_den(push - 1, 4);
        if (extra > FX_HALF) extra = FX_HALF;
        strength = fx_clamp01(strength + extra);
    }
    sl_denoise_hotpixel(img, 48);
    sl_denoise_fpn(img, fx_mul(strength, FX_HALF));
    sl_denoise_banding(img, fx_mul(strength, FX_HALF));
    if (p && p->chroma_nr > 0) sl_denoise_chroma(img, p->chroma_nr);
    if (strength > 0) sl_denoise_luma(img, strength, 24);
    if (push > 2) sl_denoise_sharpen(img, fx_mul(strength, FX_HALF), 24);
}

void sl_denoise_apply(sl_image *img, const sl_profile_t *p) {
    sl_denoise_hotpixel(img, 48);
    if (p->chroma_nr > 0) sl_denoise_chroma(img, p->chroma_nr);
    if (p->luma_nr   > 0) sl_denoise_luma(img, p->luma_nr, 24);
}
