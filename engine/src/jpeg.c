/* jpeg.c — bounded-memory streaming baseline JPEG encoder. GPLv2. */
#include "jpeg.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- tables ---------- */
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
    { 0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
      0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
      0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
      0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
      0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
      0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
      0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
      0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
      0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
      0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
      0xf9,0xfa },
    { 0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
      0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
      0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
      0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
      0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
      0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
      0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
      0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
      0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
      0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
      0xf9,0xfa },
};

struct sl_jpeg_encoder {
    FILE *f;
    sl_jpeg_sink_fn sink;   /* sink mode: bytes go here, memory is the caller's */
    void *sink_user;
    unsigned char *membuf;
    size_t memcap;
    size_t memlen;
    unsigned char outbuf[8192];
    int outn;
    int ok;
    int finalized;
    int mem_mode;
    unsigned int bits;
    int nbits;
    unsigned short dc_code[2][12];
    unsigned char dc_len[2][12];
    unsigned short ac_code[2][256];
    unsigned char ac_len[2][256];
    int recip[2][64];
    unsigned char q[2][64];
    int width;
    int height;
    int mcu_w;      /* width padded to a multiple of 16 (block loop bound) */
    int cw;         /* chroma width = (width + 1) / 2 */
    int quality;
    int y;
    int dc[3];
    /* Planar YCbCr 4:2:0 band: Y[16*width u8] + Cb[8*cw i16] + Cr[8*cw i16] + rowsum[4*cw i32]. */
    unsigned char *band_y;
    int16_t *band_cb;
    int16_t *band_cr;
    int band_rows;
    size_t peak;
};

static size_t g_jpeg_peak = 0;

static void jpeg_note_peak(struct sl_jpeg_encoder *j, size_t bytes) {
    if (bytes > j->peak) j->peak = bytes;
    if (j->peak > g_jpeg_peak) g_jpeg_peak = j->peak;
}

static void jpeg_flush(struct sl_jpeg_encoder *j) {
    if (!j || j->outn <= 0) return;
    if (j->sink) {
        if (j->sink(j->sink_user, j->outbuf, (size_t)j->outn) != 0) j->ok = 0;
    } else if (j->f) {
        size_t want = (size_t)j->outn;
        size_t got = fwrite(j->outbuf, 1, want, j->f);
        if (got != want || ferror(j->f)) j->ok = 0;
    } else if (j->mem_mode) {
        size_t need = j->memlen + (size_t)j->outn;
        if (need < j->memlen) { j->ok = 0; j->outn = 0; return; }
        if (need > j->memcap) {
            size_t nc = j->memcap ? j->memcap : 8192;
            while (nc < need) {
                if (nc > (SIZE_MAX / 2)) { nc = need; break; }
                nc *= 2;
            }
            unsigned char *nb = (unsigned char *)realloc(j->membuf, nc);
            if (!nb) { j->ok = 0; j->outn = 0; return; }
            j->membuf = nb;
            j->memcap = nc;
            jpeg_note_peak(j, sizeof(*j) + 16u * (size_t)j->width + 48u * (size_t)j->cw + j->memcap);
        }
        memcpy(j->membuf + j->memlen, j->outbuf, (size_t)j->outn);
        j->memlen = need;
    } else {
        j->ok = 0;
    }
    j->outn = 0;
}

static void jpeg_put8(struct sl_jpeg_encoder *j, int b) {
    if (!j) return;
    if (j->outn == (int)sizeof(j->outbuf)) jpeg_flush(j);
    j->outbuf[j->outn++] = (unsigned char)b;
}

static void jpeg_put16(struct sl_jpeg_encoder *j, int v) {
    jpeg_put8(j, (v >> 8) & 0xFF);
    jpeg_put8(j, v & 0xFF);
}

static void jpeg_put_bits(struct sl_jpeg_encoder *j, unsigned int code, int len) {
    if (!j || len <= 0) return;
    j->bits = (j->bits << len) | (code & ((1u << len) - 1u));
    j->nbits += len;
    while (j->nbits >= 8) {
        int b = (int)((j->bits >> (j->nbits - 8)) & 0xFFu);
        jpeg_put8(j, b);
        if (b == 0xFF) jpeg_put8(j, 0x00);
        j->nbits -= 8;
    }
}

