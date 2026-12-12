/* film.c — see film.h. GPLv2. Part of Silver Lantern. */
#include "film.h"
#include "grain.h"
#include "image.h"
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
    int i, s;
    f->p = p;
    for (i = 0; i < SL_TONE_LUT_N; i++) {
        double x = (double)i / (SL_TONE_LUT_N - 1);
        f->tone[i] = tone_eval(p, x);
    }
    for (i = 0; i < SL_TONE_LUT_N - 1; i++)
        f->tone_d[i] = f->tone[i + 1] - f->tone[i];
    /* push/pull: gain = 2^stops, stops = push_pull/FX_ONE */
    f->push_gain = (fx_t)(pow(2.0, p->push_pull / (double)FX_ONE) * FX_ONE + 0.5);
    /* per-channel WB table over the encoded sRGB byte: decode+gain fused into one load */
    for (s = 0; s < 256; s++) {
        fx_t lin = sl_srgb_to_lin[s];
        f->wb[0 * 256 + s] = fx_clamp01(fx_mul(lin, p->wb_r));
        f->wb[1 * 256 + s] = fx_clamp01(fx_mul(lin, p->wb_g));
        f->wb[2 * 256 + s] = fx_clamp01(fx_mul(lin, p->wb_b));
    }
}

/* saturation + optional global hue shift, operating via luma + chroma scaling. */
static void apply_sat_hue(const sl_profile_t *p, fx_t *r, fx_t *g, fx_t *b) {
    fx_t y = sl_luma(*r, *g, *b);
    if (p->is_bw) { *r = *g = *b = y; return; }
    /* saturation: push each channel away from/toward luma */
    *r = fx_clamp01(y + fx_mul(*r - y, p->saturation));
    *g = fx_clamp01(y + fx_mul(*g - y, p->saturation));
    *b = fx_clamp01(y + fx_mul(*b - y, p->saturation));
    /* cheap hue rotation: small cyclic channel mix proportional to hue_shift.
     * (full HSV rotation is avoided per-pixel; this is a perceptual nudge.) */
    if (p->hue_shift != 0) {
        fx_t h = p->hue_shift;                 /* turns */
        fx_t rr = *r, gg = *g, bb = *b;
        *r = fx_clamp01(rr + fx_mul(gg - rr, h));
        *g = fx_clamp01(gg + fx_mul(bb - gg, h));
        *b = fx_clamp01(bb + fx_mul(rr - bb, h));
    }
}

/* Tone LUT lookup specialised for SL_TONE_LUT_N=64: identical arithmetic to
 * fx_lut_lookup, but the delta table turns interpolation into one multiply. */
static inline fx_t tone_lookup(const sl_film_t *f, fx_t x) {
    if (x <= 0) return f->tone[0];
    if (x >= FX_ONE) return f->tone[SL_TONE_LUT_N - 1];
    fx_t pos = fx_mul(x, fx_from_int(SL_TONE_LUT_N - 1));
    int i = fx_to_int(pos);
    fx_t frac = pos & (FX_ONE - 1);
    return f->tone[i] + fx_mul(f->tone_d[i], frac);
}

/* CCM -> push gain -> tone -> saturation/hue, on linear Q16 inputs. */
static void film_core(const sl_film_t *f, fx_t *r, fx_t *g, fx_t *b) {
    const sl_profile_t *p = f->p;
    /* CCM (linear color response) */
    sl_ccm_apply(&p->ccm, r, g, b);
    /* push/pull exposure gain */
    if (f->push_gain != FX_ONE) {
        *r = fx_clamp01(fx_mul(*r, f->push_gain));
        *g = fx_clamp01(fx_mul(*g, f->push_gain));
        *b = fx_clamp01(fx_mul(*b, f->push_gain));
    }
    /* tone curve (per channel keeps film-like crosstalk minimal but saturated rolls) */
    *r = tone_lookup(f, *r);
    *g = tone_lookup(f, *g);
    *b = tone_lookup(f, *b);
    /* color */
    apply_sat_hue(p, r, g, b);
}

