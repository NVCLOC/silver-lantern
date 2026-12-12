/* spatial_fast.h — shared integer-only hot helpers for spatial film effects
 * (box blur, halation/bloom mask & sliding window, grain).
 * Internal header included by grain.c and film.c. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_SPATIAL_FAST_H
#define SL_SPATIAL_FAST_H

#include <stdint.h>
#include <stddef.h>
#include "fixed.h"

#ifndef SL_HAVE_X86_AVX2_DISPATCH
#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>
#define SL_HAVE_X86_AVX2_DISPATCH 1
#else
#define SL_HAVE_X86_AVX2_DISPATCH 0
#endif
#elif SL_HAVE_X86_AVX2_DISPATCH
#include <immintrin.h>
#endif

#if defined(__arm__) && !defined(__thumb__) && defined(__ARM_FEATURE_DSP) && defined(__GNUC__)
#define SL_HAVE_ARMV5TE_DSP 1
static inline uint32_t sl_pack_s16(int32_t lo, int32_t hi) {
    return ((uint32_t)(uint16_t)(int16_t)lo) | ((uint32_t)(uint16_t)(int16_t)hi << 16);
}
static inline int32_t sl_smulwb(int32_t a, uint32_t b) {
    int32_t r;
    __asm__ ("smulwb %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
}
static inline int32_t sl_smulwt(int32_t a, uint32_t b) {
    int32_t r;
    __asm__ ("smulwt %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
}
#else
#define SL_HAVE_ARMV5TE_DSP 0
#endif

/* Exact precomputed highlight-energy masks:
 *   sl_hal_mask_lut[l] = (l > 200) ? (l - 200) * 255 / 55 : 0
 *   sl_blm_mask_lut[l] = (l > 180) ? (l - 180) * 255 / 75 : 0 */
extern const uint8_t sl_hal_mask_lut[256];
extern const uint8_t sl_blm_mask_lut[256];

/* Internal fused halation+bloom+grain helper defined in grain.c (used by sl_film_render_image). */
struct sl_image;
void sl_grain_halation_and_apply(struct sl_image *img, const sl_profile_t *p, uint32_t seed);

/* Exact multiplicative reciprocal for sum / win when 1 <= win <= 255 and
 * 0 <= sum <= 255 * win: ((uint32_t)sum * sl_inv_win24(win)) >> 24 == sum / win. */
static inline uint32_t sl_inv_win24(int win) {
    return ((1u << 24) + (uint32_t)win - 1u) / (uint32_t)win;
}

