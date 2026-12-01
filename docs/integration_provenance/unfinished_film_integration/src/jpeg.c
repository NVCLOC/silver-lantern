/* jpeg.c — bounded-memory streaming baseline JPEG encoder. GPLv2. */
#include "jpeg.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "film.h"
#include "profile_io.h"

/* ---------- tables (from standard, see fos_jpeg) ---------- */
static const unsigned char zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

static const unsigned char std_q[2][64] = {
    { 16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56,
      14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
      49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99 },
    { 17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99,
      47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
      99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99 },
};

static const unsigned char dc_bits[2][16] = {
    { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 },
};
static const unsigned char dc_vals[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const unsigned char ac_bits[2][16] = {
    { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d },
    { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 },
};
static const unsigned char ac_vals[2][162] = {
    { 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
      0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
      0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
      0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
      0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
      0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
      0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
      0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
      0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
      0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
      0xf9, 0xfa },
    { 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
      0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
      0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
      0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
      0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
      0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
      0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
      0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
      0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
      0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
      0xf9, 0xfa },
};

struct sl_jpeg_encoder {
    /* output */
    FILE *f;
    unsigned char *membuf;
    size_t memcap, memlen;
    unsigned char outbuf[8192];
    int outn;
    int ok;
    /* bitstream */
    unsigned int bits;
    int nbits;
    /* tables */
    unsigned short dc_code[2][12];
    unsigned char dc_len[2][12];
    unsigned short ac_code[2][256];
    unsigned char ac_len[2][256];
    int recip[2][64];
    unsigned char q[2][64];
    /* image */
    int width, height, quality;
    int y;
    int dc[3];
    /* row buffer */
    int band_rows;
    unsigned char *band;
    int band_cap;
    /* peak */
    size_t peak;
    int closed;
};

static size_t g_jpeg_peak = 0;

/* ---------- output ---------- */
static void jpeg_flush(struct sl_jpeg_encoder *w) {
    if (w->outn && w->f) {
        if (fwrite(w->outbuf, 1, w->outn, w->f) != (size_t)w->outn) w->ok = 0;
    }
    if (w->outn && !w->f && w->membuf) {
        if (w->memlen + w->outn > w->memcap) {
            size_t nc = w->memcap ? w->memcap * 2 : 8192;
            while (nc < w->memlen + w->outn) nc *= 2;
            unsigned char *nb = (unsigned char *)realloc(w->membuf, nc);
            if (!nb) { w->ok = 0; return; }
            w->membuf = nb; w->memcap = nc;
        }
        memcpy(w->membuf + w->memlen, w->outbuf, w->outn);
        w->memlen += w->outn;
    }
    w->outn = 0;
}

static void jpeg_put8(struct sl_jpeg_encoder *w, int b) {
    if (w->outn == 8192) jpeg_flush(w);
    w->outbuf[w->outn++] = (unsigned char)b;
}

static void jpeg_put16(struct sl_jpeg_encoder *w, int v) { jpeg_put8(w, v >> 8); jpeg_put8(w, v); }

static void jpeg_put_bits(struct sl_jpeg_encoder *w, unsigned int code, int len) {
    w->bits = (w->bits << len) | (code & ((1u << len) - 1));
    w->nbits += len;
    while (w->nbits >= 8) {
        int b = (int)((w->bits >> (w->nbits - 8)) & 0xFF);
        jpeg_put8(w, b);
        if (b == 0xFF) jpeg_put8(w, 0);
        w->nbits -= 8;
    }
}

static void huff_codes(const unsigned char *bits, const unsigned char *vals,
                       unsigned short *code, unsigned char *len) {
    int c = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        for (int i = 0; i < bits[l - 1]; i++, k++) {
            code[vals[k]] = (unsigned short)c++;
            len[vals[k]] = (unsigned char)l;
        }
        c <<= 1;
    }
}