static void huff_codes(const unsigned char *bits, const unsigned char *vals,
                       unsigned short *code, unsigned char *len, int ncodes) {
    int c = 0, k = 0;
    memset(code, 0, sizeof(unsigned short) * (size_t)ncodes);
    memset(len, 0, sizeof(unsigned char) * (size_t)ncodes);
    for (int l = 1; l <= 16; l++) {
        for (int i = 0; i < bits[l - 1]; i++, k++) {
            unsigned char v = vals[k];
            if ((int)v < ncodes) {
                code[v] = (unsigned short)c++;
                len[v] = (unsigned char)l;
            } else {
                c++;
            }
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

static void block(struct sl_jpeg_encoder *j, int *d, int t, int *dc_prev) {
    fdct(d);
    int qv[64];
    for (int i = 0; i < 64; i++) {
        int v = d[zigzag[i]];
        int r = j->recip[t][i];
        qv[i] = v >= 0 ? (int)((v * r + 32768) >> 16) : -(int)((-v * r + 32768) >> 16);
    }
    int diff = qv[0] - *dc_prev;
    int n = bit_size(diff);
    *dc_prev = qv[0];
    jpeg_put_bits(j, j->dc_code[t][n], j->dc_len[t][n]);
    if (n) jpeg_put_bits(j, (unsigned int)(diff < 0 ? diff - 1 : diff), n);
    int run = 0;
    for (int i = 1; i < 64; i++) {
        if (!qv[i]) { run++; continue; }
        while (run > 15) { jpeg_put_bits(j, j->ac_code[t][0xF0], j->ac_len[t][0xF0]); run -= 16; }
        int s = bit_size(qv[i]);
        int sym = (run << 4) | s;
        jpeg_put_bits(j, j->ac_code[t][sym], j->ac_len[t][sym]);
        jpeg_put_bits(j, (unsigned int)(qv[i] < 0 ? qv[i] - 1 : qv[i]), s);
        run = 0;
    }
    if (run) jpeg_put_bits(j, j->ac_code[t][0], j->ac_len[t][0]);
}

/* ---------- band processing ---------- */
static void process_band(struct sl_jpeg_encoder *j, int nrows) {
    const int width = j->width;
    const int mcu_w = j->mcu_w;
    const int chroma_w = j->cw;
    int blk[64], cb[64], cr[64];
    for (int mx = 0; mx < mcu_w; mx += 16) {
        /* 4 Y 8x8 blocks */
        for (int b = 0; b < 4; b++) {
            int bx = mx + (b & 1) * 8;
            int by = (b >> 1) * 8;
            for (int y = 0; y < 8; y++) {
                int ry = by + y;
                if (ry >= nrows) ry = nrows - 1;
                const unsigned char *yrow = j->band_y + (size_t)ry * (size_t)width;
                for (int x = 0; x < 8; x++) {
                    int rx = bx + x;
                    if (rx >= width) rx = width - 1;   /* right-edge MCU padding */
                    blk[y * 8 + x] = (int)yrow[rx] - 128;
                }
            }
            block(j, blk, 0, &j->dc[0]);
        }
        /* Cb/Cr 8x8 (one per MCU), already 4:2:0 subsampled, centered and padded. */
        int chroma_x = mx / 2;
        for (int y = 0; y < 8; y++) {
            const int16_t *cbrow = j->band_cb + (size_t)y * (size_t)chroma_w;
            const int16_t *crrow = j->band_cr + (size_t)y * (size_t)chroma_w;
            for (int x = 0; x < 8; x++) {
                cb[y * 8 + x] = cbrow[chroma_x + x];
                cr[y * 8 + x] = crrow[chroma_x + x];
            }
        }
        block(j, cb, 1, &j->dc[1]);
        block(j, cr, 1, &j->dc[2]);
    }
    j->y += nrows;
}

static int jpeg_write_headers(struct sl_jpeg_encoder *j) {
    jpeg_put16(j, 0xFFD8);
    /* JFIF APP0 */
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
    jpeg_put16(j, j->height); jpeg_put16(j, j->width); jpeg_put8(j, 3);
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
    return j->ok;
}

/* Encoder struct rounded up so the band that follows it in caller memory stays aligned. */
#define JPEG_HDR_BYTES ((sizeof(struct sl_jpeg_encoder) + 15u) & ~(size_t)15u)

static int jpeg_mcu_w(int width) { return (width + 15) & ~15; }

/* 16-row planar YCbCr 4:2:0 band, sized from the true width (no MCU padding):
 *   Y[16*width u8] + Cb[8*cw i16] + Cr[8*cw i16] + rowsum[4*cw i32],  cw = (width+1)/2
 * For even width that is 40*width bytes against the previous 48*width RGB band.
 * Cb/Cr are int16 so the full centered range (-128..128) survives for exact parity. */
/* Chroma covers the padded MCU width so the right-edge samples that the block loop
 * reads exist. They are formed with per-pixel clamping, i.e. a padded sample is the
 * last pixel doubled, which is what the previous row/pixel-clamped scan produced. */
static int jpeg_chroma_w(int width) { return jpeg_mcu_w(width) / 2; }

static size_t jpeg_band_bytes(int width) {
    size_t cw = (size_t)jpeg_chroma_w(width);
    return 16u * (size_t)width + 48u * cw;   /* Y + Cb + Cr + row sums */
}

size_t sl_jpeg_footprint(int width) {
    if (width <= 0) return 0;
    if ((size_t)width > (SIZE_MAX - JPEG_HDR_BYTES) / 48u) return 0;
    return JPEG_HDR_BYTES + jpeg_band_bytes(width);
}

static void jpeg_setup(struct sl_jpeg_encoder *j, int width, int height, int quality) {
    j->width = width;
    j->height = height;
    j->mcu_w = jpeg_mcu_w(width);
    j->cw = jpeg_chroma_w(width);
    j->quality = quality < 1 ? 1 : (quality > 100 ? 100 : quality);
    j->ok = 1;
    j->band_rows = 0;

    int scale = j->quality < 50 ? 5000 / j->quality : 200 - j->quality * 2;
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < 64; i++) {
            int v = (std_q[t][zigzag[i]] * scale + 50) / 100;
            if (v < 1) v = 1;
            if (v > 255) v = 255;
            j->q[t][i] = (unsigned char)v;
            j->recip[t][i] = 65536 / (8 * v);
        }
        huff_codes(dc_bits[t], dc_vals, j->dc_code[t], j->dc_len[t], 12);
        huff_codes(ac_bits[t], ac_vals[t], j->ac_code[t], j->ac_len[t], 256);
    }
}

sl_jpeg_encoder_t *sl_jpeg_begin(const char *path, int width, int height, int quality,
                                 const sl_jpeg_meta_t *meta) {
    (void)meta;
    if (width <= 0 || height <= 0) return NULL;
    int cw = jpeg_chroma_w(width);
    size_t bbytes = jpeg_band_bytes(width);
    if ((size_t)width > (SIZE_MAX - JPEG_HDR_BYTES) / 48u) return NULL;

    struct sl_jpeg_encoder *j = (struct sl_jpeg_encoder *)calloc(1, sizeof(*j));
    if (!j) return NULL;
    j->band_y = (unsigned char *)malloc(bbytes);
    if (!j->band_y) { free(j); return NULL; }
    j->band_cb = (int16_t *)(void *)(j->band_y + 16 * width);
    j->band_cr = j->band_cb + 8 * cw;
    jpeg_setup(j, width, height, quality);

    if (path) {
        if (*path == '\0') { free(j->band_y); free(j); return NULL; }
        j->f = fopen(path, "wb");
        if (!j->f) { free(j->band_y); free(j); return NULL; }
        j->mem_mode = 0;
    } else {
        j->f = NULL;
        j->membuf = NULL;
        j->memcap = 0;
        j->memlen = 0;
        j->mem_mode = 1;
    }

    jpeg_note_peak(j, sizeof(*j) + bbytes + j->memcap);
    if (!jpeg_write_headers(j) || !j->ok) {
        if (j->f) { fclose(j->f); j->f = NULL; }
        free(j->membuf);
        free(j->band_y);
        free(j);
        return NULL;
    }
    return j;
}

sl_jpeg_encoder_t *sl_jpeg_begin_sink(void *mem, size_t mem_size, sl_jpeg_sink_fn sink,
                                      void *user, int width, int height, int quality) {
    size_t need = sl_jpeg_footprint(width);
    if (!mem || !sink || height <= 0 || need == 0 || mem_size < need) return NULL;
    if (((uintptr_t)mem & (sizeof(void *) - 1u)) != 0) return NULL;
    struct sl_jpeg_encoder *j = (struct sl_jpeg_encoder *)mem;
    memset(j, 0, sizeof(*j));
    int cw = jpeg_chroma_w(width);
    j->band_y = (unsigned char *)mem + JPEG_HDR_BYTES;
    j->band_cb = (int16_t *)(void *)(j->band_y + 16 * width);
    j->band_cr = j->band_cb + 8 * cw;
    j->sink = sink;
    j->sink_user = user;
    jpeg_setup(j, width, height, quality);
    jpeg_note_peak(j, need);
    if (!jpeg_write_headers(j) || !j->ok) return NULL;
    return j;
}

static void jpeg_finalize_chroma_pair(struct sl_jpeg_encoder *j, int brow_odd) {
    /* Finalize a 4:2:0 chroma row for the even/odd pair ending at brow_odd.
     * If brow_odd is the even row itself (no pair), duplicate it. */
    int chroma_w = j->cw;
    int cy = brow_odd >> 1;
    int *ctmp = (int *)(void *)(j->band_y + 16 * (size_t)j->width + 32 * (size_t)chroma_w);
    int16_t *dcb = j->band_cb + (size_t)cy * (size_t)chroma_w;
    int16_t *dcr = j->band_cr + (size_t)cy * (size_t)chroma_w;
    if ((brow_odd & 1) == 0) {
        /* No odd partner: duplicate the even row's 2-pixel sums -> 4-pixel average. */
        for (int cx = 0; cx < chroma_w; cx++) {
            int cb2 = ctmp[cx];
            int cr2 = ctmp[chroma_w + cx];
            dcb[cx] = (int16_t)(((cb2 * 2) + 131072) >> 18);
            dcr[cx] = (int16_t)(((cr2 * 2) + 131072) >> 18);
        }
    } else {
        for (int cx = 0; cx < chroma_w; cx++) {
            int cb4 = ctmp[cx];
            int cr4 = ctmp[chroma_w + cx];
            dcb[cx] = (int16_t)((cb4 + 131072) >> 18);
            dcr[cx] = (int16_t)((cr4 + 131072) >> 18);
        }
    }
}

/* Fill chroma rows [from, 8) for a partial band. The row-clamped scan that this
 * encoder must match repeats the last *pixel* row for missing rows, so each padded
 * chroma row is the last row's 2-pixel sums doubled (4-pixel-equivalent average). */
static void jpeg_pad_chroma_rows(struct sl_jpeg_encoder *j, int from) {
    int chroma_w = j->cw;
    int *ctmp = (int *)(void *)(j->band_y + 16 * (size_t)j->width + 32 * (size_t)chroma_w);
    for (int cy = from; cy < 8; cy++) {
        int16_t *dcb = j->band_cb + (size_t)cy * (size_t)chroma_w;
        int16_t *dcr = j->band_cr + (size_t)cy * (size_t)chroma_w;
        for (int cx = 0; cx < chroma_w; cx++) {
            dcb[cx] = (int16_t)(((ctmp[2 * chroma_w + cx] * 2) + 131072) >> 18);
            dcr[cx] = (int16_t)(((ctmp[3 * chroma_w + cx] * 2) + 131072) >> 18);
        }
    }
}

void sl_jpeg_rows(sl_jpeg_encoder_t *j, const unsigned char *rgb, int stride, int rows) {
    if (!j || !rgb || rows <= 0) return;
    if (j->finalized || !j->ok) return;
    if (stride < j->width * 3) { j->ok = 0; return; }

    int width = j->width;
    int chroma_w = j->cw;
    int *ctmp = (int *)(void *)(j->band_y + 16 * (size_t)width + 32 * (size_t)chroma_w);
    int r = 0;
    while (r < rows) {
        int to_copy = 16 - j->band_rows;
        if (to_copy > rows - r) to_copy = rows - r;
        if (to_copy <= 0) break;
        for (int k = 0; k < to_copy; k++) {
            int brow = j->band_rows + k;
            const unsigned char *src = rgb + (size_t)(r + k) * (size_t)stride;
            unsigned char *dy = j->band_y + (size_t)brow * (size_t)width;
            for (int x = 0; x < width; x++) {
                const unsigned char *px = src + x * 3;
                dy[x] = (unsigned char)((19595 * px[0] + 38470 * px[1] + 7471 * px[2] + 32768) >> 16);
            }
            /* 4:2:0 chroma: accumulate 2-pixel horizontal sums; finalize on odd row.
             * ctmp also keeps the most recent row's own sums (second half) so a
             * partial band can pad chroma exactly as the row-clamped scan did. */
            for (int cx = 0; cx < chroma_w; cx++) {
                int sx0 = cx * 2 < j->width ? cx * 2 : j->width - 1;
                int sx1 = cx * 2 + 1 < j->width ? cx * 2 + 1 : j->width - 1;
                const unsigned char *p0 = src + sx0 * 3;
                const unsigned char *p1 = src + sx1 * 3;
                int cb2 = (-11059 * p0[0] - 21709 * p0[1] + 32768 * p0[2])
                        + (-11059 * p1[0] - 21709 * p1[1] + 32768 * p1[2]);
                int cr2 = (32768 * p0[0] - 27439 * p0[1] - 5329 * p0[2])
                        + (32768 * p1[0] - 27439 * p1[1] - 5329 * p1[2]);
                ctmp[2 * chroma_w + cx] = cb2;
                ctmp[3 * chroma_w + cx] = cr2;
                if ((brow & 1) == 0) {
                    ctmp[cx] = cb2;
                    ctmp[chroma_w + cx] = cr2;
                } else {
                    ctmp[cx] += cb2;
                    ctmp[chroma_w + cx] += cr2;
                }
            }
            if (brow & 1) jpeg_finalize_chroma_pair(j, brow);
        }
        j->band_rows += to_copy;
        r += to_copy;
        if (j->band_rows >= 16) {
            process_band(j, 16);
            j->band_rows = 0;
            if (!j->ok) return;
        }
    }
}

void sl_jpeg_row(sl_jpeg_encoder_t *j, const unsigned char *row) {
    if (!j || !row) return;
    sl_jpeg_rows(j, row, j->width * 3, 1);
}

int sl_jpeg_end(sl_jpeg_encoder_t *j) {
    if (!j) return 0;
    if (j->finalized) return 0;

    if (j->ok && j->band_rows > 0) {
        if (j->band_rows & 1) jpeg_finalize_chroma_pair(j, j->band_rows - 1);
        jpeg_pad_chroma_rows(j, (j->band_rows + 1) / 2);
        process_band(j, j->band_rows);
        j->band_rows = 0;
    }

    if (j->ok) {
        if (j->nbits) jpeg_put_bits(j, 0x7Fu, 8 - j->nbits);
        jpeg_put16(j, 0xFFD9);
    }
    jpeg_flush(j);

    if (j->f) {
        if (fflush(j->f) != 0) j->ok = 0;
        if (ferror(j->f)) j->ok = 0;
        if (fclose(j->f) != 0) j->ok = 0;
        j->f = NULL;
    }

    j->finalized = 1;
    return (j->ok && j->y >= j->height) ? 1 : 0;
}

int sl_jpeg_write(const char *path, const unsigned char *rgb, int stride, int width, int height,
                  int quality, const sl_jpeg_meta_t *meta) {
    if (!path || !rgb || width <= 0 || height <= 0) return 0;
    if (stride < width * 3) return 0;
    sl_jpeg_encoder_t *j = sl_jpeg_begin(path, width, height, quality, meta);
    if (!j) return 0;
    sl_jpeg_rows(j, rgb, stride, height);
    int ok = sl_jpeg_end(j);
    sl_jpeg_free(j);
    return ok;
}

size_t sl_jpeg_peak_memory(void) { return g_jpeg_peak; }

int sl_jpeg_ok(const sl_jpeg_encoder_t *j) { return j && j->ok; }

const unsigned char *sl_jpeg_data(sl_jpeg_encoder_t *j, size_t *size) {
    if (size) *size = 0;
    if (!j || !j->mem_mode || !j->finalized) return NULL;
    if (!j->ok || j->y < j->height) return NULL;
    if (size) *size = j->memlen;
    return j->membuf;
}

void sl_jpeg_free(sl_jpeg_encoder_t *j) {
    if (!j || j->sink) return;   /* sink mode: the caller owns all memory */
    if (j->f) {
        fclose(j->f);
        j->f = NULL;
    }
    free(j->band_y);
    j->band_y = NULL;
    j->band_cb = NULL;
    j->band_cr = NULL;
    free(j->membuf);
    j->membuf = NULL;
    free(j);
}

/* ---------- integration helper ---------- */
#include "raw_dev.h"

typedef struct { struct sl_jpeg_encoder *enc; int width; } jpeg_dev_user_t;

static int jpeg_dev_row_cb(int row, const unsigned char *rgb, int width, void *user) {
    jpeg_dev_user_t *u = (jpeg_dev_user_t *)user;
    (void)row;
    if (!u || !u->enc) return -1;
    if (!rgb || width != u->width || width != u->enc->width) {
        u->enc->ok = 0;
        return -1;
    }
    sl_jpeg_rows(u->enc, rgb, u->enc->width * 3, 1);
    return u->enc->ok ? 0 : -1;
}

/* Test hook: validates row callback behavior without a real CR2. */
int sl_jpeg_test_dev_row_cb(int row, const unsigned char *rgb, int width,
                             sl_jpeg_encoder_t *enc, int expected_width) {
    jpeg_dev_user_t u;
    u.enc = enc;
    u.width = expected_width;
    return jpeg_dev_row_cb(row, rgb, width, &u);
}

char *sl_jpeg_tmp_path(const char *path) {
    size_t n = strlen(path);
    const char suffix[] = ".sl_tmp";
    char *tmp = (char *)malloc(n + sizeof(suffix));
    if (!tmp) return NULL;
    memcpy(tmp, path, n);
    memcpy(tmp + n, suffix, sizeof(suffix));
    return tmp;
}

int sl_raw_develop_to_jpeg(const char *raw_path, const char *jpeg_path, int quality) {
    sl_cr2_meta_t meta;
    char *tmp_path = NULL;
    if (!raw_path || !jpeg_path) return -1;
    if (sl_cr2_parse_metadata(raw_path, &meta) != 0) return -1;
    if (meta.width <= 0 || meta.height <= 0) return -1;
    int width = meta.width * meta.ljpeg.components;
    if (width <= 0) width = meta.width;
    int height = meta.height;

    tmp_path = sl_jpeg_tmp_path(jpeg_path);
    if (!tmp_path) return -1;

    sl_jpeg_encoder_t *enc = sl_jpeg_begin(tmp_path, width, height, quality, NULL);
    if (!enc) {
        remove(tmp_path);
        free(tmp_path);
        return -1;
    }
    jpeg_dev_user_t u;
    u.enc = enc;
    u.width = width;
    int rc = sl_raw_develop_stream(raw_path, jpeg_dev_row_cb, &u);
    int ok = sl_jpeg_end(enc);
    sl_jpeg_free(enc);
    if (rc != 0 || !ok) {
        remove(tmp_path);
        free(tmp_path);
        return -1;
    }
    if (rename(tmp_path, jpeg_path) != 0) {
        remove(tmp_path);
        free(tmp_path);
        return -1;
    }
    free(tmp_path);
    return 0;
}
