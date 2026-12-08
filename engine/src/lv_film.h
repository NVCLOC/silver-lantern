/* lv_film.h - film simulation for Live View frames, in place on YUV 4:2:2.
 *
 * A Live View frame arrives already rendered by Canon (display YUV). Running the full film
 * pipeline per pixel is too slow for every frame, so a stock is reduced once (when it is
 * selected) to a table, and each frame only pays lookups and a few multiplies:
 *
 *   per pixel pair (Y0, U, Y1, V):
 *     b        = luma band of (Y0 + Y1) / 2                       (SL_LVF_BANDS bands)
 *     U', V', d = bilinear over the 33 x 33 chroma grid of band b (grid step 8 codes)
 *     Y0'      = tone[Y0] + d,  Y1' = tone[Y1] + d
 *
 * tone[] is the stock's exact response to neutral grey; d is how the stock moves luma away
 * from that for this chroma. Grid points are the stock's own render of each (Y, U, V), so hue
 * shifts, saturation, split toning and monochrome stocks need no model. U and V of one grid
 * point share a 32-bit word (16 bits each), so both interpolate with one multiply per corner.
 * Spatial effects (grain, halation, bloom) are not part of a preview frame.
 *
 * The fit takes any sRGB8 -> sRGB8 render callback; the camera module passes the same
 * per-pixel stock path its JPEG develop uses. GPLv2. Part of Silver Lantern. */
#ifndef SL_LV_FILM_H
#define SL_LV_FILM_H
#include <stddef.h>
#include <stdint.h>

#define SL_LVF_BANDS 16          /* luma bands, 16 codes each */
#define SL_LVF_GRID 33           /* chroma grid points per axis, 0..256 step 8 */

/* Byte order of one pixel pair in the frame buffer. */
enum { SL_LVF_YUYV = 0, SL_LVF_UYVY = 1 };
/* sl_lvf_fit flags: YUV quantisation of the frame (full range is what Canon's 4bpp palette
 * takes; the image plane's range is not traced yet, docs/LIVE_VIEW_30D.md). */
enum { SL_LVF_FULL_RANGE = 0, SL_LVF_VIDEO_RANGE = 1 };

typedef struct {
    uint8_t tone[256];
    int8_t dy[SL_LVF_BANDS][SL_LVF_GRID][SL_LVF_GRID];
    uint32_t uv[SL_LVF_BANDS][SL_LVF_GRID][SL_LVF_GRID];   /* U' | V' << 16 */
    uint32_t flags;
} sl_lvf_t;

/* Render n sRGB8 pixels (rgb triples) through the look; in and out may not alias. */
typedef void (*sl_lvf_render_fn)(void *ctx, const uint8_t *in, uint8_t *out, unsigned n);

/* Pixels per render call; scratch for sl_lvf_fit is 2 * SL_LVF_BATCH * 3 bytes. */
#define SL_LVF_BATCH (SL_LVF_GRID * SL_LVF_GRID)

/* Table that leaves every frame unchanged. */
void sl_lvf_identity(sl_lvf_t *t, uint32_t flags);

/* Fit t from the render callback. Returns 0, or -1 on a NULL argument. */
int sl_lvf_fit(sl_lvf_t *t, sl_lvf_render_fn render, void *ctx, uint32_t flags, uint8_t *scratch);

/* Apply t in place to `pairs` pixel pairs (4 bytes each) in the given layout. */
void sl_lvf_apply(const sl_lvf_t *t, uint8_t *frame, size_t pairs, int layout);

/* YUV <-> sRGB8 conversions the fit uses (BT.601 matrix, full or video range). */
void sl_lvf_yuv_to_rgb(int y, int u, int v, uint32_t flags, int rgb[3]);
void sl_lvf_rgb_to_yuv(const uint8_t rgb[3], uint32_t flags, int yuv[3]);

#endif /* SL_LV_FILM_H */
