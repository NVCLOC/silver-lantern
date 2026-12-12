/* film.h — the film-simulation profile and the shared render pipeline (Phase 3/4).
 *
 * One pipeline serves both the low-res Live View preview and the full-res final
 * render; the preview simply runs it on a smaller buffer. Per-pixel work is
 * integer/LUT only. Profile setup (sl_film_compile) runs once and may use float.
 *
 * Pipeline order (per pixel, linear domain unless noted):
 *   black-level subtract -> WB -> CCM -> push/pull gain -> tone curve (+highlight
 *   roll-off, shadow) -> saturation -> hue-vs-hue / luma-vs-sat tweaks -> encode.
 * Grain / halation / bloom are spatial and run in a separate pass (grain.h).
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_FILM_H
#define SL_FILM_H

#include <stdint.h>
#include <stddef.h>
#include "fixed.h"
#include "color.h"

#define SL_TONE_LUT_N 64
#define SL_PROFILE_NAME_MAX 32

/* User-facing, CF-loadable profile parameters (mission §7 "Profile configuration"). */
typedef struct {
    char   name[SL_PROFILE_NAME_MAX];
    /* white balance bias as per-channel linear gains (Q16) */
    fx_t   wb_r, wb_g, wb_b;
    /* 3x3 color response matrix (Q16, linear) */
    sl_ccm_t ccm;
    /* tone: contrast (Q16, 1.0=neutral), black lift, highlight softness (0..1 Q16) */
    fx_t   contrast;
    fx_t   shadow_lift;      /* raises deep shadows (Q16, 0=none) */
    fx_t   highlight_soft;   /* 0=hard clip, FX_ONE=very soft roll-off */
    fx_t   push_pull;        /* exposure gain in stops*FX_ONE; +FX_ONE = +1 stop */
    /* color */
    fx_t   saturation;       /* Q16, 1.0 = neutral */
    fx_t   hue_shift;        /* global hue rotation, Q16 turns (1.0 = 360deg) */
    /* grain / halation (consumed by grain.h) */
    fx_t   grain_intensity;  /* 0..1 Q16 */
    fx_t   grain_size;       /* Q16, >=1.0 = coarser */
    fx_t   halation_intensity; /* 0..1 Q16 */
    fx_t   halation_radius;  /* pixels, Q16 */
    fx_t   bloom;            /* 0..1 Q16 */
    /* noise handling */
    fx_t   chroma_nr;        /* 0..1 Q16 */
    fx_t   luma_nr;          /* 0..1 Q16 */
    int    is_bw;            /* 1 = monochrome stock */
    uint16_t black_level;    /* sensor black level in 16-bit linear scene units */
} sl_profile_t;

/* Compiled form: tone LUT baked from contrast/shadow/highlight, plus a
 * per-channel white-balance table indexed by the encoded sRGB byte. */
typedef struct {
    const sl_profile_t *p;
    fx_t tone[SL_TONE_LUT_N];       /* maps linear [0,1] -> linear [0,1] */
    fx_t tone_d[SL_TONE_LUT_N - 1]; /* tone[i+1] - tone[i], for fast lerp */
    fx_t push_gain;                 /* 2^(push_pull stops), Q16 */
    fx_t wb[3 * 256];               /* [ch*256+s]: clamp01(fx_mul(srgb_to_lin[s], gain_ch)) */
} sl_film_t;

void sl_profile_defaults(sl_profile_t *p);      /* neutral identity profile */
void sl_film_compile(sl_film_t *f, const sl_profile_t *p); /* bake LUTs (float ok) */

/* Render one linear-RGB pixel (Q16) in place through the tone/color pipeline.
 * Input and output are LINEAR Q16; spatial effects are applied separately. */
void sl_film_pixel(const sl_film_t *f, fx_t *r, fx_t *g, fx_t *b);

/* Convenience: render an 8-bit sRGB image buffer in place (host / JPEG path).
 * w*h pixels, 3 bytes each. Applies the full pipeline incl. grain/halation. */
