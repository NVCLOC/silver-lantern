/* film.c — see film.h. GPLv2. Part of Silver Lantern. */
#include "film.h"
#include "grain.h"
#include "image.h"
#include "spatial_fast.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

void sl_profile_defaults(sl_profile_t *p) {
    int i;
    for (i = 0; i < SL_PROFILE_NAME_MAX; i++) p->name[i] = 0;
    p->name[0] = 'N'; p->name[1] = 'e'; p->name[2] = 'u'; p->name[3] = 't';
    p->wb_r = p->wb_g = p->wb_b = FX_ONE;
    p->ccm.m[0]=FX_ONE; p->ccm.m[1]=0; p->ccm.m[2]=0;
    p->ccm.m[3]=0; p->ccm.m[4]=FX_ONE; p->ccm.m[5]=0;
    p->ccm.m[6]=0; p->ccm.m[7]=0; p->ccm.m[8]=FX_ONE;
    p->contrast = FX_ONE;
    p->shadow_lift = 0;
    p->highlight_soft = FX_HALF;
    p->push_pull = 0;
    p->saturation = FX_ONE;
    p->hue_shift = 0;
    p->grain_intensity = 0;
    p->grain_size = FX_ONE;
    p->halation_intensity = 0;
    p->halation_radius = fx_from_int(3);
    p->bloom = 0;
    p->chroma_nr = 0;
    p->luma_nr = 0;
    p->is_bw = 0;
    p->black_level = 0;
}

/* Filmic tone transfer baked into a LUT. Combines:
 *  - shadow lift (raises toe),
 *  - contrast around 0.18 mid-grey (pivot, in log-ish linear),
 *  - highlight soft roll-off (Reinhard-like shoulder scaled by highlight_soft).
 * Built once in float; applied per pixel as an integer LUT lookup. */
static fx_t tone_eval(const sl_profile_t *p, double x) {
    double c  = p->contrast       / (double)FX_ONE;
    double sl = p->shadow_lift    / (double)FX_ONE;
    double hs = p->highlight_soft / (double)FX_ONE;
    double y, pivot = 0.18, shoulder;
    if (x < 0) x = 0;
    if (x > 1) x = 1;
    /* shadow lift: blend toward a gentle gamma<1 toe */
    y = x + sl * (pow(x, 0.45) - x);
    /* contrast around pivot in linear domain */
    y = pivot * pow(y / pivot, c);
    if (y < 0) y = 0;
    /* highlight soft shoulder: mix hard value with Reinhard shoulder */
    shoulder = y / (1.0 + y);                 /* compresses highs, max 0.5 at y=1 */
    shoulder *= 2.0;                          /* renormalize so y=1 -> 1.0 */
    y = y * (1.0 - hs) + shoulder * hs;
    if (y < 0) y = 0;
    if (y > 1) y = 1;
    return (fx_t)(y * FX_ONE + 0.5);
}

void sl_film_compile(sl_film_t *f, const sl_profile_t *p) {
    int i;
    f->p = p;
    for (i = 0; i < SL_TONE_LUT_N; i++) {
        double x = (double)i / (SL_TONE_LUT_N - 1);
        f->tone[i] = tone_eval(p, x);
    }
    /* push/pull: gain = 2^stops, stops = push_pull/FX_ONE */
    f->push_gain = (fx_t)(pow(2.0, p->push_pull / (double)FX_ONE) * FX_ONE + 0.5);
}

/* ---- Internal integer-only pixel pipeline helpers ---- */

#define PX_TONE_FAST  (1u << 0)  /* tone[0..63] monotone in [0, FX_ONE] */
#define PX_DIAG_CCM   (1u << 1)  /* off-diagonal CCM entries are all 0 */
#define PX_ID_CCM     (1u << 2)  /* CCM is exact identity */
#define PX_ID_WB      (1u << 3)  /* wb_r == wb_g == wb_b == FX_ONE */
#define PX_FAST_WB    (1u << 4)  /* |wb_k - FX_ONE| <= 32767 */
#define PX_FAST_CCM   (1u << 5)  /* |m[diag] - FX_ONE| <= 32767 and |m[off]| <= 32767 */
#define PX_NO_PUSH    (1u << 6)  /* push_gain == FX_ONE */
#define PX_PUSH_2X    (1u << 7)  /* push_gain == 2 * FX_ONE */
#define PX_NO_SAT     (1u << 8)  /* saturation == FX_ONE */
#define PX_FAST_SAT   (1u << 9)  /* |saturation - FX_ONE| <= 32767 */
#define PX_NO_HUE     (1u << 10) /* hue_shift == 0 */
#define PX_FAST_HUE   (1u << 11) /* |hue_shift| <= 32767 */
#define PX_IS_BW      (1u << 12) /* is_bw != 0 */
#define PX_TONE_S15   (1u << 13) /* PX_TONE_FAST and all tone[i+1]-tone[i] <= 32767 */

static inline int in_s15(fx_t v) {
    return v >= -32767 && v <= 32767;
}

static uint16_t analyze_pixel_flags(const sl_profile_t *p, const fx_t *tone, fx_t push_gain) {
    uint16_t fl = 0;
    int i, ok = 1, s15 = 1;
    if (!p) return 0;

    for (i = 0; i < SL_TONE_LUT_N; i++) {
        if ((uint32_t)tone[i] > (uint32_t)FX_ONE) { ok = 0; break; }
    }
    if (ok) {
        for (i = 0; i < SL_TONE_LUT_N - 1; i++) {
            fx_t d = tone[i + 1] - tone[i];
            if (d < 0) { ok = 0; break; }
            if (d > 32767) s15 = 0;
        }
    }
    if (ok) {
        fl |= PX_TONE_FAST;
        if (s15) fl |= PX_TONE_S15;
    }

    {
        const fx_t *m = p->ccm.m;
        if (m[1] == 0 && m[2] == 0 && m[3] == 0 && m[5] == 0 && m[6] == 0 && m[7] == 0) {
            fl |= PX_DIAG_CCM;
            if (m[0] == FX_ONE && m[4] == FX_ONE && m[8] == FX_ONE) fl |= PX_ID_CCM;
        }
        if (in_s15(m[0] - FX_ONE) && in_s15(m[4] - FX_ONE) && in_s15(m[8] - FX_ONE) &&
            in_s15(m[1]) && in_s15(m[2]) && in_s15(m[3]) &&
            in_s15(m[5]) && in_s15(m[6]) && in_s15(m[7])) {
            fl |= PX_FAST_CCM;
        }
    }

    if (p->wb_r == FX_ONE && p->wb_g == FX_ONE && p->wb_b == FX_ONE) fl |= PX_ID_WB;
    if (in_s15(p->wb_r - FX_ONE) && in_s15(p->wb_g - FX_ONE) && in_s15(p->wb_b - FX_ONE))
        fl |= PX_FAST_WB;

    if (push_gain == FX_ONE) fl |= PX_NO_PUSH;
    else if (push_gain == (2 * FX_ONE)) fl |= PX_PUSH_2X;

    if (p->saturation == FX_ONE) fl |= PX_NO_SAT;
    if (in_s15(p->saturation - FX_ONE)) fl |= PX_FAST_SAT;

    if (p->hue_shift == 0) fl |= PX_NO_HUE;
    if (in_s15(p->hue_shift)) fl |= PX_FAST_HUE;

    if (p->is_bw) fl |= PX_IS_BW;
    return fl;
}

/* Branchless tone lookup for x in [0, FX_ONE] and monotone tone[0..64] with tone[64]==tone[63]. */
static inline fx_t tone_lookup_01(const fx_t *tone, fx_t x) {
    uint32_t pos = ((uint32_t)x << 6) - (uint32_t)x;
    uint32_t idx = pos >> FX_SHIFT;
    uint32_t frac = pos & (FX_ONE - 1);
    fx_t t0 = tone[idx];
    uint32_t d = (uint32_t)(tone[idx + 1] - t0);
    return t0 + (fx_t)((d * frac) >> FX_SHIFT);
}

#if SL_HAVE_ARMV5TE_DSP
/* 1-cycle ARMv5TE DSP tone lookup (smulwb has no CPSR.Q update overhead). */
static inline fx_t tone_lookup_01_s15(const fx_t *tone, fx_t x) {
    uint32_t pos = ((uint32_t)x << 6) - (uint32_t)x;
    uint32_t idx = pos >> FX_SHIFT;
    fx_t t0 = tone[idx];
    fx_t d  = tone[idx + 1] - t0;
    return t0 + sl_smulwb((int32_t)(pos & (FX_ONE - 1)), (uint32_t)d);
}
#endif

/* General exact branchless tone lookup for arbitrary x and tone[0..63]. */
static inline fx_t tone_lookup_gen(const fx_t *tone, fx_t x) {
    uint32_t pos, idx, idx1, frac;
    fx_t t0, d;
    if (x < 0) x = 0;
    if (x > FX_ONE) x = FX_ONE;
    pos = ((uint32_t)x << 6) - (uint32_t)x;
    idx = pos >> FX_SHIFT;
    idx1 = (idx < (uint32_t)(SL_TONE_LUT_N - 1)) ? (idx + 1u) : (uint32_t)(SL_TONE_LUT_N - 1);
    frac = pos & (FX_ONE - 1);
    t0 = tone[idx];
    d = tone[idx1] - t0;
#if defined(__x86_64__) || defined(__aarch64__)
    return t0 + fx_mul(d, (fx_t)frac);
#elif SL_HAVE_ARMV5TE_DSP
    if ((uint32_t)d <= 32767u) return t0 + sl_smulwb((int32_t)frac, (uint32_t)d);
    if ((uint32_t)d <= (uint32_t)FX_ONE) return t0 + (fx_t)(((uint32_t)d * frac) >> FX_SHIFT);
    return t0 + fx_mul(d, (fx_t)frac);
#else
    if ((uint32_t)d <= (uint32_t)FX_ONE) {
        return t0 + (fx_t)(((uint32_t)d * frac) >> FX_SHIFT);
    }
    return t0 + fx_mul(d, (fx_t)frac);
#endif
}

/* Rec.601 luma for r, g, b already in [0, FX_ONE]. */
static inline fx_t luma_01(fx_t r, fx_t g, fx_t b) {
#if SL_HAVE_ARMV5TE_DSP
    uint32_t c_rb = sl_pack_s16(19595, 7471);
    fx_t y = g + sl_smulwb(g, (uint32_t)(uint16_t)(int16_t)(-27066));
    y += sl_smulwb(r, c_rb);
    return y + sl_smulwt(b, c_rb);
#else
    return (fx_t)(((uint32_t)r * 19595u) >> FX_SHIFT)
         + (fx_t)(((uint32_t)g * 38470u) >> FX_SHIFT)
         + (fx_t)(((uint32_t)b *  7471u) >> FX_SHIFT);
#endif
}

static inline fx_t clamp01_fast(fx_t v) {
    if (v < 0) return 0;
    if (v > FX_ONE) return FX_ONE;
    return v;
}

typedef struct {
    int32_t t[768][4]; /* [0..255]=R, [256..511]=G, [512..767]=B */
} sl_ccm_luts_t;

static void build_ccm_luts(sl_ccm_luts_t *L, const sl_profile_t *p) {
    const fx_t *m = p->ccm.m;
    int c;
    for (c = 0; c < 256; c++) {
        fx_t lin = sl_srgb_to_lin_lut[c];
        fx_t r1 = clamp01_fast(fx_mul(lin, p->wb_r));
        fx_t g1 = clamp01_fast(fx_mul(lin, p->wb_g));
        fx_t b1 = clamp01_fast(fx_mul(lin, p->wb_b));
        L->t[c][0]       = fx_mul(m[0], r1); L->t[c][1]       = fx_mul(m[3], r1); L->t[c][2]       = fx_mul(m[6], r1); L->t[c][3]       = 0;
        L->t[c + 256][0] = fx_mul(m[1], g1); L->t[c + 256][1] = fx_mul(m[4], g1); L->t[c + 256][2] = fx_mul(m[7], g1); L->t[c + 256][3] = 0;
        L->t[c + 512][0] = fx_mul(m[2], b1); L->t[c + 512][1] = fx_mul(m[5], b1); L->t[c + 512][2] = fx_mul(m[8], b1); L->t[c + 512][3] = 0;
    }
}

void sl_film_pixel(const sl_film_t *f, fx_t *r, fx_t *g, fx_t *b) {
    const sl_profile_t *p = f->p;
    const fx_t *m = p->ccm.m;
    fx_t R = *r, G = *g, B = *b;

    /* WB */
#if defined(__x86_64__) || defined(__aarch64__)
    R = clamp01_fast(fx_mul(R, p->wb_r));
    G = clamp01_fast(fx_mul(G, p->wb_g));
    B = clamp01_fast(fx_mul(B, p->wb_b));

    /* CCM (linear color response) */
    if (!p->is_bw || (m[1] | m[2] | m[3] | m[5] | m[6] | m[7]) != 0) {
        fx_t r2 = clamp01_fast(fx_mul(m[0], R) + fx_mul(m[1], G) + fx_mul(m[2], B));
        fx_t g2 = clamp01_fast(fx_mul(m[3], R) + fx_mul(m[4], G) + fx_mul(m[5], B));
        fx_t b2 = clamp01_fast(fx_mul(m[6], R) + fx_mul(m[7], G) + fx_mul(m[8], B));
        R = r2; G = g2; B = b2;
    } else if (m[0] != FX_ONE || m[4] != FX_ONE || m[8] != FX_ONE) {
        R = clamp01_fast(fx_mul(m[0], R));
        G = clamp01_fast(fx_mul(m[4], G));
        B = clamp01_fast(fx_mul(m[8], B));
    }
#else
    R = (p->wb_r == FX_ONE) ? clamp01_fast(R) : clamp01_fast(fx_mul(R, p->wb_r));
    G = (p->wb_g == FX_ONE) ? clamp01_fast(G) : clamp01_fast(fx_mul(G, p->wb_g));
    B = (p->wb_b == FX_ONE) ? clamp01_fast(B) : clamp01_fast(fx_mul(B, p->wb_b));

    /* CCM (linear color response) */
    if ((m[1] | m[2] | m[3] | m[5] | m[6] | m[7]) != 0) {
        fx_t r2 = clamp01_fast(fx_mul(m[0], R) + fx_mul(m[1], G) + fx_mul(m[2], B));
        fx_t g2 = clamp01_fast(fx_mul(m[3], R) + fx_mul(m[4], G) + fx_mul(m[5], B));
        fx_t b2 = clamp01_fast(fx_mul(m[6], R) + fx_mul(m[7], G) + fx_mul(m[8], B));
        R = r2; G = g2; B = b2;
    } else if (m[0] != FX_ONE || m[4] != FX_ONE || m[8] != FX_ONE) {
        R = clamp01_fast(fx_mul(m[0], R));
        G = clamp01_fast(fx_mul(m[4], G));
        B = clamp01_fast(fx_mul(m[8], B));
    }
#endif

    /* push/pull exposure gain */
    if (f->push_gain != FX_ONE) {
        if (f->push_gain == (2 * FX_ONE)) {
            R = clamp01_fast(R << 1);
            G = clamp01_fast(G << 1);
            B = clamp01_fast(B << 1);
        } else {
            R = clamp01_fast(fx_mul(R, f->push_gain));
            G = clamp01_fast(fx_mul(G, f->push_gain));
            B = clamp01_fast(fx_mul(B, f->push_gain));
        }
    }

    /* tone curve */
    R = tone_lookup_gen(f->tone, R);
    G = tone_lookup_gen(f->tone, G);
    B = tone_lookup_gen(f->tone, B);

    /* saturation + optional global hue shift */
    if (p->is_bw) {
        fx_t y = ((uint32_t)R <= (uint32_t)FX_ONE &&
                  (uint32_t)G <= (uint32_t)FX_ONE &&
                  (uint32_t)B <= (uint32_t)FX_ONE)
                 ? luma_01(R, G, B)
                 : sl_luma(R, G, B);
        *r = y; *g = y; *b = y;
        return;
    }
    if (p->saturation == FX_ONE && p->hue_shift == 0) {
        *r = clamp01_fast(R);
        *g = clamp01_fast(G);
        *b = clamp01_fast(B);
        return;
    }
    {
        fx_t y = ((uint32_t)R <= (uint32_t)FX_ONE &&
                  (uint32_t)G <= (uint32_t)FX_ONE &&
                  (uint32_t)B <= (uint32_t)FX_ONE)
                 ? luma_01(R, G, B)
                 : sl_luma(R, G, B);
        if (p->saturation != FX_ONE) {
            fx_t sat = p->saturation;
            R = clamp01_fast(y + fx_mul(R - y, sat));
            G = clamp01_fast(y + fx_mul(G - y, sat));
            B = clamp01_fast(y + fx_mul(B - y, sat));
        } else {
            R = clamp01_fast(R);
            G = clamp01_fast(G);
            B = clamp01_fast(B);
        }
        if (p->hue_shift != 0) {
            fx_t h = p->hue_shift;
            fx_t rr = R, gg = G, bb = B;
            R = clamp01_fast(rr + fx_mul(gg - rr, h));
            G = clamp01_fast(gg + fx_mul(bb - gg, h));
            B = clamp01_fast(bb + fx_mul(rr - bb, h));
        }
        *r = R; *g = G; *b = B;
    }
}

