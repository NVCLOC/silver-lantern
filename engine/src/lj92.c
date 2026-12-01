/* lj92.c -- see lj92.h. GPLv2. Part of Silver Lantern. */
#include "lj92.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

static int parse_buffer(const uint8_t *hdr, size_t n, sl_lj92_header_t *out) {
    if (n < 64) return -1;
    if (hdr[0] != 0xFF || hdr[1] != 0xD8) return -1;
    memset(out, 0, sizeof *out);
    size_t p = 2;
    int have_sof = 0, ntab = 0, defined = 0;
    int restart = 0;
    while (p + 4 <= n) {
        if (hdr[p] != 0xFF) return -1;
        int tag = hdr[p + 1];
        int len = (hdr[p + 2] << 8) | hdr[p + 3];
        if (len < 2) return -1;
        if (p + 2 + (size_t)len > n) return -1;
        const uint8_t *s = hdr + p + 4;
        const uint8_t *end = hdr + p + 2 + len;
        if (tag == 0xC3) { /* SOF3 */
            if (len < 10) return -1;
            out->bits = s[0];
            out->height = (s[1] << 8) | s[2];
            out->width = (s[3] << 8) | s[4];
            out->components = s[5];
            /* sampling factors at s[6..], must be 1x1 for lossless full RAW */
            if (((s[7] >> 4) * (s[7] & 15) - 1) & 3) return -1;
            have_sof = 1;
        } else if (tag == 0xC4) { /* DHT */
            for (const uint8_t *q = s; q < end; ) {
                if (end - q < 17) return -1;
                int id = *q++;
                if (id & ~3) return -1;
                int total = 0;
                for (int i = 0; i < 16; i++) total += q[i];
                if (end - q < 16 + total) return -1;
                if (total < 1 || total > 256) return -1;
                defined |= 1 << id;
                if (id + 1 > ntab) ntab = id + 1;
                q += 16 + total;
            }
        } else if (tag == 0xDD) { /* DRI */
            if (len < 4) return -1;
            restart = (s[0] << 8) | s[1];
        } else if (tag == 0xDA) { /* SOS */
            if (len < 6 || len < 6 + 2 * s[0]) return -1;
            int psv = s[1 + s[0] * 2];
            int bits = s[3 + s[0] * 2] & 15;
            if (!have_sof || !ntab) return -1;
            out->bits -= bits;
            if (out->components < 1 || out->components > 4) return -1;
            if (out->bits < 8 || out->bits > 16) return -1;
            if (psv != 1) return -1; /* predictor selection */
            out->predictor = psv;
            out->restart_interval = restart;
            out->huffman_tables = ntab;
            /* component table assignment check (basic) */
            for (int c = 0; c < out->components; c++) {
                int t = c < ntab ? c : ntab - 1;
                if (!(defined >> t & 1)) return -1;
            }
            out->valid = 1;
            return 0;
        }
        p += 2 + len;
    }
    return -1;
}

int sl_lj92_parse_buffer(const uint8_t *data, size_t len, sl_lj92_header_t *out) {
    if (!data || !out) return -1;
    return parse_buffer(data, len, out);
}

int sl_lj92_parse_file(const char *path, unsigned offset, unsigned length, sl_lj92_header_t *out) {
    FILE *f;
    uint8_t *buf;
    int rc;
    if (!path || !out) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    if (length == 0) {
        /* read to EOF */
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        if (sz < 0 || (unsigned)sz <= offset) { fclose(f); return -1; }
        length = (unsigned)(sz - offset);
    }
    buf = (uint8_t *)malloc(length);
    if (!buf) { fclose(f); return -1; }
    if (fseek(f, (long)offset, SEEK_SET) != 0 || fread(buf, 1, length, f) != length) {
        free(buf); fclose(f); return -1;
    }
    fclose(f);
    rc = sl_lj92_parse_buffer(buf, length, out);
    free(buf);
    return rc;
}

/* ---------------------------------------------------------------- Huffman */

static int huff_build_impl(sl_lj92_huff_t *h, const uint8_t bits[16],
                          const uint8_t *vals, int nvals) {
    if (!h || !bits || !vals) return -1;
    memset(h, 0, sizeof *h);
    int total = 0;
    for (int i = 0; i < 16; i++) total += bits[i];
    if (total < 1 || total > 256) return -1;
    if (nvals >= 0 && nvals != total) return -1;
    if (nvals < 0) nvals = total;
    for (int i = 0; i < nvals; i++) {
        if (vals[i] > 16) return -1;
    }
    memcpy(h->vals, vals, (size_t)nvals);
    h->nvals = nvals;
    for (int i = 0; i < 16; i++) h->bits[i] = bits[i];

    int code = 0, k = 0;
    for (int len = 1; len <= 16; len++) {
        if (code + bits[len - 1] > (1 << len)) return -1;
        h->valptr[len] = k;
        h->mincode[len] = (uint16_t)code;
        for (int i = 0; i < bits[len - 1]; i++) {
            k++;
            code++;
        }
        h->maxcode[len] = bits[len - 1] ? code - 1 : -1;
        code <<= 1;
    }
    h->maxcode[17] = INT_MAX;
    return 0;
}

