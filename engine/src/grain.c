/* grain.c — see grain.h. GPLv2. Part of Silver Lantern. */
#include "grain.h"
#include "image.h"
#include "color.h"
#include "spatial_fast.h"
#include <stdlib.h>
#include <string.h>

const uint8_t sl_hal_mask_lut[256] = {
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  4,  9, 13, 18, 23, 27, 32,
     37, 41, 46, 51, 55, 60, 64, 69, 74, 78, 83, 88, 92, 97,102,106,
    111,115,120,125,129,134,139,143,148,153,157,162,166,171,176,180,
    185,190,194,199,204,208,213,217,222,227,231,236,241,245,250,255
};

const uint8_t sl_blm_mask_lut[256] = {
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
      0,  0,  0,  0,  0,  3,  6, 10, 13, 17, 20, 23, 27, 30, 34, 37,
     40, 44, 47, 51, 54, 57, 61, 64, 68, 71, 74, 78, 81, 85, 88, 91,
     95, 98,102,105,108,112,115,119,122,125,129,132,136,139,142,146,
    149,153,156,159,163,166,170,173,176,180,183,187,190,193,197,200,
    204,207,210,214,217,221,224,227,231,234,238,241,244,248,251,255
};

void sl_box_blur_plane(uint8_t *plane, int w, int h, int radius) {
    int x, y, k, win;
    if (radius < 1 || w < 1 || h < 1) return;
    win = 2 * radius + 1;

    if (radius <= 127) {
        size_t col_bytes = (size_t)w * sizeof(uint16_t);
        size_t plane_bytes = (size_t)w * (size_t)h;
        uint8_t *mem = (uint8_t *)malloc(col_bytes + plane_bytes);
        uint16_t *col_sum;
        uint8_t *tmp;
        uint32_t inv_win;
        if (!mem) return;
        col_sum = (uint16_t *)mem;
        tmp = mem + col_bytes;
        inv_win = sl_inv_win24(win);

        /* horizontal pass */
        for (y = 0; y < h; y++) {
            size_t off = (size_t)y * (size_t)w;
            sl_hblur_plain(plane + off, tmp + off, w, radius, inv_win);
        }

        /* vertical pass: row-major sliding window */
        for (x = 0; x < w; x++) {
            col_sum[x] = (uint16_t)((uint32_t)(radius + 1) * (uint32_t)tmp[x]);
        }
        for (k = 1; k <= radius; k++) {
            const uint8_t *rk = tmp + (size_t)(k < h ? k : h - 1) * (size_t)w;
            for (x = 0; x < w; x++) col_sum[x] = (uint16_t)(col_sum[x] + rk[x]);
        }
        for (y = 0; y < h - 1; y++) {
            uint8_t *dst = plane + (size_t)y * (size_t)w;
            int y_add = y + 1 + radius;
            int y_sub = y - radius;
            const uint8_t *add_row = tmp + (size_t)(y_add < h ? y_add : h - 1) * (size_t)w;
            const uint8_t *sub_row = tmp + (size_t)(y_sub > 0 ? y_sub : 0) * (size_t)w;
            for (x = 0; x < w; x++) {
                uint32_t s = col_sum[x];
                dst[x] = (uint8_t)((s * inv_win) >> 24);
                col_sum[x] = (uint16_t)(s + add_row[x] - sub_row[x]);
            }
        }
        {
            uint8_t *dst = plane + (size_t)(h - 1) * (size_t)w;
            for (x = 0; x < w; x++) {
                dst[x] = (uint8_t)(((uint32_t)col_sum[x] * inv_win) >> 24);
            }
        }
        free(mem);
    } else {
        /* Large radius (>127) O(w*h) sliding-window fallback using 32-bit sums */
        size_t col_bytes = (size_t)w * sizeof(uint32_t);
        size_t plane_bytes = (size_t)w * (size_t)h;
        uint8_t *mem = (uint8_t *)malloc(col_bytes + plane_bytes);
        uint32_t *col_sum;
        uint8_t *tmp;
        if (!mem) return;
        col_sum = (uint32_t *)mem;
        tmp = mem + col_bytes;

        for (y = 0; y < h; y++) {
            const uint8_t *row = plane + (size_t)y * (size_t)w;
            uint8_t *dst = tmp + (size_t)y * (size_t)w;
            uint32_t sum = (uint32_t)(radius + 1) * (uint32_t)row[0];
            if (radius < w) {
                for (k = 1; k <= radius; k++) sum += row[k];
            } else {
                for (k = 1; k < w; k++) sum += row[k];
                sum += (uint32_t)(radius - (w - 1)) * (uint32_t)row[w - 1];
            }
            dst[0] = (uint8_t)(sum / (uint32_t)win);
            for (x = 1; x < w; x++) {
                int xr = x + radius;
                int xl = x - radius - 1;
                sum += (uint32_t)row[xr < w ? xr : w - 1]
                     - (uint32_t)row[xl > 0 ? xl : 0];
                dst[x] = (uint8_t)(sum / (uint32_t)win);
            }
        }
        for (x = 0; x < w; x++) {
            col_sum[x] = (uint32_t)(radius + 1) * (uint32_t)tmp[x];
        }
        for (k = 1; k <= radius; k++) {
            const uint8_t *rk = tmp + (size_t)(k < h ? k : h - 1) * (size_t)w;
            for (x = 0; x < w; x++) col_sum[x] += rk[x];
        }
        for (y = 0; y < h; y++) {
            uint8_t *dst = plane + (size_t)y * (size_t)w;
            for (x = 0; x < w; x++) dst[x] = (uint8_t)(col_sum[x] / (uint32_t)win);
            if (y + 1 < h) {
                int y_add = y + 1 + radius;
                int y_sub = y - radius;
                const uint8_t *add_row = tmp + (size_t)(y_add < h ? y_add : h - 1) * (size_t)w;
                const uint8_t *sub_row = tmp + (size_t)(y_sub > 0 ? y_sub : 0) * (size_t)w;
                for (x = 0; x < w; x++) col_sum[x] += (uint32_t)add_row[x] - (uint32_t)sub_row[x];
            }
        }
        free(mem);
    }
}

