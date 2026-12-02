/* tiff_writer.c - see tiff_writer.h. GPLv2. Part of Silver Lantern. */
#include "tiff_writer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sl_tiff_writer {
    FILE *f;
    int width;
    int height;
    int rows;
    int failed;
};

/* Little-endian TIFF. Layout:
 *   0   header: "II", 42, offset 8
 *   8   IFD: count (10), ten 12-byte entries, next-IFD offset (0)
 *   134 BitsPerSample values (three SHORTs -> 6 bytes)
 *   140 pixel data (one uncompressed strip)
 *
 * No tag needs a value outside the IFD except BitsPerSample, whose offset is
 * fixed by this layout. That lets the header be written before the pixels. */
#define SL_TIFF_IFD_ENTRIES 10
#define SL_TIFF_BITS_OFFSET 134
#define SL_TIFF_DATA_OFFSET 140

static int put16(FILE *f, unsigned v) {
    unsigned char b[2];
    b[0] = (unsigned char)(v & 0xffu);
    b[1] = (unsigned char)((v >> 8) & 0xffu);
    return fwrite(b, 1, 2, f) == 2;
}

static int put32(FILE *f, uint32_t v) {
    unsigned char b[4];
    b[0] = (unsigned char)(v & 0xffu);
    b[1] = (unsigned char)((v >> 8) & 0xffu);
    b[2] = (unsigned char)((v >> 16) & 0xffu);
    b[3] = (unsigned char)((v >> 24) & 0xffu);
    return fwrite(b, 1, 4, f) == 4;
}

static int entry(FILE *f, unsigned tag, unsigned type, uint32_t count, uint32_t value) {
    return put16(f, tag) && put16(f, type) && put32(f, count) && put32(f, value);
}

sl_tiff_writer_t *sl_tiff_begin(const char *path, int width, int height) {
    sl_tiff_writer_t *w;
    uint64_t bytes;

    if (!path || width <= 0 || height <= 0) return NULL;
    bytes = (uint64_t)(unsigned)width * (uint64_t)(unsigned)height * 3u;
    if (bytes > 0xffffffffu) return NULL; /* classic TIFF strip byte count is 32-bit */

    w = (sl_tiff_writer_t *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->f = fopen(path, "wb");
    if (!w->f) { free(w); return NULL; }
    w->width = width;
    w->height = height;

    if (!put16(w->f, 0x4949u) ||  /* "II" */
        !put16(w->f, 42u) ||
        !put32(w->f, 8u) ||
        !put16(w->f, SL_TIFF_IFD_ENTRIES) ||
        !entry(w->f, 256u, 4u, 1u, (uint32_t)width) ||          /* ImageWidth */
        !entry(w->f, 257u, 4u, 1u, (uint32_t)height) ||         /* ImageLength */
        !entry(w->f, 258u, 3u, 3u, SL_TIFF_BITS_OFFSET) ||      /* BitsPerSample */
        !entry(w->f, 259u, 3u, 1u, 1u) ||                       /* Compression: none */
        !entry(w->f, 262u, 3u, 1u, 2u) ||                       /* Photometric: RGB */
        !entry(w->f, 273u, 4u, 1u, SL_TIFF_DATA_OFFSET) ||      /* StripOffsets */
        !entry(w->f, 277u, 3u, 1u, 3u) ||                       /* SamplesPerPixel */
        !entry(w->f, 278u, 4u, 1u, (uint32_t)height) ||         /* RowsPerStrip */
        !entry(w->f, 279u, 4u, 1u, (uint32_t)bytes) ||          /* StripByteCounts */
        !entry(w->f, 284u, 3u, 1u, 1u) ||                       /* PlanarConfig: chunky */
        !put32(w->f, 0u) ||                                     /* next IFD */
        !put16(w->f, 8u) || !put16(w->f, 8u) || !put16(w->f, 8u)) {
        sl_tiff_abort(w);
        return NULL;
    }
    return w;
}

int sl_tiff_row(sl_tiff_writer_t *w, const unsigned char *rgb) {
    size_t n;
    if (!w || !w->f || !rgb || w->failed) return -1;
    if (w->rows >= w->height) { w->failed = 1; return -1; }
    n = (size_t)w->width * 3u;
    if (fwrite(rgb, 1, n, w->f) != n) { w->failed = 1; return -1; }
    w->rows++;
    return 0;
}

int sl_tiff_end(sl_tiff_writer_t *w) {
    int ok;
    if (!w) return 0;
    ok = w->f && !w->failed && w->rows == w->height;
    if (w->f) {
        if (fclose(w->f) != 0) ok = 0;
        w->f = NULL;
    }
    free(w);
    return ok;
}

void sl_tiff_abort(sl_tiff_writer_t *w) {
    if (!w) return;
    if (w->f) fclose(w->f);
    free(w);
}