/* ---- Optional x86-64 AVX2 integer SIMD kernels (runtime-dispatched, 0 float) ---- */

#if SL_HAVE_X86_AVX2_DISPATCH
/* Build packed 64-bit tone+diff pairs: low32 = tone[i], high32 = tone[i+1] - tone[i]. */
static inline void build_tone_td64(uint64_t td[SL_TONE_LUT_N], const fx_t *tone65) {
    int i;
    for (i = 0; i < SL_TONE_LUT_N; i++) {
        uint32_t t0 = (uint32_t)tone65[i];
        uint32_t d  = (uint32_t)(tone65[i + 1] - tone65[i]);
        td[i] = (uint64_t)t0 | ((uint64_t)d << 32);
    }
}

/* Zero-gather AVX2 tone lookup: pack 8 indices into one uint64_t (1 vmovq instead of 8 vpextrd). */
__attribute__((target("avx2"), always_inline))
static inline __m256i tone_01_avx2_td(const uint64_t *td, __m256i v, __m256i v_ffff) {
    __m256i pos  = _mm256_sub_epi32(_mm256_slli_epi32(v, 6), v);
    __m256i vidx = _mm256_srli_epi32(pos, 16);
    __m256i frac = _mm256_and_si256(pos, v_ffff);
    __m128i p16  = _mm_packus_epi32(_mm256_castsi256_si128(vidx),
                                    _mm256_extracti128_si256(vidx, 1));
    uint64_t ix  = (uint64_t)_mm_cvtsi128_si64(_mm_packus_epi16(p16, p16));
    __m256i lo = _mm256_setr_epi64x(
        (int64_t)td[(ix      ) & 0xFFu], (int64_t)td[(ix >>  8) & 0xFFu],
        (int64_t)td[(ix >> 32) & 0xFFu], (int64_t)td[(ix >> 40) & 0xFFu]);
    __m256i hi = _mm256_setr_epi64x(
        (int64_t)td[(ix >> 16) & 0xFFu], (int64_t)td[(ix >> 24) & 0xFFu],
        (int64_t)td[(ix >> 48) & 0xFFu], (int64_t)td[(ix >> 56)        ]);
    __m256i p0 = _mm256_unpacklo_epi32(lo, hi);
    __m256i p1 = _mm256_unpackhi_epi32(lo, hi);
    __m256i t0 = _mm256_unpacklo_epi32(p0, p1);
    __m256i d  = _mm256_unpackhi_epi32(p0, p1);
    return _mm256_add_epi32(t0, _mm256_srli_epi32(_mm256_mullo_epi32(d, frac), 16));
}

/* Encode 8 linear Q16 RGB pixels to interleaved sRGB8. */
__attribute__((target("avx2"), always_inline))
static inline void sl_avx2_encode_rgb8_store(unsigned char *dst,
                                             __m256i vr, __m256i vg, __m256i vb) {
    __m256i ir = _mm256_srli_epi32(_mm256_sub_epi32(_mm256_slli_epi32(vr, 12), vr), 16);
    __m256i ig = _mm256_srli_epi32(_mm256_sub_epi32(_mm256_slli_epi32(vg, 12), vg), 16);
    __m256i ib = _mm256_srli_epi32(_mm256_sub_epi32(_mm256_slli_epi32(vb, 12), vb), 16);
    uint32_t ar[8], ag[8], ab[8];
    const uint8_t *lut = sl_lin_to_srgb_lut;
    _mm256_storeu_si256((__m256i *)ar, ir);
    _mm256_storeu_si256((__m256i *)ag, ig);
    _mm256_storeu_si256((__m256i *)ab, ib);
    dst[0]  = lut[ar[0]]; dst[1]  = lut[ag[0]]; dst[2]  = lut[ab[0]];
    dst[3]  = lut[ar[1]]; dst[4]  = lut[ag[1]]; dst[5]  = lut[ab[1]];
    dst[6]  = lut[ar[2]]; dst[7]  = lut[ag[2]]; dst[8]  = lut[ab[2]];
    dst[9]  = lut[ar[3]]; dst[10] = lut[ag[3]]; dst[11] = lut[ab[3]];
    dst[12] = lut[ar[4]]; dst[13] = lut[ag[4]]; dst[14] = lut[ab[4]];
    dst[15] = lut[ar[5]]; dst[16] = lut[ag[5]]; dst[17] = lut[ab[5]];
    dst[18] = lut[ar[6]]; dst[19] = lut[ag[6]]; dst[20] = lut[ab[6]];
    dst[21] = lut[ar[7]]; dst[22] = lut[ag[7]]; dst[23] = lut[ab[7]];
}

/* Load 8 RGB pixels through 12 KB precomputed WB+CCM LUT and transpose to r2, g2, b2 (0 muls). */
__attribute__((target("avx2"), always_inline))
static inline void sl_avx2_load_ccm8(const sl_ccm_luts_t *L, const unsigned char *src,
                                     __m256i *r2, __m256i *g2, __m256i *b2) {
    const int32_t (*lt)[4] = L->t;
    __m128i p0 = _mm_add_epi32(_mm_add_epi32(_mm_loadu_si128((const __m128i *)lt[src[0]]),
                                             _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[1] + 256u])),
                               _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[2] + 512u]));
    __m128i p1 = _mm_add_epi32(_mm_add_epi32(_mm_loadu_si128((const __m128i *)lt[src[3]]),
                                             _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[4] + 256u])),
                               _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[5] + 512u]));
    __m128i p2 = _mm_add_epi32(_mm_add_epi32(_mm_loadu_si128((const __m128i *)lt[src[6]]),
                                             _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[7] + 256u])),
                               _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[8] + 512u]));
    __m128i p3 = _mm_add_epi32(_mm_add_epi32(_mm_loadu_si128((const __m128i *)lt[src[9]]),
                                             _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[10] + 256u])),
                               _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[11] + 512u]));
    __m128i p4 = _mm_add_epi32(_mm_add_epi32(_mm_loadu_si128((const __m128i *)lt[src[12]]),
                                             _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[13] + 256u])),
                               _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[14] + 512u]));
    __m128i p5 = _mm_add_epi32(_mm_add_epi32(_mm_loadu_si128((const __m128i *)lt[src[15]]),
                                             _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[16] + 256u])),
                               _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[17] + 512u]));
    __m128i p6 = _mm_add_epi32(_mm_add_epi32(_mm_loadu_si128((const __m128i *)lt[src[18]]),
                                             _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[19] + 256u])),
                               _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[20] + 512u]));
    __m128i p7 = _mm_add_epi32(_mm_add_epi32(_mm_loadu_si128((const __m128i *)lt[src[21]]),
                                             _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[22] + 256u])),
                               _mm_loadu_si128((const __m128i *)lt[(uint32_t)src[23] + 512u]));
    __m256i q0 = _mm256_inserti128_si256(_mm256_castsi128_si256(p0), p4, 1);
    __m256i q1 = _mm256_inserti128_si256(_mm256_castsi128_si256(p1), p5, 1);
    __m256i q2 = _mm256_inserti128_si256(_mm256_castsi128_si256(p2), p6, 1);
    __m256i q3 = _mm256_inserti128_si256(_mm256_castsi128_si256(p3), p7, 1);
    __m256i t0 = _mm256_unpacklo_epi32(q0, q1);
    __m256i t1 = _mm256_unpacklo_epi32(q2, q3);
    __m256i t2 = _mm256_unpackhi_epi32(q0, q1);
    __m256i t3 = _mm256_unpackhi_epi32(q2, q3);
    *r2 = _mm256_unpacklo_epi64(t0, t1);
    *g2 = _mm256_unpackhi_epi64(t0, t1);
    *b2 = _mm256_unpacklo_epi64(t2, t3);
}

/* 8-pixel AVX2 CCM-LUT color pipeline (0 WB/CCM muls, handles arbitrary WB/CCM). */
__attribute__((target("avx2")))
static int pixel_row_ccm_avx2(const sl_ccm_luts_t *L, const sl_profile_t *p,
                              const uint64_t *td, uint16_t fl,
                              const unsigned char *src, unsigned char *dst, int w) {
    const __m256i v_zero  = _mm256_setzero_si256();
    const __m256i v_one   = _mm256_set1_epi32(FX_ONE);
    const __m256i v_ffff  = _mm256_set1_epi32(FX_ONE - 1);
    const int do_sat = !(fl & PX_NO_SAT);
    const int do_hue = !(fl & PX_NO_HUE);
    const __m256i v_19595 = _mm256_set1_epi32(19595);
    const __m256i v_38470 = _mm256_set1_epi32(38470);
    const __m256i v_7471  = _mm256_set1_epi32(7471);
    const __m256i v_sat_d = _mm256_set1_epi32(p->saturation - FX_ONE);
    const __m256i v_hue   = _mm256_set1_epi32(p->hue_shift);
    int x = 0;

    for (; x + 8 <= w; x += 8, src += 24, dst += 24) {
        __m256i r2, g2, b2, vr, vg, vb;
        sl_avx2_load_ccm8(L, src, &r2, &g2, &b2);
        r2 = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, r2));
        g2 = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, g2));
        b2 = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, b2));
        vr = tone_01_avx2_td(td, r2, v_ffff);
        vg = tone_01_avx2_td(td, g2, v_ffff);
        vb = tone_01_avx2_td(td, b2, v_ffff);
        if (do_sat) {
            __m256i vy = _mm256_add_epi32(
                _mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(vr, v_19595), 16),
                                 _mm256_srli_epi32(_mm256_mullo_epi32(vg, v_38470), 16)),
                _mm256_srli_epi32(_mm256_mullo_epi32(vb, v_7471), 16));
            vr = _mm256_add_epi32(vr, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(vr, vy), v_sat_d), 16));
            vg = _mm256_add_epi32(vg, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(vg, vy), v_sat_d), 16));
            vb = _mm256_add_epi32(vb, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(vb, vy), v_sat_d), 16));
            vr = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vr));
            vg = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vg));
            vb = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vb));
        }
        if (do_hue) {
            __m256i rr = vr, gg = vg, bb = vb;
            vr = _mm256_add_epi32(rr, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(gg, rr), v_hue), 16));
            vg = _mm256_add_epi32(gg, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(bb, gg), v_hue), 16));
            vb = _mm256_add_epi32(bb, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(rr, bb), v_hue), 16));
            vr = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vr));
            vg = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vg));
            vb = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vb));
        }
        sl_avx2_encode_rgb8_store(dst, vr, vg, vb);
    }
    return x;
}

/* 8-pixel AVX2 color pipeline (compact for Op-Cache, zero gathers, zero float). */
__attribute__((target("avx2")))
static int pixel_row_color_avx2(const sl_profile_t *p, const uint64_t *td,
                                const fx_t *lut_r, const fx_t *lut_g, const fx_t *lut_b,
                                int do_wb, uint16_t fl,
                                const unsigned char *src, unsigned char *dst, int w) {
    const __m256i v_zero = _mm256_setzero_si256();
    const __m256i v_one  = _mm256_set1_epi32(FX_ONE);
    const __m256i v_ffff = _mm256_set1_epi32(FX_ONE - 1);
    const int32_t wb_rd = do_wb ? (p->wb_r - FX_ONE) : 0;
    const int32_t wb_gd = do_wb ? (p->wb_g - FX_ONE) : 0;
    const int32_t wb_bd = do_wb ? (p->wb_b - FX_ONE) : 0;
    const __m256i v_wbrd = _mm256_set1_epi32(wb_rd);
    const __m256i v_wbgd = _mm256_set1_epi32(wb_gd);
    const __m256i v_wbbd = _mm256_set1_epi32(wb_bd);
    const __m256i v_m0d  = _mm256_set1_epi32(p->ccm.m[0] - FX_ONE);
    const __m256i v_m1   = _mm256_set1_epi32(p->ccm.m[1]);
    const __m256i v_m2   = _mm256_set1_epi32(p->ccm.m[2]);
    const __m256i v_m3   = _mm256_set1_epi32(p->ccm.m[3]);
    const __m256i v_m4d  = _mm256_set1_epi32(p->ccm.m[4] - FX_ONE);
    const __m256i v_m5   = _mm256_set1_epi32(p->ccm.m[5]);
    const __m256i v_m6   = _mm256_set1_epi32(p->ccm.m[6]);
    const __m256i v_m7   = _mm256_set1_epi32(p->ccm.m[7]);
    const __m256i v_m8d  = _mm256_set1_epi32(p->ccm.m[8] - FX_ONE);
    const int do_sat = !(fl & PX_NO_SAT);
    const int do_hue = !(fl & PX_NO_HUE);
    const __m256i v_19595 = _mm256_set1_epi32(19595);
    const __m256i v_38470 = _mm256_set1_epi32(38470);
    const __m256i v_7471  = _mm256_set1_epi32(7471);
    const __m256i v_sat_d = _mm256_set1_epi32(p->saturation - FX_ONE);
    const __m256i v_hue   = _mm256_set1_epi32(p->hue_shift);
    int x = 0;

    for (; x + 8 <= w; x += 8, src += 24, dst += 24) {
        __m256i vr = _mm256_setr_epi32(
            lut_r[src[0]],  lut_r[src[3]],  lut_r[src[6]],  lut_r[src[9]],
            lut_r[src[12]], lut_r[src[15]], lut_r[src[18]], lut_r[src[21]]);
        __m256i vg = _mm256_setr_epi32(
            lut_g[src[1]],  lut_g[src[4]],  lut_g[src[7]],  lut_g[src[10]],
            lut_g[src[13]], lut_g[src[16]], lut_g[src[19]], lut_g[src[22]]);
        __m256i vb = _mm256_setr_epi32(
            lut_b[src[2]],  lut_b[src[5]],  lut_b[src[8]],  lut_b[src[11]],
            lut_b[src[14]], lut_b[src[17]], lut_b[src[20]], lut_b[src[23]]);

        if (wb_rd) {
            vr = _mm256_add_epi32(vr, _mm256_srai_epi32(_mm256_mullo_epi32(vr, v_wbrd), 16));
            vr = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vr));
        }
        if (wb_gd) {
            vg = _mm256_add_epi32(vg, _mm256_srai_epi32(_mm256_mullo_epi32(vg, v_wbgd), 16));
            vg = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vg));
        }
        if (wb_bd) {
            vb = _mm256_add_epi32(vb, _mm256_srai_epi32(_mm256_mullo_epi32(vb, v_wbbd), 16));
            vb = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vb));
        }

        __m256i r2 = _mm256_add_epi32(
            _mm256_add_epi32(vr, _mm256_srai_epi32(_mm256_mullo_epi32(vr, v_m0d), 16)),
            _mm256_add_epi32(_mm256_srai_epi32(_mm256_mullo_epi32(vg, v_m1), 16),
                             _mm256_srai_epi32(_mm256_mullo_epi32(vb, v_m2), 16)));
        __m256i g2 = _mm256_add_epi32(
            _mm256_add_epi32(_mm256_srai_epi32(_mm256_mullo_epi32(vr, v_m3), 16), vg),
            _mm256_add_epi32(_mm256_srai_epi32(_mm256_mullo_epi32(vg, v_m4d), 16),
                             _mm256_srai_epi32(_mm256_mullo_epi32(vb, v_m5), 16)));
        __m256i b2 = _mm256_add_epi32(
            _mm256_add_epi32(_mm256_srai_epi32(_mm256_mullo_epi32(vr, v_m6), 16),
                             _mm256_srai_epi32(_mm256_mullo_epi32(vg, v_m7), 16)),
            _mm256_add_epi32(vb, _mm256_srai_epi32(_mm256_mullo_epi32(vb, v_m8d), 16)));

        r2 = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, r2));
        g2 = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, g2));
        b2 = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, b2));

        vr = tone_01_avx2_td(td, r2, v_ffff);
        vg = tone_01_avx2_td(td, g2, v_ffff);
        vb = tone_01_avx2_td(td, b2, v_ffff);

        if (do_sat) {
            __m256i vy = _mm256_add_epi32(
                _mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(vr, v_19595), 16),
                                 _mm256_srli_epi32(_mm256_mullo_epi32(vg, v_38470), 16)),
                _mm256_srli_epi32(_mm256_mullo_epi32(vb, v_7471), 16));
            vr = _mm256_add_epi32(vr, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(vr, vy), v_sat_d), 16));
            vg = _mm256_add_epi32(vg, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(vg, vy), v_sat_d), 16));
            vb = _mm256_add_epi32(vb, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(vb, vy), v_sat_d), 16));
            vr = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vr));
            vg = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vg));
            vb = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vb));
        }
        if (do_hue) {
            __m256i rr = vr, gg = vg, bb = vb;
            vr = _mm256_add_epi32(rr, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(gg, rr), v_hue), 16));
            vg = _mm256_add_epi32(gg, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(bb, gg), v_hue), 16));
            vb = _mm256_add_epi32(bb, _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_sub_epi32(rr, bb), v_hue), 16));
            vr = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vr));
            vg = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vg));
            vb = _mm256_min_epi32(v_one, _mm256_max_epi32(v_zero, vb));
        }

        sl_avx2_encode_rgb8_store(dst, vr, vg, vb);
    }
    return x;
}

