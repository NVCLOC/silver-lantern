#include "bracket.h"
#include "sl_runtime.h"
#include "sl_hdr.h"
#include "render.h"

/* Read only the little-endian TIFF/Exif fields needed to identify an actual
 * shutter bracket. Offsets are restricted to Canon FIO's signed seek range. */
static unsigned le16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned le32(const uint8_t *p) { return le16(p) | le16(p+2) << 16; }

static int read_bytes(const q7_request *r, int fd, unsigned off, uint8_t *p, size_t n) {
    if (off > INT32_MAX || n > INT32_MAX-off) return -1;
    while (n) {
        size_t got = 0;
        if (r->read_at(r->ctx,fd,off,p,n,&got) != SL_OK || !got || got > n) return -1;
        n -= got;
        p += got;
        off += got;
    }
    return 0;
}

static int tag(const q7_request *r, int fd, unsigned ifd, unsigned id, unsigned type, unsigned *value) {
    uint8_t e[12];
    if (read_bytes(r,fd,ifd,e,2)) return -1;
    unsigned count = le16(e);
    if (count > 400 || ifd > INT32_MAX-2-count*12) return -1;
    for (unsigned i=0; i<count; ++i) {
        if (read_bytes(r,fd,ifd+2+i*12,e,12)) return -1;
        if (le16(e) != id) continue;
        if (le16(e+2) != type || le32(e+4) != 1) return -1;
        *value = type == 3 ? le16(e+8) : le32(e+8);
        return 0;
    }
    return -1;
}

static double rational(const q7_request *r, int fd, unsigned ifd, unsigned id) {
    unsigned offset;
    uint8_t pair[8];
    if (tag(r,fd,ifd,id,5,&offset) || read_bytes(r,fd,offset,pair,8) || !le32(pair+4)) return 0;
    return (double)le32(pair) / le32(pair+4);
}

int q7_bracket_init(q7_bracket *b, const q7_request *r, sl_cr2src_t *s, SlArena *arena) {
    double time[3], aperture = 0;
    unsigned iso = 0, longest = 0;
    b->shortest = b->decoded = 0;
    for (int i=0; i<3; ++i) {
        uint8_t offset[4];
        unsigned exif, sensitivity;
        if (read_bytes(r,i,4,offset,4) || tag(r,i,le32(offset),0x8769,4,&exif) ||
            tag(r,i,exif,0x8827,3,&sensitivity)) return SL_ERR_CORRUPT;
        double f = rational(r,i,exif,0x829d);
        time[i] = rational(r,i,exif,0x829a);
        if (!(f>0 && time[i]>0 && sensitivity) || (i && (f != aperture || sensitivity != iso)))
            return SL_ERR_UNSUPPORTED;
        aperture = f;
        iso = sensitivity;
        if (time[i] < time[b->shortest]) b->shortest = i;
        if (time[i] > time[longest]) longest = i;
        b->raw[i] = sl_arena_alloc(arena,s[i].stored_width*sizeof(uint16_t),8);
        b->ring[i] = sl_arena_alloc(arena,s[0].width*sizeof(uint16_t),8);
        if (!b->raw[i] || !b->ring[i]) return SL_ERR_NOMEM;
    }
    if (longest == b->shortest) return SL_ERR_UNSUPPORTED;
    b->middle = 3u - b->shortest - longest;
    double expected = r->options[5] == 1 ? 2.0 : 4.0;
    double lo = time[b->middle]/time[b->shortest], hi = time[longest]/time[b->middle];
    /* Nominal Canon shutter times (e.g. 1/125 and 1/60) are rounded. */
    if (lo < 0.92*expected || lo > 1.08*expected || hi < 0.92*expected || hi > 1.08*expected)
        return SL_ERR_UNSUPPORTED;
    sl_hdr_config_t cfg;
    sl_hdr_config_init(&cfg,s[0].width,s[0].height,3);
    /* Use exposure, saturation and shadow reliability. Camera noise parameters
     * are uncalibrated. No alignment/deghost or desktop scratch allocation. */
    cfg.enable_noise = 0;
    cfg.tonemap_white = lo;
    for (int i=0; i<3; ++i) {
        double exposure = time[i]/time[b->middle];
        for (int v=0; v<4096; ++v) {
            double sample = (double)(v-s[i].black)/(s[i].white-s[i].black);
            if (sample < 0) sample = 0;
            b->weight[i][v] = (uint16_t)(4096*sl_hdr_sample_weight(&cfg,sample,exposure)+0.5);
            b->level[i][v] = (uint16_t)(4095*sample*(time[b->shortest]/time[i])+0.5);
        }
    }
    for (int v=0; v<256; ++v) {
        double rad = lo*(sl_srgb8_to_linear(v)/(double)FX_ONE);
        b->tone[v] = q8_stock_tone8(sl_linear_to_srgb8((fx_t)(sl_hdr_tonemap_linear(&cfg,rad)*FX_ONE+0.5)));
    }
    return SL_OK;
}

int q7_bracket_row(q7_bracket *b, const q7_request *r, sl_cr2src_t *s, int y, uint8_t *rgb) {
    sl_cr2src_t *ref = &s[b->middle];
    int first = ref->crop_y, last = first+ref->height-1, row = first+y;
    int prev = row > first ? row-1 : row, next = row < last ? row+1 : row;
    int through = row == last ? ref->meta.height-1 : next;
    while (b->decoded <= through) {
        for (int i=0; i<3; ++i) {
            int ready = 0;
            while (!ready) {
                if (r->cancelled(r->ctx, (unsigned)y)) return SL_ERR_BUSY;
                int rc = sl_cr2src_raw_row(&s[i],b->raw[i],&ready);
                if (rc != SL_OK) return rc;
            }
        }
        int stored = b->decoded++;
        if (stored < first || stored > last) continue;
        uint16_t *dst = b->ring[stored%3];
        for (int x=0; x<ref->width; ++x) {
            int col = x+ref->crop_x;
            unsigned sum = 0, weight = 0;
            for (int i=0; i<3; ++i) {
                unsigned v = b->raw[i][col], w = b->weight[i][v];
                weight += w;
                sum += w*b->level[i][v];
            }
            dst[x] = weight ? (sum+weight/2)/weight : b->level[b->shortest][b->raw[b->shortest][col]];
        }
    }
    sl_raw_demosaic_row(b->ring[prev%3],b->ring[row%3],b->ring[next%3],y,ref->width,0,4095,
                        ref->opts.wb_r,ref->opts.wb_g,ref->opts.wb_b,&ref->opts.ccm,rgb);
    for (int i=0; i<3*ref->width; ++i) rgb[i]=b->tone[rgb[i]];
    return SL_OK;
}