/* Branchless clamp to [0, 255]: compiles to cmov on x86 and movgt+bic on ARMv5TE. */
static inline uint8_t sl_clamp_u8(int32_t v) {
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

static inline uint8_t sl_clamp_u8_hi(int32_t v) {
    return (uint8_t)(v > 255 ? 255 : v);
}

#if SL_HAVE_X86_AVX2_DISPATCH
/* ---- AVX2 24-byte (8 RGB pixels) deinterleave / interleave helpers ---- */

__attribute__((target("avx2"), always_inline))
static inline void sl_avx2_load_rgb8_u8(const uint8_t *px,
                                        __m128i *r8, __m128i *g8, __m128i *b8) {
    const __m128i s_ra = _mm_setr_epi8(0, 3, 6, 9, 12, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i s_rb = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, 2, 5, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i s_ga = _mm_setr_epi8(1, 4, 7, 10, 13, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i s_gb = _mm_setr_epi8(-1, -1, -1, -1, -1, 0, 3, 6, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i s_ba = _mm_setr_epi8(2, 5, 8, 11, 14, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i s_bb = _mm_setr_epi8(-1, -1, -1, -1, -1, 1, 4, 7, -1, -1, -1, -1, -1, -1, -1, -1);
    __m128i a = _mm_loadu_si128((const __m128i *)px);
    __m128i b = _mm_loadl_epi64((const __m128i *)(px + 16));
    *r8 = _mm_or_si128(_mm_shuffle_epi8(a, s_ra), _mm_shuffle_epi8(b, s_rb));
    *g8 = _mm_or_si128(_mm_shuffle_epi8(a, s_ga), _mm_shuffle_epi8(b, s_gb));
    *b8 = _mm_or_si128(_mm_shuffle_epi8(a, s_ba), _mm_shuffle_epi8(b, s_bb));
}

__attribute__((target("avx2"), always_inline))
static inline __m128i sl_avx2_pack_u32x8_u8(__m256i v) {
    __m128i lo = _mm256_castsi256_si128(v);
    __m128i hi = _mm256_extracti128_si256(v, 1);
    __m128i p16 = _mm_packus_epi32(lo, hi);
    return _mm_packus_epi16(p16, p16);
}

__attribute__((target("avx2"), always_inline))
static inline void sl_avx2_store_rgb8_u8(uint8_t *px, __m128i r8, __m128i g8, __m128i b8) {
    const __m128i r_lo = _mm_setr_epi8(0, -1, -1, 1, -1, -1, 2, -1, -1, 3, -1, -1, 4, -1, -1, 5);
    const __m128i g_lo = _mm_setr_epi8(-1, 0, -1, -1, 1, -1, -1, 2, -1, -1, 3, -1, -1, 4, -1, -1);
    const __m128i b_lo = _mm_setr_epi8(-1, -1, 0, -1, -1, 1, -1, -1, 2, -1, -1, 3, -1, -1, 4, -1);
    const __m128i r_hi = _mm_setr_epi8(-1, -1, 6, -1, -1, 7, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i g_hi = _mm_setr_epi8(5, -1, -1, 6, -1, -1, 7, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i b_hi = _mm_setr_epi8(-1, 5, -1, -1, 6, -1, -1, 7, -1, -1, -1, -1, -1, -1, -1, -1);
    __m128i lo16 = _mm_or_si128(_mm_or_si128(_mm_shuffle_epi8(r8, r_lo),
                                             _mm_shuffle_epi8(g8, g_lo)),
                                _mm_shuffle_epi8(b8, b_lo));
    __m128i hi8  = _mm_or_si128(_mm_or_si128(_mm_shuffle_epi8(r8, r_hi),
                                             _mm_shuffle_epi8(g8, g_hi)),
                                _mm_shuffle_epi8(b8, b_hi));
    _mm_storeu_si128((__m128i *)px, lo16);
    _mm_storel_epi64((__m128i *)(px + 16), hi8);
}

__attribute__((target("avx2"), always_inline))
static inline void sl_avx2_store_bw8_u8(uint8_t *px, __m128i v8) {
    const __m128i m_lo = _mm_setr_epi8(0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4, 5);
    const __m128i m_hi = _mm_setr_epi8(5, 5, 6, 6, 6, 7, 7, 7, -1, -1, -1, -1, -1, -1, -1, -1);
    _mm_storeu_si128((__m128i *)px, _mm_shuffle_epi8(v8, m_lo));
    _mm_storel_epi64((__m128i *)(px + 16), _mm_shuffle_epi8(v8, m_hi));
}

/* 16-pixel AVX2 highlight mask using exact 16-bit integer reciprocals:
 *   mode 0 (halation): ((d * 1187) >> 8) == (d * 255) / 55 for all d in [0, 55]
 *   mode 1 (bloom):    ((d *  871) >> 8) == (d * 255) / 75 for all d in [0, 75] */
__attribute__((target("avx2")))
static uint8_t sl_mask_row_avx2(const uint8_t *rgb, uint8_t *mask, int w, int mode) {
    const __m256i v_77  = _mm256_set1_epi16(77);
    const __m256i v_150 = _mm256_set1_epi16(150);
    const __m256i v_29  = _mm256_set1_epi16(29);
    const __m256i v_thr = _mm256_set1_epi16(mode == 0 ? 200 : 180);
    const __m256i v_mul = _mm256_set1_epi16(mode == 0 ? 1187 : 871);
    const uint8_t *lut  = (mode == 0) ? sl_hal_mask_lut : sl_blm_mask_lut;
    __m256i v_any = _mm256_setzero_si256();
    uint32_t any = 0;
    int x = 0;

    for (; x + 16 <= w; x += 16, rgb += 48) {
        __m128i r0, g0, b0, r1, g1, b1;
        sl_avx2_load_rgb8_u8(rgb, &r0, &g0, &b0);
        sl_avx2_load_rgb8_u8(rgb + 24, &r1, &g1, &b1);
        __m256i vr = _mm256_cvtepu8_epi16(_mm_unpacklo_epi64(r0, r1));
        __m256i vg = _mm256_cvtepu8_epi16(_mm_unpacklo_epi64(g0, g1));
        __m256i vb = _mm256_cvtepu8_epi16(_mm_unpacklo_epi64(b0, b1));
        __m256i vl = _mm256_srli_epi16(
            _mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(vr, v_77),
                                              _mm256_mullo_epi16(vg, v_150)),
                             _mm256_mullo_epi16(vb, v_29)), 8);
        __m256i vd = _mm256_subs_epu16(vl, v_thr);
        __m256i vm = _mm256_srli_epi16(_mm256_mullo_epi16(vd, v_mul), 8);
        v_any = _mm256_or_si256(v_any, vm);
        {
            __m128i lo = _mm256_castsi256_si128(vm);
            __m128i hi = _mm256_extracti128_si256(vm, 1);
            _mm_storeu_si128((__m128i *)(mask + x), _mm_packus_epi16(lo, hi));
        }
    }
    if (!_mm256_testz_si256(v_any, v_any)) any = 1;
    for (; x < w; x++, rgb += 3) {
        uint32_t l = ((uint32_t)rgb[0] * 77u + (uint32_t)rgb[1] * 150u +
                      (uint32_t)rgb[2] * 29u) >> 8;
        uint8_t m = lut[l];
        mask[x] = m;
        any |= m;
    }
    return (uint8_t)any;
}

/* For 1 <= r <= 92 (win = 2*r + 1 in [3..185]), exact 16-bit mulhi_epu16 params:
 *   (((uint32_t)sum * mul) >> 16) >> sh == sum / win  for all sum in [0, 255*win]. */
static inline void sl_div16_params(int win, uint16_t *mul_out, int *sh_out) {
    int sh = 0;
    uint32_t w = (uint32_t)win;
    while ((1u << (sh + 1)) < w) sh++;
    *mul_out = (uint16_t)(((1u << (16 + sh)) + w - 1u) / w);
    *sh_out = sh;
}

/* Branchless AVX2 col_sum apply with 16-pixel fast zero-skip (for nonneg intensity <= 8388607). */
__attribute__((target("avx2")))
static void sl_apply_colsum_nonneg_avx2(uint8_t *rgb, const uint16_t *cs, int w,
                                        int r, uint32_t inv_win, uint32_t min_cs,
                                        uint32_t u_int, int mode) {
    int x = 0;

    if (min_cs > 65535u) return;
    if (min_cs >= 1u && r <= 92 && u_int <= 65535u) {
        uint16_t mul16;
        int sh16;
        sl_div16_params(2 * r + 1, &mul16, &sh16);
        {
            const __m256i v_min_m1 = _mm256_set1_epi16((short)(uint16_t)(min_cs - 1u));
            const __m256i v_mul16  = _mm256_set1_epi16((short)mul16);
            const __m256i v_uint16 = _mm256_set1_epi16((short)(uint16_t)u_int);
            const __m128i v_sh16   = _mm_cvtsi32_si128(sh16);
            for (; x + 16 <= w; x += 16) {
                __m256i vcs = _mm256_loadu_si256((const __m256i *)(cs + x));
                __m256i act = _mm256_subs_epu16(vcs, v_min_m1);
                if (_mm256_testz_si256(act, act)) continue;
                {
                    __m256i vmv  = _mm256_srl_epi16(_mm256_mulhi_epu16(vcs, v_mul16), v_sh16);
                    __m256i vadd = _mm256_mulhi_epu16(vmv, v_uint16);
                    __m128i add16 = _mm_packus_epi16(_mm256_castsi256_si128(vadd),
                                                     _mm256_extracti128_si256(vadd, 1));
                    __m128i add1  = _mm_srli_si128(add16, 8);
                    __m128i r0, g0, b0, r1, g1, b1;
                    uint8_t *p0 = rgb + (size_t)x * 3u;
                    uint8_t *p1 = p0 + 24;
                    sl_avx2_load_rgb8_u8(p0, &r0, &g0, &b0);
                    sl_avx2_load_rgb8_u8(p1, &r1, &g1, &b1);
                    if (mode == 0) {
                        __m256i vaddg = _mm256_srli_epi16(vadd, 2);
                        __m128i addg16 = _mm_packus_epi16(_mm256_castsi256_si128(vaddg),
                                                          _mm256_extracti128_si256(vaddg, 1));
                        __m128i addg1  = _mm_srli_si128(addg16, 8);
                        sl_avx2_store_rgb8_u8(p0, _mm_adds_epu8(r0, add16), _mm_adds_epu8(g0, addg16), b0);
                        sl_avx2_store_rgb8_u8(p1, _mm_adds_epu8(r1, add1),  _mm_adds_epu8(g1, addg1),  b1);
                    } else {
                        sl_avx2_store_rgb8_u8(p0, _mm_adds_epu8(r0, add16), _mm_adds_epu8(g0, add16), _mm_adds_epu8(b0, add16));
                        sl_avx2_store_rgb8_u8(p1, _mm_adds_epu8(r1, add1),  _mm_adds_epu8(g1, add1),  _mm_adds_epu8(b1, add1));
                    }
                }
            }
        }
    } else if (min_cs >= 1u) {
        const __m256i v_inv = _mm256_set1_epi32((int32_t)inv_win);
        const __m256i v_int = _mm256_set1_epi32((int32_t)u_int);
        const __m256i v_255 = _mm256_set1_epi32(255);
        const __m256i v_min_m1 = _mm256_set1_epi16((short)(uint16_t)(min_cs - 1u));
        for (; x + 16 <= w; x += 16) {
            __m256i vcs = _mm256_loadu_si256((const __m256i *)(cs + x));
            __m256i act = _mm256_subs_epu16(vcs, v_min_m1);
            if (_mm256_testz_si256(act, act)) continue;
            {
                __m128i cs_lo = _mm256_castsi256_si128(vcs);
                __m128i cs_hi = _mm256_extracti128_si256(vcs, 1);
                __m256i add_lo = _mm256_srli_epi32(
                    _mm256_mullo_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(_mm256_cvtepu16_epi32(cs_lo), v_inv), 24), v_int), 16);
                __m256i add_hi = _mm256_srli_epi32(
                    _mm256_mullo_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(_mm256_cvtepu16_epi32(cs_hi), v_inv), 24), v_int), 16);
                __m128i r0, g0, b0, r1, g1, b1;
                uint8_t *p0 = rgb + (size_t)x * 3u;
                uint8_t *p1 = p0 + 24;
                sl_avx2_load_rgb8_u8(p0, &r0, &g0, &b0);
                sl_avx2_load_rgb8_u8(p1, &r1, &g1, &b1);
                if (mode == 0) {
                    __m256i nr0 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(r0), add_lo));
                    __m256i ng0 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(g0), _mm256_srli_epi32(add_lo, 2)));
                    __m256i nr1 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(r1), add_hi));
                    __m256i ng1 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(g1), _mm256_srli_epi32(add_hi, 2)));
                    sl_avx2_store_rgb8_u8(p0, sl_avx2_pack_u32x8_u8(nr0), sl_avx2_pack_u32x8_u8(ng0), b0);
                    sl_avx2_store_rgb8_u8(p1, sl_avx2_pack_u32x8_u8(nr1), sl_avx2_pack_u32x8_u8(ng1), b1);
                } else {
                    __m256i nr0 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(r0), add_lo));
                    __m256i ng0 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(g0), add_lo));
                    __m256i nb0 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(b0), add_lo));
                    __m256i nr1 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(r1), add_hi));
                    __m256i ng1 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(g1), add_hi));
                    __m256i nb1 = _mm256_min_epi32(v_255, _mm256_add_epi32(_mm256_cvtepu8_epi32(b1), add_hi));
                    sl_avx2_store_rgb8_u8(p0, sl_avx2_pack_u32x8_u8(nr0), sl_avx2_pack_u32x8_u8(ng0), sl_avx2_pack_u32x8_u8(nb0));
                    sl_avx2_store_rgb8_u8(p1, sl_avx2_pack_u32x8_u8(nr1), sl_avx2_pack_u32x8_u8(ng1), sl_avx2_pack_u32x8_u8(nb1));
                }
            }
        }
    }
    {
        uint8_t *p = rgb + (size_t)x * 3u;
        for (; x < w; x++, p += 3) {
            uint32_t sv = cs[x];
            if (sv < min_cs) continue;
            {
                uint32_t mv = (sv * inv_win) >> 24;
                int32_t add = (int32_t)((u_int * mv) >> FX_SHIFT);
                if (mode == 0) {
                    p[0] = sl_clamp_u8_hi((int32_t)p[0] + add);
                    p[1] = sl_clamp_u8_hi((int32_t)p[1] + (add >> 2));
                } else {
                    p[0] = sl_clamp_u8_hi((int32_t)p[0] + add);
                    p[1] = sl_clamp_u8_hi((int32_t)p[1] + add);
                    p[2] = sl_clamp_u8_hi((int32_t)p[2] + add);
                }
            }
        }
    }
}
#endif /* SL_HAVE_X86_AVX2_DISPATCH */

