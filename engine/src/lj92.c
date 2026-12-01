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

static int read_file_chunk(FILE *f, unsigned offset, unsigned length,
                           unsigned char *buf, size_t want, size_t *got) {
    size_t rd;
    if (want > length) want = length;
    if (fseek(f, (long)offset, SEEK_SET) != 0) return -1;
    rd = fread(buf, 1, want, f);
    if (got) *got = rd;
    if (rd == 0) return -1;
    return 0;
}

int sl_lj92_parse_file(const char *path, unsigned offset, unsigned length, sl_lj92_header_t *out) {
    FILE *f;
    unsigned char *buf;
    int rc;
    size_t got = 0;
    size_t cap;
    if (!path || !out) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    if (length == 0) {
        long sz;
        if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
        sz = ftell(f);
        if (sz < 0 || (unsigned)sz <= offset) { fclose(f); return -1; }
        length = (unsigned)(sz - offset);
    }
    /* Read progressively until SOS found or cap reached; headers are small. */
    cap = length < 65536u ? length : 65536u;
    if (cap < 64u) cap = length < 64u ? length : 64u;
    buf = (unsigned char *)malloc(cap);
    if (!buf) { fclose(f); return -1; }
    rc = read_file_chunk(f, offset, length, buf, cap, &got);
    if (rc != 0) { free(buf); fclose(f); return -1; }
    rc = sl_lj92_parse_buffer(buf, got, out);
    if (rc != 0 && got < length) {
        /* Try larger read up to full length (bounded by a reasonable cap). */
        size_t cap2 = length < (1u << 20) ? length : (1u << 20);
        unsigned char *buf2 = (unsigned char *)realloc(buf, cap2);
        if (buf2) {
            buf = buf2;
            if (read_file_chunk(f, offset, length, buf, cap2, &got) == 0)
                rc = sl_lj92_parse_buffer(buf, got, out);
        }
    }
    free(buf);
    fclose(f);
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

static void bs_reset(sl_lj92_bitstream_t *bs) {
    bs->data = NULL;
    bs->len = 0;
    bs->pos = 0;
    bs->bitbuf = 0;
    bs->nbits = 0;
    bs->error = 0;
    bs->fp = NULL;
    bs->fbuf = NULL;
    bs->fbuf_cap = 0;
    bs->fbuf_len = 0;
    bs->fbuf_pos = 0;
    bs->file_base = 0;
    bs->file_end = 0;
    bs->file_cur = 0;
    bs->file_eof = 0;
    bs->fp_owned = 0;
}

void sl_lj92_bitstream_init(sl_lj92_bitstream_t *bs, const uint8_t *data, size_t len) {
    if (!bs) return;
    bs_reset(bs);
    bs->data = data;
    bs->len = len;
    bs->pos = 0;
    if (!data && len) bs->error = 1;
}

static int bs_file_fill(sl_lj92_bitstream_t *bs) {
    size_t keep = 0;
    size_t rd;
    size_t want;
    uint64_t remain;
    if (!bs || !bs->fp || !bs->fbuf) return -1;
    /* keep last 2 bytes for restart backtrack */
    if (bs->pos >= 2) keep = 2;
    else keep = bs->pos;
    if (keep > 0 && bs->pos > keep) {
        memmove(bs->fbuf, bs->data + bs->pos - keep, keep);
    } else if (keep > 0) {
        memmove(bs->fbuf, bs->data, keep);
    }
    bs->data = bs->fbuf;
    bs->pos = keep;
    bs->len = keep;
    bs->fbuf_len = keep;
    bs->fbuf_pos = keep;
    if (bs->file_cur >= bs->file_end) { bs->file_eof = 1; return 0; }
    remain = bs->file_end - bs->file_cur;
    want = bs->fbuf_cap - keep;
    if ((uint64_t)want > remain) want = (size_t)remain;
    if (want == 0) { bs->file_eof = 1; return 0; }
    if (fseek(bs->fp, (long)bs->file_cur, SEEK_SET) != 0) { bs->error = 1; return -1; }
    rd = fread(bs->fbuf + keep, 1, want, bs->fp);
    if (rd == 0) { bs->file_eof = 1; if (ferror(bs->fp)) { bs->error = 1; return -1; } return 0; }
    bs->file_cur += (uint64_t)rd;
    bs->len = keep + rd;
    bs->fbuf_len = bs->len;
    if (bs->file_cur >= bs->file_end) bs->file_eof = 1;
    return 1;
}

int sl_lj92_bitstream_init_fp(sl_lj92_bitstream_t *bs, FILE *fp,
                              unsigned offset, unsigned length, size_t buf_size) {
    long sz;
    unsigned char *buf;
    if (!bs || !fp) return -1;
    bs_reset(bs);
    if (length == 0) {
        if (fseek(fp, 0, SEEK_END) != 0) return -1;
        sz = ftell(fp);
        if (sz < 0 || (unsigned)sz <= offset) return -1;
        length = (unsigned)(sz - offset);
    }
    if (buf_size == 0) buf_size = SL_LJ92_DEFAULT_INPUT_BUF;
    if (buf_size < SL_LJ92_MIN_INPUT_BUF) buf_size = SL_LJ92_MIN_INPUT_BUF;
    if (buf_size > length) buf_size = length;
    if (buf_size < 4) buf_size = 4;
    buf = (unsigned char *)malloc(buf_size);
    if (!buf) return -1;
    bs->fp = fp;
    bs->fbuf = buf;
    bs->fbuf_cap = buf_size;
    bs->file_base = offset;
    bs->file_end = (uint64_t)offset + (uint64_t)length;
    bs->file_cur = offset;
    bs->data = buf;
    bs->len = 0;
    bs->pos = 0;
    /* prime buffer */
    if (bs_file_fill(bs) < 0) {
        free(buf);
        bs_reset(bs);
        return -1;
    }
    return 0;
}

int sl_lj92_bitstream_init_file(sl_lj92_bitstream_t *bs, const char *path,
                                unsigned offset, unsigned length, size_t buf_size) {
    FILE *fp;
    int rc;
    if (!bs || !path) return -1;
    fp = fopen(path, "rb");
    if (!fp) return -1;
    rc = sl_lj92_bitstream_init_fp(bs, fp, offset, length, buf_size);
    if (rc != 0) { fclose(fp); return -1; }
    bs->fp_owned = 1;
    return 0;
}

void sl_lj92_bitstream_close(sl_lj92_bitstream_t *bs) {
    if (!bs) return;
    if (bs->fbuf) {
        free(bs->fbuf);
        bs->fbuf = NULL;
    }
    if (bs->fp_owned && bs->fp) {
        fclose(bs->fp);
    }
    bs->fp = NULL;
    bs->fp_owned = 0;
    bs->data = NULL;
    bs->len = 0;
    bs->pos = 0;
}

size_t sl_lj92_bitstream_input_buf_size(const sl_lj92_bitstream_t *bs) {
    if (!bs) return 0;
    if (bs->fbuf) return bs->fbuf_cap;
    return bs->len;
}

static int bs_ensure_byte(sl_lj92_bitstream_t *bs) {
    if (bs->pos < bs->len) return 1;
    if (!bs->fp) return 0;
    if (bs_file_fill(bs) <= 0) return 0;
    return bs->pos < bs->len;
}

static void bs_fill(sl_lj92_bitstream_t *bs) {
    while (bs->nbits < 1 && !bs->error) {
        uint8_t b;
        uint8_t next;
        if (!bs_ensure_byte(bs)) {
            bs->error = 1;
            break;
        }
        b = bs->data[bs->pos++];
        if (b == 0xFF) {
            if (bs_ensure_byte(bs)) {
                next = bs->data[bs->pos];
                if (next == 0x00) {
                    bs->pos++; /* stuffed */
                } else {
                    /* marker: back up so restart skip can find it */
                    if (bs->pos > 0) bs->pos--;
                    bs->error = 1;
                    break;
                }
            } else {
                /* FF at end of stream: marker */
                if (bs->pos > 0) bs->pos--;
                bs->error = 1;
                break;
            }
        }
        bs->bitbuf = (bs->bitbuf << 8) | b;
        bs->nbits += 8;
    }
}

int sl_lj92_bitstream_read_bit(sl_lj92_bitstream_t *bs) {
    int bit;
    if (!bs) return -1;
    if (bs->nbits == 0) bs_fill(bs);
    if (bs->nbits <= 0) return -1;
    bs->nbits--;
    bit = (int)((bs->bitbuf >> bs->nbits) & 1u);
    return bit;
}

int sl_lj92_bitstream_read_bits(sl_lj92_bitstream_t *bs, int n, uint32_t *out) {
    uint32_t val = 0;
    int i;
    if (!bs || n < 0 || n > 25 || !out) return -1;
    if (n == 0) { *out = 0; return 0; }
    for (i = 0; i < n; i++) {
        int b = sl_lj92_bitstream_read_bit(bs);
        if (b < 0) { bs->error = 1; return -1; }
        val = (val << 1) | (uint32_t)b;
    }
    *out = val;
    return 0;
}

int sl_lj92_bitstream_eof(const sl_lj92_bitstream_t *bs) {
    if (!bs) return 1;
    if (bs->nbits > 0) return 0;
    if (bs->pos < bs->len) return 0;
    if (bs->fp && !bs->file_eof) return 0;
    return 1;
}

/* ---------------------------------------------------------------- decode */

int sl_lj92_huff_decode(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs, int *symbol) {
    int code = 0;
    int len;
    if (!h || !bs || !symbol) return -1;
    for (len = 1; len <= 16; len++) {
        int b = sl_lj92_bitstream_read_bit(bs);
        int idx;
        if (b < 0) { bs->error = 1; return -1; }
        code = (code << 1) | b;
        if (h->maxcode[len] >= 0 && code >= h->mincode[len] && code <= h->maxcode[len]) {
            idx = h->valptr[len] + (code - h->mincode[len]);
            if (idx < 0 || idx >= h->nvals) { bs->error = 1; return -1; }
            *symbol = h->vals[idx];
            return 0;
        }
    }
    bs->error = 1;
    return -1;
}

int sl_lj92_decode_diff(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs, int *diff) {
    int sym;
    uint32_t val;
    if (!diff) return -1;
    if (sl_lj92_huff_decode(h, bs, &sym) != 0) return -1;
    if (sym == 0) { *diff = 0; return 0; }
    if (sym == 16) { *diff = -32768; return 0; }
    if (sym < 0 || sym > 16) { bs->error = 1; return -1; }
    if (sl_lj92_bitstream_read_bits(bs, sym, &val) != 0) return -1;
    if (val < (1u << (sym - 1))) val -= (1u << sym) - 1;
    *diff = (int)val;
    return 0;
}

int sl_lj92_decode_diffs(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs,
                         int *out, size_t n) {
    size_t done = 0;
    if (!out && n) return -1;
    while (done < n) {
        if (sl_lj92_decode_diff(h, bs, &out[done]) != 0) return -1;
        done++;
    }
    return (int)done;
}

/* ---------------------------------------------------------------- full decoder */

static int find_marker(const uint8_t *data, size_t len, size_t start, uint8_t marker) {
    size_t i;
    for (i = start; i + 1 < len; i++) {
        if (data[i] == 0xFF && data[i+1] == marker) return (int)i;
    }
    return -1;
}

static int parse_tables(const uint8_t *data, size_t len, sl_lj92_huff_t *tables, int *ntables) {
    size_t p = 2;
    int ntab = 0;
    int i;
    for (i = 0; i < 4; i++) memset(&tables[i], 0, sizeof tables[i]);
    while (p + 4 <= len) {
        int tag, seglen;
        const uint8_t *s, *end;
        if (data[p] != 0xFF) break;
        tag = data[p+1];
        if (tag == 0xDA) break; /* SOS */
        if (tag == 0xD9) break; /* EOI */
        seglen = (data[p+2] << 8) | data[p+3];
        if (seglen < 2 || p + 2 + (size_t)seglen > len) return -1;
        s = data + p + 4;
        end = data + p + 2 + seglen;
        if (tag == 0xC4) {
            const uint8_t *q;
            for (q = s; q < end; ) {
                int id, total;
                uint8_t bits[16];
                int j;
                if (end - q < 17) return -1;
                id = *q++;
                if (id & ~3) return -1;
                for (j = 0; j < 16; j++) bits[j] = q[j];
                total = 0;
                for (j = 0; j < 16; j++) total += bits[j];
                if (end - q < 16 + total) return -1;
                if (total < 1 || total > 256) return -1;
                if (sl_lj92_huff_build(&tables[id], bits, q + 16, total) != 0) return -1;
                if (id + 1 > ntab) ntab = id + 1;
                q += 16 + total;
            }
        }
        p += 2 + seglen;
    }
    if (ntab == 0) return -1;
    *ntables = ntab;
    return 0;
}

static int find_sos(const uint8_t *data, size_t len, size_t *sos_pos, size_t *entropy_start) {
    size_t p = 2;
    while (p + 4 <= len) {
        int seglen;
        if (data[p] != 0xFF) { p++; continue; }
        if (data[p+1] == 0xDA) {
            seglen = (data[p+2] << 8) | data[p+3];
            if (seglen < 2 || p + 2 + (size_t)seglen > len) return -1;
            *sos_pos = p;
            *entropy_start = p + 2 + (size_t)seglen;
            return 0;
        }
        if (data[p+1] == 0xD9) break;
        seglen = (data[p+2] << 8) | data[p+3];
        if (seglen < 2 || p + 2 + (size_t)seglen > len) return -1;
        p += 2 + (size_t)seglen;
    }
    return -1;
}

int sl_lj92_decoder_init(sl_lj92_decoder_t *dec, const uint8_t *data, size_t len) {
    size_t sos_pos = 0, entropy_start = 0;
    int eoi;
    if (!dec || !data) return -1;
    memset(dec, 0, sizeof *dec);
    if (sl_lj92_parse_buffer(data, len, &dec->header) != 0) return -1;
    if (parse_tables(data, len, dec->tables, &dec->ntables) != 0) return -1;
    if (find_sos(data, len, &sos_pos, &entropy_start) != 0) return -1;
    if (entropy_start > len) return -1;
    eoi = find_marker(data, len, entropy_start, 0xD9);
    dec->entropy = data + entropy_start;
    dec->entropy_len = (eoi >= 0) ? ((size_t)eoi - entropy_start) : (len - entropy_start);
    dec->input_buf_size = dec->entropy_len;
    (void)sos_pos;
    return 0;
}

int sl_lj92_decoder_init_file(sl_lj92_decoder_t *dec, const char *path,
                              unsigned offset, unsigned length, size_t buf_size) {
    FILE *fp;
    long sz;
    unsigned char *hdr_buf = NULL;
    size_t hdr_cap, hdr_got = 0;
    size_t sos_pos = 0, entropy_start = 0;
    int eoi;
    int need_more;
    if (!dec || !path) return -1;
    memset(dec, 0, sizeof *dec);
    fp = fopen(path, "rb");
    if (!fp) return -1;
    if (length == 0) {
        if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -1; }
        sz = ftell(fp);
        if (sz < 0 || (unsigned)sz <= offset) { fclose(fp); return -1; }
        length = (unsigned)(sz - offset);
    }
    hdr_cap = length < 65536u ? length : 65536u;
    if (hdr_cap < 64u) hdr_cap = length < 64u ? length : 64u;
    hdr_buf = (unsigned char *)malloc(hdr_cap);
    if (!hdr_buf) { fclose(fp); return -1; }
    if (fseek(fp, (long)offset, SEEK_SET) != 0) { free(hdr_buf); fclose(fp); return -1; }
    hdr_got = fread(hdr_buf, 1, hdr_cap, fp);
    if (hdr_got < 16u) { free(hdr_buf); fclose(fp); return -1; }
    need_more = (sl_lj92_parse_buffer(hdr_buf, hdr_got, &dec->header) != 0 ||
                 parse_tables(hdr_buf, hdr_got, dec->tables, &dec->ntables) != 0 ||
                 find_sos(hdr_buf, hdr_got, &sos_pos, &entropy_start) != 0);
    if (need_more && hdr_got < length) {
        size_t cap2 = length < (1u << 20) ? length : (1u << 20);
        unsigned char *tmp = (unsigned char *)realloc(hdr_buf, cap2);
        if (!tmp) { free(hdr_buf); fclose(fp); return -1; }
        hdr_buf = tmp; hdr_cap = cap2;
        if (fseek(fp, (long)offset, SEEK_SET) != 0) { free(hdr_buf); fclose(fp); return -1; }
        hdr_got = fread(hdr_buf, 1, hdr_cap, fp);
    }
    if (sl_lj92_parse_buffer(hdr_buf, hdr_got, &dec->header) != 0) { free(hdr_buf); fclose(fp); return -1; }
    if (parse_tables(hdr_buf, hdr_got, dec->tables, &dec->ntables) != 0) { free(hdr_buf); fclose(fp); return -1; }
    if (find_sos(hdr_buf, hdr_got, &sos_pos, &entropy_start) != 0) { free(hdr_buf); fclose(fp); return -1; }
    if (entropy_start > length) { free(hdr_buf); fclose(fp); return -1; }
    eoi = find_marker(hdr_buf, hdr_got, entropy_start, 0xD9);
    dec->entropy = NULL;
    dec->entropy_len = 0;
    dec->fp = fp;
    dec->fp_owned = 1;
    dec->file_off = offset;
    dec->file_len = length;
    dec->entropy_off = (uint64_t)offset + (uint64_t)entropy_start;
    if (eoi >= 0) dec->entropy_len64 = (uint64_t)eoi - (uint64_t)entropy_start;
    else dec->entropy_len64 = (uint64_t)length - (uint64_t)entropy_start;
    if (buf_size == 0) buf_size = SL_LJ92_DEFAULT_INPUT_BUF;
    if (buf_size < SL_LJ92_MIN_INPUT_BUF) buf_size = SL_LJ92_MIN_INPUT_BUF;
    if ((uint64_t)buf_size > dec->entropy_len64) buf_size = (size_t)dec->entropy_len64;
    if (buf_size < 4) buf_size = 4;
    dec->input_buf = (unsigned char *)malloc(buf_size);
    if (!dec->input_buf) { free(hdr_buf); fclose(fp); memset(dec, 0, sizeof *dec); return -1; }
    dec->input_buf_size = buf_size;
    free(hdr_buf);
    (void)sos_pos;
    return 0;
}