/* Fused B&W (identity WB/CCM, push 1x or 2x) + optional gs==1 grain in AVX2 (zero gather). */
__attribute__((target("avx2")))
static int pixel_row_bw_avx2(const uint64_t *td, int push_2x,
                             const unsigned char *src, unsigned char *dst, int w,
                             int do_grain, int y, uint32_t u_int, uint32_t seed) {
    const __m256i v_one  = _mm256_set1_epi32(FX_ONE);
    const __m256i v_ffff = _mm256_set1_epi32(FX_ONE - 1);
    const __m256i v_19595 = _mm256_set1_epi32(19595);
    const __m256i v_38470 = _mm256_set1_epi32(38470);
    const __m256i v_7471  = _mm256_set1_epi32(7471);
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
    __m256i v_xh = _mm256_setr_epi32(
        0, (int32_t)(73856093u * 1u), (int32_t)(73856093u * 2u), (int32_t)(73856093u * 3u),
        (int32_t)(73856093u * 4u), (int32_t)(73856093u * 5u), (int32_t)(73856093u * 6u), (int32_t)(73856093u * 7u));
    int x = 0;

    for (; x + 8 <= w; x += 8, src += 24, dst += 24) {
        __m256i vr = _mm256_setr_epi32(
            sl_srgb_to_lin_lut[src[0]],  sl_srgb_to_lin_lut[src[3]],
            sl_srgb_to_lin_lut[src[6]],  sl_srgb_to_lin_lut[src[9]],
            sl_srgb_to_lin_lut[src[12]], sl_srgb_to_lin_lut[src[15]],
            sl_srgb_to_lin_lut[src[18]], sl_srgb_to_lin_lut[src[21]]);
        __m256i vg = _mm256_setr_epi32(
            sl_srgb_to_lin_lut[src[1]],  sl_srgb_to_lin_lut[src[4]],
            sl_srgb_to_lin_lut[src[7]],  sl_srgb_to_lin_lut[src[10]],
            sl_srgb_to_lin_lut[src[13]], sl_srgb_to_lin_lut[src[16]],
            sl_srgb_to_lin_lut[src[19]], sl_srgb_to_lin_lut[src[22]]);
        __m256i vb = _mm256_setr_epi32(
            sl_srgb_to_lin_lut[src[2]],  sl_srgb_to_lin_lut[src[5]],
            sl_srgb_to_lin_lut[src[8]],  sl_srgb_to_lin_lut[src[11]],
            sl_srgb_to_lin_lut[src[14]], sl_srgb_to_lin_lut[src[17]],
            sl_srgb_to_lin_lut[src[20]], sl_srgb_to_lin_lut[src[23]]);
        if (push_2x) {
            vr = _mm256_min_epi32(v_one, _mm256_slli_epi32(vr, 1));
            vg = _mm256_min_epi32(v_one, _mm256_slli_epi32(vg, 1));
            vb = _mm256_min_epi32(v_one, _mm256_slli_epi32(vb, 1));
        }
        vr = tone_01_avx2_td(td, vr, v_ffff);
        vg = tone_01_avx2_td(td, vg, v_ffff);
        vb = tone_01_avx2_td(td, vb, v_ffff);
        __m256i vy = _mm256_add_epi32(
            _mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(vr, v_19595), 16),
                             _mm256_srli_epi32(_mm256_mullo_epi32(vg, v_38470), 16)),
            _mm256_srli_epi32(_mm256_mullo_epi32(vb, v_7471), 16));
        __m256i iy = _mm256_srli_epi32(_mm256_sub_epi32(_mm256_slli_epi32(vy, 12), vy), 16);
        uint32_t ay[8];
        _mm256_storeu_si256((__m256i *)ay, iy);
        if (!do_grain) {
            __m128i v8 = _mm_setr_epi8(
                (char)sl_lin_to_srgb_lut[ay[0]], (char)sl_lin_to_srgb_lut[ay[1]],
                (char)sl_lin_to_srgb_lut[ay[2]], (char)sl_lin_to_srgb_lut[ay[3]],
                (char)sl_lin_to_srgb_lut[ay[4]], (char)sl_lin_to_srgb_lut[ay[5]],
                (char)sl_lin_to_srgb_lut[ay[6]], (char)sl_lin_to_srgb_lut[ay[7]],
                0, 0, 0, 0, 0, 0, 0, 0);
            sl_avx2_store_bw8_u8(dst, v8);
        } else {
            __m256i vv = _mm256_setr_epi32(
                sl_lin_to_srgb_lut[ay[0]], sl_lin_to_srgb_lut[ay[1]],
                sl_lin_to_srgb_lut[ay[2]], sl_lin_to_srgb_lut[ay[3]],
                sl_lin_to_srgb_lut[ay[4]], sl_lin_to_srgb_lut[ay[5]],
                sl_lin_to_srgb_lut[ay[6]], sl_lin_to_srgb_lut[ay[7]]);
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
            sl_avx2_store_bw8_u8(dst, sl_avx2_pack_u32x8_u8(vo));
        }
    }
    return x;
}
/* Fused 1-pass B&W using yr/yg/yb[256] LUTs + optional gs==1 AVX2 grain. */
__attribute__((target("avx2")))
static void pixel_row_bw_lut_avx2(const uint16_t *yr, const uint16_t *yg, const uint16_t *yb,
                                  const unsigned char *src, unsigned char *dst, int w,
                                  int do_grain, int y, uint32_t u_int, uint32_t seed) {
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
    __m256i v_xh = _mm256_setr_epi32(
        0, (int32_t)(73856093u * 1u), (int32_t)(73856093u * 2u), (int32_t)(73856093u * 3u),
        (int32_t)(73856093u * 4u), (int32_t)(73856093u * 5u), (int32_t)(73856093u * 6u), (int32_t)(73856093u * 7u));
    int x = 0;

    for (; x + 8 <= w; x += 8, src += 24, dst += 24) {
        uint32_t y0 = (uint32_t)yr[src[0]]  + (uint32_t)yg[src[1]]  + (uint32_t)yb[src[2]];
        uint32_t y1 = (uint32_t)yr[src[3]]  + (uint32_t)yg[src[4]]  + (uint32_t)yb[src[5]];
        uint32_t y2 = (uint32_t)yr[src[6]]  + (uint32_t)yg[src[7]]  + (uint32_t)yb[src[8]];
        uint32_t y3 = (uint32_t)yr[src[9]]  + (uint32_t)yg[src[10]] + (uint32_t)yb[src[11]];
        uint32_t y4 = (uint32_t)yr[src[12]] + (uint32_t)yg[src[13]] + (uint32_t)yb[src[14]];
        uint32_t y5 = (uint32_t)yr[src[15]] + (uint32_t)yg[src[16]] + (uint32_t)yb[src[17]];
        uint32_t y6 = (uint32_t)yr[src[18]] + (uint32_t)yg[src[19]] + (uint32_t)yb[src[20]];
        uint32_t y7 = (uint32_t)yr[src[21]] + (uint32_t)yg[src[22]] + (uint32_t)yb[src[23]];
        uint8_t e0 = sl_lin_to_srgb_lut[((y0 << 12) - y0) >> FX_SHIFT];
        uint8_t e1 = sl_lin_to_srgb_lut[((y1 << 12) - y1) >> FX_SHIFT];
        uint8_t e2 = sl_lin_to_srgb_lut[((y2 << 12) - y2) >> FX_SHIFT];
        uint8_t e3 = sl_lin_to_srgb_lut[((y3 << 12) - y3) >> FX_SHIFT];
        uint8_t e4 = sl_lin_to_srgb_lut[((y4 << 12) - y4) >> FX_SHIFT];
        uint8_t e5 = sl_lin_to_srgb_lut[((y5 << 12) - y5) >> FX_SHIFT];
        uint8_t e6 = sl_lin_to_srgb_lut[((y6 << 12) - y6) >> FX_SHIFT];
        uint8_t e7 = sl_lin_to_srgb_lut[((y7 << 12) - y7) >> FX_SHIFT];
        if (!do_grain) {
            __m128i v8 = _mm_setr_epi8((char)e0, (char)e1, (char)e2, (char)e3,
                                       (char)e4, (char)e5, (char)e6, (char)e7,
                                       0, 0, 0, 0, 0, 0, 0, 0);
            sl_avx2_store_bw8_u8(dst, v8);
        } else {
            __m256i vv = _mm256_setr_epi32(e0, e1, e2, e3, e4, e5, e6, e7);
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
            sl_avx2_store_bw8_u8(dst, sl_avx2_pack_u32x8_u8(vo));
        }
    }
    if (x < w) {
        uint32_t y_part = (uint32_t)y * 19349663u ^ seed;
        uint32_t xh = (uint32_t)x * 73856093u;
        for (; x < w; x++, src += 3, dst += 3) {
            uint32_t yv = (uint32_t)yr[src[0]] + (uint32_t)yg[src[1]] + (uint32_t)yb[src[2]];
            uint32_t v = sl_lin_to_srgb_lut[((yv << 12) - yv) >> FX_SHIFT];
            uint8_t out = (uint8_t)v;
            if (do_grain) {
                uint32_t wgt = (v < 128u) ? (v << 1) : (510u - (v << 1));
                uint32_t scale = (u_int * wgt) >> FX_SHIFT;
                uint32_t hv = sl_grain_hash32(xh ^ y_part);
                int32_t nz = (int32_t)(hv & 0xFFu) - 128;
                int32_t sgn = nz >> 31;
                uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
                int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
                xh += 73856093u;
                out = sl_clamp_u8((int32_t)v + amt);
            }
            dst[0] = out; dst[1] = out; dst[2] = out;
        }
    }
}

__attribute__((target("avx2")))
static void build_bw_luts_avx2(uint16_t yr[256], uint16_t yg[256], uint16_t yb[256],
                               const uint64_t *td, int push_2x) {
    const __m256i v_one  = _mm256_set1_epi32(FX_ONE);
    const __m256i v_ffff = _mm256_set1_epi32(FX_ONE - 1);
    const __m256i v_19595 = _mm256_set1_epi32(19595);
    const __m256i v_38470 = _mm256_set1_epi32(38470);
    const __m256i v_7471  = _mm256_set1_epi32(7471);
    int c;
    for (c = 0; c < 256; c += 8) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(sl_srgb_to_lin_lut + c));
        if (push_2x) v = _mm256_min_epi32(v_one, _mm256_slli_epi32(v, 1));
        v = tone_01_avx2_td(td, v, v_ffff);
        __m256i vr = _mm256_srli_epi32(_mm256_mullo_epi32(v, v_19595), 16);
        __m256i vg = _mm256_srli_epi32(_mm256_mullo_epi32(v, v_38470), 16);
        __m256i vb = _mm256_srli_epi32(_mm256_mullo_epi32(v, v_7471), 16);
        _mm_storeu_si128((__m128i *)(yr + c), _mm_packus_epi32(_mm256_castsi256_si128(vr), _mm256_extracti128_si256(vr, 1)));
        _mm_storeu_si128((__m128i *)(yg + c), _mm_packus_epi32(_mm256_castsi256_si128(vg), _mm256_extracti128_si256(vg, 1)));
        _mm_storeu_si128((__m128i *)(yb + c), _mm_packus_epi32(_mm256_castsi256_si128(vb), _mm256_extracti128_si256(vb, 1)));
    }
}
#endif /* SL_HAVE_X86_AVX2_DISPATCH */

/* ---- Direct (zero-table-setup) row pixel transform for streaming and tiny images ---- */

static void pixel_row_fallback(const sl_profile_t *p, const fx_t *tone65, fx_t push_gain,
                               const unsigned char *src, unsigned char *dst, int w) {
    sl_film_t tmp_f;
    int x;
    tmp_f.p = p;
    memcpy(tmp_f.tone, tone65, sizeof(tmp_f.tone));
    tmp_f.push_gain = push_gain;
    for (x = 0; x < w; x++, src += 3, dst += 3) {
        fx_t r = sl_srgb_to_lin_lut[src[0]];
        fx_t g = sl_srgb_to_lin_lut[src[1]];
        fx_t b = sl_srgb_to_lin_lut[src[2]];
        sl_film_pixel(&tmp_f, &r, &g, &b);
        dst[0] = sl_linear_to_srgb8(r);
        dst[1] = sl_linear_to_srgb8(g);
        dst[2] = sl_linear_to_srgb8(b);
    }
}

/* Fused B&W row with per-row LUT (used by streaming when width is wide enough on non-AVX2). */
static void pixel_row_bw_lut_fused(const fx_t *tone65, uint16_t fl, int push_2x,
                                   const unsigned char *src, unsigned char *dst, int w,
                                   int do_grain, int y, int gs, fx_t g_int, uint32_t seed) {
    uint16_t yr[256], yg[256], yb[256];
    int c, x;
#if SL_HAVE_ARMV5TE_DSP
    const uint32_t c_rb = sl_pack_s16(19595, 7471);
    const uint32_t c_gs = sl_pack_s16(-27066, 4095);
    const int s15 = (fl & PX_TONE_S15) != 0;
#else
    (void)fl;
#endif
    for (c = 0; c < 256; c++) {
        fx_t v = sl_srgb_to_lin_lut[c];
        if (push_2x) {
            v <<= 1;
            if (v >= FX_ONE) {
                fx_t t = tone65[SL_TONE_LUT_N - 1];
                uint16_t rr = (uint16_t)(((uint32_t)t * 19595u) >> FX_SHIFT);
                uint16_t gg = (uint16_t)(((uint32_t)t * 38470u) >> FX_SHIFT);
                uint16_t bb = (uint16_t)(((uint32_t)t *  7471u) >> FX_SHIFT);
                for (; c < 256; c++) { yr[c] = rr; yg[c] = gg; yb[c] = bb; }
                break;
            }
        }
#if SL_HAVE_ARMV5TE_DSP
        v = s15 ? tone_lookup_01_s15(tone65, v) : tone_lookup_01(tone65, v);
        yr[c] = (uint16_t)sl_smulwb(v, c_rb);
        yg[c] = (uint16_t)(v + sl_smulwb(v, c_gs));
        yb[c] = (uint16_t)sl_smulwt(v, c_rb);
#else
        v = tone_lookup_01(tone65, v);
        yr[c] = (uint16_t)(((uint32_t)v * 19595u) >> FX_SHIFT);
        yg[c] = (uint16_t)(((uint32_t)v * 38470u) >> FX_SHIFT);
        yb[c] = (uint16_t)(((uint32_t)v *  7471u) >> FX_SHIFT);
#endif
    }
    if (!do_grain) {
        for (x = 0; x < w; x++, src += 3, dst += 3) {
            uint32_t yv = (uint32_t)yr[src[0]] + (uint32_t)yg[src[1]] + (uint32_t)yb[src[2]];
#if SL_HAVE_ARMV5TE_DSP
            uint8_t enc = sl_lin_to_srgb_lut[sl_smulwt((int32_t)yv, c_gs)];
#else
            uint8_t enc = sl_lin_to_srgb_lut[((yv << 12) - yv) >> FX_SHIFT];
#endif
            dst[0] = enc; dst[1] = enc; dst[2] = enc;
        }
    } else if (gs == 1) {
        uint32_t u_int = (uint32_t)g_int;
        uint32_t y_part = (uint32_t)y * 19349663u ^ seed;
        uint32_t xh = 0;
        for (x = 0; x < w; x++, src += 3, dst += 3) {
            uint32_t yv = (uint32_t)yr[src[0]] + (uint32_t)yg[src[1]] + (uint32_t)yb[src[2]];
#if SL_HAVE_ARMV5TE_DSP
            uint32_t v = sl_lin_to_srgb_lut[sl_smulwt((int32_t)yv, c_gs)];
#else
            uint32_t v = sl_lin_to_srgb_lut[((yv << 12) - yv) >> FX_SHIFT];
#endif
            uint32_t wgt = (v < 128u) ? (v << 1) : (510u - (v << 1));
            uint32_t scale = sl_grain_scale_fast(u_int, wgt);
            uint32_t hv = sl_grain_hash32(xh ^ y_part);
            int32_t nz = (int32_t)(hv & 0xFFu) - 128;
            int32_t sgn = nz >> 31;
            uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
            int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
            uint8_t out = sl_clamp_u8((int32_t)v + amt);
            xh += 73856093u;
            dst[0] = out; dst[1] = out; dst[2] = out;
        }
    } else {
        for (x = 0; x < w; x++, src += 3, dst += 3) {
            uint32_t yv = (uint32_t)yr[src[0]] + (uint32_t)yg[src[1]] + (uint32_t)yb[src[2]];
#if SL_HAVE_ARMV5TE_DSP
            uint8_t enc = sl_lin_to_srgb_lut[sl_smulwt((int32_t)yv, c_gs)];
#else
            uint8_t enc = sl_lin_to_srgb_lut[((yv << 12) - yv) >> FX_SHIFT];
#endif
            dst[0] = enc; dst[1] = enc; dst[2] = enc;
        }
        sl_grain_row_bw_fast(dst - (size_t)w * 3u, w, y, gs, g_int, seed);
    }
}