int sl_lj92_huff_build(sl_lj92_huff_t *h, const uint8_t bits[16],
                       const uint8_t *vals, int nvals) {
    return huff_build_impl(h, bits, vals, nvals);
}

/* ---------------------------------------------------------------- bitstream */

void sl_lj92_bitstream_init(sl_lj92_bitstream_t *bs, const uint8_t *data, size_t len) {
    if (!bs) return;
    bs->data = data;
    bs->len = len;
    bs->pos = 0;
    bs->bitbuf = 0;
    bs->nbits = 0;
    bs->error = 0;
    if (!data && len) bs->error = 1;
}
static void bs_fill(sl_lj92_bitstream_t *bs) {
    /* ensure at least 1 bit; read bytes until nbits >= 1 or end/error */
    while (bs->nbits < 1 && !bs->error) {
        if (bs->pos >= bs->len) {
            /* pad with zeros; mark EOF but not necessarily error */
            bs->error = 1;
            break;
        }
        uint8_t b = bs->data[bs->pos++];
        if (b == 0xFF) {
            if (bs->pos < bs->len && bs->data[bs->pos] == 0x00) {
                bs->pos++; /* stuffed */
            } else {
                /* marker or end of data */
                bs->pos = bs->len;
                bs->error = 1;
                break;
            }
        }
        bs->bitbuf = (bs->bitbuf << 8) | b;
        bs->nbits += 8;
    }
}

int sl_lj92_bitstream_read_bit(sl_lj92_bitstream_t *bs) {
    if (!bs) return -1;
    if (bs->nbits == 0) bs_fill(bs);
    if (bs->nbits <= 0) return -1;
    bs->nbits--;
    int bit = (int)((bs->bitbuf >> bs->nbits) & 1u);
    return bit;
}
int sl_lj92_bitstream_read_bits(sl_lj92_bitstream_t *bs, int n, uint32_t *out) {
    if (!bs || n < 0 || n > 25 || !out) return -1;
    if (n == 0) { *out = 0; return 0; }
    uint32_t val = 0;
    for (int i = 0; i < n; i++) {
        int b = sl_lj92_bitstream_read_bit(bs);
        if (b < 0) {
            bs->error = 1;
            return -1;
        }
        val = (val << 1) | (uint32_t)b;
    }
    *out = val;
    return 0;
}

int sl_lj92_bitstream_eof(const sl_lj92_bitstream_t *bs) {
    if (!bs) return 1;
    return bs->error || (bs->pos >= bs->len && bs->nbits == 0);
}

/* ---------------------------------------------------------------- decode */

int sl_lj92_huff_decode(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs, int *symbol) {
    if (!h || !bs || !symbol) return -1;
    int code = 0;
    for (int len = 1; len <= 16; len++) {
        int b = sl_lj92_bitstream_read_bit(bs);
        if (b < 0) { bs->error = 1; return -1; }
        code = (code << 1) | b;
        if (h->maxcode[len] >= 0 && code >= h->mincode[len] && code <= h->maxcode[len]) {
            int idx = h->valptr[len] + (code - h->mincode[len]);
            if (idx < 0 || idx >= h->nvals) { bs->error = 1; return -1; }
            *symbol = h->vals[idx];
            return 0;
        }
    }
    bs->error = 1;
    return -1;
}

int sl_lj92_decode_diff(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs, int *diff) {
    if (!diff) return -1;
    int sym;
    if (sl_lj92_huff_decode(h, bs, &sym) != 0) return -1;
    if (sym == 0) {
        *diff = 0;
        return 0;
    }
    if (sym == 16) {
        *diff = -32768;
        return 0;
    }
    if (sym < 0 || sym > 16) { bs->error = 1; return -1; }
    uint32_t val;
    if (sl_lj92_bitstream_read_bits(bs, sym, &val) != 0) return -1;
    if (val < (1u << (sym - 1))) val -= (1u << sym) - 1;
    *diff = (int)val;
    return 0;
}
int sl_lj92_decode_diffs(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs,
                         int *out, size_t n) {
    if (!out && n) return -1;
    size_t done = 0;
    while (done < n) {
        if (sl_lj92_decode_diff(h, bs, &out[done]) != 0) {
            return -1;
        }
        done++;
    }
    return (int)done;
}

/* ---------------------------------------------------------------- full decoder */

