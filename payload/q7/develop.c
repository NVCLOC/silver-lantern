/* Q7 bounded row developer. All state is confined to module BSS or a job arena.
 * No camera addresses, pathnames, fd opens, removes or configuration saves. GPLv2. */
#include "develop.h"
#include "q7.h"
#include "sl_cr2src.h"
#include "sl_runtime.h"
#include "expo.h"
#include "bracket.h"
#include "bend.h"
#include "render.h"
#include "lab.h"
#include "profile_io.h"
#include "profiles.inc"
#include <string.h>

typedef struct {
    const q7_request *req;
    sl_platform_t source;
    sl_cr2src_t input[4];
    sl_profile_t profile;
    sl_film_t film;
    sl_film_stream_t *film_rows;
    sl_jpeg_encoder_t *jpeg;
    sl_denoise_stream_t *nr;
    uint8_t header[SL_CR2SRC_HEADER];
    int exif_done;
    int width, height;
    uint8_t *look_row; /* the row after the stock's look curves (q8_look_lut) */
} job;

static size_t align8(size_t n) { return (n + 7u) & ~(size_t)7u; }

/* Q8: minimal Exif APP1 written right after SOI, so viewers and Canon playback can rotate a
 * portrait frame. IFD0: Make, Model, Orientation (the CR2's IFD0 0x0112), ExifIFD pointer;
 * Exif IFD: ExifVersion 0221, ColorSpace sRGB, PixelX/YDimension. Little-endian TIFF. */