/* ---------- DCT ---------- */
#define C0298 2446
#define C0390 3196
#define C0541 4433
#define C0765 6270
#define C0899 7373
#define C1175 9633
#define C1501 12299
#define C1847 15137
#define C1961 16069
#define C2053 16819
#define C2562 20995
#define C3072 25172

static void fdct(int *d) {
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 8; i++) {
            int *p = pass ? d + i : d + i * 8;
            const int s = pass ? 8 : 1;
            int t0 = p[0] + p[7 * s], t7 = p[0] - p[7 * s];
            int t1 = p[s] + p[6 * s], t6 = p[s] - p[6 * s];
            int t2 = p[2 * s] + p[5 * s], t5 = p[2 * s] - p[5 * s];
            int t3 = p[3 * s] + p[4 * s], t4 = p[3 * s] - p[4 * s];
            int t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
            const int sh = pass ? 15 : 11;
            if (pass) { p[0] = (t10 + t11 + 2) >> 2; p[4 * s] = (t10 - t11 + 2) >> 2; }
            else      { p[0] = (t10 + t11) * 4;      p[4 * s] = (t10 - t11) * 4; }
            int z1 = (t12 + t13) * C0541;
            p[2 * s] = (z1 + t13 * C0765 + (1 << (sh - 1))) >> sh;
            p[6 * s] = (z1 - t12 * C1847 + (1 << (sh - 1))) >> sh;
            int a = t4 + t7, b = t5 + t6, c = t4 + t6, e = t5 + t7;
            int z5 = (c + e) * C1175;
            t4 *= C0298; t5 *= C2053; t6 *= C3072; t7 *= C1501;
            a *= -C0899; b *= -C2562; c = c * -C1961 + z5; e = e * -C0390 + z5;
            p[7 * s] = (t4 + a + c + (1 << (sh - 1))) >> sh;
            p[5 * s] = (t5 + b + e + (1 << (sh - 1))) >> sh;
            p[3 * s] = (t6 + b + c + (1 << (sh - 1))) >> sh;
            p[s]     = (t7 + a + e + (1 << (sh - 1))) >> sh;
        }
    }
}

static int bit_size(int v) {
    int n = 0;
    if (v < 0) v = -v;
    while (v) { n++; v >>= 1; }
    return n;
}

static void block(struct sl_jpeg_encoder *w, int *d, int t, int *dc_prev) {
    fdct(d);
    int q[64];
    for (int i = 0; i < 64; i++) {
        int v = d[zigzag[i]], r = w->recip[t][i];
        q[i] = v >= 0 ? (int)((v * r + 32768) >> 16) : -(int)((-v * r + 32768) >> 16);
    }
    int diff = q[0] - *dc_prev, n = bit_size(diff);
    *dc_prev = q[0];
    jpeg_put_bits(w, w->dc_code[t][n], w->dc_len[t][n]);
    if (n) jpeg_put_bits(w, (unsigned int)(diff < 0 ? diff - 1 : diff), n);
    int run = 0;
    for (int i = 1; i < 64; i++) {
        if (!q[i]) { run++; continue; }
        while (run > 15) { jpeg_put_bits(w, w->ac_code[t][0xF0], w->ac_len[t][0xF0]); run -= 16; }
        int s = bit_size(q[i]), sym = run << 4 | s;
        jpeg_put_bits(w, w->ac_code[t][sym], w->ac_len[t][sym]);
        jpeg_put_bits(w, (unsigned int)(q[i] < 0 ? q[i] - 1 : q[i]), s);
        run = 0;
    }
    if (run) jpeg_put_bits(w, w->ac_code[t][0], w->ac_len[t][0]);
}