static void build_grain_scale_lut(uint16_t scale_lut[256], fx_t intensity) {
    uint32_t u_int = (uint32_t)intensity;
    int l;
    for (l = 0; l < 128; l++) {
        uint16_t sc = (uint16_t)((u_int * (uint32_t)(l << 1)) >> FX_SHIFT);
        scale_lut[l] = sc;
        scale_lut[255 - l] = sc;
    }
}

void sl_grain_apply(sl_image *img, const sl_profile_t *p, uint32_t seed) {
    int y, gs, w = img->w, h = img->h;
    fx_t intensity = p->grain_intensity;
    if (intensity <= 0 || w < 1 || h < 1) return;
    gs = fx_to_int(p->grain_size);
    if (gs < 1) gs = 1;

    if ((uint32_t)intensity <= (uint32_t)(2 * FX_ONE) && (int64_t)w * (int64_t)h >= 256) {
        uint16_t scale_lut[256];
        build_grain_scale_lut(scale_lut, intensity);
        for (y = 0; y < h; y++) {
            sl_grain_row_lut(img->data + (size_t)y * (size_t)w * 3u, w, y, gs, seed, scale_lut, intensity);
        }
    } else {
        for (y = 0; y < h; y++) {
            sl_grain_row_fast(img->data + (size_t)y * (size_t)w * 3u, w, y, gs, intensity, seed);
        }
    }
}

static void apply_colsum_row(uint8_t *rgb, const uint16_t *col_sum, int w,
                             int r, uint32_t inv_win, uint32_t min_col_sum,
                             fx_t intensity, const int32_t *add_lut, int mode, int nonneg) {
    int x;
    uint8_t *p = rgb;
#if SL_HAVE_X86_AVX2_DISPATCH
    if (nonneg && w >= 16 && __builtin_cpu_supports("avx2")) {
        sl_apply_colsum_nonneg_avx2(rgb, col_sum, w, r, inv_win, min_col_sum, (uint32_t)intensity, mode);
        return;
    }
#endif
    (void)r;
    (void)intensity;
    if (mode == 0) {
        if (nonneg) {
            for (x = 0; x < w; x++, p += 3) {
                uint32_t s = col_sum[x];
                if (s < min_col_sum) continue;
                {
                    int32_t add = add_lut[(s * inv_win) >> 24];
                    p[0] = sl_clamp_u8_hi((int32_t)p[0] + add);
                    p[1] = sl_clamp_u8_hi((int32_t)p[1] + (add >> 2));
                }
            }
        } else {
            for (x = 0; x < w; x++, p += 3) {
                uint32_t s = col_sum[x];
                int32_t add = add_lut[(s * inv_win) >> 24];
                if (add == 0) continue;
                p[0] = sl_clamp_u8((int32_t)p[0] + add);
                p[1] = sl_clamp_u8((int32_t)p[1] + (add >> 2));
            }
        }
    } else {
        if (nonneg) {
            for (x = 0; x < w; x++, p += 3) {
                uint32_t s = col_sum[x];
                if (s < min_col_sum) continue;
                {
                    int32_t add = add_lut[(s * inv_win) >> 24];
                    p[0] = sl_clamp_u8_hi((int32_t)p[0] + add);
                    p[1] = sl_clamp_u8_hi((int32_t)p[1] + add);
                    p[2] = sl_clamp_u8_hi((int32_t)p[2] + add);
                }
            }
        } else {
            for (x = 0; x < w; x++, p += 3) {
                uint32_t s = col_sum[x];
                int32_t add = add_lut[(s * inv_win) >> 24];
                if (add == 0) continue;
                p[0] = sl_clamp_u8((int32_t)p[0] + add);
                p[1] = sl_clamp_u8((int32_t)p[1] + add);
                p[2] = sl_clamp_u8((int32_t)p[2] + add);
            }
        }
    }
}