enum { Q8_EXIF_LEN = 2u + 2u + 6u + 136u };
static void put16le(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32le(uint8_t *p, uint32_t v) { put16le(p, v & 0xFFFFu); put16le(p + 2, v >> 16); }
static uint8_t *ifd_entry(uint8_t *p, unsigned tag, unsigned type, uint32_t count, uint32_t value) {
    put16le(p, tag); put16le(p + 2, type); put32le(p + 4, count);
    if (type == 3u && count == 1u) { put16le(p + 8, value); put16le(p + 10, 0); }
    else put32le(p + 8, value);
    return p + 12;
}
static void q8_exif_app1(uint8_t out[Q8_EXIF_LEN], unsigned orient, unsigned w, unsigned h) {
    memset(out, 0, Q8_EXIF_LEN);
    out[0] = 0xFF; out[1] = 0xE1;
    out[2] = (uint8_t)((Q8_EXIF_LEN - 2u) >> 8); out[3] = (uint8_t)(Q8_EXIF_LEN - 2u);
    memcpy(out + 4, "Exif\0\0", 6);
    uint8_t *t = out + 10;                       /* TIFF header: offsets below are from t */
    memcpy(t, "II*\0", 4); put32le(t + 4, 8);
    uint8_t *p = t + 8;
    put16le(p, 4); p += 2;
    p = ifd_entry(p, 0x010Fu, 2u, 6u, 62u);       /* Make  -> t+62 */
    p = ifd_entry(p, 0x0110u, 2u, 14u, 68u);      /* Model -> t+68 */
    p = ifd_entry(p, 0x0112u, 3u, 1u, orient >= 1u && orient <= 8u ? orient : 1u);
    p = ifd_entry(p, 0x8769u, 4u, 1u, 82u);       /* Exif IFD -> t+82 */
    put32le(p, 0); p += 4;                         /* t+62 */
    memcpy(p, "Canon\0", 6); p += 6;
    memcpy(p, "Canon EOS 30D\0", 14); p += 14;     /* t+82 */
    put16le(p, 4); p += 2;
    p = ifd_entry(p, 0x9000u, 7u, 4u, 0);
    memcpy(p - 4, "0221", 4);
    p = ifd_entry(p, 0xA001u, 3u, 1u, 1u);
    p = ifd_entry(p, 0xA002u, 4u, 1u, w);
    p = ifd_entry(p, 0xA003u, 4u, 1u, h);
    put32le(p, 0);                                 /* ends at t+136 */
}

/* Encoder sink: forwards SOI, inserts the Exif APP1 once, then passes everything through. */
static int exif_sink(void *user, const unsigned char *data, size_t len) {
    job *j = user;
    const q7_request *r = j->req;
    if (j->exif_done || len < 2u || data[0] != 0xFFu || data[1] != 0xD8u)
        return r->write_stage(r->ctx, data, len);
    j->exif_done = 1;
    uint8_t app1[Q8_EXIF_LEN];
    unsigned orient = (unsigned)j->input[0].meta.orientation;
#ifdef Q8_MUTANT_ORIENT1 /* negative control for tools/q8_lab_check.py only */
    orient = 1u;
#endif
    q8_exif_app1(app1, orient, (unsigned)j->width, (unsigned)j->height);
    int rc = r->write_stage(r->ctx, data, 2u);
    if (!rc) rc = r->write_stage(r->ctx, app1, sizeof app1);
    /* DCF files are Exif-only, like Canon's: drop the encoder's JFIF APP0 when it is whole
     * in this first chunk (the encoder's headers always are). */
    size_t skip = 2u;
    if (len >= 6u && data[2] == 0xFFu && data[3] == 0xE0u) {
        size_t seg = 2u + ((size_t)data[4] << 8 | data[5]);
        if (len >= 2u + seg) skip += seg;
    }
    if (!rc && len > skip) rc = r->write_stage(r->ctx, data + skip, len - skip);
    return rc;
}

static int jpeg_row(int y, const uint8_t *row, int width, void *context) {
    job *j = context;
    if (j->req->bend) {
        q8_bend_row(j->look_row, row, width, j->height, y, j->req->bend);
        row = j->look_row;
    }
    if (j->req->thumb_row)
        j->req->thumb_row(j->req->ctx, y, row, width, j->height);
    sl_jpeg_row(j->jpeg, row);
    return sl_jpeg_ok(j->jpeg) ? 0 : -1;
}

static int film_row(void *ctx, int y, uint8_t *rgb) {
    job *j = ctx;
    unsigned n = (unsigned)j->width * 3u;
    if (j->req->cube) {
        sl_lut3d_apply_row(j->req->cube, rgb, (size_t)j->width);
        /* CUBE uses the neutral spatial profile. Grain follows the grade just as
         * it follows the built-in stock colors. NR already ran upstream. */
        sl_film_grain_row(&j->profile, y, rgb, j->width, SL_RT_GRAIN_SEED);
        return jpeg_row(y, rgb, j->width, j);
    }
    for (unsigned k = 0; k < n; k += 3u) {
        j->look_row[k] = q8_look_lut[0][rgb[k]];
        j->look_row[k + 1u] = q8_look_lut[1][rgb[k + 1u]];
        j->look_row[k + 2u] = q8_look_lut[2][rgb[k + 2u]];
    }
    return sl_film_stream_push(j->film_rows, y, j->look_row, j->width);
}

static sl_status_t prepare_input(job *j, unsigned i, SlArena *arena) {
    sl_cr2src_t *s = &j->input[i];
    size_t n = 0;
    sl_status_t st = sl_cr2src_probe(s, &j->source, i, j->header, sizeof j->header, &n);
    if (st != SL_OK) return st;
    if (!s->slice_width || strcmp(s->meta.model, "Canon EOS 30D") ||
        (i && (s->width != j->input[0].width || s->height != j->input[0].height ||
               s->crop_x != j->input[0].crop_x || s->crop_y != j->input[0].crop_y)))
        return SL_ERR_UNSUPPORTED;
    q8_src_tune(s); /* Q8: 30D matrix, clip-safe white, measured black */
    return sl_cr2src_start(s, arena, j->header, n);
}

static sl_status_t next_row(const q7_request *r, sl_cr2src_t *s, int y, uint8_t *rgb) {
    int ready = 0;
    while (!ready) {
        if (r->cancelled(r->ctx, (unsigned)y * (r->fast ? 2u : 1u))) return SL_ERR_BUSY;
        sl_status_t rc = r->fast ? q8_src_binned_row(s, rgb, &ready) : q8_src_row(s, rgb, &ready);
        if (rc != SL_OK) return rc;
    }
    return SL_OK;
}

int q7_options_valid(const uint8_t o[9]) {
    if (!o) return 0;
    return o[0] <= Q8_STOCK_CUBE && o[1] < 4u && o[2] < 3u && o[3] < 5u &&
           o[4] == 0u && o[5] < 3u && o[6] < 4u && !(o[5] && o[6]) &&
           o[7] < 3u && o[8] < 4u;
}

unsigned q7_frames(const uint8_t o[9]) {
    return o[5] ? 3u : (unsigned)o[6] + 1u;
}

/* Q8.2 camera-side stock signatures, on top of the shared engine/profiles (which the
 * runtime, simulator and arm_alpha also use, so they stay as they are). Q8.1 measured
 * near-duplicate stocks (DELTA32|TMAX32 0.24 dE00, PORTRA|PORT160 0.94, ...): the shared
 * profiles differ mostly in grain, and the menu's GRAIN replaces the stock's grain.
 * Each entry adds to the profile, in hundredths: WB gains (for B&W stocks a colour
 * filter before the luma: TMAX32 red, DELTA32 yellow), saturation, contrast, shadow lift
 * and highlight softness; then per-channel curves in sRGB codes (fade: black raised to
 * that code; sh/hi: tint at black/white, falling off quadratically) give each colour
 * stock its split tone. Applied identically by the develop (film_row) and the lab
 * preview (lab.c), before the film stage. */
typedef struct {
    int8_t wb[3], sat, con, lift, soft;
    uint8_t fade;
    int8_t sh[3], hi[3];
} q8_look_t;

static const q8_look_t LOOKS[Q7_STOCKS] = {
    /*            wb r  g   b   sat con lift soft fade  shadow r g b   highlight r g b */
    /* STD     */ {{  0,  0,   0},  0,  0,  0,   0,  0, {  0, 0,  0}, {  0, 0,   0}},
    /* PORTRA  */ {{  4,  0,  -3}, -6,-10, 10,  12, 10, { -2, 0,  4}, { 10, 3,  -8}},
    /* EKTAR   */ {{  1,  0,   0}, 32, 16, -6, -10,  0, {  0, 0,  2}, {  4, 0,  -3}},
    /* GOLD    */ {{  5,  1,  -8}, 10,  4,  0,   0,  4, {  2, 2, -4}, { 10, 8, -14}},
    /* TRI-X   */ {{  8,  0, -12},  0, 14,  0,  -2,  2, {  0, 0,  0}, {  0, 0,   0}},
    /* VELVIA  */ {{ -2,  0,   2}, 45, 24,-10, -12,  0, {  4,-4,  8}, {  0, 2,   0}},
    /* CINE800T*/ {{ -6,  0,  10},  4, -4,  6,   8, 10, { -8, 4, 10}, { 12, 2,  -6}},
    /* PORT160 */ {{ -1,  0,   2},-18, -4,  2,   4,  2, {  0, 0,  3}, {  0, 1,   1}},
    /* PROVIA  */ {{ -1,  0,   6},  8, 10, -4,  -6,  0, { -3, 0,  6}, {  0, 0,   2}},
    /* SUPERIA */ {{ -3,  4,   0}, 12,  2,  4,   0,  6, { -6, 6,  4}, {  3,-2,   4}},
    /* UMAX400 */ {{  8, -1,  -4}, 20, 10,  0,  -4,  3, {  4,-1, -2}, { 10, 0,  -6}},
    /* HP5+    */ {{  0,  0,   0},  0,-12, 10,  10, 10, {  0, 0,  0}, {  0, 0,   0}},
    /* DELTA32 */ {{ 15,  5, -35},  0,-14, 28,  12, 30, {  0, 0,  0}, {  0, 0,   0}},
    /* TMAX32  */ {{ 40, -5, -60},  0, 56,-14, -20,  0, {-12,-12,-12}, { 10,10,  10}},
};

uint8_t q8_look_lut[3][256];

static void q8_look_apply(sl_profile_t *prof, unsigned stock) {
    q8_look_t L = LOOKS[stock];
#ifdef Q8_MUTANT_NO_LOOK /* negative control for tools/q8_color_check.py only */
    memset(&L, 0, sizeof L);
#endif
    const fx_t c = FX_ONE / 100;
    prof->wb_r += L.wb[0] * c;
    prof->wb_g += L.wb[1] * c;
    prof->wb_b += L.wb[2] * c;
    prof->saturation += L.sat * c;
    prof->contrast += L.con * c;
    prof->shadow_lift += L.lift * c;
    if (prof->shadow_lift < 0) prof->shadow_lift = 0;
    prof->highlight_soft = fx_clamp01(prof->highlight_soft + L.soft * c);
    for (int ch = 0; ch < 3; ++ch) {
        for (int e = 0; e < 256; ++e) {
            int32_t v = ((int32_t)L.fade * (255 - e) + 255 * e + 127) / 255;
            int32_t t = (int32_t)L.sh[ch] * (255 - e) * (255 - e) + (int32_t)L.hi[ch] * e * e;
            v += (t + (t >= 0 ? 32512 : -32512)) / 65025;
            q8_look_lut[ch][e] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    }
}

static int build_film(sl_profile_t *prof, sl_film_t *film, const uint8_t o[9]) {
    unsigned stock = o[0] == Q8_STOCK_CUBE ? 0u : o[0];
    if (sl_profile_parse(prof, profiles[stock]) != 0) return -1;
    q8_look_apply(prof, stock);
    prof->grain_intensity = (fx_t)o[1] * (FX_ONE / 4);
    prof->highlight_soft = fx_clamp01(prof->highlight_soft + (1 - (int)o[2]) * (FX_ONE / 4));
    prof->contrast += ((int)o[3] - 2) * (FX_ONE / 8);
    sl_color_init();
    q8_tone_take(prof); /* Q8: stock tone moves into the 12-bit row table (render.c) */
    sl_film_compile(film, prof);
    return 0;
}

int q8_build_film(void *prof, void *film, const uint8_t o[9]) { return build_film(prof, film, o); }

/* Compute exact upper bound for an EOS 30D CR2 (3596x2360 stored, 3504x2334 active). */
static sl_profile_t g_est_prof;
static sl_film_t g_est_film;

size_t q7_arena_need(const uint8_t o[9], int fast) {
    if (!q7_options_valid(o)) return 0;
    unsigned stock = o[0] == Q8_STOCK_CUBE ? 0u : o[0];
    if (sl_profile_parse(&g_est_prof, profiles[stock]) != 0) return 0;
    /* Only halation radius and bloom affect the ring sizes. Compile the tone once,
     * when the job starts, rather than running soft-float on the sizing path. */
    g_est_film.p = &g_est_prof;
    enum { STORED_W = 3596 };
    int W = fast ? 1752 : 3504, H = fast ? 1167 : 2334;
    unsigned frames = q7_frames(o);
    sl_cr2src_t dummy;
    memset(&dummy, 0, sizeof dummy);
    dummy.stored_width = STORED_W;
    dummy.slice_width = STORED_W / 2;
    size_t need = align8(sizeof(job)) + frames * align8(sl_cr2src_footprint(&dummy));
    need += align8(sl_film_stream_footprint(W, H, &g_est_film));
    fx_t nr = (fx_t)o[7] * (FX_ONE / 4);
    if (nr) need += align8(sl_denoise_stream_workspace(W, H, 1, nr, nr));
    size_t samples = (size_t)W * 3u;
    need += align8(samples);
    if (o[5]) {
        need += align8(sizeof(q7_bracket)) +
                3u * (align8((size_t)STORED_W * sizeof(uint16_t)) +
                      align8((size_t)W * sizeof(uint16_t)));
    } else if (frames > 1u) {
        need += 2u * align8(samples * sizeof(fx_t));
    }
    need += align8(sl_jpeg_footprint_ex(W, SL_JPEG_H2V1));
    need += align8(samples); /* look_row */
    return align8(need + 8192u);
}

static int develop(q7_request *r, SlArena *a);

/* STD uses the engine neutral profile. Highlight and contrast modify the stock,
 * grain is an absolute user control. NR precedes the full spatial film stream. */
int q7_develop(q7_request *r, void *workspace, size_t bytes) {
    if (!r || !r->read_at || !r->write_stage || !r->cancelled ||
        !workspace || ((uintptr_t)workspace & 7u) || bytes > 6u*1024u*1024u)
        return SL_ERR_INVALID_ARG;
    const uint8_t *o = r->options;
    if (!q7_options_valid(o)) return SL_ERR_UNSUPPORTED;
    if (r->frames != q7_frames(o) || (r->fast && r->frames != 1u) ||
        ((o[0] == Q8_STOCK_CUBE) != (r->cube != NULL))) return SL_ERR_INVALID_ARG;
    if (r->cancelled(r->ctx, 0)) return SL_ERR_BUSY;
    SlArena arena = {.base = workspace, .size = bytes};
    int rc = develop(r, &arena);
    r->high_water = arena.high_water;
    return rc;
}

static int develop(q7_request *r, SlArena *a) {
    const uint8_t *o = r->options;
    job *j = sl_arena_alloc(a, sizeof *j, 8);
    if (!j) return SL_ERR_NOMEM;
    memset(j, 0, sizeof *j);
    j->req = r;
    j->source.ctx = r->ctx;
    j->source.file_read_at = r->read_at;
    for (unsigned i = 0; i < r->frames; ++i) {
        sl_status_t rc = prepare_input(j, i, a);
        if (rc != SL_OK) return rc;
    }
    int w = j->input[0].width, h = j->input[0].height;
    if (r->fast) { w /= 2; h /= 2; }
    j->width = w;
    j->height = h;
    if (build_film(&j->profile, &j->film, o) != 0) return SL_ERR_CORRUPT;
    size_t film_bytes = sl_film_stream_footprint(w, h, &j->film);
    void *fm = sl_arena_alloc(a, film_bytes, 8);
    j->film_rows = sl_film_stream_init(fm, film_bytes, w, h, &j->film, SL_RT_GRAIN_SEED, jpeg_row, j);
    fx_t nr = (fx_t)o[7] * (FX_ONE / 4);
    if (nr) {
        size_t needed = sl_denoise_stream_workspace(w, h, 1, nr, nr);
        j->nr = sl_denoise_stream_init(sl_arena_alloc(a, needed, 8), needed, w, h, 1, nr, nr, film_row, j);
        if (!j->nr) return SL_ERR_NOMEM;
    }
    size_t samples = (size_t)w * 3u;
    uint8_t *rgb = sl_arena_alloc(a, samples, 8);
    j->look_row = sl_arena_alloc(a, samples, 8);
    if (!j->look_row) return SL_ERR_NOMEM;
    fx_t *tile = NULL, *acc = NULL;
    q7_bracket *bracket = NULL;
    /* Q8: multi-exposure sources stay plain sRGB so frames add in linear light; the base
     * and stock tone apply once to the blend. HDR has its own tonemap (bracket.c). */
    q8_encode_mode(!o[5] && r->frames > 1 ? Q8_ENC_PLAIN : Q8_ENC_JOB);
    if (o[5]) {
        bracket = sl_arena_alloc(a, sizeof *bracket, 8);
        if (!bracket) return SL_ERR_NOMEM;
        int rc = q7_bracket_init(bracket, r, j->input, a);
        if (rc != SL_OK) return rc;
    } else if (r->frames > 1) {
        tile = sl_arena_alloc(a, samples * sizeof *tile, 8);
        acc = sl_arena_alloc(a, samples * sizeof *acc, 8);
        if (!acc || !tile) return SL_ERR_NOMEM;
    }
    /* 4:2:2 like Canon's own JPEGs (R-90); Q8_MUTANT_420 is the negative control. */
#ifndef Q8_MUTANT_420
    const unsigned jflags = SL_JPEG_H2V1;
#else
    const unsigned jflags = 0;
#endif
    size_t jpeg_bytes = sl_jpeg_footprint_ex(w, jflags);
    void *mem = sl_arena_alloc(a, jpeg_bytes, 8);
    if (!rgb || !mem || !j->film_rows) return SL_ERR_NOMEM;
    j->exif_done = 0;
    j->jpeg = sl_jpeg_begin_sink_ex(mem, jpeg_bytes, exif_sink, j, w, h, SL_RT_JPEG_QUALITY, jflags);
    if (!j->jpeg) return SL_ERR_IO;
    for (int y = 0; y < h; ++y) {
        sl_expo_t expo;
        if (acc) sl_expo_init(&expo, acc, w, (sl_blend_t)o[8]);
        if (bracket) {
            int rc = q7_bracket_row(bracket, r, j->input, y, rgb);
            if (rc != SL_OK) return rc;
        }
        for (unsigned i = 0; !bracket && i < r->frames; ++i) {
            sl_status_t rc = next_row(r, &j->input[i], y, rgb);
            if (rc != SL_OK) return rc;
            if (acc) {
                for (size_t k = 0; k < samples; ++k) tile[k] = sl_srgb8_to_linear(rgb[k]);
                sl_expo_add_frame(&expo, tile);
            }
        }
        if (acc) {
            sl_expo_finalize(&expo);
            for (size_t k = 0; k < samples; ++k) rgb[k] = q8_job_encode(acc[k]);
        }
        int rc = j->nr ? sl_denoise_stream_push(j->nr, y, rgb) : film_row(j, y, rgb);
        if (rc != 0) return SL_ERR_IO;
    }
    for (unsigned i = 0; i < r->frames; ++i) {
        sl_cr2src_t *s = &j->input[i];
        while (s->decoded < s->meta.height) {
            int ready;
            if (r->cancelled(r->ctx, (unsigned)(s->decoded - s->crop_y))) return SL_ERR_BUSY;
            sl_status_t rc = sl_cr2src_raw_row(s, NULL, &ready);
            if (rc != SL_OK) return rc;
        }
    }
    if ((j->nr && sl_denoise_stream_finish(j->nr)) ||
        (!r->cube && sl_film_stream_finish(j->film_rows)) ||
        !sl_jpeg_end(j->jpeg)) return SL_ERR_IO;
    return SL_OK;
}
