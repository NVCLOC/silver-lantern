/* sl_denoise_stream.h -- bounded-memory streaming denoise for the portable runtime.
 *
 * Reproduces the engine's single-frame denoise order (hot-pixel -> chroma -> luma, as
 * sl_denoise_apply in engine/src/denoise.c) over an in-order row stream, using only
 * caller-provided workspace. No allocator, no file I/O.
 *
 * The filters are the same integer filters as the full-image engine path, with the same
 * boundary handling (hot-pixel only on the interior; chroma and luma clamp at the edges),
 * so the emitted rows are byte-identical to sl_denoise_apply on the whole image.
 *
 * Rows are pushed in order y = 0..height-1. push() emits zero or more denoised rows via
 * the emit callback; finish() emits the delayed rows. Every emitted row is the caller's to
 * modify in place (the runtime applies the film/grain/JPEG stages there).
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DENOISE_STREAM_H
#define SL_DENOISE_STREAM_H

#include <stddef.h>
#include <stdint.h>
#include "fixed.h"

typedef struct sl_denoise_stream sl_denoise_stream_t;

/* y is the absolute output row; rgb is width*3 bytes of 8-bit sRGB, mutable. */
typedef int (*sl_denoise_stream_emit_fn)(void *user, int y, uint8_t *rgb);

/* Workspace bytes for width x height and the requested filters. Returns 0 when no filter
 * is active (hot-pixel off, chroma <= 0 and luma <= 0) or the geometry is invalid. */
size_t sl_denoise_stream_workspace(int width, int height, int hotpixel, fx_t chroma, fx_t luma);

/* Initialise inside caller workspace (8-byte aligned, at least sl_denoise_stream_workspace
 * bytes). Returns NULL if the workspace is too small. width/height must match the push
 * stream. hotpixel is the config toggle; chroma/luma are the effective profile strengths. */
sl_denoise_stream_t *sl_denoise_stream_init(void *workspace, size_t bytes,
                                            int width, int height,
                                            int hotpixel, fx_t chroma, fx_t luma,
                                            sl_denoise_stream_emit_fn emit, void *user);

/* Push input row y (width*3 bytes, 8-bit sRGB). Returns 0, or -1 if y is out of order,
 * the stream is finished, or an emit callback failed. */
int sl_denoise_stream_push(sl_denoise_stream_t *s, int y, const uint8_t *rgb);

/* Emit the delayed rows after the last push. Returns 0 or -1. */
int sl_denoise_stream_finish(sl_denoise_stream_t *s);

/* Rows emitted so far (equals height after finish). */
int sl_denoise_stream_out_rows(const sl_denoise_stream_t *s);

/* 1 when at least one filter is active, else 0. */
int sl_denoise_stream_active(const sl_denoise_stream_t *s);

#endif /* SL_DENOISE_STREAM_H */