/* L1-resident single-pass spatial glow (mode 0 = halation, mode 1 = bloom).
 * Optionally fuses grain onto each finished output row while it is hot in cache. */
static void spatial_glow_pass(sl_image *img, int radius, fx_t intensity, int mode,
                              const sl_profile_t *grain_p, uint32_t seed) {
    int w = img->w, h = img->h;
    int x, y, win, hm_cap;
    int32_t add_lut[256];
    int nonneg = (intensity > 0 && intensity <= 8388607);
    uint32_t min_col_sum = 0;
    int min_m = 256;
    int do_grain = (grain_p != NULL && grain_p->grain_intensity > 0);
    int grain_gs = 1;
    uint16_t grain_lut[256];
    int use_grain_lut = 0;

    if (w < 1 || h < 1) return;
    if (radius < 1) radius = 1;
    win = 2 * radius + 1;
    hm_cap = win;

    for (x = 0; x < 256; x++) {
        add_lut[x] = fx_to_int(fx_mul(intensity, fx_from_int(x)));
        if (nonneg && min_m == 256 && add_lut[x] != 0) min_m = x;
    }
    if (nonneg) {
        if (min_m == 256) {
            if (do_grain) sl_grain_apply(img, grain_p, seed);
            return;
        }
        min_col_sum = (uint32_t)min_m * (uint32_t)win;
    }

    if (do_grain) {
        grain_gs = fx_to_int(grain_p->grain_size);
        if (grain_gs < 1) grain_gs = 1;
        if ((uint32_t)grain_p->grain_intensity <= (uint32_t)(2 * FX_ONE) &&
            (int64_t)w * (int64_t)h >= 256) {
            build_grain_scale_lut(grain_lut, grain_p->grain_intensity);
            use_grain_lut = 1;
        }
    }

    if (radius <= 127) {
        size_t col_bytes = (size_t)w * sizeof(uint16_t);
        size_t ring_bytes = (size_t)hm_cap * (size_t)w;
        size_t scratch_bytes = (size_t)w;
        uint8_t *mem = (uint8_t *)malloc(col_bytes + ring_bytes + scratch_bytes);
        uint16_t *col_sum;
        uint8_t *hm_ring, *hm_scratch;
        uint32_t inv_win;
        int prime_end, leave_slot = 0, last_slot = 0;

        if (!mem) {
            if (do_grain) sl_grain_apply(img, grain_p, seed);
            return;
        }
        col_sum = (uint16_t *)mem;
        hm_ring = mem + col_bytes;
        hm_scratch = hm_ring + ring_bytes;
        inv_win = sl_inv_win24(win);

        /* Prime rows 0 .. min(radius, h - 1) */
        if (sl_mask_row_fast(img->data, hm_scratch, w, mode)) {
            sl_hblur_init_col(hm_scratch, hm_ring, col_sum, w, radius, inv_win);
        } else {
            memset(hm_ring, 0, (size_t)w);
            memset(col_sum, 0, col_bytes);
        }
        prime_end = radius < h ? radius : h - 1;
        for (y = 1; y <= prime_end; y++) {
            uint8_t *hm_dst = hm_ring + (size_t)y * (size_t)w;
            if (sl_mask_row_fast(img->data + (size_t)y * (size_t)w * 3u, hm_scratch, w, mode)) {
                sl_hblur_add_col(hm_scratch, hm_dst, col_sum, w, radius, inv_win);
            } else {
                memset(hm_dst, 0, (size_t)w);
            }
        }
        last_slot = prime_end;
        if (h <= radius) {
            const uint8_t *last_hm = hm_ring + (size_t)(h - 1) * (size_t)w;
            uint32_t rep = (uint32_t)(radius + 1 - h);
            for (x = 0; x < w; x++) {
                col_sum[x] = (uint16_t)(col_sum[x] + rep * last_hm[x]);
            }
        }

        /* Process output rows y = 0 .. h - 1 */
        for (y = 0; y < h; y++) {
            uint8_t *out_row = img->data + (size_t)y * (size_t)w * 3u;
            apply_colsum_row(out_row, col_sum, w, radius, inv_win, min_col_sum, intensity, add_lut, mode, nonneg);
            if (do_grain) {
                if (use_grain_lut) {
                    sl_grain_row_lut(out_row, w, y, grain_gs, seed, grain_lut, grain_p->grain_intensity);
                } else {
                    sl_grain_row_fast(out_row, w, y, grain_gs, grain_p->grain_intensity, seed);
                }
            }
            if (y + 1 == h) break;

            {
                int y_in = y + 1 + radius;
                if (y_in < h) {
                    const uint8_t *in_row = img->data + (size_t)y_in * (size_t)w * 3u;
                    uint8_t any = sl_mask_row_fast(in_row, hm_scratch, w, mode);
                    if (y < radius) {
                        uint8_t *hm_dst = hm_ring + (size_t)y_in * (size_t)w;
                        const uint8_t *hm_leave = hm_ring;
                        if (any) {
                            sl_hblur_upd_col(hm_scratch, hm_dst, hm_leave, col_sum, w, radius, inv_win);
                        } else {
                            memset(hm_dst, 0, (size_t)w);
                            for (x = 0; x < w; x++) col_sum[x] = (uint16_t)(col_sum[x] - hm_leave[x]);
                        }
                        last_slot = y_in;
                    } else {
                        uint8_t *hm_slot = hm_ring + (size_t)leave_slot * (size_t)w;
                        if (any) {
                            sl_hblur_repl_col(hm_scratch, hm_slot, col_sum, w, radius, inv_win);
                        } else {
                            for (x = 0; x < w; x++) {
                                col_sum[x] = (uint16_t)(col_sum[x] - hm_slot[x]);
                                hm_slot[x] = 0;
                            }
                        }
                        last_slot = leave_slot;
                        if (++leave_slot == hm_cap) leave_slot = 0;
                    }
                } else {
                    const uint8_t *hm_enter = hm_ring + (size_t)last_slot * (size_t)w;
                    const uint8_t *hm_leave = hm_ring + (size_t)leave_slot * (size_t)w;
                    if (last_slot != leave_slot) {
                        for (x = 0; x < w; x++) {
                            col_sum[x] = (uint16_t)(col_sum[x] + hm_enter[x] - hm_leave[x]);
                        }
                    }
                    if (y >= radius) {
                        if (++leave_slot == hm_cap) leave_slot = 0;
                    }
                }
            }
        }
        free(mem);
    } else {
        /* Large radius (>127) fallback using sl_box_blur_plane */
        size_t n = (size_t)w * (size_t)h;
        uint8_t *mask = (uint8_t *)malloc(n);
        if (mask) {
            for (y = 0; y < h; y++) {
                sl_mask_row_fast(img->data + (size_t)y * (size_t)w * 3u,
                                 mask + (size_t)y * (size_t)w, w, mode);
            }
            sl_box_blur_plane(mask, w, h, radius);
            for (y = 0; y < h; y++) {
                uint8_t *p = img->data + (size_t)y * (size_t)w * 3u;
                const uint8_t *m = mask + (size_t)y * (size_t)w;
                for (x = 0; x < w; x++, p += 3) {
                    int32_t add = add_lut[m[x]];
                    if (add == 0) continue;
                    if (mode == 0) {
                        p[0] = sl_clamp_u8((int32_t)p[0] + add);
                        p[1] = sl_clamp_u8((int32_t)p[1] + (add >> 2));
                    } else {
                        p[0] = sl_clamp_u8((int32_t)p[0] + add);
                        p[1] = sl_clamp_u8((int32_t)p[1] + add);
                        p[2] = sl_clamp_u8((int32_t)p[2] + add);
                    }
                }
            }
            free(mask);
        }
        if (do_grain) sl_grain_apply(img, grain_p, seed);
    }
}