/* Compute highlight mask row. Returns non-zero iff any mask byte > 0. */
static inline uint8_t sl_mask_row_fast(const uint8_t *rgb, uint8_t *mask, int w, int mode) {
#if SL_HAVE_X86_AVX2_DISPATCH
    if (w >= 16 && __builtin_cpu_supports("avx2")) {
        return sl_mask_row_avx2(rgb, mask, w, mode);
    }
#endif
    {
        const uint8_t *lut = (mode == 0) ? sl_hal_mask_lut : sl_blm_mask_lut;
        uint32_t any = 0;
        int x;
        for (x = 0; x < w; x++, rgb += 3) {
            uint32_t l = ((uint32_t)rgb[0] * 77u + (uint32_t)rgb[1] * 150u +
                          (uint32_t)rgb[2] * 29u) >> 8;
            uint8_t m = lut[l];
            mask[x] = m;
            any |= m;
        }
        return (uint8_t)any;
    }
}

/* O(w) sliding-window horizontal box blur with exact clamp-to-edge boundaries.
 * Requires 1 <= r <= 127 (win <= 255) and inv_win == sl_inv_win24(2*r + 1). */
#define SL_HBLUR_LOOP(SRC, W, R, INV_WIN, EMIT_AT) do { \
    int _x, _k, _w = (W), _r = (R); \
    uint32_t _inv = (INV_WIN); \
    uint32_t _sum = (uint32_t)(_r + 1) * (uint32_t)(SRC)[0]; \
    if (_r < _w) { \
        for (_k = 1; _k <= _r; _k++) _sum += (SRC)[_k]; \
    } else { \
        for (_k = 1; _k < _w; _k++) _sum += (SRC)[_k]; \
        _sum += (uint32_t)(_r - (_w - 1)) * (uint32_t)(SRC)[_w - 1]; \
    } \
    if (_w > 2 * _r + 1) { \
        uint32_t _first = (SRC)[0]; \
        uint32_t _last = (SRC)[_w - 1]; \
        const uint8_t *_padd = (SRC) + 2 * _r + 1; \
        const uint8_t *_psub = (SRC); \
        int _mid_end = _w - 1 - _r; \
        { uint8_t _v = (uint8_t)((_sum * _inv) >> 24); EMIT_AT(0, _v); } \
        for (_x = 1; _x <= _r; _x++) { \
            _sum += (uint32_t)(SRC)[_x + _r] - _first; \
            { uint8_t _v = (uint8_t)((_sum * _inv) >> 24); EMIT_AT(_x, _v); } \
        } \
        for (_x = _r + 1; _x <= _mid_end; _x++) { \
            _sum += (uint32_t)(*_padd++) - (uint32_t)(*_psub++); \
            { uint8_t _v = (uint8_t)((_sum * _inv) >> 24); EMIT_AT(_x, _v); } \
        } \
        for (_x = _mid_end + 1; _x < _w; _x++) { \
            _sum += _last - (uint32_t)(SRC)[_x - _r - 1]; \
            { uint8_t _v = (uint8_t)((_sum * _inv) >> 24); EMIT_AT(_x, _v); } \
        } \
    } else { \
        { uint8_t _v = (uint8_t)((_sum * _inv) >> 24); EMIT_AT(0, _v); } \
        for (_x = 1; _x < _w; _x++) { \
            int _xr = _x + _r; \
            int _xl = _x - _r - 1; \
            _sum += (uint32_t)(SRC)[_xr < _w ? _xr : _w - 1] \
                  - (uint32_t)(SRC)[_xl > 0 ? _xl : 0]; \
            { uint8_t _v = (uint8_t)((_sum * _inv) >> 24); EMIT_AT(_x, _v); } \
        } \
    } \
} while (0)

