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
    uint8_t *src = (uint8_t *)malloc((size_t)w * h * 3);
    if (!src) return;
    memcpy(src, img->data, (size_t)w * h * 3);
    for (y = 1; y < h - 1; y++) {
        for (x = 1; x < w - 1; x++) {
            int i = (y * w + x) * 3;
            for (ch = 0; ch < 3; ch++) {
                int c  = src[i + ch];
                int up = src[((y-1)*w + x)*3 + ch];
                int dn = src[((y+1)*w + x)*3 + ch];
                int lf = src[(y*w + x-1)*3 + ch];
                int rt = src[(y*w + x+1)*3 + ch];
                int m  = med5(c, up, dn, lf, rt);
                if (abs(c - m) > thresh)
                    img->data[i + ch] = (uint8_t)m;  /* spike -> neighbour median */
            }
        }
    }
    free(src);
}

/* work in Y / (R-Y) / (B-Y); blur the chroma planes only. */
void sl_denoise_chroma(sl_image *img, fx_t strength) {
    int i, n = img->w * img->h, radius;
    uint8_t *cr, *cb, *y;
    if (strength <= 0) return;
    radius = 1 + fx_to_int(fx_mul(strength, fx_from_int(3)));  /* 1..4 */
    y  = (uint8_t *)malloc((size_t)n);
    cr = (uint8_t *)malloc((size_t)n);
    cb = (uint8_t *)malloc((size_t)n);
    if (!y || !cr || !cb) { free(y); free(cr); free(cb); return; }
    for (i = 0; i < n; i++) {
        int R = img->data[3*i], G = img->data[3*i+1], B = img->data[3*i+2];
        int Y = (R*77 + G*150 + B*29) >> 8;
        y[i]  = (uint8_t)Y;
        cr[i] = (uint8_t)iclamp(R - Y + 128, 0, 255);
        cb[i] = (uint8_t)iclamp(B - Y + 128, 0, 255);
    }
    { extern void sl_box_blur_plane(uint8_t*,int,int,int);
      sl_box_blur_plane(cr, img->w, img->h, radius);
      sl_box_blur_plane(cb, img->w, img->h, radius); }
    for (i = 0; i < n; i++) {
        int Y = y[i];
        int R = Y + (cr[i] - 128);
        int B = Y + (cb[i] - 128);
        int G = (int)((Y - ( (77*R + 29*B) >> 8 )) * 256 / 150); /* invert luma eq */
        /* blend toward denoised by strength */
        int R0 = img->data[3*i], G0 = img->data[3*i+1], B0 = img->data[3*i+2];
        img->data[3*i+0] = (uint8_t)iclamp(R0 + fx_to_int(fx_mul(strength, fx_from_int(iclamp(R,0,255)-R0))), 0, 255);
        img->data[3*i+1] = (uint8_t)iclamp(G0 + fx_to_int(fx_mul(strength, fx_from_int(iclamp(G,0,255)-G0))), 0, 255);
        img->data[3*i+2] = (uint8_t)iclamp(B0 + fx_to_int(fx_mul(strength, fx_from_int(iclamp(B,0,255)-B0))), 0, 255);
    }
    free(y); free(cr); free(cb);
}

void sl_denoise_luma(sl_image *img, fx_t strength, int edge) {
    int x, y, ch, w = img->w, h = img->h, i, j;
    uint8_t *src;
    if (strength <= 0) return;
    src = (uint8_t *)malloc((size_t)w * h * 3);
    if (!src) return;
    memcpy(src, img->data, (size_t)w * h * 3);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            int idx = (y * w + x) * 3;
            int cl = (src[idx]*77 + src[idx+1]*150 + src[idx+2]*29) >> 8;
            for (ch = 0; ch < 3; ch++) {
                int sum = 0, cnt = 0, c = src[idx + ch];
                for (j = -1; j <= 1; j++) for (i = -1; i <= 1; i++) {
                    int xx = iclamp(x+i,0,w-1), yy = iclamp(y+j,0,h-1);
                    int nidx = (yy*w+xx)*3;
                    int nl = (src[nidx]*77 + src[nidx+1]*150 + src[nidx+2]*29) >> 8;
                    if (abs(nl - cl) <= edge) { sum += src[nidx+ch]; cnt++; }
                }
                if (cnt > 0) {
                    int avg = sum / cnt;
                    img->data[idx+ch] = (uint8_t)iclamp(
                        c + fx_to_int(fx_mul(strength, fx_from_int(avg - c))), 0, 255);
                }
            }
        }
    }
    free(src);
}

void sl_denoise_apply(sl_image *img, const sl_profile_t *p) {
    sl_denoise_hotpixel(img, 48);
    if (p->chroma_nr > 0) sl_denoise_chroma(img, p->chroma_nr);
    if (p->luma_nr   > 0) sl_denoise_luma(img, p->luma_nr, 24);
}