void sl_lj92_decoder_close(sl_lj92_decoder_t *dec) {
    if (!dec) return;
    if (dec->input_buf) { free(dec->input_buf); dec->input_buf = NULL; }
    if (dec->fp_owned && dec->fp) { fclose(dec->fp); dec->fp = NULL; }
    dec->fp_owned = 0;
}

size_t sl_lj92_decoder_input_buf_size(const sl_lj92_decoder_t *dec) {
    if (!dec) return 0;
    if (dec->input_buf) return dec->input_buf_size;
    return dec->entropy_len;
}

static void sl_lj92_bitstream_skip_restart(sl_lj92_bitstream_t *bs) {
    uint8_t m;
    if (!bs) return;
    /* back up to include possible marker bytes in current bit window */
    if (bs->pos > 2) bs->pos -= 2;
    else bs->pos = 0;
    bs->bitbuf = 0;
    bs->nbits = 0;
    bs->error = 0;
    for (;;) {
        if (!bs_ensure_byte(bs)) { bs->error = 1; return; }
        if (bs->data[bs->pos] != 0xFF) { bs->pos++; continue; }
        bs->pos++;
        if (!bs_ensure_byte(bs)) { bs->error = 1; return; }
        m = bs->data[bs->pos++];
        if (m >= 0xD0 && m <= 0xD7) {
            bs->error = 0;
            return;
        }
        /* not a restart marker; keep scanning (step back one to recheck) */
        bs->pos--;
    }
}

