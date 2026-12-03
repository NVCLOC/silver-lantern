/* sl_cr2src.c -- see sl_cr2src.h. No stdio or heap. GPLv2. Part of Silver Lantern. */
#include "sl_cr2src.h"
#include "sl_runtime.h"

#include <string.h>

#define ALIGN8(n) (((size_t)(n) + 7u) & ~(size_t)7u)
/* Up to 31 bits per sample, plus stuffing and FF lookahead. */
#define REFILL_AT 16u

struct sl_cr2_cursor {
    sl_lj92_bitstream_t bs;
    uint8_t *win;
    uint64_t next_off;
    int vpred[4];               /* first sample of the preceding JPEG row */
    int left[4];                /* previous sample in the current JPEG row */
    int col;                    /* JPEG column in component groups */
};

static int rd_at(void *user, unsigned off, void *buf, size_t n) {
    sl_cr2src_t *s = user;
    size_t done = 0;
    while (done < n) {
        size_t got = 0;
        sl_status_t st = s->pf->file_read_at(s->pf->ctx, s->fd, (uint64_t)off + done,
                                            (uint8_t *)buf + done, n - done, &got);
        if (st != SL_OK && s->io == SL_OK) s->io = st;
        if (st != SL_OK || !got || got > n - done) return 0;
        done += got;
    }
    return 1;
}

/* The predictor loop uses scan order 1,2, with DC tables 0,1. Require the
 * verified full-RAW 30D SOF/SOS layout before using the split cursors. */
static int scan_bytes_match(const uint8_t *scan, const uint8_t *expected, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (scan[i] != expected[i]) return 0;
    return 1;
}

static int canon_scan(const uint8_t *hdr, size_t n) {
    static const uint8_t sof_components[] = {2, 1, 0x11, 0, 2, 0x11, 0};
    static const uint8_t sos[] = {2, 1, 0, 2, 0x10, 1, 0, 0};
    int have_sof = 0;
    for (size_t p = 2; p + 4 <= n; ) {
        size_t len = ((size_t)hdr[p + 2] << 8) | hdr[p + 3];
        if (hdr[p] != 0xff || len < 2 || len > n - p - 2) return 0;
        if (hdr[p + 1] == 0xc3) {
            if (have_sof || len != 7 + sizeof sof_components ||
                !scan_bytes_match(hdr + p + 9, sof_components, sizeof sof_components))
                return 0;
            have_sof = 1;
        }
        if (hdr[p + 1] == 0xda)
            return have_sof && len == sizeof sos + 2 && scan_bytes_match(hdr + p + 4, sos, sizeof sos);
        p += len + 2;
    }
    return 0;
}

sl_status_t sl_cr2src_probe(sl_cr2src_t *s, const sl_platform_t *pf, sl_file_t fd,
                            uint8_t *hdr, size_t cap, size_t *hdr_len) {
    const sl_lj92_header_t *h = &s->meta.ljpeg;
    int eos30d;
    size_t n;
    memset(s, 0, sizeof(*s));
    s->pf = pf;
    s->fd = fd;
    if (sl_cr2_parse_tiff(rd_at, s, &s->meta) != 0) return s->io != SL_OK ? s->io : SL_ERR_CORRUPT;
    if (s->io != SL_OK) return s->io;
    if (!s->meta.raw_offset || !s->meta.raw_length) return SL_ERR_CORRUPT;
    n = cap < s->meta.raw_length ? cap : s->meta.raw_length;
    if (!rd_at(s, s->meta.raw_offset, hdr, n)) return s->io != SL_OK ? s->io : SL_ERR_CORRUPT;
    if (sl_lj92_parse_buffer(hdr, n, &s->meta.ljpeg) != 0) return SL_ERR_CORRUPT;
    if (h->restart_interval != 0) return SL_ERR_UNSUPPORTED;
    if (h->width <= 0 || h->height <= 0) return SL_ERR_CORRUPT;
    s->meta.bits_per_sample = h->bits;
    s->meta.width = h->width;
    s->meta.height = h->height;
    s->meta.valid = 1;
    s->stored_width = s->width = h->width * h->components;
    s->height = h->height;
    eos30d = strcmp(s->meta.model, "Canon EOS 30D") == 0;
    if (s->meta.slices[0] != 0 || (eos30d && h->components == 2)) {
        int right = s->meta.crop_l + s->meta.crop_w;
        int bottom = s->meta.crop_t + s->meta.crop_h;
        if (!eos30d || h->width != 1798 || h->height != 2360 || h->bits != 12 ||
            !canon_scan(hdr, n)) return SL_ERR_UNSUPPORTED;
        if (s->meta.slices[0] != 1 || s->meta.slices[1] != h->width || s->meta.slices[2] != h->width)
            return SL_ERR_CORRUPT;
        if (s->meta.crop_l < 0 || right > s->stored_width || bottom > h->height)
            return SL_ERR_CORRUPT;
        /* Stored (0,0) is R. Align inward to whole RGGB cells so the existing
         * demosaic can use crop-relative coordinates and clamp at crop edges. */
        s->crop_x = (s->meta.crop_l + 1) & ~1;
        s->crop_y = (s->meta.crop_t + 1) & ~1;
        s->width = (right & ~1) - s->crop_x;
        s->height = (bottom & ~1) - s->crop_y;
        if (s->width < 2 || s->height < 2) return SL_ERR_CORRUPT;
        s->slice_width = h->width;
    } else if (s->meta.slices[2] && s->meta.slices[2] != s->stored_width) {
        return SL_ERR_CORRUPT;
    }
    sl_raw_levels(&s->meta, &s->black, &s->white);
    sl_raw_dev_defaults(&s->opts, &s->meta);
    *hdr_len = n;
    return SL_OK;
}

