/* sl_30d_pixel.c -- the one RGB888 -> packed 4bpp mapping for the EOS 30D LCD.
 * See sl_30d_pixel.h for the evidence.  Portable C: no allocation, no I/O.
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_30d_pixel.h"

#include <stddef.h>

/* Weighted RGB distance: 2R + 5G + 1B, the usual integer approximation of luminance
 * sensitivity.  Ties go to the lower index, so the result is stable. */
unsigned sl_30d_nearest_palette(const uint8_t *pal, unsigned r, unsigned g, unsigned b) {
    unsigned best = 0, bestd = 0xFFFFFFFFu;
    for (unsigned i = 0; i < SL_30D_PALETTE_ENTRIES; i++) {
        int dr = (int)r - pal[i * 3 + 0];
        int dg = (int)g - pal[i * 3 + 1];
        int db = (int)b - pal[i * 3 + 2];
        unsigned d = 2u * (unsigned)(dr * dr) + 5u * (unsigned)(dg * dg) +
                     (unsigned)(db * db);
        if (d < bestd) { bestd = d; best = i; }
    }
    return best;
}

void sl_30d_pack_row(uint8_t *fb, int stride, int x, int y, const uint8_t *rgb888, int w,
                     const uint8_t *palette) {
    uint8_t *row;
    if (!fb || !rgb888 || !palette || w <= 0 || stride <= 0 || x < 0 || y < 0) return;
    row = fb + (size_t)y * (size_t)(stride >> 1);
    for (int i = 0; i < w; i++) {
        size_t px = (size_t)(x + i);
        uint8_t *b = row + (px >> 1);
        unsigned idx = sl_30d_nearest_palette(palette, rgb888[i * 3 + 0],
                                              rgb888[i * 3 + 1], rgb888[i * 3 + 2]);
        /* Even x is the low nibble, odd x the high nibble (fast fill 0xFF926CB0). */
        if (px & 1u) *b = (uint8_t)((*b & 0x0Fu) | (uint8_t)(idx << 4));
        else         *b = (uint8_t)((*b & 0xF0u) | (uint8_t)idx);
    }
}
