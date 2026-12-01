/* lj92.h -- portable lossless JPEG (legacy lossless) header parser + entropy
 * decoder. Adapts M-Film's parse_ljpeg / Huffman logic. GPLv2. Part of Silver
 * Lantern. */
#ifndef SL_LJ92_H
#define SL_LJ92_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    int bits;             /* sample precision */
    int width;            /* image width */
    int height;           /* image height */
    int components;       /* number of components */
    int predictor;        /* predictor selection (1 = supported) */
    int huffman_tables;   /* number of Huffman tables defined */
    int restart_interval; /* DRI value (0 if absent) */
    int valid;
} sl_lj92_header_t;

/* Parse from a memory buffer containing the full JPEG stream. */
int sl_lj92_parse_buffer(const uint8_t *data, size_t len, sl_lj92_header_t *out);

/* Parse from a file at a given offset/length (CR2 RAW segment). */
int sl_lj92_parse_file(const char *path, unsigned offset, unsigned length, sl_lj92_header_t *out);

/* Peak memory observed by LJ92 header parsing / decoder init (bytes). */
size_t sl_lj92_peak_memory(void);
void   sl_lj92_reset_peak_memory(void);

/* ---------------------------------------------------------------- entropy */

/* Canonical Huffman table (JPEG DHT). `bits[0..15]` are counts for code
 * lengths 1..16; `vals` holds the symbols (size categories, 0..16) in code
 * order; `nvals` == sum(bits). */
typedef struct {
    uint8_t bits[16];
    uint8_t vals[256];
    int nvals;
    uint16_t mincode[17];   /* first code of each length (1..16) */
    int maxcode[18];        /* last code of each length, -1 if none; [17]=INT_MAX */
    int valptr[17];         /* index into vals for first code of each length */
} sl_lj92_huff_t;

/* Build a canonical table. Returns 0 on success, -1 on malformed input. */
int sl_lj92_huff_build(sl_lj92_huff_t *h, const uint8_t bits[16],
                       const uint8_t *vals, int nvals);

/* Bitstream reader with JPEG byte-stuffing (0xFF 0x00 -> 0xFF).
 * Supports memory mode (init with buffer) and bounded file-backed mode
 * (init_file/init_fp) for incremental compressed input reading. */
#define SL_LJ92_DEFAULT_INPUT_BUF ((size_t)65536u)
#define SL_LJ92_MIN_INPUT_BUF     ((size_t)4096u)
/* Explicitly budgeted scratch storage for incremental header/marker scanning.
 * Moved off the task stack; callers account it in peak memory. */
#define SL_LJ92_SCAN_BUF          ((size_t)4096u)

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    uint32_t bitbuf;
    int nbits;
    int error;
    /* file-backed incremental mode (zero in memory mode) */
    FILE *fp;
    unsigned char *fbuf;
    size_t fbuf_cap;
    size_t fbuf_len;
    size_t fbuf_pos;
    uint64_t file_base;
    uint64_t file_end;
    uint64_t file_cur;
    int file_eof;
    int fp_owned;
} sl_lj92_bitstream_t;

void sl_lj92_bitstream_init(sl_lj92_bitstream_t *bs, const uint8_t *data, size_t len);
int  sl_lj92_bitstream_init_file(sl_lj92_bitstream_t *bs, const char *path,
                                 unsigned offset, unsigned length, size_t buf_size);
int  sl_lj92_bitstream_init_fp(sl_lj92_bitstream_t *bs, FILE *fp,
                               unsigned offset, unsigned length, size_t buf_size);
void sl_lj92_bitstream_close(sl_lj92_bitstream_t *bs);
int  sl_lj92_bitstream_read_bit(sl_lj92_bitstream_t *bs);
int  sl_lj92_bitstream_read_bits(sl_lj92_bitstream_t *bs, int n, uint32_t *out);
int  sl_lj92_bitstream_eof(const sl_lj92_bitstream_t *bs);
size_t sl_lj92_bitstream_input_buf_size(const sl_lj92_bitstream_t *bs);

/* Decode one canonical Huffman symbol (size category). Returns 0 on success. */
int sl_lj92_huff_decode(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs, int *symbol);

/* Decode one signed prediction difference (uses the size category + extra
 * bits). Returns 0 on success. */
int sl_lj92_decode_diff(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs, int *diff);

/* Decode n differences into out[]. Returns number decoded (>=0) or -1 on error. */
int sl_lj92_decode_diffs(const sl_lj92_huff_t *h, sl_lj92_bitstream_t *bs,
                         int *out, size_t n);

/* Full decoder context parsed from a lossless JPEG buffer or file segment. */
typedef struct {
    sl_lj92_header_t header;
    sl_lj92_huff_t tables[4];
    int ntables;
    const uint8_t *entropy;
    size_t entropy_len;
    /* file-backed mode */
    FILE *fp;
    int fp_owned;
    uint64_t file_off;
    uint64_t file_len;
    uint64_t entropy_off;
    uint64_t entropy_len64;
    size_t input_buf_size;
    unsigned char *input_buf;
} sl_lj92_decoder_t;

int sl_lj92_decoder_init(sl_lj92_decoder_t *dec, const uint8_t *data, size_t len);
int sl_lj92_decoder_init_file(sl_lj92_decoder_t *dec, const char *path,
                              unsigned offset, unsigned length, size_t buf_size);
void sl_lj92_decoder_close(sl_lj92_decoder_t *dec);
size_t sl_lj92_decoder_input_buf_size(const sl_lj92_decoder_t *dec);
int sl_lj92_decode_all(sl_lj92_decoder_t *dec, uint16_t *out, size_t max_out, size_t *ndiff);
/* Streaming row callback. row_pixels has width (=header.width*components)
   samples. Return 0 to continue, nonzero to abort. */
typedef int (*sl_lj92_row_cb)(int row, const uint16_t *row_pixels, int width, void *user);

/* Decode incrementally, emitting one row at a time; no full-image array. */
int sl_lj92_decode_stream(sl_lj92_decoder_t *dec, sl_lj92_row_cb cb, void *user, size_t *ndiff);


/* Convenience: decode entropy from a buffer already positioned at the entropy
   data, using caller-supplied tables. Returns number decoded or -1. */
int sl_lj92_decode_entropy(const uint8_t *data, size_t len,
                           const sl_lj92_huff_t *tables, int ntables,
                           int components, int *out, size_t max_out);

#endif /* SL_LJ92_H */