void sl_film_pixel(const sl_film_t *f, fx_t *r, fx_t *g, fx_t *b) {
    const sl_profile_t *p = f->p;
    /* WB */
    sl_wb_apply(p->wb_r, p->wb_g, p->wb_b, r, g, b);
    film_core(f, r, g, b);
}

void sl_film_render_image(const sl_film_t *f, struct sl_image *img, uint32_t seed) {
    int i, n = img->w * img->h;
    uint8_t *px = img->data;
    const fx_t *wb = f->wb;
    for (i = 0; i < n; i++) {
        /* fused decode+WB: one table load per channel */
        fx_t r = wb[px[3*i+0]];
        fx_t g = wb[256 + px[3*i+1]];
        fx_t b = wb[512 + px[3*i+2]];
        film_core(f, &r, &g, &b);
        px[3*i+0] = sl_linear_to_srgb8(r);
        px[3*i+1] = sl_linear_to_srgb8(g);
        px[3*i+2] = sl_linear_to_srgb8(b);
    }
    /* spatial stage: halation/bloom then grain (operate on encoded buffer) */
    sl_grain_halation(img, f->p);
    sl_grain_apply(img, f->p, seed);
}

/* ===================== streaming film renderer ===================== */

#define SL_STREAM_ALIGN 8u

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

static int stage_rgb_slot(sl_spatial_stage_t *st, int y) {
    int cap = st->radius + 1;
    return ((y % cap) + cap) % cap;
}

static int stage_hm_slot(sl_spatial_stage_t *st, int y) {
    int cap = 2 * st->radius + 1;
    return ((y % cap) + cap) % cap;
}

static unsigned char *stage_rgb_row(sl_spatial_stage_t *st, int y) {
    return st->rgb_ring + (size_t)stage_rgb_slot(st, y) * (size_t)st->width * 3u;
}

static unsigned char *stage_hm_row(sl_spatial_stage_t *st, int y) {
    return st->hm_ring + (size_t)stage_hm_slot(st, y) * (size_t)st->width;
}

/* Sliding-window horizontal box blur: O(w) per row instead of O(w*(2r+1)). */
static void stage_hblur(sl_spatial_stage_t *st, const unsigned char *src, unsigned char *dst) {
    int x, i, r = st->radius, w = st->width;
    uint64_t M = st->dM;
    int s = st->ds;
    int sum = 0;
    for (i = -r; i <= r; i++) sum += src[iclamp(i, 0, w - 1)];
    dst[0] = (uint8_t)((sum * M) >> s);
    for (x = 1; x < w; x++) {
        sum -= src[iclamp(x - 1 - r, 0, w - 1)];
        sum += src[iclamp(x + r, 0, w - 1)];
        dst[x] = (uint8_t)((sum * M) >> s);
    }
}

static void stage_compute_mask_row(sl_spatial_stage_t *st, const unsigned char *rgb, unsigned char *mask) {
    int i, n = st->width;
    if (st->mode == 0) {
        /* halation: luma threshold 200 */
        for (i = 0; i < n; i++) {
            int l = (rgb[3*i]*77 + rgb[3*i+1]*150 + rgb[3*i+2]*29) >> 8;
            mask[i] = (uint8_t)(l > 200 ? (l - 200) * 255 / 55 : 0);
        }
    } else {
        /* bloom: luma threshold 180 */
        for (i = 0; i < n; i++) {
            int l = (rgb[3*i]*77 + rgb[3*i+1]*150 + rgb[3*i+2]*29) >> 8;
            mask[i] = (uint8_t)(l > 180 ? (l - 180) * 255 / 75 : 0);
        }
    }
}

/* Vertical blur via per-column accumulators updated row by row: each output
 * row costs O(w), not O(w*(2r+1)). Window rows are resolved once per row. */