#if SL_HAVE_X86_AVX2_DISPATCH
/* 16-pixel modular uint16 prefix-sum AVX2 horizontal blur (exact for all r <= 127,
 * since every true window sum fits in [0, 65025] < 65536).
 * op: 0=plain, 1=init_col, 2=add_col, 3=upd_col, 4=repl_col. */
__attribute__((target("avx2")))
static void sl_hblur_col_avx2(const uint8_t *src, uint8_t *hm_dst, const uint8_t *hm_leave,
                              uint16_t *col_sum, int w, int r, uint32_t inv_win, int op) {
    uint32_t sum = (uint32_t)(r + 1) * (uint32_t)src[0];
    uint32_t first = src[0];
    uint32_t last = src[w - 1];
    uint32_t mult = (uint32_t)(r + 1);
    const uint8_t *padd = src + 2 * r + 1;
    const uint8_t *psub = src;
    int mid_end = w - 1 - r;
    int x, k;

    for (k = 1; k <= r; k++) sum += src[k];

    /* Left edge: x = 0 .. r */
    {
        uint8_t v = (uint8_t)((sum * inv_win) >> 24);
        if (op == 0) hm_dst[0] = v;
        else if (op == 1) { hm_dst[0] = v; col_sum[0] = (uint16_t)((uint32_t)v * mult); }
        else if (op == 2) { hm_dst[0] = v; col_sum[0] = (uint16_t)(col_sum[0] + v); }
        else if (op == 3) { hm_dst[0] = v; col_sum[0] = (uint16_t)(col_sum[0] + v - hm_leave[0]); }
        else { col_sum[0] = (uint16_t)(col_sum[0] + v - hm_dst[0]); hm_dst[0] = v; }
    }
    for (x = 1; x <= r; x++) {
        uint8_t v;
        sum += (uint32_t)src[x + r] - first;
        v = (uint8_t)((sum * inv_win) >> 24);
        if (op == 0) hm_dst[x] = v;
        else if (op == 1) { hm_dst[x] = v; col_sum[x] = (uint16_t)((uint32_t)v * mult); }
        else if (op == 2) { hm_dst[x] = v; col_sum[x] = (uint16_t)(col_sum[x] + v); }
        else if (op == 3) { hm_dst[x] = v; col_sum[x] = (uint16_t)(col_sum[x] + v - hm_leave[x]); }
        else { col_sum[x] = (uint16_t)(col_sum[x] + v - hm_dst[x]); hm_dst[x] = v; }
    }

    /* Interior: 16 pixels per iteration via modular uint16 prefix sum */
    x = r + 1;
    {
        const __m256i v_inv = _mm256_set1_epi32((int32_t)inv_win);
        const __m256i v_mult16 = _mm256_set1_epi16((short)(uint16_t)mult);
        const __m128i v_bcast7 = _mm_setr_epi8(14, 15, 14, 15, 14, 15, 14, 15,
                                               14, 15, 14, 15, 14, 15, 14, 15);
        __m128i v_carry = _mm_set1_epi16((short)(uint16_t)sum);
        uint16_t mul16 = 0;
        int sh16 = 0;
        const int use_mulhi16 = (r <= 92);
        __m256i v_mul16 = _mm256_setzero_si256();
        __m128i v_sh16  = _mm_setzero_si128();
        if (use_mulhi16) {
            sl_div16_params(2 * r + 1, &mul16, &sh16);
            v_mul16 = _mm256_set1_epi16((short)mul16);
            v_sh16  = _mm_cvtsi32_si128(sh16);
        }

        for (; x + 16 <= mid_end + 1; x += 16, padd += 16, psub += 16) {
            __m256i va = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i *)padd));
            __m256i vs = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i *)psub));
            __m256i d = _mm256_sub_epi16(va, vs);
            d = _mm256_add_epi16(d, _mm256_slli_si256(d, 2));
            d = _mm256_add_epi16(d, _mm256_slli_si256(d, 4));
            d = _mm256_add_epi16(d, _mm256_slli_si256(d, 8));
            __m128i lo = _mm_add_epi16(_mm256_castsi256_si128(d), v_carry);
            __m128i mid = _mm_shuffle_epi8(lo, v_bcast7);
            __m128i hi = _mm_add_epi16(_mm256_extracti128_si256(d, 1), mid);
            v_carry = _mm_shuffle_epi8(hi, v_bcast7);

            __m256i v_new16;
            __m128i v_new8;
            if (use_mulhi16) {
                __m256i vsum = _mm256_inserti128_si256(_mm256_castsi128_si256(lo), hi, 1);
                v_new16 = _mm256_srl_epi16(_mm256_mulhi_epu16(vsum, v_mul16), v_sh16);
                v_new8  = _mm_packus_epi16(_mm256_castsi256_si128(v_new16),
                                           _mm256_extracti128_si256(v_new16, 1));
            } else {
                __m256i v0 = _mm256_srli_epi32(_mm256_mullo_epi32(_mm256_cvtepu16_epi32(lo), v_inv), 24);
                __m256i v1 = _mm256_srli_epi32(_mm256_mullo_epi32(_mm256_cvtepu16_epi32(hi), v_inv), 24);
                __m128i p0 = _mm_packus_epi32(_mm256_castsi256_si128(v0), _mm256_extracti128_si256(v0, 1));
                __m128i p1 = _mm_packus_epi32(_mm256_castsi256_si128(v1), _mm256_extracti128_si256(v1, 1));
                v_new16 = _mm256_inserti128_si256(_mm256_castsi128_si256(p0), p1, 1);
                v_new8  = _mm_packus_epi16(p0, p1);
            }
            if (op == 0) {
                _mm_storeu_si128((__m128i *)(hm_dst + x), v_new8);
            } else if (op == 1) {
                _mm_storeu_si128((__m128i *)(hm_dst + x), v_new8);
                _mm256_storeu_si256((__m256i *)(col_sum + x), _mm256_mullo_epi16(v_new16, v_mult16));
            } else if (op == 2) {
                __m256i cs = _mm256_loadu_si256((const __m256i *)(col_sum + x));
                _mm_storeu_si128((__m128i *)(hm_dst + x), v_new8);
                _mm256_storeu_si256((__m256i *)(col_sum + x), _mm256_add_epi16(cs, v_new16));
            } else if (op == 3) {
                __m256i cs = _mm256_loadu_si256((const __m256i *)(col_sum + x));
                __m256i lv = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i *)(hm_leave + x)));
                _mm_storeu_si128((__m128i *)(hm_dst + x), v_new8);
                _mm256_storeu_si256((__m256i *)(col_sum + x), _mm256_sub_epi16(_mm256_add_epi16(cs, v_new16), lv));
            } else {
                __m256i cs = _mm256_loadu_si256((const __m256i *)(col_sum + x));
                __m256i old = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i *)(hm_dst + x)));
                _mm256_storeu_si256((__m256i *)(col_sum + x), _mm256_sub_epi16(_mm256_add_epi16(cs, v_new16), old));
                _mm_storeu_si128((__m128i *)(hm_dst + x), v_new8);
            }
        }
        sum = (uint32_t)(uint16_t)_mm_extract_epi16(v_carry, 0);
    }

    /* Interior tail + right edge */
    for (; x <= mid_end; x++) {
        uint8_t v;
        sum += (uint32_t)(*padd++) - (uint32_t)(*psub++);
        v = (uint8_t)((sum * inv_win) >> 24);
        if (op == 0) hm_dst[x] = v;
        else if (op == 1) { hm_dst[x] = v; col_sum[x] = (uint16_t)((uint32_t)v * mult); }
        else if (op == 2) { hm_dst[x] = v; col_sum[x] = (uint16_t)(col_sum[x] + v); }
        else if (op == 3) { hm_dst[x] = v; col_sum[x] = (uint16_t)(col_sum[x] + v - hm_leave[x]); }
        else { col_sum[x] = (uint16_t)(col_sum[x] + v - hm_dst[x]); hm_dst[x] = v; }
    }
    for (; x < w; x++) {
        uint8_t v;
        sum += last - (uint32_t)src[x - r - 1];
        v = (uint8_t)((sum * inv_win) >> 24);
        if (op == 0) hm_dst[x] = v;
        else if (op == 1) { hm_dst[x] = v; col_sum[x] = (uint16_t)((uint32_t)v * mult); }
        else if (op == 2) { hm_dst[x] = v; col_sum[x] = (uint16_t)(col_sum[x] + v); }
        else if (op == 3) { hm_dst[x] = v; col_sum[x] = (uint16_t)(col_sum[x] + v - hm_leave[x]); }
        else { col_sum[x] = (uint16_t)(col_sum[x] + v - hm_dst[x]); hm_dst[x] = v; }
    }
}
#endif /* SL_HAVE_X86_AVX2_DISPATCH */