/* ---------- processing a band ---------- */
static void process_band(struct sl_jpeg_encoder *j, const unsigned char *band, int nrows) {

    const int width = j->width;
    int blk[64], cb[64], cr[64];
    for (int mx = 0; mx < width; mx += 16) {
        memset(cb, 0, sizeof(cb));
        memset(cr, 0, sizeof(cr));
        for (int b = 0; b < 4; b++) {
            int bx = mx + (b & 1) * 8, by = (b >> 1) * 8;
            for (int y = 0; y < 8; y++) {
                int ry = by + y;
                if (ry >= nrows) ry = nrows - 1;
                if (ry < 0) ry = 0;
                const unsigned char *row = band + (size_t)ry * width * 3;
                for (int x = 0; x < 8; x++) {
                    int rx = bx + x;
                    if (rx >= width) rx = width - 1;
                    if (rx < 0) rx = 0;
                    const unsigned char *px = row + 3 * rx;
                    int r = px[0], g = px[1], bl = px[2];
                    blk[y * 8 + x] = ((19595 * r + 38470 * g + 7471 * bl + 32768) >> 16) - 128;
                    int k = ((b >> 1) * 4 + (y >> 1)) * 8 + (b & 1) * 4 + (x >> 1);
                    cb[k] += -11059 * r - 21709 * g + 32768 * bl;
                    cr[k] += 32768 * r - 27439 * g - 5329 * bl;
                }
            }
            block(j, blk, 0, &j->dc[0]);
        }
        for (int i = 0; i < 64; i++) {
            cb[i] = (cb[i] + 131072) >> 18;
            cr[i] = (cr[i] + 131072) >> 18;
        }
        block(j, cb, 1, &j->dc[1]);
        block(j, cr, 1, &j->dc[2]);
    }
    j->y += nrows;
}

/* ---------- begin ---------- */
static struct sl_jpeg_encoder *jpeg_begin_common(const char *path, int width, int height,
                                                 int quality, const sl_jpeg_meta_t *meta) {
    (void)meta;
    if (width <= 0 || height <= 0) return NULL;
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    struct sl_jpeg_encoder *j = (struct sl_jpeg_encoder *)calloc(1, sizeof(*j));
    if (!j) return NULL;
    j->width = width;
    j->height = height;
    j->quality = quality;
    j->ok = 1;
    j->band_cap = 16;
    j->band = (unsigned char *)malloc((size_t)16 * width * 3);
    if (!j->band) { free(j); return NULL; }

    int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < 64; i++) {
            int v = (std_q[t][zigzag[i]] * scale + 50) / 100;
            v = v < 1 ? 1 : v > 255 ? 255 : v;
            j->q[t][i] = (unsigned char)v;
            j->recip[t][i] = 65536 / (8 * v);
        }
        huff_codes(dc_bits[t], dc_vals, j->dc_code[t], j->dc_len[t]);
        /* dc_bits arrays have 16 entries; huff_codes expects bits counts; ok */
        huff_codes(ac_bits[t], ac_vals[t], j->ac_code[t], j->ac_len[t]);
    }

    if (path && *path) {
        j->f = fopen(path, "wb");
        if (!j->f) { free(j->band); free(j); return NULL; }
    } else {
        j->f = NULL;
        j->membuf = NULL;
        j->memcap = 0;
        j->memlen = 0;
    }

    /* headers */
    jpeg_put16(j, 0xFFD8);
    /* JFIF */
    jpeg_put16(j, 0xFFE0); jpeg_put16(j, 16);
    static const unsigned char jfif[14] = { 'J','F','I','F',0,1,1,0,0,1,0,1,0,0 };
    for (int i = 0; i < 14; i++) jpeg_put8(j, jfif[i]);
    /* quant tables */
    for (int t = 0; t < 2; t++) {
        jpeg_put16(j, 0xFFDB); jpeg_put16(j, 67); jpeg_put8(j, t);
        for (int i = 0; i < 64; i++) jpeg_put8(j, j->q[t][i]);
    }
    /* SOF0 */
    jpeg_put16(j, 0xFFC0); jpeg_put16(j, 17); jpeg_put8(j, 8);
    jpeg_put16(j, height); jpeg_put16(j, width); jpeg_put8(j, 3);
    jpeg_put8(j, 1); jpeg_put8(j, 0x22); jpeg_put8(j, 0);
    jpeg_put8(j, 2); jpeg_put8(j, 0x11); jpeg_put8(j, 1);
    jpeg_put8(j, 3); jpeg_put8(j, 0x11); jpeg_put8(j, 1);
    /* Huffman tables */
    for (int t = 0; t < 2; t++) {
        int nd = 0, na = 0;
        for (int i = 0; i < 16; i++) { nd += dc_bits[t][i]; na += ac_bits[t][i]; }
        jpeg_put16(j, 0xFFC4); jpeg_put16(j, 2 + 17 + nd + 17 + na);
        jpeg_put8(j, t);
        for (int i = 0; i < 16; i++) jpeg_put8(j, dc_bits[t][i]);
        for (int i = 0; i < nd; i++) jpeg_put8(j, dc_vals[i]);
        jpeg_put8(j, 0x10 | t);
        for (int i = 0; i < 16; i++) jpeg_put8(j, ac_bits[t][i]);
        for (int i = 0; i < na; i++) jpeg_put8(j, ac_vals[t][i]);
    }
    /* SOS */
    jpeg_put16(j, 0xFFDA); jpeg_put16(j, 12); jpeg_put8(j, 3);
    jpeg_put8(j, 1); jpeg_put8(j, 0x00);
    jpeg_put8(j, 2); jpeg_put8(j, 0x11);
    jpeg_put8(j, 3); jpeg_put8(j, 0x11);
    jpeg_put8(j, 0); jpeg_put8(j, 63); jpeg_put8(j, 0);

    j->peak = sizeof(*j) + (size_t)16 * width * 3;
    if (j->peak > g_jpeg_peak) g_jpeg_peak = j->peak;
    (void)meta;
    return j;
}