static void stage_apply_row(sl_spatial_stage_t *st, int y, unsigned char *rgb) {
    int x, k, r = st->radius, w = st->width, win = st->win;
    uint64_t M = st->dM;
    int s = st->ds;
    const unsigned char *rows[win]; /* VLA: one pointer per window row */
    for (k = 0; k < win; k++)
        rows[k] = stage_hm_row(st, iclamp(y - r + k, 0, st->height - 1));
    if (st->mode == 0) {
        for (x = 0; x < w; x++) {
            int sum = rows[0][x];
            for (k = 1; k < win; k++) sum += rows[k][x];
            int add = fx_to_int(fx_mul(st->intensity, fx_from_int((uint8_t)((sum * M) >> s))));
            if (add == 0) continue;
            rgb[3*x+0] = (uint8_t)iclamp(rgb[3*x+0] + add, 0, 255);
            rgb[3*x+1] = (uint8_t)iclamp(rgb[3*x+1] + (add >> 2), 0, 255);
        }
    } else {
        for (x = 0; x < w; x++) {
            int sum = rows[0][x];
            for (k = 1; k < win; k++) sum += rows[k][x];
            int add = fx_to_int(fx_mul(st->intensity, fx_from_int((uint8_t)((sum * M) >> s))));
            if (add == 0) continue;
            rgb[3*x+0] = (uint8_t)iclamp(rgb[3*x+0] + add, 0, 255);
            rgb[3*x+1] = (uint8_t)iclamp(rgb[3*x+1] + add, 0, 255);
            rgb[3*x+2] = (uint8_t)iclamp(rgb[3*x+2] + add, 0, 255);
        }
    }
}

static int stage_emit_ready(sl_spatial_stage_t *st, int up_to_exclusive) {
    while (st->next_out < up_to_exclusive && st->next_out < st->height) {
        int y = st->next_out;
        unsigned char *rgb = stage_rgb_row(st, y);
        stage_apply_row(st, y, rgb);
        if (st->emit(y, rgb, st->width, st->user) != 0) return -1;
        st->next_out++;
    }
    return 0;
}

static int stage_push(sl_spatial_stage_t *st, int y, const unsigned char *rgb, int width) {
    unsigned char *dst;
    unsigned char *hm;
    (void)width;
    if (y != st->next_in) return -1;
    dst = stage_rgb_row(st, y);
    memcpy(dst, rgb, (size_t)st->width * 3u);
    hm = stage_hm_row(st, y);
    stage_compute_mask_row(st, rgb, st->hm_scratch);
    stage_hblur(st, st->hm_scratch, hm);
    st->next_in++;
    /* row y-r can be emitted once y is available (has hm rows y-2r..y) */
    return stage_emit_ready(st, st->next_in - st->radius);
}

static int stage_finish(sl_spatial_stage_t *st) {
    return stage_emit_ready(st, st->height);
}

/* Bytes one spatial stage needs: RGB ring, horizontally-blurred mask ring and scratch. */
static size_t stage_footprint(int width, int radius) {
    size_t r = (size_t)stream_radius(radius);
    size_t rgb_bytes = (r + 1u) * (size_t)width * 3u;
    size_t hm_bytes = (2u * r + 1u) * (size_t)width;
    return stream_align(rgb_bytes) + stream_align(hm_bytes) + stream_align((size_t)width);
}

/* Carve one spatial stage from caller memory. Buffers are zeroed so a reused arena gives
 * the same output as a fresh heap block. */
