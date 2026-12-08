/* Q8 Develop Lab: a fast low-resolution colour preview of one CR2 under every film stock.
 * The source is the CR2's own 384x256 8-bit camera-RGB preview (IFD2), read once,
 * linearised, white-balanced with the CR2's as-shot gains and matrixed with the same 30D
 * matrix as the full develop, then box-averaged to 288x170 linear RGB (the "base").
 * Each stock re-renders the base through the very tone table (render.c) and film pixel
 * stage (film.c sl_film_pixel) that the full-resolution JPEG uses. Halation and bloom run
 * through the same film stream with the halation radius scaled to the preview (at least
 * 1 pixel); demosaic, NR and grain are absent. The render is
 * then quantised to 14 colours plus black and white for the camera's 16-entry 4bpp
 * overlay palette, each pixel mapped to its nearest entry without dithering (the Q8.3c error
 * diffusion and the Q8.3b ordered dither before it were removed). GPLv2. Part of Silver Lantern. */
#ifndef SL_Q8_LAB_H
#define SL_Q8_LAB_H
#include <stddef.h>
#include <stdint.h>
#include "sl_contract.h"
#include "sl_cr2src.h"
#include "lut3d.h"

#define Q8_PV_W 288u
#define Q8_PV_H 170u
#define Q8_PV_RGB (Q8_PV_W * Q8_PV_H * 3u)
#define Q8_IFD2_W 384u
#define Q8_IFD2_H 256u
#define Q8_IFD2_BYTES (Q8_IFD2_W * Q8_IFD2_H * 3u)

typedef struct {
    uint16_t hist[32768];                  /* 5:5:5 histogram of rgb */
    uint8_t lut[32768];                    /* 5:5:5 -> nearest palette index */
    uint8_t pal[16][3];                    /* palette RGB: 0 black, 1 white, 2..15 image */
} q8_quant_work;

typedef struct {
    uint16_t base[Q8_PV_RGB];              /* linear sRGB after WB + matrix, 65535 = 1.0 */
    uint8_t rgb[Q8_PV_RGB];                /* the last stock render, sRGB */
    uint8_t row[Q8_IFD2_W * 3u];
    uint32_t acc[Q8_PV_W * 3u];
    uint8_t enc[Q8_PV_W * 3u];             /* one toned row entering the film stream */
    union {                                /* render, then quantise: never live together */
        uint8_t spatial[32768];            /* film stream for halation/bloom stocks */
        q8_quant_work quant;
    };
} q8_preview;

/* Read IFD2 of the probed 30D CR2 (s: after sl_cr2src_probe and q8_src_tune) into p->base.
 * cancelled(ctx, n) is polled before each row read. Returns SL_OK, SL_ERR_CORRUPT
 * (no valid 384x256x3 uncompressed IFD2), SL_ERR_BUSY (cancelled) or the read error. */
sl_status_t q8_preview_load(q8_preview *p, const sl_platform_t *pf, sl_file_t fd,
                            const sl_cr2src_t *s, int (*cancelled)(void *, unsigned), void *ctx);

/* Render p->base for menu options o (stock, hilight, contrast; grain/NR/EXP ignored)
 * into p->rgb. Returns 0, or -1 for an unparsable stock. */
int q8_preview_render(q8_preview *p, const uint8_t o[9], unsigned bend);
int q8_preview_render_cube(q8_preview *p, const uint8_t o[9], unsigned bend, const sl_lut3d_rows *cube);

/* Quantise p->rgb into packed (Q8_PV_H rows of Q8_PV_W bytes, two 4-bit screen pixels per
 * byte, high nibble first) and the 16-entry YUV palette yuv[64] {flag,Y,U,V} (BT.601 full
 * range, U/V + 128, as SetYUVPaletteToDisplayDevice takes it). Each preview pixel takes its
 * nearest palette entry, with no dithering; the quantizer reuses spatial scratch after rendering. */
void q8_preview_quantize(q8_preview *p, uint8_t *packed, uint8_t yuv[64], uint8_t flag);
void q8_quantize(q8_quant_work *work, const uint8_t *rgb, uint8_t *packed,
                 uint8_t yuv[64], uint8_t flag);

/* Full colour: rgb (Q8_PV_W x Q8_PV_H sRGB) into a Q8_PLANE_BYTES image-plane frame (q7.h
 * Q8_PLANE_*), placed under the overlay's photo window (screen x 72..647, rows 26..195, the
 * 720-wide overlay mapped onto the 704-wide plane) and black elsewhere. BT.601 full range. */
void q8_plane_fill(uint8_t *dst, const uint8_t *rgb);

/* IFD2 code -> camera-linear (Q16, 1.0 = raw white above black), for tools and tests. */
uint16_t q8_ifd2_linear(uint8_t code);

/* develop.c: the job's film for menu options o (also loads the stock tone, render.c). */
int q8_build_film(void *profile, void *film, const uint8_t o[9]);
/* develop.c: the stock's per-channel look curves (sRGB code -> code), set by q8_build_film. */
extern uint8_t q8_look_lut[3][256];
#endif