sl_jpeg_encoder_t *sl_jpeg_begin(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta) {
    return jpeg_begin_common(path, width, height, quality, meta);
}
sl_jpeg_encoder_t *sl_jpeg_create(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta) { return jpeg_begin_common(path,width,height,quality,meta); }
sl_jpeg_encoder_t *sl_jpeg_open(const char *path, int width, int height, int quality,
                                const sl_jpeg_meta_t *meta) { return jpeg_begin_common(path,width,height,quality,meta); }
sl_jpeg_encoder_t *sl_jpeg_start(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta) { return jpeg_begin_common(path,width,height,quality,meta); }
sl_jpeg_encoder_t *sl_jpeg_encoder_begin(const char *path, int width, int height, int quality,
                                         const sl_jpeg_meta_t *meta) { return jpeg_begin_common(path,width,height,quality,meta); }
sl_jpeg_encoder_t *sl_jpeg_encoder_create(const char *path, int width, int height, int quality,
                                          const sl_jpeg_meta_t *meta) { return jpeg_begin_common(path,width,height,quality,meta); }
sl_jpeg_encoder_t *sl_jpeg_encoder_new(const char *path, int width, int height, int quality,
                                       const sl_jpeg_meta_t *meta) { return jpeg_begin_common(path,width,height,quality,meta); }
sl_jpeg_encoder_t *sl_jpeg_encoder_open(const char *path, int width, int height, int quality,
                                        const sl_jpeg_meta_t *meta) { return jpeg_begin_common(path,width,height,quality,meta); }

/* ---------- feeding ---------- */
static void feed_common(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) {
    if (!j || !rgb || rows <= 0) return;
    int r = 0;
    while (r < rows) {
        int to_copy = 16 - j->band_rows;
        if (to_copy > rows - r) to_copy = rows - r;
        if (to_copy <= 0) to_copy = 1;
        /* copy rows */
        for (int k = 0; k < to_copy; k++) {
            const unsigned char *src = rgb + (size_t)(r + k) * stride;
            unsigned char *dst = j->band + (size_t)(j->band_rows + k) * j->width * 3;
            memcpy(dst, src, (size_t)j->width * 3);
        }
        j->band_rows += to_copy;
        r += to_copy;
        if (j->band_rows >= 16) {
            process_band(j, j->band, 16);
            j->band_rows = 0;
        }
    }
}