static inline void sl_hblur_plain(const uint8_t *src, uint8_t *dst, int w, int r,
                                  uint32_t inv_win) {
#if SL_HAVE_X86_AVX2_DISPATCH
    if (w >= 2 * r + 18 && __builtin_cpu_supports("avx2")) {
        sl_hblur_col_avx2(src, dst, NULL, NULL, w, r, inv_win, 0);
        return;
    }
#endif
#define SL_EMIT_PLAIN(x, v) do { dst[(x)] = (v); } while (0)
    SL_HBLUR_LOOP(src, w, r, inv_win, SL_EMIT_PLAIN);
#undef SL_EMIT_PLAIN
}

static inline void sl_hblur_init_col(const uint8_t *src, uint8_t *hm_dst, uint16_t *col_sum,
                                     int w, int r, uint32_t inv_win) {
#if SL_HAVE_X86_AVX2_DISPATCH
    if (w >= 2 * r + 18 && __builtin_cpu_supports("avx2")) {
        sl_hblur_col_avx2(src, hm_dst, NULL, col_sum, w, r, inv_win, 1);
        return;
    }
#endif
    {
        uint32_t mult = (uint32_t)(r + 1);
#define SL_EMIT_INIT(x, v) do { hm_dst[(x)] = (v); col_sum[(x)] = (uint16_t)((uint32_t)(v) * mult); } while (0)
        SL_HBLUR_LOOP(src, w, r, inv_win, SL_EMIT_INIT);
#undef SL_EMIT_INIT
    }
}

static inline void sl_hblur_add_col(const uint8_t *src, uint8_t *hm_dst, uint16_t *col_sum,
                                    int w, int r, uint32_t inv_win) {
#if SL_HAVE_X86_AVX2_DISPATCH
    if (w >= 2 * r + 18 && __builtin_cpu_supports("avx2")) {
        sl_hblur_col_avx2(src, hm_dst, NULL, col_sum, w, r, inv_win, 2);
        return;
    }
#endif
#define SL_EMIT_ADD(x, v) do { hm_dst[(x)] = (v); col_sum[(x)] = (uint16_t)(col_sum[(x)] + (v)); } while (0)
    SL_HBLUR_LOOP(src, w, r, inv_win, SL_EMIT_ADD);
#undef SL_EMIT_ADD
}

static inline void sl_hblur_upd_col(const uint8_t *src, uint8_t *hm_dst, const uint8_t *hm_leave,
                                    uint16_t *col_sum, int w, int r, uint32_t inv_win) {
#if SL_HAVE_X86_AVX2_DISPATCH
    if (w >= 2 * r + 18 && __builtin_cpu_supports("avx2")) {
        sl_hblur_col_avx2(src, hm_dst, hm_leave, col_sum, w, r, inv_win, 3);
        return;
    }
#endif
#define SL_EMIT_UPD(x, v) do { hm_dst[(x)] = (v); col_sum[(x)] = (uint16_t)(col_sum[(x)] + (v) - hm_leave[(x)]); } while (0)
    SL_HBLUR_LOOP(src, w, r, inv_win, SL_EMIT_UPD);
#undef SL_EMIT_UPD
}

static inline void sl_hblur_repl_col(const uint8_t *src, uint8_t *hm_slot, uint16_t *col_sum,
                                     int w, int r, uint32_t inv_win) {
#if SL_HAVE_X86_AVX2_DISPATCH
    if (w >= 2 * r + 18 && __builtin_cpu_supports("avx2")) {
        sl_hblur_col_avx2(src, hm_slot, NULL, col_sum, w, r, inv_win, 4);
        return;
    }
#endif
#define SL_EMIT_REPL(x, v) do { col_sum[(x)] = (uint16_t)(col_sum[(x)] + (v) - hm_slot[(x)]); hm_slot[(x)] = (v); } while (0)
    SL_HBLUR_LOOP(src, w, r, inv_win, SL_EMIT_REPL);
#undef SL_EMIT_REPL
}