void sl_grain_halation(sl_image *img, const sl_profile_t *p) {
    fx_t hal = p->halation_intensity, blm = p->bloom;
    if (hal <= 0 && blm <= 0) return;
    if (hal > 0) {
        int r = fx_to_int(p->halation_radius);
        if (r < 1) r = 1;
        spatial_glow_pass(img, r, hal, 0, NULL, 0u);
    }
    if (blm > 0) {
        spatial_glow_pass(img, 4, blm, 1, NULL, 0u);
    }
}

void sl_grain_halation_and_apply(sl_image *img, const sl_profile_t *p, uint32_t seed) {
    fx_t hal = p->halation_intensity, blm = p->bloom;
    if (hal > 0 && blm > 0) {
        int r = fx_to_int(p->halation_radius);
        if (r < 1) r = 1;
        spatial_glow_pass(img, r, hal, 0, NULL, 0u);
        spatial_glow_pass(img, 4, blm, 1, p, seed);
    } else if (hal > 0) {
        int r = fx_to_int(p->halation_radius);
        if (r < 1) r = 1;
        spatial_glow_pass(img, r, hal, 0, p, seed);
    } else if (blm > 0) {
        spatial_glow_pass(img, 4, blm, 1, p, seed);
    } else {
        sl_grain_apply(img, p, seed);
    }
}