int sl_lj92_decode_stream(sl_lj92_decoder_t *dec, sl_lj92_row_cb cb, void *user, size_t *ndiff) {
    int bits, width, height, components, psv, restart;
    int out_width;
    int *prev_row = NULL, *cur_row = NULL;
    int vpred[8];
    sl_lj92_bitstream_t bs;
    size_t done = 0;
    int row, col, c;
    int use_file;
    if (!dec || !cb || !ndiff) return -1;
    bits = dec->header.bits;
    width = dec->header.width;
    height = dec->header.height;
    components = dec->header.components;
    psv = dec->header.predictor;
    restart = dec->header.restart_interval;
    if (bits < 1 || bits > 31) return -1;
    if (width < 1 || height < 1 || components < 1 || components > 8) return -1;
    out_width = width * components;

    prev_row = (int *)calloc((size_t)out_width, sizeof(int));
    cur_row = (int *)malloc((size_t)out_width * sizeof(int));
    if (!prev_row || !cur_row) { free(prev_row); free(cur_row); return -1; }

    for (c = 0; c < components; c++) vpred[c] = 1 << (bits - 1);

    use_file = (dec->fp != NULL && dec->input_buf != NULL);
    if (use_file) {
        /* Initialize a file-backed bitstream over the entropy range. */
        bs_reset(&bs);
        bs.fp = dec->fp;
        bs.fbuf = dec->input_buf;
        bs.fbuf_cap = dec->input_buf_size;
        bs.file_base = dec->entropy_off;
        bs.file_end = dec->entropy_off + dec->entropy_len64;
        bs.file_cur = dec->entropy_off;
        bs.data = bs.fbuf;
        bs.len = 0;
        bs.pos = 0;
        if (bs_file_fill(&bs) < 0) { free(prev_row); free(cur_row); *ndiff = 0; return -1; }
    } else {
        sl_lj92_bitstream_init(&bs, dec->entropy, dec->entropy_len);
    }

    for (row = 0; row < height; row++) {
        for (col = 0; col < width; col++) {
            if (restart > 0 && col == 0 && row > 0 &&
                ((row * width) % restart) == 0) {
                for (c = 0; c < components; c++) vpred[c] = 1 << (bits - 1);
                sl_lj92_bitstream_skip_restart(&bs);
                if (bs.error) { *ndiff = done; free(prev_row); free(cur_row); return -1; }
            }
            for (c = 0; c < components; c++) {
                int t = c < dec->ntables ? c : dec->ntables - 1;
                int diff;
                int pred;
                int sample;
                int limit;
                if (t < 0) t = 0;
                if (sl_lj92_decode_diff(&dec->tables[t], &bs, &diff) != 0) {
                    bs.error = 1;
                    *ndiff = done;
                    free(prev_row); free(cur_row);
                    return -1;
                }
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
                sample = pred + diff;
                limit = 1 << bits;
                if (sample < 0 || sample >= limit) {
                    bs.error = 1;
                    *ndiff = done;
                    free(prev_row); free(cur_row);
                    return -1;
                }
                cur_row[col * components + c] = sample;
                done++;
            }
        }
        {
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
    sl_lj92_collect_ctx_t ctx;
    int width, height, components;
    size_t total_samples;
    if (!dec || !out || !ndiff) return -1;
    width = dec->header.width;
    height = dec->header.height;
    components = dec->header.components;
    if (dec->header.bits < 1 || dec->header.bits > 31) return -1;
    if (width < 1 || height < 1 || components < 1) return -1;
    total_samples = (size_t)width * (size_t)height * (size_t)components;
    if (max_out < total_samples) return -1;
    ctx.out = out;
    ctx.width = width * components;
    return sl_lj92_decode_stream(dec, sl_lj92_collect_row, &ctx, ndiff);
}

int sl_lj92_decode_entropy(const uint8_t *data, size_t len,
                           const sl_lj92_huff_t *tables, int ntables,
                           int components, int *out, size_t max_out) {
    sl_lj92_bitstream_t bs;
    size_t done = 0;
    if (!data || !tables || components < 1 || !out) return -1;
    sl_lj92_bitstream_init(&bs, data, len);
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