struct sl_image; /* fwd */
void sl_film_render_image(const sl_film_t *f, struct sl_image *img, uint32_t seed);

/* Grain for one encoded sRGB row (width*3 bytes) in place, deterministic from (x, y, seed):
 * the grain stage of the streaming renderer, usable without its buffers. */
void sl_film_grain_row(const sl_profile_t *p, int y, unsigned char *px, int width, uint32_t seed);

/* ---- Bounded-memory streaming film renderer ----
 * Applies the same film pipeline as sl_film_render_image to a row stream:
 *   per-pixel film -> halation -> bloom -> grain.
 * Spatial effects use bounded row buffers (radius-dependent halos); no full-image
 * allocation. Grain is deterministic from absolute (x,y,seed).
 *
 * Rows must be pushed in order y=0..height-1. push() may emit zero or more rows
 * via the emit callback. finish() emits all remaining rows. free() releases a
 * heap-backed stream; it is a no-op for a caller-memory (arena) stream. */
typedef int (*sl_film_stream_emit_fn)(int y, const unsigned char *rgb, int width, void *user);

/* One spatial stage (halation or bloom) of the streaming pipeline. */
typedef struct {
    int width, height, radius, win;
    int next_in;
    int next_out;
    int mode; /* 0 = halation, 1 = bloom */
    fx_t intensity;
    unsigned char *rgb_ring;   /* (radius+1) rows of width*3 bytes */
    unsigned char *hm_ring;    /* (2*radius+1) rows of width bytes */
    unsigned char *hm_scratch; /* width bytes */
    sl_film_stream_emit_fn emit;
    void *user;
    uint64_t dM;   /* magic divisor: (n*dM)>>ds == n/win for n <= 255*win */
    int ds;
} sl_spatial_stage_t;

struct sl_film_stream {
    int width, height;
    const sl_film_t *film;      /* caller-owned; must outlive the stream */
    uint32_t seed;
    sl_film_stream_emit_fn emit;
    void *user;
    unsigned char *row_scratch; /* width*3 */
    int has_halation;
    int has_bloom;
    int has_grain;
    sl_spatial_stage_t hal;
    sl_spatial_stage_t bloom;
    int finished;
    int error;
    size_t peak;
    unsigned char *owned;   /* non-NULL when this stream owns a heap block */
};

typedef struct sl_film_stream sl_film_stream_t;

/* Bytes the streaming renderer needs for this image/profile, including the stream object
 * itself, the row scratch and every radius-dependent ring. The runtime grants exactly this
 * amount from a platform arena; the buffers are O(width * radius), never O(width * height). */
size_t sl_film_stream_footprint(int width, int height, const sl_film_t *film);

/* Heap-backed convenience constructor (host engine); free with sl_film_stream_free. */
sl_film_stream_t *sl_film_stream_new(int width, int height, const sl_film_t *film,
                                     uint32_t seed, sl_film_stream_emit_fn emit, void *user);

/* Caller-memory constructor for bounded arenas. `mem` must be 8-byte aligned and hold at
 * least sl_film_stream_footprint() bytes; `bytes` is that available size. Nothing is
 * allocated or freed. The returned stream is valid until the arena is released; calling
 * sl_film_stream_free on it is a no-op. Returns NULL on any invalid argument or short buffer. */
sl_film_stream_t *sl_film_stream_init(void *mem, size_t bytes, int width, int height,
                                      const sl_film_t *film, uint32_t seed,
                                      sl_film_stream_emit_fn emit, void *user);

/* Push one RGB row (width*3 bytes). Returns 0 on success, -1 on emit failure. */
int sl_film_stream_push(sl_film_stream_t *s, int y, const unsigned char *rgb, int width);
/* Flush delayed rows after the last push. Returns 0 on success, -1 on emit failure. */
int sl_film_stream_finish(sl_film_stream_t *s);
void sl_film_stream_free(sl_film_stream_t *s);
/* Bytes this stream uses, equal to its footprint (heap or caller memory). */
size_t sl_film_stream_peak_memory(const sl_film_stream_t *s);

#endif /* SL_FILM_H */