/* ---- Grain helpers ---- */

static inline uint32_t sl_grain_hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

/* Exact signed (scale * nz) / 255 (truncating toward zero) for scale <= 510, nz in [-128, 127]. */
static inline int32_t sl_grain_amt_fast(uint32_t scale, int32_t sgn, uint32_t anz) {
    uint32_t u = scale * anz;
#if SL_HAVE_ARMV5TE_DSP
    int32_t q = sl_smulwb((int32_t)(u + 1u), 257u);
#else
    int32_t q = (int32_t)((u + (u >> 8) + 1u) >> 8);
#endif
    return (q ^ sgn) - sgn;
}

static inline uint32_t sl_grain_scale_fast(uint32_t u_int, uint32_t wgt) {
#if SL_HAVE_ARMV5TE_DSP
    return (uint32_t)sl_smulwb((int32_t)u_int, wgt);
#else
    return (u_int * wgt) >> FX_SHIFT;
#endif
}

#if SL_HAVE_X86_AVX2_DISPATCH
__attribute__((target("avx2")))
static void sl_grain_row_gs1_avx2(unsigned char *px, int w, int y,
                                  uint32_t u_int, uint32_t seed) {
    const __m256i v_ypart = _mm256_set1_epi32((int32_t)((uint32_t)y * 19349663u ^ seed));
    const __m256i v_xstep8 = _mm256_set1_epi32((int32_t)(73856093u * 8u));
    const __m256i v_c1 = _mm256_set1_epi32((int32_t)0x7feb352dU);
    const __m256i v_c2 = _mm256_set1_epi32((int32_t)0x846ca68bU);
    const __m256i v_77 = _mm256_set1_epi32(77);
    const __m256i v_150 = _mm256_set1_epi32(150);
    const __m256i v_29 = _mm256_set1_epi32(29);
    const __m256i v_510 = _mm256_set1_epi32(510);
    const __m256i v_int = _mm256_set1_epi32((int32_t)u_int);
    const __m256i v_255 = _mm256_set1_epi32(255);
    const __m256i v_128 = _mm256_set1_epi32(128);
    const __m256i v_1 = _mm256_set1_epi32(1);
    const __m256i v_0 = _mm256_setzero_si256();
    __m256i v_xh = _mm256_setr_epi32(
        0, (int32_t)(73856093u * 1u), (int32_t)(73856093u * 2u), (int32_t)(73856093u * 3u),
        (int32_t)(73856093u * 4u), (int32_t)(73856093u * 5u), (int32_t)(73856093u * 6u), (int32_t)(73856093u * 7u));
    int x = 0;

    for (; x + 8 <= w; x += 8, px += 24) {
        __m128i r8, g8, b8;
        sl_avx2_load_rgb8_u8(px, &r8, &g8, &b8);
        __m256i vr = _mm256_cvtepu8_epi32(r8);
        __m256i vg = _mm256_cvtepu8_epi32(g8);
        __m256i vb = _mm256_cvtepu8_epi32(b8);

        __m256i vl = _mm256_srli_epi32(
            _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(vr, v_77),
                                              _mm256_mullo_epi32(vg, v_150)),
                             _mm256_mullo_epi32(vb, v_29)), 8);
        __m256i vl2 = _mm256_slli_epi32(vl, 1);
        __m256i vwgt = _mm256_min_epi32(vl2, _mm256_sub_epi32(v_510, vl2));
        __m256i vscale = _mm256_srli_epi32(_mm256_mullo_epi32(v_int, vwgt), 16);

        __m256i h = _mm256_xor_si256(v_xh, v_ypart);
        v_xh = _mm256_add_epi32(v_xh, v_xstep8);
        h = _mm256_xor_si256(h, _mm256_srli_epi32(h, 16));
        h = _mm256_mullo_epi32(h, v_c1);
        h = _mm256_xor_si256(h, _mm256_srli_epi32(h, 15));
        h = _mm256_mullo_epi32(h, v_c2);
        h = _mm256_xor_si256(h, _mm256_srli_epi32(h, 16));

        __m256i vnz = _mm256_sub_epi32(_mm256_and_si256(h, v_255), v_128);
        __m256i vsgn = _mm256_srai_epi32(vnz, 31);
        __m256i vanz = _mm256_abs_epi32(vnz);
        __m256i vu = _mm256_mullo_epi32(vscale, vanz);
        __m256i vq = _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(vu, _mm256_srli_epi32(vu, 8)), v_1), 8);
        __m256i vamt = _mm256_sub_epi32(_mm256_xor_si256(vq, vsgn), vsgn);

        vr = _mm256_min_epi32(v_255, _mm256_max_epi32(v_0, _mm256_add_epi32(vr, vamt)));
        vg = _mm256_min_epi32(v_255, _mm256_max_epi32(v_0, _mm256_add_epi32(vg, vamt)));
        vb = _mm256_min_epi32(v_255, _mm256_max_epi32(v_0, _mm256_add_epi32(vb, vamt)));

        sl_avx2_store_rgb8_u8(px, sl_avx2_pack_u32x8_u8(vr),
                              sl_avx2_pack_u32x8_u8(vg), sl_avx2_pack_u32x8_u8(vb));
    }
    if (x < w) {
        uint32_t y_part = (uint32_t)y * 19349663u ^ seed;
        uint32_t xh = (uint32_t)x * 73856093u;
        for (; x < w; x++, px += 3) {
            uint32_t l = ((uint32_t)px[0] * 77u + (uint32_t)px[1] * 150u +
                          (uint32_t)px[2] * 29u) >> 8;
            uint32_t wgt = (l < 128u) ? (l << 1) : (510u - (l << 1));
            uint32_t scale = (u_int * wgt) >> FX_SHIFT;
            uint32_t h = sl_grain_hash32(xh ^ y_part);
            int32_t nz = (int32_t)(h & 0xFFu) - 128;
            int32_t sgn = nz >> 31;
            uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
            int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
            xh += 73856093u;
            px[0] = sl_clamp_u8((int32_t)px[0] + amt);
            px[1] = sl_clamp_u8((int32_t)px[1] + amt);
            px[2] = sl_clamp_u8((int32_t)px[2] + amt);
        }
    }
}