static int stage_init_mem(sl_spatial_stage_t *st, int width, int height, int radius,
                          int mode, fx_t intensity, sl_film_stream_emit_fn emit, void *user,
                          unsigned char **cursor, unsigned char *end) {
    size_t rgb_bytes, hm_bytes, scratch_bytes;
    memset(st, 0, sizeof *st);
    st->width = width;
    st->height = height;
    st->radius = stream_radius(radius);
    st->win = 2 * st->radius + 1;
    st->mode = mode;
    st->intensity = intensity;
    st->emit = emit;
    st->user = user;
    rgb_bytes = (size_t)(st->radius + 1) * (size_t)width * 3u;
    hm_bytes = (size_t)(2 * st->radius + 1) * (size_t)width;
    scratch_bytes = (size_t)width;

    st->rgb_ring = stream_take(cursor, end, rgb_bytes);
    st->hm_ring = st->rgb_ring ? stream_take(cursor, end, hm_bytes) : NULL;
    st->hm_scratch = st->hm_ring ? stream_take(cursor, end, scratch_bytes) : NULL;
    if (!st->rgb_ring || !st->hm_ring || !st->hm_scratch) return -1;
    memset(st->rgb_ring, 0, rgb_bytes);
    memset(st->hm_ring, 0, hm_bytes);
    memset(st->hm_scratch, 0, scratch_bytes);
    fx_divrec((uint32_t)st->win, (uint32_t)(255u * (unsigned)st->win), &st->dM, &st->ds);
    return 0;
}

/* ---- stream ---- */

void sl_film_grain_row(const sl_profile_t *p, int y, unsigned char *px, int w, uint32_t seed) {
    int x, xb, gs;
    fx_t intensity = p->grain_intensity;
    if (intensity <= 0) return;
    gs = fx_to_int(p->grain_size);
    if (gs < 1) gs = 1;
    uint32_t gy = (uint32_t)(y / gs) * 19349663u ^ seed;
    /* one hash per grain cell: all pixels of a cell share the same nz */
    for (xb = 0; xb < w; xb += gs) {
        uint32_t h = (uint32_t)(xb / gs) * 73856093u ^ gy;
        h ^= h >> 16; h *= 0x7feb352dU; h ^= h >> 15; h *= 0x846ca68bU; h ^= h >> 16;
        int nz = (int)(h & 0xFF) - 128;
        int xe = xb + gs < w ? xb + gs : w;
        for (x = xb; x < xe; x++) {
            int l = (px[3*x]*77 + px[3*x+1]*150 + px[3*x+2]*29) >> 8;
            int wgt = 255 - abs(2 * l - 255);
            int amt = (int)(((int64_t)((intensity * wgt) >> 16) * nz) / 255);
            if (amt == 0) continue;
            px[3*x+0] = (uint8_t)iclamp(px[3*x+0] + amt, 0, 255);
            px[3*x+1] = (uint8_t)iclamp(px[3*x+1] + amt, 0, 255);
            px[3*x+2] = (uint8_t)iclamp(px[3*x+2] + amt, 0, 255);
        }
    }
}

static int stream_emit_final(sl_film_stream_t *s, int y, unsigned char *rgb) {
    if (s->has_grain) sl_film_grain_row(s->film->p, y, rgb, s->width, s->seed);
    if (s->emit(y, rgb, s->width, s->user) != 0) { s->error = 1; return -1; }
    return 0;
}

/* bloom stage emits to final */
static int bloom_emit_cb(int y, const unsigned char *rgb, int width, void *user) {
    sl_film_stream_t *s = (sl_film_stream_t *)user;
    (void)width;
    return stream_emit_final(s, y, (unsigned char *)rgb);
}

/* halation stage emits to bloom or final */
static int hal_emit_cb(int y, const unsigned char *rgb, int width, void *user) {
    sl_film_stream_t *s = (sl_film_stream_t *)user;
    if (s->has_bloom) return stage_push(&s->bloom, y, rgb, width);
    return stream_emit_final(s, y, (unsigned char *)rgb);
}

