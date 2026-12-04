/* Software model of a bent chroma bus and displaced horizontal sync. GPLv2. */
#include "bend.h"
#include <string.h>

static int luminance(const uint8_t *p) {
    return (77 * p[0] + 150 * p[1] + 29 * p[2] + 128) >> 8;
}

static unsigned clip(int v) {
    return v < 0 ? 0u : v > 255 ? 255u : (unsigned)v;
}

static void rgb(uint8_t *p, int y, int cb, int cr) {
    p[0] = (uint8_t)clip(y + ((359 * cr + 128) >> 8));
    p[1] = (uint8_t)clip(y - ((88 * cb + 183 * cr + 128) >> 8));
    p[2] = (uint8_t)clip(y + ((454 * cb + 128) >> 8));
}

void q8_bend_row(uint8_t *dst, const uint8_t *src, unsigned width, unsigned height,
                 unsigned y, unsigned bend) {
    /* Positions and offsets are fractions of the frame, so preview and export
     * put the same tears in the same places. A wrapped row models loss of sync. */
    static const int8_t offsets[] = {0, 0, 0, 3, 3, 0, -7, 0, 0, 5, 5, -2, 0, 8, 0, 0};
    unsigned band = y * 16u / height;
    int shift = offsets[band] * (int)(bend >> 2) * (int)width / 128;
#ifdef Q8_MUTANT_NO_SYNC_BEND
    shift = 0;
#endif
    unsigned start = (unsigned)(shift < 0 ? (int)width + shift : shift);
    unsigned head = width - start;
    memcpy(dst, src + start * 3u, head * 3u);
    memcpy(dst + head * 3u, src, start * 3u);

    unsigned fault = bend & 3u;
#ifdef Q8_MUTANT_NO_CHROMA_BEND
    fault = 0;
#endif
    if (!fault) return;

    /* Model 8-bit, 4:2:2 chroma samples. Keep the original two luma values
     * and decode the now-corrupted shared chroma back to display RGB. */
    for (unsigned x = 0; x < width; x += 2u) {
        uint8_t *p = dst + x * 3u;
        uint8_t *q = x + 1u < width ? p + 3u : p;
        int y0 = luminance(p), y1 = luminance(q);
        unsigned cb = clip(128 + ((144 * (p[2] + q[2] - y0 - y1) + 256) >> 9));
        unsigned cr = clip(128 + ((183 * (p[0] + q[0] - y0 - y1) + 256) >> 9));
        if (fault == 1u) {                  /* BRIDGE: D7 and D6 read high together */
            if (cb & 0xC0u) cb |= 0xC0u;
            if (cr & 0xC0u) cr |= 0xC0u;
        } else if (fault == 2u) {           /* CROSS: luma transitions leak into chroma */
            cb ^= (unsigned)((y0 + y1) >> 1 & 0x20) << 2;
            cr ^= (unsigned)((y0 + y1) >> 1 & 0x40) << 1;
        } else {                           /* STUCK: high bit set on the chroma bus */
            cb |= 0x40u;
            cr |= 0x40u;
        }
        rgb(p, y0, (int)cb - 128, (int)cr - 128);
        if (p != q) rgb(q, y1, (int)cb - 128, (int)cr - 128);
    }
}