static void pixel_row_direct(const sl_profile_t *p, const fx_t *tone65, fx_t push_gain,
                             uint16_t fl, const unsigned char *src, unsigned char *dst, int w) {
    int x = 0;
    /* Fast B&W with identity WB + identity CCM + monotone tone (Delta3200/HP5/TMax/TriX) */
    if ((fl & (PX_IS_BW | PX_ID_WB | PX_ID_CCM | PX_TONE_FAST)) ==
        (PX_IS_BW | PX_ID_WB | PX_ID_CCM | PX_TONE_FAST)) {
        if ((fl & (PX_NO_PUSH | PX_PUSH_2X)) != 0) {
            int push_2x = (fl & PX_PUSH_2X) != 0;
#if SL_HAVE_X86_AVX2_DISPATCH
            if (w >= 8 && __builtin_cpu_supports("avx2")) {
                uint64_t td[SL_TONE_LUT_N];
                build_tone_td64(td, tone65);
                x = pixel_row_bw_avx2(td, push_2x, src, dst, w, 0, 0, 0, 0);
                src += (size_t)x * 3u;
                dst += (size_t)x * 3u;
            }
#endif
            if (!push_2x) {
                for (; x < w; x++, src += 3, dst += 3) {
                    fx_t r = tone_lookup_01(tone65, sl_srgb_to_lin_lut[src[0]]);
                    fx_t g = tone_lookup_01(tone65, sl_srgb_to_lin_lut[src[1]]);
                    fx_t b = tone_lookup_01(tone65, sl_srgb_to_lin_lut[src[2]]);
                    uint8_t enc = sl_linear_to_srgb8_01(luma_01(r, g, b));
                    dst[0] = enc; dst[1] = enc; dst[2] = enc;
                }
            } else {
                for (; x < w; x++, src += 3, dst += 3) {
                    fx_t r = sl_srgb_to_lin_lut[src[0]] << 1;
                    fx_t g = sl_srgb_to_lin_lut[src[1]] << 1;
                    fx_t b = sl_srgb_to_lin_lut[src[2]] << 1;
                    if (r > FX_ONE) r = FX_ONE;
                    if (g > FX_ONE) g = FX_ONE;
                    if (b > FX_ONE) b = FX_ONE;
                    r = tone_lookup_01(tone65, r);
                    g = tone_lookup_01(tone65, g);
                    b = tone_lookup_01(tone65, b);
                    {
                        uint8_t enc = sl_linear_to_srgb8_01(luma_01(r, g, b));
                        dst[0] = enc; dst[1] = enc; dst[2] = enc;
                    }
                }
            }
            return;
        }
    }

    /* Fast color 3x3 CCM + 32-bit WB/CCM/tone/sat/hue (all 9 color stocks) */
    if ((fl & (PX_TONE_FAST | PX_FAST_WB | PX_FAST_CCM | PX_NO_PUSH)) ==
        (PX_TONE_FAST | PX_FAST_WB | PX_FAST_CCM | PX_NO_PUSH) && !(fl & PX_IS_BW) &&
        (fl & PX_FAST_SAT) && (fl & PX_FAST_HUE)) {
#if SL_HAVE_X86_AVX2_DISPATCH
        if (w >= 8 && __builtin_cpu_supports("avx2")) {
            uint64_t td[SL_TONE_LUT_N];
            build_tone_td64(td, tone65);
            x = pixel_row_color_avx2(p, td, sl_srgb_to_lin_lut, sl_srgb_to_lin_lut,
                                     sl_srgb_to_lin_lut, (fl & PX_ID_WB) == 0, fl,
                                     src, dst, w);
            if (x == w) return;
            src += (size_t)x * 3u;
            dst += (size_t)x * 3u;
        }
#endif
#if SL_HAVE_ARMV5TE_DSP
        if (fl & PX_TONE_S15) {
            /* Pack all 12 WB+CCM s15 coeffs into 6 registers -> smulwb/smulwt + add (no CPSR.Q, zero spills). */
            const uint32_t c_wrg  = sl_pack_s16(p->wb_r - FX_ONE, p->wb_g - FX_ONE);
            const uint32_t c_wbm8 = sl_pack_s16(p->wb_b - FX_ONE, p->ccm.m[8] - FX_ONE);
            const uint32_t c_m01  = sl_pack_s16(p->ccm.m[0] - FX_ONE, p->ccm.m[1]);
            const uint32_t c_m23  = sl_pack_s16(p->ccm.m[2], p->ccm.m[3]);
            const uint32_t c_m45  = sl_pack_s16(p->ccm.m[4] - FX_ONE, p->ccm.m[5]);
            const uint32_t c_m67  = sl_pack_s16(p->ccm.m[6], p->ccm.m[7]);
            const uint32_t c_lrb  = sl_pack_s16(19595, 7471);
            const uint32_t c_lgs  = sl_pack_s16(-27066, 4095);
            if ((fl & (PX_NO_SAT | PX_NO_HUE)) == (PX_NO_SAT | PX_NO_HUE)) {
                for (; x < w; x++, src += 3, dst += 3) {
                    fx_t r = sl_srgb_to_lin_lut[src[0]];
                    fx_t g = sl_srgb_to_lin_lut[src[1]];
                    fx_t b = sl_srgb_to_lin_lut[src[2]];
                    r = clamp01_fast(r + sl_smulwb(r, c_wrg));
                    g = clamp01_fast(g + sl_smulwt(g, c_wrg));
                    b = clamp01_fast(b + sl_smulwb(b, c_wbm8));
                    {
                        fx_t r2 = clamp01_fast(r + sl_smulwb(r, c_m01) + sl_smulwt(g, c_m01) + sl_smulwb(b, c_m23));
                        fx_t g2 = clamp01_fast(g + sl_smulwt(r, c_m23) + sl_smulwb(g, c_m45) + sl_smulwt(b, c_m45));
                        fx_t b2 = clamp01_fast(b + sl_smulwb(r, c_m67) + sl_smulwt(g, c_m67) + sl_smulwt(b, c_wbm8));
                        dst[0] = sl_lin_to_srgb_lut[sl_smulwt(tone_lookup_01_s15(tone65, r2), c_lgs)];
                        dst[1] = sl_lin_to_srgb_lut[sl_smulwt(tone_lookup_01_s15(tone65, g2), c_lgs)];
                        dst[2] = sl_lin_to_srgb_lut[sl_smulwt(tone_lookup_01_s15(tone65, b2), c_lgs)];
                    }
                }
                return;
            }
            if (fl & PX_NO_HUE) {
                const uint32_t c_sh = sl_pack_s16(p->saturation - FX_ONE, 0);
                for (; x < w; x++, src += 3, dst += 3) {
                    fx_t r = sl_srgb_to_lin_lut[src[0]];
                    fx_t g = sl_srgb_to_lin_lut[src[1]];
                    fx_t b = sl_srgb_to_lin_lut[src[2]];
                    r = clamp01_fast(r + sl_smulwb(r, c_wrg));
                    g = clamp01_fast(g + sl_smulwt(g, c_wrg));
                    b = clamp01_fast(b + sl_smulwb(b, c_wbm8));
                    {
                        fx_t r2 = clamp01_fast(r + sl_smulwb(r, c_m01) + sl_smulwt(g, c_m01) + sl_smulwb(b, c_m23));
                        fx_t g2 = clamp01_fast(g + sl_smulwt(r, c_m23) + sl_smulwb(g, c_m45) + sl_smulwt(b, c_m45));
                        fx_t b2 = clamp01_fast(b + sl_smulwb(r, c_m67) + sl_smulwt(g, c_m67) + sl_smulwt(b, c_wbm8));
                        fx_t rt = tone_lookup_01_s15(tone65, r2);
                        fx_t gt = tone_lookup_01_s15(tone65, g2);
                        fx_t bt = tone_lookup_01_s15(tone65, b2);
                        fx_t y  = gt + sl_smulwb(gt, c_lgs) + sl_smulwb(rt, c_lrb) + sl_smulwt(bt, c_lrb);
                        rt = clamp01_fast(rt + sl_smulwb(rt - y, c_sh));
                        gt = clamp01_fast(gt + sl_smulwb(gt - y, c_sh));
                        bt = clamp01_fast(bt + sl_smulwb(bt - y, c_sh));
                        dst[0] = sl_lin_to_srgb_lut[sl_smulwt(rt, c_lgs)];
                        dst[1] = sl_lin_to_srgb_lut[sl_smulwt(gt, c_lgs)];
                        dst[2] = sl_lin_to_srgb_lut[sl_smulwt(bt, c_lgs)];
                    }
                }
                return;
            }
            {
                const uint32_t c_sh = sl_pack_s16(p->saturation - FX_ONE, p->hue_shift);
                for (; x < w; x++, src += 3, dst += 3) {
                    fx_t r = sl_srgb_to_lin_lut[src[0]];
                    fx_t g = sl_srgb_to_lin_lut[src[1]];
                    fx_t b = sl_srgb_to_lin_lut[src[2]];
                    r = clamp01_fast(r + sl_smulwb(r, c_wrg));
                    g = clamp01_fast(g + sl_smulwt(g, c_wrg));
                    b = clamp01_fast(b + sl_smulwb(b, c_wbm8));
                    {
                        fx_t r2 = clamp01_fast(r + sl_smulwb(r, c_m01) + sl_smulwt(g, c_m01) + sl_smulwb(b, c_m23));
                        fx_t g2 = clamp01_fast(g + sl_smulwt(r, c_m23) + sl_smulwb(g, c_m45) + sl_smulwt(b, c_m45));
                        fx_t b2 = clamp01_fast(b + sl_smulwb(r, c_m67) + sl_smulwt(g, c_m67) + sl_smulwt(b, c_wbm8));
                        fx_t rt = tone_lookup_01_s15(tone65, r2);
                        fx_t gt = tone_lookup_01_s15(tone65, g2);
                        fx_t bt = tone_lookup_01_s15(tone65, b2);
                        fx_t y  = gt + sl_smulwb(gt, c_lgs) + sl_smulwb(rt, c_lrb) + sl_smulwt(bt, c_lrb);
                        fx_t rr = clamp01_fast(rt + sl_smulwb(rt - y, c_sh));
                        fx_t gg = clamp01_fast(gt + sl_smulwb(gt - y, c_sh));
                        fx_t bb = clamp01_fast(bt + sl_smulwb(bt - y, c_sh));
                        rt = clamp01_fast(rr + sl_smulwt(gg - rr, c_sh));
                        gt = clamp01_fast(gg + sl_smulwt(bb - gg, c_sh));
                        bt = clamp01_fast(bb + sl_smulwt(rr - bb, c_sh));
                        dst[0] = sl_lin_to_srgb_lut[sl_smulwt(rt, c_lgs)];
                        dst[1] = sl_lin_to_srgb_lut[sl_smulwt(gt, c_lgs)];
                        dst[2] = sl_lin_to_srgb_lut[sl_smulwt(bt, c_lgs)];
                    }
                }
                return;
            }
        }
#endif
        {
            const int32_t wb_rd = p->wb_r - FX_ONE;
            const int32_t wb_gd = p->wb_g - FX_ONE;
            const int32_t wb_bd = p->wb_b - FX_ONE;
            const int32_t m0d = p->ccm.m[0] - FX_ONE;
            const int32_t m1  = p->ccm.m[1];
            const int32_t m2  = p->ccm.m[2];
            const int32_t m3  = p->ccm.m[3];
            const int32_t m4d = p->ccm.m[4] - FX_ONE;
            const int32_t m5  = p->ccm.m[5];
            const int32_t m6  = p->ccm.m[6];
            const int32_t m7  = p->ccm.m[7];
            const int32_t m8d = p->ccm.m[8] - FX_ONE;

            if ((fl & (PX_NO_SAT | PX_NO_HUE)) == (PX_NO_SAT | PX_NO_HUE)) {
                for (; x < w; x++, src += 3, dst += 3) {
                    fx_t r = sl_srgb_to_lin_lut[src[0]];
                    fx_t g = sl_srgb_to_lin_lut[src[1]];
                    fx_t b = sl_srgb_to_lin_lut[src[2]];
                    if (wb_rd) r = clamp01_fast(r + ((r * wb_rd) >> FX_SHIFT));
                    if (wb_gd) g = clamp01_fast(g + ((g * wb_gd) >> FX_SHIFT));
                    if (wb_bd) b = clamp01_fast(b + ((b * wb_bd) >> FX_SHIFT));
                    {
                        fx_t r2 = clamp01_fast(r + ((r * m0d) >> FX_SHIFT) + ((g * m1) >> FX_SHIFT) + ((b * m2) >> FX_SHIFT));
                        fx_t g2 = clamp01_fast(((r * m3) >> FX_SHIFT) + g + ((g * m4d) >> FX_SHIFT) + ((b * m5) >> FX_SHIFT));
                        fx_t b2 = clamp01_fast(((r * m6) >> FX_SHIFT) + ((g * m7) >> FX_SHIFT) + b + ((b * m8d) >> FX_SHIFT));
                        dst[0] = sl_linear_to_srgb8_01(tone_lookup_01(tone65, r2));
                        dst[1] = sl_linear_to_srgb8_01(tone_lookup_01(tone65, g2));
                        dst[2] = sl_linear_to_srgb8_01(tone_lookup_01(tone65, b2));
                    }
                }
                return;
            }
            if (fl & PX_NO_HUE) {
                const int32_t sat_d = p->saturation - FX_ONE;
                for (; x < w; x++, src += 3, dst += 3) {
                    fx_t r = sl_srgb_to_lin_lut[src[0]];
                    fx_t g = sl_srgb_to_lin_lut[src[1]];
                    fx_t b = sl_srgb_to_lin_lut[src[2]];
                    if (wb_rd) r = clamp01_fast(r + ((r * wb_rd) >> FX_SHIFT));
                    if (wb_gd) g = clamp01_fast(g + ((g * wb_gd) >> FX_SHIFT));
                    if (wb_bd) b = clamp01_fast(b + ((b * wb_bd) >> FX_SHIFT));
                    {
                        fx_t r2 = clamp01_fast(r + ((r * m0d) >> FX_SHIFT) + ((g * m1) >> FX_SHIFT) + ((b * m2) >> FX_SHIFT));
                        fx_t g2 = clamp01_fast(((r * m3) >> FX_SHIFT) + g + ((g * m4d) >> FX_SHIFT) + ((b * m5) >> FX_SHIFT));
                        fx_t b2 = clamp01_fast(((r * m6) >> FX_SHIFT) + ((g * m7) >> FX_SHIFT) + b + ((b * m8d) >> FX_SHIFT));
                        fx_t rt = tone_lookup_01(tone65, r2);
                        fx_t gt = tone_lookup_01(tone65, g2);
                        fx_t bt = tone_lookup_01(tone65, b2);
                        fx_t y  = luma_01(rt, gt, bt);
                        rt = clamp01_fast(rt + (((rt - y) * sat_d) >> FX_SHIFT));
                        gt = clamp01_fast(gt + (((gt - y) * sat_d) >> FX_SHIFT));
                        bt = clamp01_fast(bt + (((bt - y) * sat_d) >> FX_SHIFT));
                        dst[0] = sl_linear_to_srgb8_01(rt);
                        dst[1] = sl_linear_to_srgb8_01(gt);
                        dst[2] = sl_linear_to_srgb8_01(bt);
                    }
                }
                return;
            }
            {
                const int32_t sat_d = p->saturation - FX_ONE;
                const int32_t hue = p->hue_shift;
                for (; x < w; x++, src += 3, dst += 3) {
                    fx_t r = sl_srgb_to_lin_lut[src[0]];
                    fx_t g = sl_srgb_to_lin_lut[src[1]];
                    fx_t b = sl_srgb_to_lin_lut[src[2]];
                    if (wb_rd) r = clamp01_fast(r + ((r * wb_rd) >> FX_SHIFT));
                    if (wb_gd) g = clamp01_fast(g + ((g * wb_gd) >> FX_SHIFT));
                    if (wb_bd) b = clamp01_fast(b + ((b * wb_bd) >> FX_SHIFT));
                    {
                        fx_t r2 = clamp01_fast(r + ((r * m0d) >> FX_SHIFT) + ((g * m1) >> FX_SHIFT) + ((b * m2) >> FX_SHIFT));
                        fx_t g2 = clamp01_fast(((r * m3) >> FX_SHIFT) + g + ((g * m4d) >> FX_SHIFT) + ((b * m5) >> FX_SHIFT));
                        fx_t b2 = clamp01_fast(((r * m6) >> FX_SHIFT) + ((g * m7) >> FX_SHIFT) + b + ((b * m8d) >> FX_SHIFT));
                        fx_t rt = tone_lookup_01(tone65, r2);
                        fx_t gt = tone_lookup_01(tone65, g2);
                        fx_t bt = tone_lookup_01(tone65, b2);
                        fx_t y  = luma_01(rt, gt, bt);
                        fx_t rr = clamp01_fast(rt + (((rt - y) * sat_d) >> FX_SHIFT));
                        fx_t gg = clamp01_fast(gt + (((gt - y) * sat_d) >> FX_SHIFT));
                        fx_t bb = clamp01_fast(bt + (((bt - y) * sat_d) >> FX_SHIFT));
                        rt = clamp01_fast(rr + (((gg - rr) * hue) >> FX_SHIFT));
                        gt = clamp01_fast(gg + (((bb - gg) * hue) >> FX_SHIFT));
                        bt = clamp01_fast(bb + (((rr - bb) * hue) >> FX_SHIFT));
                        dst[0] = sl_linear_to_srgb8_01(rt);
                        dst[1] = sl_linear_to_srgb8_01(gt);
                        dst[2] = sl_linear_to_srgb8_01(bt);
                    }
                }
                return;
            }
        }
    }

    pixel_row_fallback(p, tone65, push_gain, src, dst, w);
}