void sl_jpeg_rows(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) {
    feed_common(j, rgb, stride, rows);
}
void sl_jpeg_write_rows(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) { feed_common(j,rgb,stride,rows); }
void sl_jpeg_feed(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) { feed_common(j,rgb,stride,rows); }
void sl_jpeg_feed_rows(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) { feed_common(j,rgb,stride,rows); }
void sl_jpeg_add_rows(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) { feed_common(j,rgb,stride,rows); }
void sl_jpeg_put_rows(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) { feed_common(j,rgb,stride,rows); }
void sl_jpeg_encode_rows(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) { feed_common(j,rgb,stride,rows); }
void sl_jpeg_process_rows(struct sl_jpeg_encoder *j, const unsigned char *rgb, int stride, int rows) { feed_common(j,rgb,stride,rows); }

void sl_jpeg_row(struct sl_jpeg_encoder *j, const unsigned char *row) {
    if (!j || !row) return;
    feed_common(j, row, j->width * 3, 1);
}
void sl_jpeg_add_row(struct sl_jpeg_encoder *j, const unsigned char *row) { sl_jpeg_row(j,row); }
void sl_jpeg_feed_row(struct sl_jpeg_encoder *j, const unsigned char *row) { sl_jpeg_row(j,row); }
void sl_jpeg_put_row(struct sl_jpeg_encoder *j, const unsigned char *row) { sl_jpeg_row(j,row); }
void sl_jpeg_write_row(struct sl_jpeg_encoder *j, const unsigned char *row) { sl_jpeg_row(j,row); }

/* ---------- end ---------- */
static int jpeg_end_common(struct sl_jpeg_encoder *j) {
    if (!j) return 0;
    if (j->band_rows > 0) {
        process_band(j, j->band, j->band_rows);
        j->band_rows = 0;
    }
    /* pad */
    if (j->nbits) jpeg_put_bits(j, 0x7F, 8 - j->nbits);
    jpeg_put16(j, 0xFFD9);
    jpeg_flush(j);
    if (j->f) fclose(j->f);
    int ok = j->ok && (j->y >= j->height);
    /* keep membuf for data() but free encoder? We'll free band; keep struct for data() if mem mode.
       To simplify, free struct entirely; data() only valid before end. */
    free(j->band);
    /* if memory mode, detach membuf? We'll free it too; callers must get data before end. */
    if (j->membuf) free(j->membuf);
    free(j);
    return ok ? 1 : 0;
}

int sl_jpeg_end(struct sl_jpeg_encoder *j) { return jpeg_end_common(j); }
int sl_jpeg_finish(struct sl_jpeg_encoder *j) { return jpeg_end_common(j); }
int sl_jpeg_close(struct sl_jpeg_encoder *j) { return jpeg_end_common(j); }
int sl_jpeg_finalize(struct sl_jpeg_encoder *j) { return jpeg_end_common(j); }
int sl_jpeg_encoder_end(struct sl_jpeg_encoder *j) { return jpeg_end_common(j); }
int sl_jpeg_encoder_finish(struct sl_jpeg_encoder *j) { return jpeg_end_common(j); }
int sl_jpeg_encoder_close(struct sl_jpeg_encoder *j) { return jpeg_end_common(j); }
int sl_jpeg_encoder_finalize(struct sl_jpeg_encoder *j) { return jpeg_end_common(j); }

/* ---------- one-shot ---------- */
static int jpeg_write_common(const char *path, const unsigned char *rgb, int stride, int width, int height,
                            int quality, const sl_jpeg_meta_t *meta) {
    struct sl_jpeg_encoder *j = jpeg_begin_common(path, width, height, quality, meta);
    if (!j) return 0;
    feed_common(j, rgb, stride, height);
    return jpeg_end_common(j);
}