size_t sl_film_stream_footprint(int width, int height, const sl_film_t *film) {
    size_t total;
    (void)height;
    if (width <= 0 || !film) return 0;
    total = stream_align(sizeof(sl_film_stream_t));
    total += stream_align((size_t)width * 3u);
    if (film->p && film->p->halation_intensity > 0)
        total += stage_footprint(width, fx_to_int(film->p->halation_radius));
    if (film->p && film->p->bloom > 0)
        total += stage_footprint(width, 4);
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
    if (!mem || width <= 0 || height <= 0 || !film || !emit) return NULL;
    if (((uintptr_t)mem & (SL_STREAM_ALIGN - 1u)) != 0) return NULL;
    need = sl_film_stream_footprint(width, height, film);
    if (need == 0 || bytes < need) return NULL;

    s = (sl_film_stream_t *)mem;
    memset(s, 0, sizeof *s);
    cursor = (unsigned char *)mem + stream_align(sizeof *s);
    end = (unsigned char *)mem + bytes;
    s->width = width;
    s->height = height;
    s->film = film;
    s->seed = seed;
    s->emit = emit;
    s->user = user;
    s->peak = need;
    s->row_scratch = stream_take(&cursor, end, (size_t)width * 3u);
    if (!s->row_scratch) return NULL;
    memset(s->row_scratch, 0, (size_t)width * 3u);

    s->has_grain = (film->p && film->p->grain_intensity > 0);
    s->has_halation = (film->p && film->p->halation_intensity > 0);
    s->has_bloom = (film->p && film->p->bloom > 0);
    if (s->has_halation) {
        if (stage_init_mem(&s->hal, width, height, fx_to_int(film->p->halation_radius),
                           0, film->p->halation_intensity, hal_emit_cb, s,
                           &cursor, end) != 0) return NULL;
    }
    if (s->has_bloom) {
        if (stage_init_mem(&s->bloom, width, height, 4, 1, film->p->bloom,
                           bloom_emit_cb, s, &cursor, end) != 0) return NULL;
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
    int x;
    if (!s || !rgb || width != s->width) return -1;
    if (s->error || s->finished) return -1;
    if (y < 0 || y >= s->height) return -1;
    /* per-pixel film to scratch: fused decode+WB via the baked table */
    {
        const fx_t *wb = s->film->wb;
        for (x = 0; x < width; x++) {
            fx_t r = wb[rgb[x*3+0]];
            fx_t g = wb[256 + rgb[x*3+1]];
            fx_t b = wb[512 + rgb[x*3+2]];
            film_core(s->film, &r, &g, &b);
            s->row_scratch[x*3+0] = sl_linear_to_srgb8(r);
            s->row_scratch[x*3+1] = sl_linear_to_srgb8(g);
            s->row_scratch[x*3+2] = sl_linear_to_srgb8(b);
        }
    }
    if (s->has_halation) {
        if (stage_push(&s->hal, y, s->row_scratch, width) != 0) { s->error = 1; return -1; }
        return 0;
    }
    if (s->has_bloom) {
        if (stage_push(&s->bloom, y, s->row_scratch, width) != 0) { s->error = 1; return -1; }
        return 0;
    }
    /* no spatial effects: emit directly (grain only or no-op grain) */
    if (stream_emit_final(s, y, s->row_scratch) != 0) return -1;
    return 0;
}

int sl_film_stream_finish(sl_film_stream_t *s) {
    if (!s) return -1;
    if (s->finished) return s->error ? -1 : 0;
    s->finished = 1;
    if (s->error) return -1;
    if (s->has_halation) {
        if (stage_finish(&s->hal) != 0) { s->error = 1; return -1; }
    } else if (s->has_bloom) {
        if (stage_finish(&s->bloom) != 0) { s->error = 1; return -1; }
    }
    /* if halation was active and bloom is chained, halation finish will
     * drain through bloom; bloom must also be finished. */
    if (s->has_halation && s->has_bloom) {
        if (stage_finish(&s->bloom) != 0) { s->error = 1; return -1; }
    }
    return s->error ? -1 : 0;
}