static int find_marker(const uint8_t *data, size_t len, size_t start, uint8_t marker) {
    for (size_t i = start; i + 1 < len; i++) {
        if (data[i] == 0xFF && data[i+1] == marker) return (int)i;
    }
    return -1;
}

static int parse_tables(const uint8_t *data, size_t len, sl_lj92_huff_t *tables, int *ntables) {
    /* parse DHT segments */
    size_t p = 2;
    int ntab = 0;
    int defined = 0;
    /* ensure tables array zeroed */
    for (int i = 0; i < 4; i++) memset(&tables[i], 0, sizeof tables[i]);
    while (p + 4 <= len) {
        if (data[p] != 0xFF) break;
        int tag = data[p+1];
        if (tag == 0xDA) break; /* SOS */
        if (tag == 0xD9) break; /* EOI */
        int seglen = (data[p+2] << 8) | data[p+3];
        if (seglen < 2 || p + 2 + (size_t)seglen > len) return -1;
        const uint8_t *s = data + p + 4;
        const uint8_t *end = data + p + 2 + seglen;
        if (tag == 0xC4) {
            for (const uint8_t *q = s; q < end; ) {
                if (end - q < 17) return -1;
                int id = *q++;
                if (id & ~3) return -1;
                uint8_t bits[16];
                for (int i = 0; i < 16; i++) bits[i] = q[i];
                int total = 0;
                for (int i = 0; i < 16; i++) total += bits[i];
                if (end - q < 16 + total) return -1;
                if (total < 1 || total > 256) return -1;
                if (sl_lj92_huff_build(&tables[id], bits, q + 16, total) != 0) return -1;
                defined |= 1 << id;
                if (id + 1 > ntab) ntab = id + 1;
                q += 16 + total;
            }
        }
        p += 2 + seglen;
    }
    if (ntab == 0) return -1;
    *ntables = ntab;
    /* fill undefined tables with last defined */
    for (int c = 0; c < 4; c++) {
        int t = c < ntab ? c : ntab - 1;
        if (!(defined >> t & 1)) {
            /* if table t not defined, use 0 */
            if (ntab > 0) t = 0;
        }
        /* ensure at least table 0 */
    }
    return 0;
}

int sl_lj92_decoder_init(sl_lj92_decoder_t *dec, const uint8_t *data, size_t len) {
    if (!dec || !data) return -1;
    memset(dec, 0, sizeof *dec);
    if (sl_lj92_parse_buffer(data, len, &dec->header) != 0) return -1;
    if (parse_tables(data, len, dec->tables, &dec->ntables) != 0) return -1;
    /* find SOS */
    size_t p = 2;
    int found = 0;
    while (p + 4 <= len) {
        if (data[p] != 0xFF) { p++; continue; }
        if (data[p+1] == 0xDA) { found = 1; break; }
        if (data[p+1] == 0xD9) break;
        int seglen = (data[p+2] << 8) | data[p+3];
        if (seglen < 2 || p + 2 + (size_t)seglen > len) return -1;
        p += 2 + seglen;
    }
    if (!found) return -1;
    int seglen = (data[p+2] << 8) | data[p+3];
    size_t entropy_start = p + 2 + seglen;
    if (entropy_start > len) return -1;
    /* trim trailing EOI if present */
    size_t entropy_end = len;
    int eoi = find_marker(data, len, entropy_start, 0xD9);
    if (eoi >= 0) entropy_end = (size_t)eoi;
    dec->entropy = data + entropy_start;
    dec->entropy_len = entropy_end - entropy_start;
    return 0;
}

static void sl_lj92_bitstream_skip_restart(sl_lj92_bitstream_t *bs) {
    if (!bs) return;
    if (bs->pos > 2) bs->pos -= 2;
    else bs->pos = 0;
    while (bs->pos + 1 < bs->len) {
        if (bs->data[bs->pos] == 0xFF) {
            uint8_t m = bs->data[bs->pos + 1];
            if (m >= 0xD0 && m <= 0xD7) {
                bs->pos += 2;
                break;
            }
        }
        bs->pos++;
    }
    bs->bitbuf = 0;
    bs->nbits = 0;
    bs->error = 0;
}