int sl_jpeg_write(const char *path, const unsigned char *rgb, int stride, int width, int height,
                  int quality, const sl_jpeg_meta_t *meta) {
    return jpeg_write_common(path, rgb, stride, width, height, quality, meta);
}
int sl_jpeg_encode(const char *path, const unsigned char *rgb, int stride, int width, int height,
                   int quality, const sl_jpeg_meta_t *meta) { return jpeg_write_common(path,rgb,stride,width,height,quality,meta); }
int sl_jpeg_save(const char *path, const unsigned char *rgb, int stride, int width, int height,
                 int quality, const sl_jpeg_meta_t *meta) { return jpeg_write_common(path,rgb,stride,width,height,quality,meta); }
int sl_jpeg_encode_image(const char *path, const unsigned char *rgb, int stride, int width, int height,
                         int quality, const sl_jpeg_meta_t *meta) { return jpeg_write_common(path,rgb,stride,width,height,quality,meta); }

/* ---------- peak ---------- */
size_t sl_jpeg_peak_memory(void) { return g_jpeg_peak; }
size_t sl_jpeg_peak_bytes(void) { return g_jpeg_peak; }
size_t sl_jpeg_peak_mem(void) { return g_jpeg_peak; }
size_t sl_jpeg_memory_usage(void) { return g_jpeg_peak; }

/* ---------- data ---------- */
const unsigned char *sl_jpeg_data(struct sl_jpeg_encoder *j, size_t *size) {
    if (!j) { if (size) *size = 0; return NULL; }
    if (size) *size = j->memlen;
    return j->membuf;
}
void sl_jpeg_free(struct sl_jpeg_encoder *j) {
    if (!j) return;
    if (j->band) free(j->band);
    if (j->membuf) free(j->membuf);
    if (j->f) fclose(j->f);
    free(j);
}

/* ---------- integration helper ---------- */
#include "raw_dev.h"

typedef struct { struct sl_jpeg_encoder *enc; int width; int use_film; sl_film_t film; } jpeg_dev_user_t;

static void jpeg_dev_apply_film(unsigned char *rgb, int width, const sl_film_t *film) {
    int x;
    if (!film) return;
    for (x = 0; x < width; x++) {
        fx_t r = sl_srgb8_to_linear(rgb[x * 3 + 0]);
        fx_t g = sl_srgb8_to_linear(rgb[x * 3 + 1]);
        fx_t b = sl_srgb8_to_linear(rgb[x * 3 + 2]);
        sl_film_pixel(film, &r, &g, &b);
        rgb[x * 3 + 0] = sl_linear_to_srgb8(r);
        rgb[x * 3 + 1] = sl_linear_to_srgb8(g);
        rgb[x * 3 + 2] = sl_linear_to_srgb8(b);
    }
}

static int jpeg_dev_row_cb(int row, const unsigned char *rgb_in, int width, void *user) {
    jpeg_dev_user_t *u = (jpeg_dev_user_t *)user;
    unsigned char *rgb = (unsigned char *)rgb_in;
    (void)row;
    if (u->use_film) jpeg_dev_apply_film(rgb, width, &u->film);
    sl_jpeg_rows(u->enc, rgb, u->enc->width * 3, 1);
    return 0;
}