__attribute__((target("avx2")))
static void sl_grain_row_bw_gs1_avx2(unsigned char *px, int w, int y,
                                     uint32_t u_int, uint32_t seed) {
    const __m256i v_ypart = _mm256_set1_epi32((int32_t)((uint32_t)y * 19349663u ^ seed));
    const __m256i v_xstep8 = _mm256_set1_epi32((int32_t)(73856093u * 8u));
    const __m256i v_c1 = _mm256_set1_epi32((int32_t)0x7feb352dU);
    const __m256i v_c2 = _mm256_set1_epi32((int32_t)0x846ca68bU);
    const __m256i v_510 = _mm256_set1_epi32(510);
    const __m256i v_int = _mm256_set1_epi32((int32_t)u_int);
    const __m256i v_255 = _mm256_set1_epi32(255);
    const __m256i v_128 = _mm256_set1_epi32(128);
    const __m256i v_1 = _mm256_set1_epi32(1);
    const __m256i v_0 = _mm256_setzero_si256();
    const __m128i s_ra = _mm_setr_epi8(0, 3, 6, 9, 12, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
    const __m128i s_rb = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, 2, 5, -1, -1, -1, -1, -1, -1, -1, -1);
    __m256i v_xh = _mm256_setr_epi32(
        0, (int32_t)(73856093u * 1u), (int32_t)(73856093u * 2u), (int32_t)(73856093u * 3u),
        (int32_t)(73856093u * 4u), (int32_t)(73856093u * 5u), (int32_t)(73856093u * 6u), (int32_t)(73856093u * 7u));
    int x = 0;

    for (; x + 8 <= w; x += 8, px += 24) {
        __m128i a = _mm_loadu_si128((const __m128i *)px);
        __m128i b = _mm_loadl_epi64((const __m128i *)(px + 16));
        __m128i r8 = _mm_or_si128(_mm_shuffle_epi8(a, s_ra), _mm_shuffle_epi8(b, s_rb));
        __m256i vv = _mm256_cvtepu8_epi32(r8);
        __m256i vl2 = _mm256_slli_epi32(vv, 1);
        __m256i vwgt = _mm256_min_epi32(vl2, _mm256_sub_epi32(v_510, vl2));
        __m256i vscale = _mm256_srli_epi32(_mm256_mullo_epi32(v_int, vwgt), 16);

        __m256i h = _mm256_xor_si256(v_xh, v_ypart);
        v_xh = _mm256_add_epi32(v_xh, v_xstep8);
        h = _mm256_xor_si256(h, _mm256_srli_epi32(h, 16));
        h = _mm256_mullo_epi32(h, v_c1);
        h = _mm256_xor_si256(h, _mm256_srli_epi32(h, 15));
        h = _mm256_mullo_epi32(h, v_c2);
        h = _mm256_xor_si256(h, _mm256_srli_epi32(h, 16));

        __m256i vnz = _mm256_sub_epi32(_mm256_and_si256(h, v_255), v_128);
        __m256i vsgn = _mm256_srai_epi32(vnz, 31);
        __m256i vanz = _mm256_abs_epi32(vnz);
        __m256i vu = _mm256_mullo_epi32(vscale, vanz);
        __m256i vq = _mm256_srli_epi32(_mm256_add_epi32(_mm256_add_epi32(vu, _mm256_srli_epi32(vu, 8)), v_1), 8);
        __m256i vamt = _mm256_sub_epi32(_mm256_xor_si256(vq, vsgn), vsgn);
        __m256i vo = _mm256_min_epi32(v_255, _mm256_max_epi32(v_0, _mm256_add_epi32(vv, vamt)));

        sl_avx2_store_bw8_u8(px, sl_avx2_pack_u32x8_u8(vo));
    }
    if (x < w) {
        uint32_t y_part = (uint32_t)y * 19349663u ^ seed;
        uint32_t xh = (uint32_t)x * 73856093u;
        for (; x < w; x++, px += 3) {
            uint32_t v = px[0];
            uint32_t wgt = (v < 128u) ? (v << 1) : (510u - (v << 1));
            uint32_t scale = sl_grain_scale_fast(u_int, wgt);
            uint32_t h = sl_grain_hash32(xh ^ y_part);
            int32_t nz = (int32_t)(h & 0xFFu) - 128;
            int32_t sgn = nz >> 31;
            uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
            int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
            uint8_t o = sl_clamp_u8((int32_t)v + amt);
            xh += 73856093u;
            px[0] = o; px[1] = o; px[2] = o;
        }
    }
}
#endif /* SL_HAVE_X86_AVX2_DISPATCH */

/* Apply grain to one RGB row using precomputed scale_lut[256] (for 0 < intensity <= 2*FX_ONE). */
static inline void sl_grain_row_lut(unsigned char *px, int w, int y, int gs,
                                    uint32_t seed, const uint16_t *scale_lut,
                                    fx_t intensity) {
#if SL_HAVE_X86_AVX2_DISPATCH
    if (gs == 1 && w >= 16 && __builtin_cpu_supports("avx2")) {
        sl_grain_row_gs1_avx2(px, w, y, (uint32_t)intensity, seed);
        return;
    }
#endif
    (void)intensity;
    if (gs == 1) {
        uint32_t y_part = (uint32_t)y * 19349663u ^ seed;
        uint32_t xh = 0;
        int x;
        for (x = 0; x < w; x++, px += 3) {
            uint32_t l = ((uint32_t)px[0] * 77u + (uint32_t)px[1] * 150u +
                          (uint32_t)px[2] * 29u) >> 8;
            uint32_t scale = scale_lut[l];
            uint32_t h = sl_grain_hash32(xh ^ y_part);
            int32_t nz = (int32_t)(h & 0xFFu) - 128;
            int32_t sgn = nz >> 31;
            uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
            int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
            xh += 73856093u;
            px[0] = sl_clamp_u8((int32_t)px[0] + amt);
            px[1] = sl_clamp_u8((int32_t)px[1] + amt);
            px[2] = sl_clamp_u8((int32_t)px[2] + amt);
        }
    } else {
        uint32_t y_part = (uint32_t)(y / gs) * 19349663u ^ seed;
        uint32_t xh = 0;
        int x = 0;
        while (x < w) {
            int end = x + gs;
            uint32_t h;
            int32_t nz, sgn;
            uint32_t anz;
            if (end > w) end = w;
            h = sl_grain_hash32(xh ^ y_part);
            xh += 73856093u;
            nz = (int32_t)(h & 0xFFu) - 128;
            if (nz == 0) {
                px += (size_t)(end - x) * 3u;
                x = end;
                continue;
            }
            sgn = nz >> 31;
            anz = (uint32_t)((nz ^ sgn) - sgn);
            for (; x < end; x++, px += 3) {
                uint32_t l = ((uint32_t)px[0] * 77u + (uint32_t)px[1] * 150u +
                              (uint32_t)px[2] * 29u) >> 8;
                int32_t amt = sl_grain_amt_fast(scale_lut[l], sgn, anz);
                px[0] = sl_clamp_u8((int32_t)px[0] + amt);
                px[1] = sl_clamp_u8((int32_t)px[1] + amt);
                px[2] = sl_clamp_u8((int32_t)px[2] + amt);
            }
        }
    }
}

