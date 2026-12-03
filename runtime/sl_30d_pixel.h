/* sl_30d_pixel.h -- the one RGB888 -> packed 4bpp mapping for the EOS 30D normal-operation
 * LCD, shared by the Platform Contract adapter (sl_30d.c) and the GUI display adapter
 * (sl_gui_d30.c) so the two present paths cannot disagree.
 *
 * Evidence (docs/handover/NATIVE_GUI_NORMAL.md S4, tools/verify_native_gui.py):
 *   - a 4-bit pixel is an index into Canon's live 16-entry palette, not a luma level;
 *   - the fast fill (0xFF926CB0) reads the 64-byte table at 0x1B908 by `colour & 0xF`;
 *   - a row is `stride >> 1` bytes, even x is the low nibble, odd x the high nibble, RMW at
 *     both edges, and the raw fill does not clip.
 * The palette is Canon-owned runtime data: it is read from the service on every frame and
 * never written here.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_30D_PIXEL_H
#define SL_30D_PIXEL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SL_30D_PALETTE_ENTRIES 16

/* Map an RGB888 pixel to the nearest palette entry (2R + 5G + 1B, ties to the lower index).
 * `palette` is 16 x 3 bytes, index -> RGB888. */
unsigned sl_30d_nearest_palette(const uint8_t palette[SL_30D_PALETTE_ENTRIES * 3],
                                unsigned r, unsigned g, unsigned b);

/* Write `w` RGB888 pixels at (x,y) into the packed 4bpp context.  The caller validates the
 * bounds, the context and ownership; this writes only [x, x+w) of row y and clips nothing.
 * NULL, a non-positive width, a non-positive stride or a negative x/y is ignored. */
void sl_30d_pack_row(uint8_t *fb, int stride, int x, int y,
                     const uint8_t *rgb888, int w,
                     const uint8_t palette[SL_30D_PALETTE_ENTRIES * 3]);

#ifdef __cplusplus
}
#endif

#endif /* SL_30D_PIXEL_H */