size_t sl_cr2src_footprint(const sl_cr2src_t *s) {
    size_t cursors = s->slice_width ? 2u : 1u;
    return ALIGN8(sizeof(sl_lj92_decoder_t)) + 3u * ALIGN8((size_t)s->stored_width * sizeof(uint16_t))
           + cursors * (ALIGN8(sizeof(struct sl_cr2_cursor)) + SL_CR2SRC_WINDOW);
}

sl_status_t sl_cr2src_start(sl_cr2src_t *s, SlArena *mem, const uint8_t *hdr, size_t hdr_len) {
    int cursors = s->slice_width ? 2 : 1;
    if (!mem->base || mem->used > mem->size ||
        sl_cr2src_footprint(s) > mem->size - mem->used)
        return SL_ERR_NOMEM;
    s->dec = sl_arena_alloc(mem, sizeof(sl_lj92_decoder_t), 8);
    for (int i = 0; i < 3; i++)
        s->ring[i] = sl_arena_alloc(mem, (size_t)s->stored_width * sizeof(uint16_t), 8);
    s->cursor = sl_arena_alloc(mem, (size_t)cursors * sizeof(*s->cursor), 8);
    if (!s->dec || !s->ring[0] || !s->ring[1] || !s->ring[2] || !s->cursor) return SL_ERR_NOMEM;
    if (sl_lj92_decoder_init(s->dec, hdr, hdr_len) != 0) return SL_ERR_CORRUPT;
    uint64_t entropy_off = (uint64_t)s->meta.raw_offset + (uint64_t)(s->dec->entropy - hdr);
    s->end_off = (uint64_t)s->meta.raw_offset + s->meta.raw_length;
    s->dec->entropy = NULL;
    s->dec->entropy_len = 0;
    for (int i = 0; i < cursors; i++) {
        struct sl_cr2_cursor *c = &s->cursor[i];
        memset(c, 0, sizeof *c);
        c->win = sl_arena_alloc(mem, SL_CR2SRC_WINDOW, 8);
        if (!c->win) return SL_ERR_NOMEM;
        c->next_off = entropy_off;
        sl_lj92_bitstream_init(&c->bs, c->win, 0);
        for (int k = 0; k < 4; k++) c->vpred[k] = 1 << (s->dec->header.bits - 1);
    }
    s->primed = s->decoded = s->y = 0;
    return SL_OK;
}

static sl_status_t refill(sl_cr2src_t *s, struct sl_cr2_cursor *c) {
    size_t keep = c->bs.len - c->bs.pos;
    if (keep >= REFILL_AT || c->next_off >= s->end_off) return SL_OK;
    memmove(c->win, c->bs.data + c->bs.pos, keep);
    /* A conforming service may short-read successfully. Fill the lookahead
     * before decoding a symbol and never request bytes beyond the RAW strip. */
    c->bs.pos = 0;
    c->bs.len = keep;
    while (c->bs.len < REFILL_AT && c->next_off < s->end_off) {
        size_t want = SL_CR2SRC_WINDOW - c->bs.len, got = 0;
        if ((uint64_t)want > s->end_off - c->next_off) want = (size_t)(s->end_off - c->next_off);
        sl_status_t st = s->pf->file_read_at(s->pf->ctx, s->fd, c->next_off,
                                            c->win + c->bs.len, want, &got);
        if (st != SL_OK) return st;
        if (!got || got > want) return SL_ERR_CORRUPT;
        c->next_off += got;
        c->bs.len += got;
    }
    return SL_OK;
}

