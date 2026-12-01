/* sl_cr2src.c -- see sl_cr2src.h. No stdio or heap. GPLv2. Part of Silver Lantern. */
#include "sl_cr2src.h"
#include "sl_runtime.h"   /* sl_arena_alloc */

#include <string.h>

#define ALIGN8(n) (((size_t)(n) + 7u) & ~(size_t)7u)
/* A sample needs at most 31 bits (16-bit code + 15 extra bits): 4 bytes, 8 when every byte
 * is stuffed (FF 00), plus the FF lookahead. Refill below this so a sample never runs dry. */
#define REFILL_AT 16u

static int rd_at(void *user, unsigned off, void *buf, size_t n) {
    sl_cr2src_t *s = (sl_cr2src_t *)user;
    size_t got = 0;
    sl_status_t st = s->pf->file_read_at(s->pf->ctx, s->fd, off, buf, n, &got);
    if (st != SL_OK && s->io == SL_OK) s->io = st;
    return st == SL_OK && got == n;
}

sl_status_t sl_cr2src_probe(sl_cr2src_t *s, const sl_platform_t *pf, sl_file_t fd,
                            uint8_t *hdr, size_t cap, size_t *hdr_len) {
    const sl_lj92_header_t *h = &s->meta.ljpeg;
    size_t n;
    memset(s, 0, sizeof(*s));
    s->pf = pf;
    s->fd = fd;
    if (sl_cr2_parse_tiff(rd_at, s, &s->meta) != 0) return s->io != SL_OK ? s->io : SL_ERR_CORRUPT;
    if (s->io != SL_OK) return s->io;
    if (!s->meta.raw_offset || !s->meta.raw_length) return SL_ERR_CORRUPT;
    if (s->meta.slices[0] > 1) return SL_ERR_UNSUPPORTED;   /* multi-slice reassembly not implemented */
    n = cap < s->meta.raw_length ? cap : s->meta.raw_length;
    if (!rd_at(s, s->meta.raw_offset, hdr, n)) return s->io != SL_OK ? s->io : SL_ERR_CORRUPT;
    if (sl_lj92_parse_buffer(hdr, n, &s->meta.ljpeg) != 0) return SL_ERR_CORRUPT;
    if (h->restart_interval != 0) return SL_ERR_UNSUPPORTED;
    s->meta.bits_per_sample = h->bits;
    s->meta.width = h->width;
    s->meta.height = h->height;
    s->meta.valid = 1;
    s->width = h->width * h->components;
    s->height = h->height;
    sl_raw_levels(&s->meta, &s->black, &s->white);
    sl_raw_dev_defaults(&s->opts, &s->meta);
    *hdr_len = n;
    return SL_OK;
}

size_t sl_cr2src_footprint(int width) {
    return ALIGN8(sizeof(sl_lj92_decoder_t)) + 3u * ALIGN8((size_t)width * 2u) + SL_CR2SRC_WINDOW;
}

sl_status_t sl_cr2src_start(sl_cr2src_t *s, SlArena *mem, const uint8_t *hdr, size_t hdr_len) {
    s->dec = (sl_lj92_decoder_t *)sl_arena_alloc(mem, sizeof(sl_lj92_decoder_t), 8);
    for (int i = 0; i < 3; i++) s->ring[i] = (uint16_t *)sl_arena_alloc(mem, (size_t)s->width * 2u, 8);
    s->win = (uint8_t *)sl_arena_alloc(mem, SL_CR2SRC_WINDOW, 8);
    if (!s->dec || !s->ring[0] || !s->ring[1] || !s->ring[2] || !s->win) return SL_ERR_NOMEM;
    if (sl_lj92_decoder_init(s->dec, hdr, hdr_len) != 0) return SL_ERR_CORRUPT;
    s->next_off = (uint64_t)s->meta.raw_offset + (uint64_t)(s->dec->entropy - hdr);
    s->end_off = (uint64_t)s->meta.raw_offset + s->meta.raw_length;
    s->dec->entropy = NULL;      /* pointed into hdr; the entropy is read through win */
    s->dec->entropy_len = 0;
    sl_lj92_bitstream_init(&s->bs, s->win, 0);
    for (int c = 0; c < 4; c++) s->vpred[c] = 1 << (s->dec->header.bits - 1);
    s->decoded = s->y = 0;
    return SL_OK;
}

static sl_status_t refill(sl_cr2src_t *s) {
    size_t keep = s->bs.len - s->bs.pos, want, got = 0;
    sl_status_t st;
    if (keep >= REFILL_AT || s->next_off >= s->end_off) return SL_OK;
    memmove(s->win, s->bs.data + s->bs.pos, keep);
    want = SL_CR2SRC_WINDOW - keep;
    if ((uint64_t)want > s->end_off - s->next_off) want = (size_t)(s->end_off - s->next_off);
    st = s->pf->file_read_at(s->pf->ctx, s->fd, s->next_off, s->win + keep, want, &got);
    if (st != SL_OK) return st;
    if (got == 0) return SL_ERR_CORRUPT;   /* file ends inside the raw segment */
    s->next_off += got;
    s->bs.data = s->win;
    s->bs.pos = 0;
    s->bs.len = keep + got;
    return SL_OK;
}

/* One raw row into ring[decoded % 3]: the engine's predictor-1 loop (lj92 decode_stream). */
static sl_status_t decode_row(sl_cr2src_t *s) {
    const sl_lj92_header_t *h = &s->dec->header;
    uint16_t *row = s->ring[s->decoded % 3];
    int comps = h->components, limit = 1 << h->bits;
    for (int col = 0; col < h->width; col++)
        for (int c = 0; c < comps; c++) {
            int t = c < s->dec->ntables ? c : s->dec->ntables - 1, diff, pred, v;
            sl_status_t st = refill(s);
            if (st != SL_OK) return st;
            if (sl_lj92_decode_diff(&s->dec->tables[t], &s->bs, &diff) != 0) return SL_ERR_CORRUPT;
            pred = col == 0 ? (s->vpred[c] += diff) - diff : row[(col - 1) * comps + c];
            v = pred + diff;
            if (v < 0 || v >= limit) return SL_ERR_CORRUPT;
            row[col * comps + c] = (uint16_t)v;
        }
    s->decoded++;
    return SL_OK;
}

sl_status_t sl_cr2src_row(sl_cr2src_t *s, uint8_t *rgb) {
    int y = s->y, last = s->height - 1, next = y < last ? y + 1 : last;
    if (y > last) return SL_ERR_INVALID_ARG;
    while (s->decoded <= next) {
        sl_status_t st = decode_row(s);
        if (st != SL_OK) return st;
    }
    /* edges clamp to the row itself, as in sl_raw_develop_stream */
    sl_raw_demosaic_row(s->ring[(y > 0 ? y - 1 : 0) % 3], s->ring[y % 3], s->ring[next % 3], y,
                        s->width, s->black, s->white, s->opts.wb_r, s->opts.wb_g, s->opts.wb_b,
                        &s->opts.ccm, rgb);
    s->y++;
    return SL_OK;
}