/* ---- Full-image renderer with precomputed sRGB->WB->CCM LUTs ---- */

typedef struct {
    fx_t base;
    uint32_t diff;
} sl_tone_pair_t;

static inline fx_t tone_lookup_pair(const sl_tone_pair_t *td, fx_t x) {
    uint32_t pos = ((uint32_t)x << 6) - (uint32_t)x;
    const sl_tone_pair_t *e = &td[pos >> FX_SHIFT];
    return e->base + (fx_t)((e->diff * (pos & (FX_ONE - 1))) >> FX_SHIFT);
}

#if SL_HAVE_ARMV5TE_DSP
static inline fx_t tone_lookup_pair_s15(const sl_tone_pair_t *td, fx_t x) {
    uint32_t pos = ((uint32_t)x << 6) - (uint32_t)x;
    const sl_tone_pair_t *e = &td[pos >> FX_SHIFT];
    return e->base + sl_smulwb((int32_t)(pos & (FX_ONE - 1)), e->diff);
}
#endif

static void build_tone_pairs(sl_tone_pair_t td[SL_TONE_LUT_N], const fx_t *tone65) {
    int i;
    for (i = 0; i < SL_TONE_LUT_N; i++) {
        td[i].base = tone65[i];
        td[i].diff = (uint32_t)(tone65[i + 1] - tone65[i]);
    }
}

static void pixel_row_ccm_lut(const sl_ccm_luts_t *L, const sl_profile_t *p,
                              const fx_t *tone65, const sl_tone_pair_t *tp,
                              fx_t push_gain, uint16_t fl,
                              unsigned char *px, int w) {
    const int32_t (*lt)[4] = L->t;
    int x;
    if ((fl & (PX_TONE_FAST | PX_NO_PUSH)) == (PX_TONE_FAST | PX_NO_PUSH) && !(fl & PX_IS_BW)) {
#if SL_HAVE_ARMV5TE_DSP
        if (fl & PX_TONE_S15) {
            const uint32_t c_lrb = sl_pack_s16(19595, 7471);
            const uint32_t c_lgs = sl_pack_s16(-27066, 4095);
            if ((fl & (PX_NO_SAT | PX_NO_HUE)) == (PX_NO_SAT | PX_NO_HUE)) {
                for (x = 0; x < w; x++, px += 3) {
                    const int32_t *tr = lt[px[0]];
                    const int32_t *tg = lt[(uint32_t)px[1] + 256u];
                    const int32_t *tb = lt[(uint32_t)px[2] + 512u];
                    fx_t r = tone_lookup_pair_s15(tp, clamp01_fast(tr[0] + tg[0] + tb[0]));
                    fx_t g = tone_lookup_pair_s15(tp, clamp01_fast(tr[1] + tg[1] + tb[1]));
                    fx_t b = tone_lookup_pair_s15(tp, clamp01_fast(tr[2] + tg[2] + tb[2]));
                    px[0] = sl_lin_to_srgb_lut[sl_smulwt(r, c_lgs)];
                    px[1] = sl_lin_to_srgb_lut[sl_smulwt(g, c_lgs)];
                    px[2] = sl_lin_to_srgb_lut[sl_smulwt(b, c_lgs)];
                }
                return;
            }
            if ((fl & (PX_FAST_SAT | PX_NO_HUE)) == (PX_FAST_SAT | PX_NO_HUE)) {
                const uint32_t c_sh = sl_pack_s16(p->saturation - FX_ONE, 0);
                for (x = 0; x < w; x++, px += 3) {
                    const int32_t *tr = lt[px[0]];
                    const int32_t *tg = lt[(uint32_t)px[1] + 256u];
                    const int32_t *tb = lt[(uint32_t)px[2] + 512u];
                    fx_t r = tone_lookup_pair_s15(tp, clamp01_fast(tr[0] + tg[0] + tb[0]));
                    fx_t g = tone_lookup_pair_s15(tp, clamp01_fast(tr[1] + tg[1] + tb[1]));
                    fx_t b = tone_lookup_pair_s15(tp, clamp01_fast(tr[2] + tg[2] + tb[2]));
                    fx_t y = g + sl_smulwb(g, c_lgs) + sl_smulwb(r, c_lrb) + sl_smulwt(b, c_lrb);
                    r = clamp01_fast(r + sl_smulwb(r - y, c_sh));
                    g = clamp01_fast(g + sl_smulwb(g - y, c_sh));
                    b = clamp01_fast(b + sl_smulwb(b - y, c_sh));
                    px[0] = sl_lin_to_srgb_lut[sl_smulwt(r, c_lgs)];
                    px[1] = sl_lin_to_srgb_lut[sl_smulwt(g, c_lgs)];
                    px[2] = sl_lin_to_srgb_lut[sl_smulwt(b, c_lgs)];
                }
                return;
            }
            if ((fl & (PX_FAST_SAT | PX_FAST_HUE)) == (PX_FAST_SAT | PX_FAST_HUE)) {
                const uint32_t c_sh = sl_pack_s16(p->saturation - FX_ONE, p->hue_shift);
                for (x = 0; x < w; x++, px += 3) {
                    const int32_t *tr = lt[px[0]];
                    const int32_t *tg = lt[(uint32_t)px[1] + 256u];
                    const int32_t *tb = lt[(uint32_t)px[2] + 512u];
                    fx_t r = tone_lookup_pair_s15(tp, clamp01_fast(tr[0] + tg[0] + tb[0]));
                    fx_t g = tone_lookup_pair_s15(tp, clamp01_fast(tr[1] + tg[1] + tb[1]));
                    fx_t b = tone_lookup_pair_s15(tp, clamp01_fast(tr[2] + tg[2] + tb[2]));
                    fx_t y = g + sl_smulwb(g, c_lgs) + sl_smulwb(r, c_lrb) + sl_smulwt(b, c_lrb);
                    fx_t rr = clamp01_fast(r + sl_smulwb(r - y, c_sh));
                    fx_t gg = clamp01_fast(g + sl_smulwb(g - y, c_sh));
                    fx_t bb = clamp01_fast(b + sl_smulwb(b - y, c_sh));
                    r = clamp01_fast(rr + sl_smulwt(gg - rr, c_sh));
                    g = clamp01_fast(gg + sl_smulwt(bb - gg, c_sh));
                    b = clamp01_fast(bb + sl_smulwt(rr - bb, c_sh));
                    px[0] = sl_lin_to_srgb_lut[sl_smulwt(r, c_lgs)];
                    px[1] = sl_lin_to_srgb_lut[sl_smulwt(g, c_lgs)];
                    px[2] = sl_lin_to_srgb_lut[sl_smulwt(b, c_lgs)];
                }
                return;
            }
        }
#endif
        if ((fl & (PX_NO_SAT | PX_NO_HUE)) == (PX_NO_SAT | PX_NO_HUE)) {
            for (x = 0; x < w; x++, px += 3) {
                const int32_t *tr = lt[px[0]];
                const int32_t *tg = lt[(uint32_t)px[1] + 256u];
                const int32_t *tb = lt[(uint32_t)px[2] + 512u];
                fx_t r = clamp01_fast(tr[0] + tg[0] + tb[0]);
                fx_t g = clamp01_fast(tr[1] + tg[1] + tb[1]);
                fx_t b = clamp01_fast(tr[2] + tg[2] + tb[2]);
                px[0] = sl_linear_to_srgb8_01(tone_lookup_pair(tp, r));
                px[1] = sl_linear_to_srgb8_01(tone_lookup_pair(tp, g));
                px[2] = sl_linear_to_srgb8_01(tone_lookup_pair(tp, b));
            }
            return;
        }
        if ((fl & (PX_FAST_SAT | PX_NO_HUE)) == (PX_FAST_SAT | PX_NO_HUE)) {
            const int32_t sat_d = p->saturation - FX_ONE;
            for (x = 0; x < w; x++, px += 3) {
                const int32_t *tr = lt[px[0]];
                const int32_t *tg = lt[(uint32_t)px[1] + 256u];
                const int32_t *tb = lt[(uint32_t)px[2] + 512u];
                fx_t r = tone_lookup_pair(tp, clamp01_fast(tr[0] + tg[0] + tb[0]));
                fx_t g = tone_lookup_pair(tp, clamp01_fast(tr[1] + tg[1] + tb[1]));
                fx_t b = tone_lookup_pair(tp, clamp01_fast(tr[2] + tg[2] + tb[2]));
                fx_t y = luma_01(r, g, b);
                r = clamp01_fast(r + (((r - y) * sat_d) >> FX_SHIFT));
                g = clamp01_fast(g + (((g - y) * sat_d) >> FX_SHIFT));
                b = clamp01_fast(b + (((b - y) * sat_d) >> FX_SHIFT));
                px[0] = sl_linear_to_srgb8_01(r);
                px[1] = sl_linear_to_srgb8_01(g);
                px[2] = sl_linear_to_srgb8_01(b);
            }
            return;
        }
        if ((fl & (PX_FAST_SAT | PX_FAST_HUE)) == (PX_FAST_SAT | PX_FAST_HUE)) {
            const int32_t sat_d = p->saturation - FX_ONE;
            const int32_t hue = p->hue_shift;
            for (x = 0; x < w; x++, px += 3) {
                const int32_t *tr = lt[px[0]];
                const int32_t *tg = lt[(uint32_t)px[1] + 256u];
                const int32_t *tb = lt[(uint32_t)px[2] + 512u];
                fx_t r = tone_lookup_pair(tp, clamp01_fast(tr[0] + tg[0] + tb[0]));
                fx_t g = tone_lookup_pair(tp, clamp01_fast(tr[1] + tg[1] + tb[1]));
                fx_t b = tone_lookup_pair(tp, clamp01_fast(tr[2] + tg[2] + tb[2]));
                fx_t y = luma_01(r, g, b);
                fx_t rr = clamp01_fast(r + (((r - y) * sat_d) >> FX_SHIFT));
                fx_t gg = clamp01_fast(g + (((g - y) * sat_d) >> FX_SHIFT));
                fx_t bb = clamp01_fast(b + (((b - y) * sat_d) >> FX_SHIFT));
                r = clamp01_fast(rr + (((gg - rr) * hue) >> FX_SHIFT));
                g = clamp01_fast(gg + (((bb - gg) * hue) >> FX_SHIFT));
                b = clamp01_fast(bb + (((rr - bb) * hue) >> FX_SHIFT));
                px[0] = sl_linear_to_srgb8_01(r);
                px[1] = sl_linear_to_srgb8_01(g);
                px[2] = sl_linear_to_srgb8_01(b);
            }
            return;
        }
    }

    /* General CCM-LUT fallback */
    for (x = 0; x < w; x++, px += 3) {
        const int32_t *tr = lt[px[0]];
        const int32_t *tg = lt[(uint32_t)px[1] + 256u];
        const int32_t *tb = lt[(uint32_t)px[2] + 512u];
        fx_t r = clamp01_fast(tr[0] + tg[0] + tb[0]);
        fx_t g = clamp01_fast(tr[1] + tg[1] + tb[1]);
        fx_t b = clamp01_fast(tr[2] + tg[2] + tb[2]);
        if (push_gain != FX_ONE) {
            r = clamp01_fast(fx_mul(r, push_gain));
            g = clamp01_fast(fx_mul(g, push_gain));
            b = clamp01_fast(fx_mul(b, push_gain));
        }
        r = tone_lookup_gen(tone65, r);
        g = tone_lookup_gen(tone65, g);
        b = tone_lookup_gen(tone65, b);
        if (p->is_bw) {
            uint8_t enc = sl_linear_to_srgb8(sl_luma(r, g, b));
            px[0] = enc; px[1] = enc; px[2] = enc;
        } else {
            fx_t y = sl_luma(r, g, b);
            r = clamp01_fast(y + fx_mul(r - y, p->saturation));
            g = clamp01_fast(y + fx_mul(g - y, p->saturation));
            b = clamp01_fast(y + fx_mul(b - y, p->saturation));
            if (p->hue_shift != 0) {
                fx_t h = p->hue_shift;
                fx_t rr = r, gg = g, bb = b;
                r = clamp01_fast(rr + fx_mul(gg - rr, h));
                g = clamp01_fast(gg + fx_mul(bb - gg, h));
                b = clamp01_fast(bb + fx_mul(rr - bb, h));
            }
            px[0] = sl_linear_to_srgb8(r);
            px[1] = sl_linear_to_srgb8(g);
            px[2] = sl_linear_to_srgb8(b);
        }
    }
}

/* Forward declaration for fused single-pass in-place spatial pipeline (pixel -> hal -> bloom -> grain). */
static int render_ccm_spatial_fused(const sl_ccm_luts_t *L, const sl_profile_t *p,
                                    const fx_t *tone65, const sl_tone_pair_t *tp,
                                    fx_t push_gain, uint16_t fl, int use_avx2,
                                    const uint64_t *td, struct sl_image *img, uint32_t seed);