/* Prediction follows JPEG geometry, including when a sensor slice row ends
 * halfway through a JPEG row. Placement follows Canon slice geometry. */
static sl_status_t decode_span(sl_cr2src_t *s, struct sl_cr2_cursor *c, uint16_t *out, int samples) {
    const sl_lj92_header_t *h = &s->dec->header;
    int limit = 1 << h->bits;
    for (int i = 0; i < samples; i += h->components) {
        for (int k = 0; k < h->components; k++) {
            int t = k < s->dec->ntables ? k : s->dec->ntables - 1;
            int diff, v;
            sl_status_t st = refill(s, c);
            if (st != SL_OK) return st;
            if (sl_lj92_decode_diff(&s->dec->tables[t], &c->bs, &diff) != 0) return SL_ERR_CORRUPT;
            v = (c->col == 0 ? c->vpred[k] : c->left[k]) + diff;
            if (v < 0 || v >= limit) return SL_ERR_CORRUPT;
            if (c->col == 0) c->vpred[k] = v;
            c->left[k] = v;
            if (out) out[i + k] = (uint16_t)v;
        }
        if (++c->col == h->width) c->col = 0;
    }
    return SL_OK;
}

sl_status_t sl_cr2src_raw_row(sl_cr2src_t *s, uint16_t *row, int *produced) {
    int stored_h = s->meta.height;
    struct sl_cr2_cursor *left = s->cursor, *right = left + 1;
    sl_status_t st;
    *produced = 0;
    if (s->decoded >= stored_h) return SL_ERR_INVALID_ARG;
    if (s->slice_width && s->primed < stored_h) {
        st = decode_span(s, right, NULL, s->slice_width);
        if (st == SL_OK) s->primed++;
        return st;
    }
    st = decode_span(s, left, row, s->slice_width ? s->slice_width : s->stored_width);
    if (st != SL_OK) return st;
    if (s->slice_width) {
        st = decode_span(s, right, row ? row + s->slice_width : NULL, s->slice_width);
        if (st != SL_OK) return st;
        if (s->decoded == stored_h - 1) {
            st = refill(s, right);
            if (st != SL_OK) return st;
            const sl_lj92_bitstream_t *bs = &right->bs;
            if (bs->len - bs->pos < 2 || bs->data[bs->pos] != 0xff || bs->data[bs->pos + 1] != 0xd9)
                return SL_ERR_CORRUPT;
        }
    }
    s->decoded++;
    *produced = 1;
    return SL_OK;
}

sl_status_t sl_cr2src_row(sl_cr2src_t *s, uint8_t *rgb, int *produced) {
    int y = s->y + s->crop_y, last = s->crop_y + s->height - 1;
    int prev = y > s->crop_y ? y - 1 : y;
    int next = y < last ? y + 1 : last;
    int raw_ready;
    *produced = 0;
    if (y > last) return SL_ERR_INVALID_ARG;
    /* Spend one call on each priming span or discarded border row. Verify
     * the tail before returning the final RGB row, which commits the JPEG. */
    if (s->decoded < s->crop_y || (y == last && s->decoded > last && s->decoded < s->meta.height))
        return sl_cr2src_raw_row(s, NULL, &raw_ready);
    while (s->decoded <= next) {
        sl_status_t st = sl_cr2src_raw_row(s, s->ring[s->decoded % 3], &raw_ready);
        if (st != SL_OK || !raw_ready) return st;
    }
    sl_raw_demosaic_row(s->ring[prev % 3] + s->crop_x, s->ring[y % 3] + s->crop_x,
                        s->ring[next % 3] + s->crop_x, s->y, s->width, s->black, s->white,
                        s->opts.wb_r, s->opts.wb_g, s->opts.wb_b, &s->opts.ccm, rgb);
    s->y++;
    *produced = 1;
    return SL_OK;
}