/* Apply grain to one RGB row without a LUT (zero setup overhead for single-row calls). */
static inline void sl_grain_row_fast(unsigned char *px, int w, int y, int gs,
                                     fx_t intensity, uint32_t seed) {
    if ((uint32_t)intensity <= (uint32_t)(2 * FX_ONE)) {
        uint32_t u_int = (uint32_t)intensity;
#if SL_HAVE_X86_AVX2_DISPATCH
        if (gs == 1 && w >= 16 && __builtin_cpu_supports("avx2")) {
            sl_grain_row_gs1_avx2(px, w, y, u_int, seed);
            return;
        }
#endif
        if (gs == 1) {
            uint32_t y_part = (uint32_t)y * 19349663u ^ seed;
            uint32_t xh = 0;
            int x;
            for (x = 0; x < w; x++, px += 3) {
                uint32_t l = ((uint32_t)px[0] * 77u + (uint32_t)px[1] * 150u +
                              (uint32_t)px[2] * 29u) >> 8;
                uint32_t wgt = (l < 128u) ? (l << 1) : (510u - (l << 1));
                uint32_t scale = sl_grain_scale_fast(u_int, wgt);
                uint32_t h = sl_grain_hash32(xh ^ y_part);
                int32_t nz = (int32_t)(h & 0xFFu) - 128;
                int32_t sgn = nz >> 31;
                uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
                int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
                xh += 73856093u;
                px[0] = sl_clamp_u8((int32_t)px[0] + amt);
                px[1] = sl_clamp_u8((int32_t)px[1] + amt);
                px[2] = sl_clamp_u8((int32_t)px[2] + amt);
            }
        } else {
            uint32_t y_part = (uint32_t)(y / gs) * 19349663u ^ seed;
            uint32_t xh = 0;
            int x = 0;
            while (x < w) {
                int end = x + gs;
                uint32_t h;
                int32_t nz, sgn;
                uint32_t anz;
                if (end > w) end = w;
                h = sl_grain_hash32(xh ^ y_part);
                xh += 73856093u;
                nz = (int32_t)(h & 0xFFu) - 128;
                if (nz == 0) {
                    px += (size_t)(end - x) * 3u;
                    x = end;
                    continue;
                }
                sgn = nz >> 31;
                anz = (uint32_t)((nz ^ sgn) - sgn);
                for (; x < end; x++, px += 3) {
                    uint32_t l = ((uint32_t)px[0] * 77u + (uint32_t)px[1] * 150u +
                                  (uint32_t)px[2] * 29u) >> 8;
                    uint32_t wgt = (l < 128u) ? (l << 1) : (510u - (l << 1));
                    uint32_t scale = sl_grain_scale_fast(u_int, wgt);
                    int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
                    px[0] = sl_clamp_u8((int32_t)px[0] + amt);
                    px[1] = sl_clamp_u8((int32_t)px[1] + amt);
                    px[2] = sl_clamp_u8((int32_t)px[2] + amt);
                }
            }
        }
    } else {
        /* Fallback for extreme custom intensity > 2.0 */
        uint32_t y_part = (uint32_t)(y / gs) * 19349663u ^ seed;
        uint32_t xh = 0;
        int x = 0;
        while (x < w) {
            int end = x + gs;
            uint32_t h;
            int nz;
            if (end > w) end = w;
            h = sl_grain_hash32(xh ^ y_part);
            xh += 73856093u;
            nz = (int)(h & 0xFFu) - 128;
            for (; x < end; x++, px += 3) {
                int l = ((int)px[0] * 77 + (int)px[1] * 150 + (int)px[2] * 29) >> 8;
                int wgt = l < 128 ? (l << 1) : (510 - (l << 1));
                int amt = (int)(((int64_t)fx_to_int(fx_mul(intensity, fx_from_int(wgt))) * nz) / 255);
                if (amt == 0) continue;
                px[0] = sl_clamp_u8((int32_t)px[0] + amt);
                px[1] = sl_clamp_u8((int32_t)px[1] + amt);
                px[2] = sl_clamp_u8((int32_t)px[2] + amt);
            }
        }
    }
}

/* Fast B&W grain row: caller guarantees px[0] == px[1] == px[2] for every pixel
 * (since (v*77 + v*150 + v*29) >> 8 == v) and 0 < intensity <= 2*FX_ONE. */
static inline void sl_grain_row_bw_fast(unsigned char *px, int w, int y, int gs,
                                        fx_t intensity, uint32_t seed) {
    uint32_t u_int = (uint32_t)intensity;
#if SL_HAVE_X86_AVX2_DISPATCH
    if (gs == 1 && w >= 16 && __builtin_cpu_supports("avx2")) {
        sl_grain_row_bw_gs1_avx2(px, w, y, u_int, seed);
        return;
    }
#endif
    if (gs == 1) {
        uint32_t y_part = (uint32_t)y * 19349663u ^ seed;
        uint32_t xh = 0;
        int x;
        for (x = 0; x < w; x++, px += 3) {
            uint32_t v = px[0];
            uint32_t wgt = (v < 128u) ? (v << 1) : (510u - (v << 1));
            uint32_t scale = sl_grain_scale_fast(u_int, wgt);
            uint32_t h = sl_grain_hash32(xh ^ y_part);
            int32_t nz = (int32_t)(h & 0xFFu) - 128;
            int32_t sgn = nz >> 31;
            uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
            int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
            uint8_t out = sl_clamp_u8((int32_t)v + amt);
            xh += 73856093u;
            px[0] = out; px[1] = out; px[2] = out;
        }
    } else {
        uint32_t y_part = (uint32_t)(y / gs) * 19349663u ^ seed;
        uint32_t xh = 0;
        int x = 0;
        while (x < w) {
            int end = x + gs;
            uint32_t h;
            int32_t nz, sgn;
            uint32_t anz;
            if (end > w) end = w;
            h = sl_grain_hash32(xh ^ y_part);
            xh += 73856093u;
            nz = (int32_t)(h & 0xFFu) - 128;
            if (nz == 0) {
                px += (size_t)(end - x) * 3u;
                x = end;
                continue;
            }
            sgn = nz >> 31;
            anz = (uint32_t)((nz ^ sgn) - sgn);
            for (; x < end; x++, px += 3) {
                uint32_t v = px[0];
                uint32_t wgt = (v < 128u) ? (v << 1) : (510u - (v << 1));
                uint32_t scale = sl_grain_scale_fast(u_int, wgt);
                int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
                uint8_t out = sl_clamp_u8((int32_t)v + amt);
                px[0] = out; px[1] = out; px[2] = out;
            }
        }
    }
}

#endif /* SL_SPATIAL_FAST_H */