static int jpeg_develop_common(const char *raw_path, const char *jpeg_path, int quality,
                             const char *profile_path, const sl_profile_t *profile_ptr,
                             const sl_film_t *film_ptr) {
    sl_cr2_meta_t meta;
    int width, height;
    jpeg_dev_user_t u;
    memset(&u, 0, sizeof u);
    if (sl_cr2_parse_metadata(raw_path, &meta) != 0) return -1;
    if (meta.width <= 0 || meta.height <= 0) return -1;
    width = meta.width * meta.ljpeg.components;
    if (width <= 0) width = meta.width;
    height = meta.height;
    struct sl_jpeg_encoder *enc = sl_jpeg_begin(jpeg_path, width, height, quality, NULL);
    if (!enc) return -1;
    u.enc = enc;
    u.width = width;
    u.use_film = 0;
    if (film_ptr) {
        u.film = *film_ptr;
        u.use_film = 1;
    } else if (profile_ptr) {
        sl_film_compile(&u.film, profile_ptr);
        u.use_film = 1;
    } else if (profile_path && profile_path[0] != '\0' &&
               strcmp(profile_path, "none") != 0 && strcmp(profile_path, "NONE") != 0) {
        sl_profile_t p;
        if (sl_profile_load_file(&p, profile_path) != 0) { sl_jpeg_free(enc); return -1; }
        sl_film_compile(&u.film, &p);
        u.use_film = 1;
    }
    int rc = sl_raw_develop_stream(raw_path, jpeg_dev_row_cb, &u);
    int ok = sl_jpeg_end(enc);
    if (rc != 0) return -1;
    return ok ? 0 : -1;
}

int sl_raw_develop_to_jpeg(const char *raw_path, const char *jpeg_path, int quality) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, NULL, NULL);
}

/* profile path variants */
int sl_raw_develop_to_jpeg_profile(const char *raw_path, const char *jpeg_path, int quality,
                                   const char *profile_path) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, profile_path, NULL, NULL);
}
int sl_raw_develop_to_jpeg_with_profile(const char *raw_path, const char *jpeg_path, int quality,
                                       const char *profile_path) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, profile_path, NULL, NULL);
}
int sl_raw_develop_to_jpeg_film(const char *raw_path, const char *jpeg_path, int quality,
                                const char *profile_path) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, profile_path, NULL, NULL);
}
int sl_raw_develop_to_jpeg_with_film_path(const char *raw_path, const char *jpeg_path, int quality,
                                         const char *profile_path) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, profile_path, NULL, NULL);
}
int sl_raw_to_jpeg_profile(const char *raw_path, const char *jpeg_path, int quality,
                           const char *profile_path) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, profile_path, NULL, NULL);
}
int sl_raw_to_jpeg_film(const char *raw_path, const char *jpeg_path, int quality,
                        const char *profile_path) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, profile_path, NULL, NULL);
}

/* sl_profile_t * variants */
int sl_raw_develop_to_jpeg_profile_ptr(const char *raw_path, const char *jpeg_path, int quality,
                                      const sl_profile_t *profile) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, profile, NULL);
}
int sl_raw_develop_to_jpeg_with_profile_ptr(const char *raw_path, const char *jpeg_path, int quality,
                                           const sl_profile_t *profile) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, profile, NULL);
}
int sl_raw_develop_to_jpeg_with_profile_obj(const char *raw_path, const char *jpeg_path, int quality,
                                           const sl_profile_t *profile) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, profile, NULL);
}
int sl_raw_develop_film_to_jpeg(const char *raw_path, const char *jpeg_path, int quality,
                                const sl_profile_t *profile) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, profile, NULL);
}
int sl_raw_develop_profile_to_jpeg(const char *raw_path, const char *jpeg_path, int quality,
                                  const sl_profile_t *profile) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, profile, NULL);
}

/* sl_film_t * variants */
int sl_raw_develop_to_jpeg_with_film(const char *raw_path, const char *jpeg_path, int quality,
                                     const sl_film_t *film) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, NULL, film);
}
int sl_raw_develop_to_jpeg_with_compiled_film(const char *raw_path, const char *jpeg_path, int quality,
                                             const sl_film_t *film) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, NULL, film);
}
int sl_raw_develop_film_to_jpeg_compiled(const char *raw_path, const char *jpeg_path, int quality,
                                        const sl_film_t *film) {
    return jpeg_develop_common(raw_path, jpeg_path, quality, NULL, NULL, film);
}