int sl_lj92_decode_stream(sl_lj92_decoder_t *dec, sl_lj92_row_cb cb, void *user, size_t *ndiff) {
    if (!dec || !cb || !ndiff) return -1;
    int bits = dec->header.bits;
    int width = dec->header.width;
    int height = dec->header.height;
    int components = dec->header.components;
    int psv = dec->header.predictor;
    int restart = dec->header.restart_interval;
    if (bits < 1 || bits > 31) return -1;
    if (width < 1 || height < 1 || components < 1 || components > 8) return -1;
    int out_width = width * components;

    int *prev_row = (int *)calloc((size_t)out_width, sizeof(int));
    int *cur_row = (int *)malloc((size_t)out_width * sizeof(int));
    if (!prev_row || !cur_row) { free(prev_row); free(cur_row); return -1; }

    int vpred[8];
    for (int c = 0; c < components; c++) vpred[c] = 1 << (bits - 1);

    sl_lj92_bitstream_t bs;
    sl_lj92_bitstream_init(&bs, dec->entropy, dec->entropy_len);

    size_t done = 0;
    for (int row = 0; row < height; row++) {
        for (int col = 0; col < width; col++) {
            if (restart > 0 && col == 0 && row > 0 &&
                ((row * width) % restart) == 0) {
                for (int c = 0; c < components; c++) vpred[c] = 1 << (bits - 1);
                sl_lj92_bitstream_skip_restart(&bs);
            }
            for (int c = 0; c < components; c++) {
                int t = c < dec->ntables ? c : dec->ntables - 1;
                if (t < 0) t = 0;
                int diff;
                if (sl_lj92_decode_diff(&dec->tables[t], &bs, &diff) != 0) {
                    bs.error = 1;
                    *ndiff = done;
                    free(prev_row); free(cur_row);
                    return -1;
                }
                int pred;
                if (col == 0) {
                    pred = (vpred[c] += diff) - diff;
                } else {
                    pred = cur_row[(col - 1) * components + c];
                }
                if (row > 0 && col > 0) {
                    int above = prev_row[col * components + c];
                    int above_left = prev_row[(col - 1) * components + c];
                    switch (psv) {
                        case 1: break;
                        case 2: pred = above; break;
                        case 3: pred = above_left; break;
                        case 4: pred = pred + above - above_left; break;
                        case 5: pred = pred + ((above - above_left) >> 1); break;
                        case 6: pred = above + ((pred - above_left) >> 1); break;
                        case 7: pred = (pred + above) >> 1; break;
                        default: pred = 0; break;
                    }
                }
                int sample = pred + diff;
                int limit = 1 << bits;
                if (sample < 0 || sample >= limit) {
                    bs.error = 1;
                    *ndiff = done;
                    free(prev_row); free(cur_row);
                    return -1;
                }
                cur_row[col * components + c] = sample;
                done++;
                if (bs.error) {
                    *ndiff = done;
                    free(prev_row); free(cur_row);
                    return -1;
                }
            }
        }
        int rc = cb(row, cur_row, out_width, user);
        int *tmp = prev_row;
        prev_row = cur_row;
        cur_row = tmp;
        if (rc != 0) {
            *ndiff = done;
            free(prev_row); free(cur_row);
            return rc;
        }
    }
    *ndiff = done;
    free(prev_row); free(cur_row);
    return 0;
}

typedef struct { int *out; int width; } sl_lj92_collect_ctx_t;
static int sl_lj92_collect_row(int row, const int *row_pixels, int width, void *user) {
    sl_lj92_collect_ctx_t *ctx = (sl_lj92_collect_ctx_t *)user;
    memcpy(ctx->out + (size_t)row * (size_t)width, row_pixels, (size_t)width * sizeof(int));
    (void)row;
    return 0;
}

int sl_lj92_decode_all(sl_lj92_decoder_t *dec, int *out, size_t max_out, size_t *ndiff) {
    if (!dec || !out || !ndiff) return -1;
    int bits = dec->header.bits;
    int width = dec->header.width;
    int height = dec->header.height;
    int components = dec->header.components;
    if (bits < 1 || bits > 31) return -1;
    if (width < 1 || height < 1 || components < 1) return -1;
    size_t total_samples = (size_t)width * (size_t)height * (size_t)components;
    if (max_out < total_samples) return -1;
    sl_lj92_collect_ctx_t ctx;
    ctx.out = out;
    ctx.width = width * components;
    return sl_lj92_decode_stream(dec, sl_lj92_collect_row, &ctx, ndiff);
}
int sl_lj92_decode_entropy(const uint8_t *data, size_t len,
                           const sl_lj92_huff_t *tables, int ntables,
                           int components, int *out, size_t max_out) {
    if (!data || !tables || components < 1 || !out) return -1;
    /* unknown total: decode until bitstream error or max_out */
    sl_lj92_bitstream_t bs;
    sl_lj92_bitstream_init(&bs, data, len);
    size_t done = 0;
    while (done < max_out) {
        int comp = (int)(done % (size_t)components);
        int t = comp < ntables ? comp : ntables - 1;
        if (t < 0) t = 0;
        if (sl_lj92_decode_diff(&tables[t], &bs, &out[done]) != 0) break;
        done++;
        if (bs.error) break;
    }
    return (int)done;
}