void sl_film_render_image(const sl_film_t *f, struct sl_image *img, uint32_t seed) {
    const sl_profile_t *p = f->p;
    int w = img->w, h = img->h, y;
    int64_t npix = (int64_t)w * (int64_t)h;
    fx_t tone65[SL_TONE_LUT_N + 1];
    uint16_t fl;
    int has_spatial;
    int fuse_grain;

    if (w < 1 || h < 1) return;
    memcpy(tone65, f->tone, sizeof(f->tone));
    tone65[SL_TONE_LUT_N] = f->tone[SL_TONE_LUT_N - 1];
    fl = analyze_pixel_flags(p, f->tone, f->push_gain);
    has_spatial = (p->halation_intensity > 0 || p->bloom > 0);
    fuse_grain = (!has_spatial && p->grain_intensity > 0);

    if (npix < 256) {
        pixel_row_direct(p, tone65, f->push_gain, fl, img->data, img->data, (int)npix);
        sl_grain_halation_and_apply(img, p, seed);
        return;
    }

    /* Fast diagonal-CCM + B&W (Delta3200, HP5Plus, TMax3200, TriX400, BW_Spatial) */
    if ((fl & (PX_DIAG_CCM | PX_IS_BW | PX_TONE_FAST)) ==
        (PX_DIAG_CCM | PX_IS_BW | PX_TONE_FAST)) {
        uint16_t yr[256], yg[256], yb[256];
        int c, same_ch = (p->wb_r == p->wb_g && p->wb_g == p->wb_b &&
                          p->ccm.m[0] == p->ccm.m[4] && p->ccm.m[4] == p->ccm.m[8]);
        for (c = 0; c < 256; c++) {
            fx_t lin = sl_srgb_to_lin_lut[c];
            fx_t r1 = clamp01_fast(fx_mul(p->ccm.m[0], clamp01_fast(fx_mul(lin, p->wb_r))));
            if (f->push_gain != FX_ONE) r1 = clamp01_fast(fx_mul(r1, f->push_gain));
            r1 = tone_lookup_01(tone65, r1);
            yr[c] = (uint16_t)(((uint32_t)r1 * 19595u) >> FX_SHIFT);
            if (same_ch) {
                yg[c] = (uint16_t)(((uint32_t)r1 * 38470u) >> FX_SHIFT);
                yb[c] = (uint16_t)(((uint32_t)r1 *  7471u) >> FX_SHIFT);
            } else {
                fx_t g1 = clamp01_fast(fx_mul(p->ccm.m[4], clamp01_fast(fx_mul(lin, p->wb_g))));
                fx_t b1 = clamp01_fast(fx_mul(p->ccm.m[8], clamp01_fast(fx_mul(lin, p->wb_b))));
                if (f->push_gain != FX_ONE) {
                    g1 = clamp01_fast(fx_mul(g1, f->push_gain));
                    b1 = clamp01_fast(fx_mul(b1, f->push_gain));
                }
                g1 = tone_lookup_01(tone65, g1);
                b1 = tone_lookup_01(tone65, b1);
                yg[c] = (uint16_t)(((uint32_t)g1 * 38470u) >> FX_SHIFT);
                yb[c] = (uint16_t)(((uint32_t)b1 *  7471u) >> FX_SHIFT);
            }
        }
        if (fuse_grain && (uint32_t)p->grain_intensity <= (uint32_t)(2 * FX_ONE)) {
            int gs = fx_to_int(p->grain_size);
            uint16_t gl[256];
            uint32_t u_int = (uint32_t)p->grain_intensity;
            int l;
            if (gs < 1) gs = 1;
#if SL_HAVE_X86_AVX2_DISPATCH
            if (gs == 1 && w >= 16 && __builtin_cpu_supports("avx2")) {
                for (y = 0; y < h; y++) {
                    unsigned char *row = img->data + (size_t)y * (size_t)w * 3u;
                    pixel_row_bw_lut_avx2(yr, yg, yb, row, row, w, 1, y, u_int, seed);
                }
                return;
            }
#endif
            for (l = 0; l < 128; l++) {
                uint16_t sc = (uint16_t)((u_int * (uint32_t)(l << 1)) >> FX_SHIFT);
                gl[l] = sc; gl[255 - l] = sc;
            }
            if (gs == 1) {
                for (y = 0; y < h; y++) {
                    unsigned char *px = img->data + (size_t)y * (size_t)w * 3u;
                    uint32_t y_part = (uint32_t)y * 19349663u ^ seed;
                    uint32_t xh = 0;
                    int x;
                    for (x = 0; x < w; x++, px += 3) {
                        uint32_t yv = (uint32_t)yr[px[0]] + (uint32_t)yg[px[1]] + (uint32_t)yb[px[2]];
                        uint32_t v = sl_lin_to_srgb_lut[((yv << 12) - yv) >> FX_SHIFT];
                        uint32_t hv = sl_grain_hash32(xh ^ y_part);
                        int32_t nz = (int32_t)(hv & 0xFFu) - 128;
                        int32_t sgn = nz >> 31;
                        uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
                        int32_t amt = sl_grain_amt_fast(gl[v], sgn, anz);
                        uint8_t out = sl_clamp_u8((int32_t)v + amt);
                        xh += 73856093u;
                        px[0] = out; px[1] = out; px[2] = out;
                    }
                }
            } else {
                for (y = 0; y < h; y++) {
                    unsigned char *px = img->data + (size_t)y * (size_t)w * 3u;
                    uint32_t y_part = (uint32_t)(y / gs) * 19349663u ^ seed;
                    uint32_t xh = 0;
                    int x = 0;
                    while (x < w) {
                        int end = x + gs;
                        uint32_t hv;
                        int32_t nz, sgn;
                        uint32_t anz;
                        if (end > w) end = w;
                        hv = sl_grain_hash32(xh ^ y_part);
                        xh += 73856093u;
                        nz = (int32_t)(hv & 0xFFu) - 128;
                        sgn = nz >> 31;
                        anz = (uint32_t)((nz ^ sgn) - sgn);
                        for (; x < end; x++, px += 3) {
                            uint32_t yv = (uint32_t)yr[px[0]] + (uint32_t)yg[px[1]] + (uint32_t)yb[px[2]];
                            uint32_t v = sl_lin_to_srgb_lut[((yv << 12) - yv) >> FX_SHIFT];
                            int32_t amt = sl_grain_amt_fast(gl[v], sgn, anz);
                            uint8_t out = sl_clamp_u8((int32_t)v + amt);
                            px[0] = out; px[1] = out; px[2] = out;
                        }
                    }
                }
            }
            return;
        }
        {
            unsigned char *px = img->data;
            int64_t i;
            for (i = 0; i < npix; i++, px += 3) {
                uint32_t yv = (uint32_t)yr[px[0]] + (uint32_t)yg[px[1]] + (uint32_t)yb[px[2]];
                uint8_t enc = sl_lin_to_srgb_lut[((yv << 12) - yv) >> FX_SHIFT];
                px[0] = enc; px[1] = enc; px[2] = enc;
            }
        }
        sl_grain_halation_and_apply(img, p, seed);
        return;
    }

    /* Fast diagonal-CCM + no sat/hue (1D byte LUT per channel) */
    if ((fl & (PX_DIAG_CCM | PX_NO_SAT | PX_NO_HUE | PX_TONE_FAST)) ==
        (PX_DIAG_CCM | PX_NO_SAT | PX_NO_HUE | PX_TONE_FAST) && !(fl & PX_IS_BW)) {
        uint8_t lr[256], lg[256], lb[256];
        int c;
        for (c = 0; c < 256; c++) {
            fx_t lin = sl_srgb_to_lin_lut[c];
            fx_t r1 = clamp01_fast(fx_mul(p->ccm.m[0], clamp01_fast(fx_mul(lin, p->wb_r))));
            fx_t g1 = clamp01_fast(fx_mul(p->ccm.m[4], clamp01_fast(fx_mul(lin, p->wb_g))));
            fx_t b1 = clamp01_fast(fx_mul(p->ccm.m[8], clamp01_fast(fx_mul(lin, p->wb_b))));
            if (f->push_gain != FX_ONE) {
                r1 = clamp01_fast(fx_mul(r1, f->push_gain));
                g1 = clamp01_fast(fx_mul(g1, f->push_gain));
                b1 = clamp01_fast(fx_mul(b1, f->push_gain));
            }
            lr[c] = sl_linear_to_srgb8_01(tone_lookup_01(tone65, r1));
            lg[c] = sl_linear_to_srgb8_01(tone_lookup_01(tone65, g1));
            lb[c] = sl_linear_to_srgb8_01(tone_lookup_01(tone65, b1));
        }
        if (fuse_grain && (uint32_t)p->grain_intensity <= (uint32_t)(2 * FX_ONE)) {
            int gs = fx_to_int(p->grain_size);
            uint16_t gl[256];
            uint32_t u_int = (uint32_t)p->grain_intensity;
            int l;
            if (gs < 1) gs = 1;
            for (l = 0; l < 128; l++) {
                uint16_t sc = (uint16_t)((u_int * (uint32_t)(l << 1)) >> FX_SHIFT);
                gl[l] = sc; gl[255 - l] = sc;
            }
            for (y = 0; y < h; y++) {
                unsigned char *row = img->data + (size_t)y * (size_t)w * 3u;
                unsigned char *px = row;
                int x;
                for (x = 0; x < w; x++, px += 3) {
                    px[0] = lr[px[0]]; px[1] = lg[px[1]]; px[2] = lb[px[2]];
                }
                sl_grain_row_lut(row, w, y, gs, seed, gl, p->grain_intensity);
            }
            return;
        }
        {
            unsigned char *px = img->data;
            int64_t i;
            for (i = 0; i < npix; i++, px += 3) {
                px[0] = lr[px[0]]; px[1] = lg[px[1]]; px[2] = lb[px[2]];
            }
        }
        sl_grain_halation_and_apply(img, p, seed);
        return;
    }

    /* General 3x3 CCM path using heap-allocated 12 KB CCM LUTs (AVX2 8-wide on x86, DSP/LUT on ARM) */
    {
        sl_ccm_luts_t *L = (sl_ccm_luts_t *)malloc(sizeof(*L));
        if (L) {
            sl_tone_pair_t tp[SL_TONE_LUT_N];
            build_ccm_luts(L, p);
            build_tone_pairs(tp, tone65);
#if SL_HAVE_X86_AVX2_DISPATCH
            if ((fl & (PX_TONE_FAST | PX_NO_PUSH | PX_FAST_SAT | PX_FAST_HUE)) ==
                (PX_TONE_FAST | PX_NO_PUSH | PX_FAST_SAT | PX_FAST_HUE) &&
                !(fl & PX_IS_BW) && w >= 8 && __builtin_cpu_supports("avx2")) {
                uint64_t td[SL_TONE_LUT_N];
                build_tone_td64(td, tone65);
                if (fuse_grain && (uint32_t)p->grain_intensity <= (uint32_t)(2 * FX_ONE)) {
                    int gs = fx_to_int(p->grain_size);
                    uint16_t gl[256];
                    uint32_t u_int = (uint32_t)p->grain_intensity;
                    int l;
                    if (gs < 1) gs = 1;
                    if (gs > 1) {
                        for (l = 0; l < 128; l++) {
                            uint16_t sc = (uint16_t)((u_int * (uint32_t)(l << 1)) >> FX_SHIFT);
                            gl[l] = sc; gl[255 - l] = sc;
                        }
                    }
                    for (y = 0; y < h; y++) {
                        unsigned char *row = img->data + (size_t)y * (size_t)w * 3u;
                        int done = pixel_row_ccm_avx2(L, p, td, fl, row, row, w);
                        if (done < w) {
                            unsigned char *tail = row + (size_t)done * 3u;
                            pixel_row_ccm_lut(L, p, tone65, tp, f->push_gain, fl, tail, w - done);
                        }
                        sl_grain_row_lut(row, w, y, gs, seed, gl, p->grain_intensity);
                    }
                    free(L);
                    return;
                }
                if (has_spatial &&
                    render_ccm_spatial_fused(L, p, tone65, tp, f->push_gain, fl, 1, td, img, seed) == 0) {
                    free(L);
                    return;
                }
                for (y = 0; y < h; y++) {
                    unsigned char *row = img->data + (size_t)y * (size_t)w * 3u;
                    int done = pixel_row_ccm_avx2(L, p, td, fl, row, row, w);
                    if (done < w) {
                        unsigned char *tail = row + (size_t)done * 3u;
                        pixel_row_ccm_lut(L, p, tone65, tp, f->push_gain, fl, tail, w - done);
                    }
                }
                free(L);
                sl_grain_halation_and_apply(img, p, seed);
                return;
            }
#endif
            if (has_spatial &&
                render_ccm_spatial_fused(L, p, tone65, tp, f->push_gain, fl, 0, NULL, img, seed) == 0) {
                free(L);
                return;
            }
            if (fuse_grain && (uint32_t)p->grain_intensity <= (uint32_t)(2 * FX_ONE)) {
                int gs = fx_to_int(p->grain_size);
                uint16_t gl[256];
                uint32_t u_int = (uint32_t)p->grain_intensity;
                int l;
                if (gs < 1) gs = 1;
                for (l = 0; l < 128; l++) {
                    uint16_t sc = (uint16_t)((u_int * (uint32_t)(l << 1)) >> FX_SHIFT);
                    gl[l] = sc; gl[255 - l] = sc;
                }
                for (y = 0; y < h; y++) {
                    unsigned char *row = img->data + (size_t)y * (size_t)w * 3u;
                    pixel_row_ccm_lut(L, p, tone65, tp, f->push_gain, fl, row, w);
                    sl_grain_row_lut(row, w, y, gs, seed, gl, p->grain_intensity);
                }
                free(L);
                return;
            }
            for (y = 0; y < h; y++) {
                pixel_row_ccm_lut(L, p, tone65, tp, f->push_gain, fl,
                                  img->data + (size_t)y * (size_t)w * 3u, w);
            }
            free(L);
        } else {
            for (y = 0; y < h; y++) {
                unsigned char *row = img->data + (size_t)y * (size_t)w * 3u;
                pixel_row_direct(p, tone65, f->push_gain, fl, row, row, w);
            }
        }
    }
    sl_grain_halation_and_apply(img, p, seed);
}

/* ===================== streaming film renderer ===================== */

#define SL_STREAM_ALIGN 8u

#define SF_HAS_HAL    (1u << 0)
#define SF_HAS_BLOOM  (1u << 1)
#define SF_HAS_GRAIN  (1u << 2)
#define SF_FINISHED   (1u << 3)
#define SF_ERROR      (1u << 4)

static size_t stream_align(size_t n) {
    return (n + (SL_STREAM_ALIGN - 1u)) & ~(size_t)(SL_STREAM_ALIGN - 1u);
}

static unsigned char *stream_align_ptr(unsigned char *p) {
    uintptr_t v = (uintptr_t)p;
    return (unsigned char *)((v + (SL_STREAM_ALIGN - 1u)) & ~(uintptr_t)(SL_STREAM_ALIGN - 1u));
}

static int stream_radius(int radius) {
    return radius < 1 ? 1 : radius;
}

/* Take `bytes` from [*cursor, end), keeping the cursor 8-byte aligned. NULL when short. */
static unsigned char *stream_take(unsigned char **cursor, unsigned char *end, size_t bytes) {
    uintptr_t p = (uintptr_t)stream_align_ptr(*cursor);
    uintptr_t e = (uintptr_t)end;
    if (p > e || (size_t)(e - p) < bytes) return NULL;
    *cursor = (unsigned char *)p + bytes;
    return (unsigned char *)p;
}

typedef struct {
    unsigned char *rgb_ring;
    unsigned char *hm_ring;
    uint16_t      *col_sum;      /* width entries when radius <= 127, else NULL */
    uint32_t       inv_win;      /* sl_inv_win24(2*radius + 1) when radius <= 127 */
    uint32_t       min_col_sum;  /* skip apply when col_sum[x] < min_col_sum */
    fx_t           intensity;
    int            radius;
    int            next_in;
    int            next_out;
    int            rgb_in_slot;
    int            rgb_out_slot;
    int            leave_slot;
    int            last_slot;
} sl_spatial_stage_t;

struct sl_film_stream {
    const sl_profile_t *p;
    fx_t tone[SL_TONE_LUT_N + 1]; /* tone[64] == tone[63] for branchless lookup */
    fx_t push_gain;
    int width, height;
    uint32_t seed;
    sl_film_stream_emit_fn emit;
    void *user;
    unsigned char *row_scratch;   /* width*3 when no spatial stages, else NULL */
    unsigned char *hm_scratch;    /* shared width bytes for spatial stages */
    unsigned char *owned;         /* non-NULL when this stream owns a heap block */
    size_t peak;
    sl_spatial_stage_t hal;
    sl_spatial_stage_t bloom;
    uint16_t px_flags;
    uint8_t flags;
};

void sl_film_grain_row(const sl_profile_t *p, int y, unsigned char *px, int w, uint32_t seed) {
    int gs;
    fx_t intensity = p->grain_intensity;
    if (intensity <= 0 || w < 1) return;
    gs = fx_to_int(p->grain_size);
    if (gs < 1) gs = 1;
    sl_grain_row_fast(px, w, y, gs, intensity, seed);
}

static int stream_emit_final(sl_film_stream_t *s, int y, unsigned char *rgb) {
    if (s->flags & SF_HAS_GRAIN) {
        const sl_profile_t *p = s->p;
        int gs = fx_to_int(p->grain_size);
        if (gs < 1) gs = 1;
        if ((s->px_flags & PX_IS_BW) && !(s->flags & SF_HAS_HAL) &&
            (uint32_t)p->grain_intensity <= (uint32_t)(2 * FX_ONE)) {
            sl_grain_row_bw_fast(rgb, s->width, y, gs, p->grain_intensity, s->seed);
        } else {
            sl_grain_row_fast(rgb, s->width, y, gs, p->grain_intensity, s->seed);
        }
    }
    if (s->emit(y, rgb, s->width, s->user) != 0) { s->flags |= SF_ERROR; return -1; }
    return 0;
}

