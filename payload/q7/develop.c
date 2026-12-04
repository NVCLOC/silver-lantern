/* Q7 bounded row developer. All state is confined to module BSS or a job arena.
 * No camera addresses, pathnames, fd opens, removes or configuration saves. GPLv2. */
#include "develop.h"
#include "q7.h"
#include "sl_cr2src.h"
#include "sl_runtime.h"
#include "expo.h"
#include "bracket.h"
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
} job;

static size_t align8(size_t n) { return (n + 7u) & ~(size_t)7u; }

static int jpeg_row(int y, const uint8_t *row, int width, void *context) {
    job *j = context;
    if (j->req->thumb_row)
        j->req->thumb_row(j->req->ctx, y, row, width, j->input[0].height);
    sl_jpeg_row(j->jpeg, row);
    return sl_jpeg_ok(j->jpeg) ? 0 : -1;
}

static int film_row(void *ctx, int y, uint8_t *rgb) {
    job *j = ctx;
    return sl_film_stream_push(j->film_rows, y, rgb, j->input[0].width);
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
        if (r->cancelled(r->ctx, (unsigned)y)) return SL_ERR_BUSY;
        sl_status_t rc = q8_src_row(s, rgb, &ready);
        if (rc != SL_OK) return rc;
    }
    return SL_OK;
}

int q7_options_valid(const uint8_t o[9]) {
    if (!o) return 0;
    return o[0] < Q7_STOCKS && o[1] < 4u && o[2] < 3u && o[3] < 5u &&
           o[4] == 0u && o[5] < 3u && o[6] < 4u && !(o[5] && o[6]) &&
           o[7] < 3u && o[8] < 4u;
}

unsigned q7_frames(const uint8_t o[9]) {
    return o[5] ? 3u : (unsigned)o[6] + 1u;
}

static int build_film(sl_profile_t *prof, sl_film_t *film, const uint8_t o[9]) {
    if (sl_profile_parse(prof, profiles[o[0]]) != 0) return -1;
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

size_t q7_arena_need(const uint8_t o[9]) {
    if (!q7_options_valid(o)) return 0;
    if (build_film(&g_est_prof, &g_est_film, o) != 0) return 0;
    enum { W = 3504, H = 2334, STORED_W = 3596 };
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
    need += align8(sl_jpeg_footprint(W));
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
    if (r->frames != q7_frames(o)) return SL_ERR_INVALID_ARG;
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
    size_t jpeg_bytes = sl_jpeg_footprint(w);
    void *mem = sl_arena_alloc(a, jpeg_bytes, 8);
    if (!rgb || !mem || !j->film_rows) return SL_ERR_NOMEM;
    j->jpeg = sl_jpeg_begin_sink(mem, jpeg_bytes, r->write_stage, r->ctx, w, h, SL_RT_JPEG_QUALITY);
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
    if ((j->nr && sl_denoise_stream_finish(j->nr)) || sl_film_stream_finish(j->film_rows) ||
        !sl_jpeg_end(j->jpeg)) return SL_ERR_IO;
    return SL_OK;
}