static void stage_apply_colsum(const sl_spatial_stage_t *st, unsigned char *rgb, int w, int mode) {
    const uint16_t *cs = st->col_sum;
    uint32_t inv_win = st->inv_win;
    uint32_t min_cs = st->min_col_sum;
    fx_t intensity = st->intensity;
    unsigned char *p = rgb;
    int x;

    if (intensity > 0 && intensity <= 8388607) {
        uint32_t u_int = (uint32_t)intensity;
#if SL_HAVE_X86_AVX2_DISPATCH
        if (w >= 16 && __builtin_cpu_supports("avx2")) {
            sl_apply_colsum_nonneg_avx2(rgb, cs, w, st->radius, inv_win, min_cs, u_int, mode);
            return;
        }
#endif
        if (mode == 0) {
            for (x = 0; x < w; x++, p += 3) {
                uint32_t sv = cs[x];
                if (sv < min_cs) continue;
                {
                    uint32_t mv = (sv * inv_win) >> 24;
#if SL_HAVE_ARMV5TE_DSP
                    int32_t add = sl_smulwb((int32_t)u_int, mv);
#else
                    int32_t add = (int32_t)((u_int * mv) >> FX_SHIFT);
#endif
                    p[0] = sl_clamp_u8_hi((int32_t)p[0] + add);
                    p[1] = sl_clamp_u8_hi((int32_t)p[1] + (add >> 2));
                }
            }
        } else {
            for (x = 0; x < w; x++, p += 3) {
                uint32_t sv = cs[x];
                if (sv < min_cs) continue;
                {
                    uint32_t mv = (sv * inv_win) >> 24;
#if SL_HAVE_ARMV5TE_DSP
                    int32_t add = sl_smulwb((int32_t)u_int, mv);
#else
                    int32_t add = (int32_t)((u_int * mv) >> FX_SHIFT);
#endif
                    p[0] = sl_clamp_u8_hi((int32_t)p[0] + add);
                    p[1] = sl_clamp_u8_hi((int32_t)p[1] + add);
                    p[2] = sl_clamp_u8_hi((int32_t)p[2] + add);
                }
            }
        }
    } else {
        for (x = 0; x < w; x++, p += 3) {
            uint8_t mv = (uint8_t)(((uint32_t)cs[x] * inv_win) >> 24);
            int32_t add = fx_to_int(fx_mul(intensity, fx_from_int(mv)));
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
}

/* ---- Fused single-pass in-place spatial pipeline for sl_film_render_image ---- */

static void inplace_stage_setup(sl_spatial_stage_t *st, int radius, fx_t intensity,
                                uint16_t *col_sum, uint8_t *hm_ring) {
    int r = stream_radius(radius);
    int win = 2 * r + 1;
    memset(st, 0, sizeof *st);
    st->radius = r;
    st->intensity = intensity;
    st->col_sum = col_sum;
    st->hm_ring = hm_ring;
    st->inv_win = sl_inv_win24(win);
    if (intensity > 0 && intensity <= 8388607) {
        uint32_t u_int = (uint32_t)intensity;
        uint32_t m;
        for (m = 1; m < 256; m++) {
            if (((u_int * m) >> FX_SHIFT) != 0) break;
        }
        st->min_col_sum = m * (uint32_t)win;
    }
}

static int inplace_stage_push(sl_spatial_stage_t *st, uint8_t *hm_scratch,
                              uint8_t *img_data, int w, int y, int mode) {
    int r = st->radius, hm_cap = 2 * r + 1;
    size_t uw;
    const uint8_t *in_rgb;
    uint8_t any;
    if (w <= 0) return -1;
    uw = (size_t)(unsigned)w;
    in_rgb = img_data + (size_t)y * uw * 3u;
    any = sl_mask_row_fast(in_rgb, hm_scratch, w, mode);
    if (y == 0) {
        if (any) sl_hblur_init_col(hm_scratch, st->hm_ring, st->col_sum, w, r, st->inv_win);
        else { memset(st->hm_ring, 0, uw); memset(st->col_sum, 0, uw * sizeof(uint16_t)); }
        st->last_slot = 0;
        st->next_in = 1;
        return -1;
    }
    if (y <= r) {
        uint8_t *hm_dst = st->hm_ring + (size_t)y * uw;
        if (any) sl_hblur_add_col(hm_scratch, hm_dst, st->col_sum, w, r, st->inv_win);
        else memset(hm_dst, 0, uw);
        st->last_slot = y;
        st->next_in = y + 1;
        if (y == r) {
            int y_out = st->next_out++;
            stage_apply_colsum(st, img_data + (size_t)y_out * uw * 3u, w, mode);
            return y_out;
        }
        return -1;
    }
    if (y <= 2 * r) {
        uint8_t *hm_dst = st->hm_ring + (size_t)y * uw;
        const uint8_t *hm_leave = st->hm_ring;
        if (any) sl_hblur_upd_col(hm_scratch, hm_dst, hm_leave, st->col_sum, w, r, st->inv_win);
        else {
            int x;
            memset(hm_dst, 0, uw);
            for (x = 0; x < w; x++) st->col_sum[x] = (uint16_t)(st->col_sum[x] - hm_leave[x]);
        }
        st->last_slot = y;
        st->next_in = y + 1;
        {
            int y_out = st->next_out++;
            stage_apply_colsum(st, img_data + (size_t)y_out * uw * 3u, w, mode);
            return y_out;
        }
    }
    {
        uint8_t *hm_slot = st->hm_ring + (size_t)st->leave_slot * uw;
        if (any) sl_hblur_repl_col(hm_scratch, hm_slot, st->col_sum, w, r, st->inv_win);
        else {
            int x;
            for (x = 0; x < w; x++) {
                st->col_sum[x] = (uint16_t)(st->col_sum[x] - hm_slot[x]);
                hm_slot[x] = 0;
            }
        }
        st->last_slot = st->leave_slot;
        if (++st->leave_slot == hm_cap) st->leave_slot = 0;
        st->next_in = y + 1;
        {
            int y_out = st->next_out++;
            stage_apply_colsum(st, img_data + (size_t)y_out * uw * 3u, w, mode);
            return y_out;
        }
    }
}

static int inplace_stage_flush_next(sl_spatial_stage_t *st, uint8_t *img_data,
                                    int w, int h, int mode) {
    int r = st->radius, hm_cap = 2 * r + 1;
    size_t uw = (size_t)(unsigned)w;
    if (st->next_out >= h) return -1;
    if (st->next_out == 0) {
        const uint8_t *last_hm = st->hm_ring + (size_t)st->last_slot * uw;
        uint32_t rep = (uint32_t)(r + 1 - st->next_in);
        int x;
        for (x = 0; x < w; x++) {
            st->col_sum[x] = (uint16_t)(st->col_sum[x] + rep * last_hm[x]);
        }
    } else {
        int y_out = st->next_out;
        const uint8_t *hm_enter = st->hm_ring + (size_t)st->last_slot * uw;
        const uint8_t *hm_leave = st->hm_ring + (size_t)st->leave_slot * uw;
        if (st->last_slot != st->leave_slot) {
            int x;
            for (x = 0; x < w; x++) {
                st->col_sum[x] = (uint16_t)(st->col_sum[x] + hm_enter[x] - hm_leave[x]);
            }
        }
        if (y_out - 1 >= r) {
            if (++st->leave_slot == hm_cap) st->leave_slot = 0;
        }
    }
    {
        int y_out = st->next_out++;
        stage_apply_colsum(st, img_data + (size_t)y_out * uw * 3u, w, mode);
        return y_out;
    }
}

static int render_ccm_spatial_fused(const sl_ccm_luts_t *L, const sl_profile_t *p,
                                    const fx_t *tone65, const sl_tone_pair_t *tp,
                                    fx_t push_gain, uint16_t fl, int use_avx2,
                                    const uint64_t *td, struct sl_image *img, uint32_t seed) {
    int w = img->w, h = img->h, y;
    int has_hal = (p->halation_intensity > 0);
    int has_blm = (p->bloom > 0);
    int r_hal = has_hal ? stream_radius(fx_to_int(p->halation_radius)) : 0;
    int r_blm = has_blm ? 4 : 0;
    int do_grain = (p->grain_intensity > 0);
    int use_grain_lut = 0, grain_gs = 1;
    uint16_t grain_lut[256];
    size_t uw = (size_t)(unsigned)w;
    size_t total_bytes;
    uint8_t *mem, *cursor, *hm_scratch;
    sl_spatial_stage_t hal, blm;

    if (!has_hal && !has_blm) return -1;
    if (has_hal && r_hal > 127) return -1;
#if !SL_HAVE_X86_AVX2_DISPATCH
    (void)use_avx2;
    (void)td;
#endif

    total_bytes = stream_align(uw); /* hm_scratch */
    if (has_hal) {
        total_bytes += stream_align(uw * sizeof(uint16_t))
                     + stream_align((size_t)(2 * r_hal + 1) * uw);
    }
    if (has_blm) {
        total_bytes += stream_align(uw * sizeof(uint16_t))
                     + stream_align((size_t)(2 * r_blm + 1) * uw);
    }
    mem = (uint8_t *)malloc(total_bytes);
    if (!mem) return -1;
    cursor = mem;
    hm_scratch = cursor; cursor += stream_align(uw);
    if (has_hal) {
        uint16_t *cs = (uint16_t *)cursor; cursor += stream_align(uw * sizeof(uint16_t));
        uint8_t  *hm = cursor;             cursor += stream_align((size_t)(2 * r_hal + 1) * uw);
        inplace_stage_setup(&hal, r_hal, p->halation_intensity, cs, hm);
    }
    if (has_blm) {
        uint16_t *cs = (uint16_t *)cursor; cursor += stream_align(uw * sizeof(uint16_t));
        uint8_t  *hm = cursor;             cursor += stream_align((size_t)(2 * r_blm + 1) * uw);
        inplace_stage_setup(&blm, r_blm, p->bloom, cs, hm);
    }
    if (do_grain) {
        grain_gs = fx_to_int(p->grain_size);
        if (grain_gs < 1) grain_gs = 1;
        if ((uint32_t)p->grain_intensity <= (uint32_t)(2 * FX_ONE)) {
            uint32_t u_int = (uint32_t)p->grain_intensity;
            int l;
            for (l = 0; l < 128; l++) {
                uint16_t sc = (uint16_t)((u_int * (uint32_t)(l << 1)) >> FX_SHIFT);
                grain_lut[l] = sc; grain_lut[255 - l] = sc;
            }
            use_grain_lut = 1;
        }
    }

    for (y = 0; y < h; y++) {
        unsigned char *row = img->data + (size_t)y * uw * 3u;
        int y_done;
#if SL_HAVE_X86_AVX2_DISPATCH
        if (use_avx2) {
            int done = pixel_row_ccm_avx2(L, p, td, fl, row, row, w);
            if (done < w) {
                pixel_row_ccm_lut(L, p, tone65, tp, push_gain, fl, row + (size_t)done * 3u, w - done);
            }
        } else
#endif
        {
            pixel_row_ccm_lut(L, p, tone65, tp, push_gain, fl, row, w);
        }

        if (has_hal && has_blm) {
            int y_hal = inplace_stage_push(&hal, hm_scratch, img->data, w, y, 0);
            y_done = (y_hal >= 0) ? inplace_stage_push(&blm, hm_scratch, img->data, w, y_hal, 1) : -1;
        } else if (has_hal) {
            y_done = inplace_stage_push(&hal, hm_scratch, img->data, w, y, 0);
        } else {
            y_done = inplace_stage_push(&blm, hm_scratch, img->data, w, y, 1);
        }

        if (y_done >= 0 && do_grain) {
            unsigned char *gr = img->data + (size_t)y_done * uw * 3u;
            if (use_grain_lut) sl_grain_row_lut(gr, w, y_done, grain_gs, seed, grain_lut, p->grain_intensity);
            else sl_grain_row_fast(gr, w, y_done, grain_gs, p->grain_intensity, seed);
        }
    }

    if (has_hal && has_blm) {
        int y_hal;
        while ((y_hal = inplace_stage_flush_next(&hal, img->data, w, h, 0)) >= 0) {
            int y_done = inplace_stage_push(&blm, hm_scratch, img->data, w, y_hal, 1);
            if (y_done >= 0 && do_grain) {
                unsigned char *gr = img->data + (size_t)y_done * uw * 3u;
                if (use_grain_lut) sl_grain_row_lut(gr, w, y_done, grain_gs, seed, grain_lut, p->grain_intensity);
                else sl_grain_row_fast(gr, w, y_done, grain_gs, p->grain_intensity, seed);
            }
        }
        {
            int y_done;
            while ((y_done = inplace_stage_flush_next(&blm, img->data, w, h, 1)) >= 0) {
                if (do_grain) {
                    unsigned char *gr = img->data + (size_t)y_done * uw * 3u;
                    if (use_grain_lut) sl_grain_row_lut(gr, w, y_done, grain_gs, seed, grain_lut, p->grain_intensity);
                    else sl_grain_row_fast(gr, w, y_done, grain_gs, p->grain_intensity, seed);
                }
            }
        }
    } else {
        sl_spatial_stage_t *st = has_hal ? &hal : &blm;
        int mode = has_hal ? 0 : 1;
        int y_done;
        while ((y_done = inplace_stage_flush_next(st, img->data, w, h, mode)) >= 0) {
            if (do_grain) {
                unsigned char *gr = img->data + (size_t)y_done * uw * 3u;
                if (use_grain_lut) sl_grain_row_lut(gr, w, y_done, grain_gs, seed, grain_lut, p->grain_intensity);
                else sl_grain_row_fast(gr, w, y_done, grain_gs, p->grain_intensity, seed);
            }
        }
    }

    free(mem);
    return 0;
}

/* Large-radius (>127) exact vertical blur apply fallback */
static void stage_apply_large_r(const sl_spatial_stage_t *st, int y, unsigned char *rgb,
                                int w, int h, int mode) {
    int r = st->radius, win = 2 * r + 1, hm_cap = win;
    int x, i;
    for (x = 0; x < w; x++) {
        uint32_t sum = 0;
        for (i = -r; i <= r; i++) {
            int yy = iclamp(y + i, 0, h - 1);
            sum += st->hm_ring[(size_t)(yy % hm_cap) * (size_t)w + (size_t)x];
        }
        {
            uint8_t mv = (uint8_t)(sum / (uint32_t)win);
            int32_t add = fx_to_int(fx_mul(st->intensity, fx_from_int(mv)));
            if (add == 0) continue;
            {
                unsigned char *p = rgb + (size_t)x * 3u;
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
    }
}

static int stage_push(sl_film_stream_t *s, sl_spatial_stage_t *st, int y,
                      const unsigned char *rgb, int copy_rgb, int mode);

static int stage_dispatch(sl_film_stream_t *s, int y, unsigned char *rgb, int mode) {
    if (mode == 0 && (s->flags & SF_HAS_BLOOM)) {
        return stage_push(s, &s->bloom, y, rgb, 1, 1);
    }
    return stream_emit_final(s, y, rgb);
}

static int stage_emit_one_fast(sl_film_stream_t *s, sl_spatial_stage_t *st, int mode) {
    int y_out = st->next_out;
    unsigned char *rgb = st->rgb_ring + (size_t)st->rgb_out_slot * (size_t)s->width * 3u;
    stage_apply_colsum(st, rgb, s->width, mode);
    if (++st->rgb_out_slot == st->radius + 1) st->rgb_out_slot = 0;
    st->next_out = y_out + 1;
    return stage_dispatch(s, y_out, rgb, mode);
}

static int stage_push(sl_film_stream_t *s, sl_spatial_stage_t *st, int y,
                      const unsigned char *rgb, int copy_rgb, int mode) {
    int w = s->width, r = st->radius, hm_cap = 2 * r + 1;
    size_t uw;

    if (w <= 0 || y != st->next_in) return -1;
    uw = (size_t)(unsigned)w;
    if (copy_rgb) {
        unsigned char *dst = st->rgb_ring + (size_t)st->rgb_in_slot * uw * 3u;
        memcpy(dst, rgb, uw * 3u);
    }
    if (++st->rgb_in_slot == r + 1) st->rgb_in_slot = 0;

    if (st->col_sum != NULL) {
        uint8_t any = sl_mask_row_fast(rgb, s->hm_scratch, w, mode);
        if (y == 0) {
            uint8_t *hm_dst = st->hm_ring;
            if (any) {
                sl_hblur_init_col(s->hm_scratch, hm_dst, st->col_sum, w, r, st->inv_win);
            } else {
                memset(hm_dst, 0, uw);
                memset(st->col_sum, 0, uw * sizeof(uint16_t));
            }
            st->last_slot = 0;
            st->next_in = 1;
            return 0;
        }
        if (y <= r) {
            uint8_t *hm_dst = st->hm_ring + (size_t)y * uw;
            if (any) {
                sl_hblur_add_col(s->hm_scratch, hm_dst, st->col_sum, w, r, st->inv_win);
            } else {
                memset(hm_dst, 0, uw);
            }
            st->last_slot = y;
            st->next_in = y + 1;
            if (y == r) return stage_emit_one_fast(s, st, mode);
            return 0;
        }
        if (y <= 2 * r) {
            uint8_t *hm_dst = st->hm_ring + (size_t)y * uw;
            const uint8_t *hm_leave = st->hm_ring;
            if (any) {
                sl_hblur_upd_col(s->hm_scratch, hm_dst, hm_leave, st->col_sum, w, r, st->inv_win);
            } else {
                int x;
                memset(hm_dst, 0, uw);
                for (x = 0; x < w; x++) st->col_sum[x] = (uint16_t)(st->col_sum[x] - hm_leave[x]);
            }
            st->last_slot = y;
            st->next_in = y + 1;
            return stage_emit_one_fast(s, st, mode);
        }
        /* y >= 2*r + 1: overwrite leave_slot in place */
        {
            uint8_t *hm_slot = st->hm_ring + (size_t)st->leave_slot * uw;
            if (any) {
                sl_hblur_repl_col(s->hm_scratch, hm_slot, st->col_sum, w, r, st->inv_win);
            } else {
                int x;
                for (x = 0; x < w; x++) {
                    st->col_sum[x] = (uint16_t)(st->col_sum[x] - hm_slot[x]);
                    hm_slot[x] = 0;
                }
            }
            st->last_slot = st->leave_slot;
            if (++st->leave_slot == hm_cap) st->leave_slot = 0;
            st->next_in = y + 1;
            return stage_emit_one_fast(s, st, mode);
        }
    }

    /* Large-radius (>127) fallback */
    {
        uint8_t *hm_dst = st->hm_ring + (size_t)(y % hm_cap) * uw;
        int x, k, win = hm_cap;
        uint32_t sum;
        sl_mask_row_fast(rgb, s->hm_scratch, w, mode);
        sum = (uint32_t)(r + 1) * (uint32_t)s->hm_scratch[0];
        if (r < w) {
            for (k = 1; k <= r; k++) sum += s->hm_scratch[k];
        } else {
            for (k = 1; k < w; k++) sum += s->hm_scratch[k];
            sum += (uint32_t)(r - (w - 1)) * (uint32_t)s->hm_scratch[w - 1];
        }
        hm_dst[0] = (uint8_t)(sum / (uint32_t)win);
        for (x = 1; x < w; x++) {
            int xr = x + r;
            int xl = x - r - 1;
            sum += (uint32_t)s->hm_scratch[xr < w ? xr : w - 1]
                 - (uint32_t)s->hm_scratch[xl > 0 ? xl : 0];
            hm_dst[x] = (uint8_t)(sum / (uint32_t)win);
        }
        st->next_in = y + 1;
        while (st->next_out < st->next_in - r && st->next_out < s->height) {
            int y_out = st->next_out;
            unsigned char *out_rgb = st->rgb_ring + (size_t)st->rgb_out_slot * uw * 3u;
            stage_apply_large_r(st, y_out, out_rgb, w, s->height, mode);
            if (++st->rgb_out_slot == r + 1) st->rgb_out_slot = 0;
            st->next_out = y_out + 1;
            if (stage_dispatch(s, y_out, out_rgb, mode) != 0) return -1;
        }
    }
    return 0;
}

static int stage_finish(sl_film_stream_t *s, sl_spatial_stage_t *st, int mode) {
    int w = s->width, h = s->height, r = st->radius, hm_cap = 2 * r + 1;
    if (st->col_sum != NULL) {
        if (st->next_in <= 0) return 0;
        if (st->next_out == 0) {
            /* h <= r: complete S(0) with (r + 1 - next_in) copies of last pushed row */
            const uint8_t *last_hm = st->hm_ring + (size_t)st->last_slot * (size_t)w;
            uint32_t rep = (uint32_t)(r + 1 - st->next_in);
            int x;
            for (x = 0; x < w; x++) {
                st->col_sum[x] = (uint16_t)(st->col_sum[x] + rep * last_hm[x]);
            }
            if (stage_emit_one_fast(s, st, mode) != 0) return -1;
        }
        while (st->next_out < h) {
            int y_out = st->next_out;
            const uint8_t *hm_enter = st->hm_ring + (size_t)st->last_slot * (size_t)w;
            const uint8_t *hm_leave = st->hm_ring + (size_t)st->leave_slot * (size_t)w;
            if (st->last_slot != st->leave_slot) {
                int x;
                for (x = 0; x < w; x++) {
                    st->col_sum[x] = (uint16_t)(st->col_sum[x] + hm_enter[x] - hm_leave[x]);
                }
            }
            if (y_out - 1 >= r) {
                if (++st->leave_slot == hm_cap) st->leave_slot = 0;
            }
            if (stage_emit_one_fast(s, st, mode) != 0) return -1;
        }
        return 0;
    }

    /* Large-radius (>127) fallback */
    while (st->next_out < h) {
        int y_out = st->next_out;
        unsigned char *out_rgb = st->rgb_ring + (size_t)st->rgb_out_slot * (size_t)w * 3u;
        stage_apply_large_r(st, y_out, out_rgb, w, h, mode);
        if (++st->rgb_out_slot == r + 1) st->rgb_out_slot = 0;
        st->next_out = y_out + 1;
        if (stage_dispatch(s, y_out, out_rgb, mode) != 0) return -1;
    }
    return 0;
}

static size_t stage_rings_footprint(int width, int radius) {
    size_t r = (size_t)stream_radius(radius);
    size_t rgb_bytes = (r + 1u) * (size_t)width * 3u;
    size_t hm_bytes = (2u * r + 1u) * (size_t)width;
    return stream_align(rgb_bytes) + stream_align(hm_bytes);
}

static int stage_init_mem(sl_spatial_stage_t *st, int width, int radius,
                          fx_t intensity, uint16_t *col_sum_buf,
                          unsigned char **cursor, unsigned char *end) {
    size_t rgb_bytes, hm_bytes;
    int r = stream_radius(radius);
    int win = 2 * r + 1;

    memset(st, 0, sizeof *st);
    st->radius = r;
    st->intensity = intensity;
    rgb_bytes = (size_t)(r + 1) * (size_t)width * 3u;
    hm_bytes = (size_t)win * (size_t)width;

    st->rgb_ring = stream_take(cursor, end, rgb_bytes);
    st->hm_ring = st->rgb_ring ? stream_take(cursor, end, hm_bytes) : NULL;
    if (!st->rgb_ring || !st->hm_ring) return -1;
    memset(st->rgb_ring, 0, rgb_bytes);
    memset(st->hm_ring, 0, hm_bytes);

    if (r <= 127 && col_sum_buf != NULL) {
        st->col_sum = col_sum_buf;
        st->inv_win = sl_inv_win24(win);
        if (intensity > 0 && intensity <= 8388607) {
            uint32_t u_int = (uint32_t)intensity;
            uint32_t m;
            for (m = 1; m < 256; m++) {
                if (((u_int * m) >> FX_SHIFT) != 0) break;
            }
            st->min_col_sum = m * (uint32_t)win;
        }
    }
    return 0;
}

size_t sl_film_stream_footprint(int width, int height, const sl_film_t *film) {
    size_t total;
    int has_hal, has_blm;
    (void)height;
    if (width <= 0 || !film) return 0;
    has_hal = (film->p && film->p->halation_intensity > 0);
    has_blm = (film->p && film->p->bloom > 0);

    total = stream_align(sizeof(sl_film_stream_t));
    if (!has_hal && !has_blm) {
        total += stream_align((size_t)width * 3u);
    } else {
        /* Combined scratch block: col_sum (2*w per active stage) + shared hm_scratch (w).
         * Always <= baseline's align(3*w) + align(w) [+ align(w)]. */
        size_t scratch_bytes = (size_t)width * (has_hal && has_blm ? 5u : 3u);
        total += stream_align(scratch_bytes);
        if (has_hal) total += stage_rings_footprint(width, fx_to_int(film->p->halation_radius));
        if (has_blm) total += stage_rings_footprint(width, 4);
    }
    return total;
}

size_t sl_film_stream_peak_memory(const sl_film_stream_t *s) {
    return s ? s->peak : 0;
}

void sl_film_stream_free(sl_film_stream_t *s) {
    if (!s) return;
    if (s->owned) free(s->owned);
}

sl_film_stream_t *sl_film_stream_init(void *mem, size_t bytes, int width, int height,
                                      const sl_film_t *film, uint32_t seed,
                                      sl_film_stream_emit_fn emit, void *user) {
    sl_film_stream_t *s;
    unsigned char *cursor, *end;
    size_t need;
    int has_hal, has_blm;

    if (!mem || width <= 0 || height <= 0 || !film || !emit) return NULL;
    if (((uintptr_t)mem & (SL_STREAM_ALIGN - 1u)) != 0) return NULL;
    need = sl_film_stream_footprint(width, height, film);
    if (need == 0 || bytes < need) return NULL;

    s = (sl_film_stream_t *)mem;
    memset(s, 0, sizeof *s);
    cursor = (unsigned char *)mem + stream_align(sizeof *s);
    end = (unsigned char *)mem + bytes;

    s->p = film->p;
    memcpy(s->tone, film->tone, sizeof(film->tone));
    s->tone[SL_TONE_LUT_N] = film->tone[SL_TONE_LUT_N - 1];
    s->push_gain = film->push_gain;
    s->width = width;
    s->height = height;
    s->seed = seed;
    s->emit = emit;
    s->user = user;
    s->peak = need;
    s->px_flags = analyze_pixel_flags(film->p, film->tone, film->push_gain);

    has_hal = (film->p && film->p->halation_intensity > 0);
    has_blm = (film->p && film->p->bloom > 0);
    if (film->p && film->p->grain_intensity > 0) s->flags |= SF_HAS_GRAIN;
    if (has_hal) s->flags |= SF_HAS_HAL;
    if (has_blm) s->flags |= SF_HAS_BLOOM;

    if (!has_hal && !has_blm) {
        s->row_scratch = stream_take(&cursor, end, (size_t)width * 3u);
        if (!s->row_scratch) return NULL;
        memset(s->row_scratch, 0, (size_t)width * 3u);
    } else {
        size_t scratch_bytes = (size_t)width * (has_hal && has_blm ? 5u : 3u);
        unsigned char *scratch = stream_take(&cursor, end, scratch_bytes);
        uint16_t *hal_cs = NULL, *blm_cs = NULL;
        if (!scratch) return NULL;
        memset(scratch, 0, scratch_bytes);
        if (has_hal && has_blm) {
            hal_cs = (uint16_t *)scratch;
            blm_cs = (uint16_t *)(scratch + (size_t)width * 2u);
            s->hm_scratch = scratch + (size_t)width * 4u;
        } else if (has_hal) {
            hal_cs = (uint16_t *)scratch;
            s->hm_scratch = scratch + (size_t)width * 2u;
        } else {
            blm_cs = (uint16_t *)scratch;
            s->hm_scratch = scratch + (size_t)width * 2u;
        }
        if (has_hal) {
            if (stage_init_mem(&s->hal, width, fx_to_int(film->p->halation_radius),
                               film->p->halation_intensity, hal_cs,
                               &cursor, end) != 0) return NULL;
        }
        if (has_blm) {
            if (stage_init_mem(&s->bloom, width, 4, film->p->bloom, blm_cs,
                               &cursor, end) != 0) return NULL;
        }
    }
    return s;
}

sl_film_stream_t *sl_film_stream_new(int width, int height, const sl_film_t *film,
                                     uint32_t seed, sl_film_stream_emit_fn emit, void *user) {
    size_t bytes;
    unsigned char *mem;
    sl_film_stream_t *s;
    if (width <= 0 || height <= 0 || !film || !emit) return NULL;
    bytes = sl_film_stream_footprint(width, height, film);
    if (bytes == 0) return NULL;
    mem = (unsigned char *)malloc(bytes);
    if (!mem) return NULL;
    s = sl_film_stream_init(mem, bytes, width, height, film, seed, emit, user);
    if (!s) { free(mem); return NULL; }
    s->owned = mem;
    return s;
}

int sl_film_stream_push(sl_film_stream_t *s, int y, const unsigned char *rgb, int width) {
    if (!s || !rgb || width != s->width) return -1;
    if (s->flags & (SF_ERROR | SF_FINISHED)) return -1;
    if (y < 0 || y >= s->height) return -1;

    if (s->flags & SF_HAS_HAL) {
        unsigned char *dst;
        if (y != s->hal.next_in) { s->flags |= SF_ERROR; return -1; }
        dst = s->hal.rgb_ring + (size_t)s->hal.rgb_in_slot * (size_t)width * 3u;
        pixel_row_direct(s->p, s->tone, s->push_gain, s->px_flags, rgb, dst, width);
        if (stage_push(s, &s->hal, y, dst, 0, 0) != 0) { s->flags |= SF_ERROR; return -1; }
        return 0;
    }
    if (s->flags & SF_HAS_BLOOM) {
        unsigned char *dst;
        if (y != s->bloom.next_in) { s->flags |= SF_ERROR; return -1; }
        dst = s->bloom.rgb_ring + (size_t)s->bloom.rgb_in_slot * (size_t)width * 3u;
        pixel_row_direct(s->p, s->tone, s->push_gain, s->px_flags, rgb, dst, width);
        if (stage_push(s, &s->bloom, y, dst, 0, 1) != 0) { s->flags |= SF_ERROR; return -1; }
        return 0;
    }

    /* No spatial stages: fused fast path for B&W + grain */
    if ((s->px_flags & (PX_IS_BW | PX_ID_WB | PX_ID_CCM | PX_TONE_FAST)) ==
        (PX_IS_BW | PX_ID_WB | PX_ID_CCM | PX_TONE_FAST) &&
        (s->px_flags & (PX_NO_PUSH | PX_PUSH_2X)) != 0) {
        int push_2x = (s->px_flags & PX_PUSH_2X) != 0;
        int do_grain = (s->flags & SF_HAS_GRAIN) != 0;
        fx_t g_int = do_grain ? s->p->grain_intensity : 0;
        int gs = do_grain ? fx_to_int(s->p->grain_size) : 1;
        if (gs < 1) gs = 1;
        if (!do_grain || (uint32_t)g_int <= (uint32_t)(2 * FX_ONE)) {
#if SL_HAVE_X86_AVX2_DISPATCH
            if ((!do_grain || gs == 1) && width >= 8 && __builtin_cpu_supports("avx2")) {
                uint64_t td[SL_TONE_LUT_N];
                build_tone_td64(td, s->tone);
                if (width >= 256) {
                    uint16_t yr[256], yg[256], yb[256];
                    build_bw_luts_avx2(yr, yg, yb, td, push_2x);
                    pixel_row_bw_lut_avx2(yr, yg, yb, rgb, s->row_scratch, width,
                                          do_grain, y, (uint32_t)g_int, s->seed);
                } else {
                    int done = pixel_row_bw_avx2(td, push_2x, rgb, s->row_scratch, width,
                                                 do_grain, y, (uint32_t)g_int, s->seed);
                    if (done < width) {
                        int rem = width - done;
                        const unsigned char *rsrc = rgb + (size_t)done * 3u;
                        unsigned char *rdst = s->row_scratch + (size_t)done * 3u;
                        pixel_row_direct(s->p, s->tone, s->push_gain, s->px_flags, rsrc, rdst, rem);
                        if (do_grain) {
                            uint32_t y_part = (uint32_t)y * 19349663u ^ s->seed;
                            uint32_t xh = (uint32_t)done * 73856093u;
                            uint32_t u_int = (uint32_t)g_int;
                            int x;
                            for (x = 0; x < rem; x++, rdst += 3) {
                                uint32_t v = rdst[0];
                                uint32_t wgt = (v < 128u) ? (v << 1) : (510u - (v << 1));
                                uint32_t scale = (u_int * wgt) >> FX_SHIFT;
                                uint32_t hv = sl_grain_hash32(xh ^ y_part);
                                int32_t nz = (int32_t)(hv & 0xFFu) - 128;
                                int32_t sgn = nz >> 31;
                                uint32_t anz = (uint32_t)((nz ^ sgn) - sgn);
                                int32_t amt = sl_grain_amt_fast(scale, sgn, anz);
                                uint8_t out = sl_clamp_u8((int32_t)v + amt);
                                xh += 73856093u;
                                rdst[0] = out; rdst[1] = out; rdst[2] = out;
                            }
                        }
                    }
                }
                if (s->emit(y, s->row_scratch, width, s->user) != 0) { s->flags |= SF_ERROR; return -1; }
                return 0;
            }
#endif
            if (width >= 200) {
                pixel_row_bw_lut_fused(s->tone, s->px_flags, push_2x, rgb, s->row_scratch, width,
                                       do_grain, y, gs, g_int, s->seed);
                if (s->emit(y, s->row_scratch, width, s->user) != 0) { s->flags |= SF_ERROR; return -1; }
                return 0;
            }
        }
    }

    /* No spatial stages: transform into row_scratch and emit directly (L1-hot grain in stream_emit_final) */
    pixel_row_direct(s->p, s->tone, s->push_gain, s->px_flags, rgb, s->row_scratch, width);
    return stream_emit_final(s, y, s->row_scratch);
}

int sl_film_stream_finish(sl_film_stream_t *s) {
    if (!s) return -1;
    if (s->flags & SF_FINISHED) return (s->flags & SF_ERROR) ? -1 : 0;
    s->flags |= SF_FINISHED;
    if (s->flags & SF_ERROR) return -1;
    if (s->flags & SF_HAS_HAL) {
        if (stage_finish(s, &s->hal, 0) != 0) { s->flags |= SF_ERROR; return -1; }
    } else if (s->flags & SF_HAS_BLOOM) {
        if (stage_finish(s, &s->bloom, 1) != 0) { s->flags |= SF_ERROR; return -1; }
    }
    if ((s->flags & (SF_HAS_HAL | SF_HAS_BLOOM)) == (SF_HAS_HAL | SF_HAS_BLOOM)) {
        if (stage_finish(s, &s->bloom, 1) != 0) { s->flags |= SF_ERROR; return -1; }
    }
    return (s->flags & SF_ERROR) ? -1 : 0;
}
