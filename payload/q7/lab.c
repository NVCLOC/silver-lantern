/* Q8 Develop Lab preview (see lab.h). No camera addresses, paths or opens. GPLv2. */
#include "lab.h"
#include "bend.h"
#include "render.h"
#include "film.h"
#include "color.h"
#include <math.h>
#include <string.h>

/* IFD2 code -> camera-linear (1.0 = raw Q8_RAW_WHITE above black), measured 2026-12-03 by
 * regressing IFD2 against the 2x2-binned RAW of four EOS 30D CR2s (RESEARCH.md 4af). The
 * curve is the same for R, G and B to within 2%; above code 192 it follows code^2.48. */
static const uint8_t K_CODE[] = {0, 4, 8, 16, 32, 64, 96, 128, 144, 160, 176, 192};
static const float K_LIN[] = {0.0f, 0.0061f, 0.0120f, 0.0225f, 0.0442f, 0.0865f, 0.136f,
                              0.216f, 0.274f, 0.358f, 0.46f, 0.566f};
/* Power-law exponent of each segment k..k+1 (k >= 1): ln(L1/L0) / ln(C1/C0). */
static const float K_EXP[] = {0.0f, 0.976153f, 0.906891f, 0.974121f, 0.968654f, 1.116028f,
                              1.608107f, 2.019388f, 2.537999f, 2.630291f, 2.383224f};
static uint16_t g_inv[256];
static int g_inv_ready;

static void inv_init(void) {
    if (g_inv_ready) return;
    for (unsigned c = 0; c < 256u; ++c) {
        double v;
        if (c <= 4u) {
            v = K_LIN[1] * c / 4.0;
        } else if (c >= 192u) {
            v = K_LIN[11] * pow(c / 192.0, 2.48);
        } else {
            unsigned k = 1;
            while (K_CODE[k + 1u] < c) ++k;
            v = K_LIN[k] * pow(c / (double)K_CODE[k], K_EXP[k]);
        }
        v = v * 65535.0 + 0.5;
        g_inv[c] = (uint16_t)(v > 65535.0 ? 65535.0 : v);
    }
    g_inv_ready = 1;
}

uint16_t q8_ifd2_linear(uint8_t code) {
    inv_init();
    return g_inv[code];
}

static uint32_t le16(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8; }
static uint32_t le32(const uint8_t *b) { return le16(b) | le16(b + 2) << 16; }

static sl_status_t read_exact(const sl_platform_t *pf, sl_file_t fd, uint64_t pos, void *dst, size_t n) {
    size_t got = 0;
    sl_status_t st = pf->file_read_at(pf->ctx, fd, pos, dst, n, &got);
    if (st != SL_OK) return st;
    return got == n ? SL_OK : SL_ERR_CORRUPT;
}

/* Walk IFD0 -> IFD1 -> IFD2 and validate IFD2 as a 384x256 RGB 8-bit uncompressed strip. */
static sl_status_t find_ifd2(const sl_platform_t *pf, sl_file_t fd, uint8_t *buf, uint32_t *strip) {
    sl_status_t st = read_exact(pf, fd, 0, buf, 8);
    if (st != SL_OK) return st;
    if (buf[0] != 'I' || buf[1] != 'I' || le16(buf + 2) != 42u) return SL_ERR_CORRUPT;
    uint32_t ifd = le32(buf + 4);
    for (unsigned hop = 0; hop < 2u; ++hop) {
        if (!ifd || ifd > 0x7FFFFFFFu) return SL_ERR_CORRUPT;
        if ((st = read_exact(pf, fd, ifd, buf, 2)) != SL_OK) return st;
        uint32_t n = le16(buf);
        if (!n || n > 64u) return SL_ERR_CORRUPT;
        if ((st = read_exact(pf, fd, ifd + 2u + n * 12u, buf, 4)) != SL_OK) return st;
        ifd = le32(buf);
    }
    if (!ifd || ifd > 0x7FFFFFFFu) return SL_ERR_CORRUPT;
    if ((st = read_exact(pf, fd, ifd, buf, 2)) != SL_OK) return st;
    uint32_t n = le16(buf);
    if (!n || n > 64u) return SL_ERR_CORRUPT;
    if ((st = read_exact(pf, fd, ifd + 2u, buf, n * 12u)) != SL_OK) return st;
    uint32_t w = 0, h = 0, spp = 0, comp = 0, off = 0, bytes = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *e = buf + i * 12u;
        uint32_t tag = le16(e), type = le16(e + 2), cnt = le32(e + 4);
        uint32_t v = type == 3u ? le16(e + 8) : le32(e + 8);
        if (cnt != 1u && tag != 258u) continue;
        if (tag == 256u) w = v;
        else if (tag == 257u) h = v;
        else if (tag == 259u) comp = v;
        else if (tag == 273u) off = v;
        else if (tag == 277u) spp = v;
        else if (tag == 279u) bytes = v;
    }
    /* Canon tags this strip Compression 6 although it is raw 8-bit RGB (the byte count is
     * exactly w * h * 3), so 1 and 6 are both accepted with that exact size. */
    if (w != Q8_IFD2_W || h != Q8_IFD2_H || spp != 3u || (comp != 1u && comp != 6u) ||
        bytes != Q8_IFD2_BYTES || !off)
        return SL_ERR_CORRUPT;
    *strip = off;
    return SL_OK;
}

static uint16_t clamp16(fx_t v) { return (uint16_t)(v <= 0 ? 0 : v >= FX_ONE ? 65535 : v); }

/* Box bounds: IFD2 column c -> preview column c*288/384, row r -> preview row r*170/256. */
static void flush_band(q8_preview *p, unsigned ty, unsigned rows, const sl_cr2src_t *s) {
    for (unsigned tx = 0; tx < Q8_PV_W; ++tx) {
        unsigned c0 = (tx * Q8_IFD2_W + Q8_PV_W - 1u) / Q8_PV_W;
        unsigned c1 = ((tx + 1u) * Q8_IFD2_W + Q8_PV_W - 1u) / Q8_PV_W;
        uint32_t n = (c1 - c0) * rows;
        uint32_t *a = p->acc + tx * 3u;
        fx_t r = n ? (fx_t)((((uint64_t)a[0] + n / 2u) / n * (uint64_t)s->opts.wb_r) >> 16) : 0;
        fx_t g = n ? (fx_t)((((uint64_t)a[1] + n / 2u) / n * (uint64_t)s->opts.wb_g) >> 16) : 0;
        fx_t b = n ? (fx_t)((((uint64_t)a[2] + n / 2u) / n * (uint64_t)s->opts.wb_b) >> 16) : 0;
        if (r > FX_ONE) r = FX_ONE;
        if (g > FX_ONE) g = FX_ONE;
        if (b > FX_ONE) b = FX_ONE;
        sl_ccm_apply(&s->opts.ccm, &r, &g, &b);
        uint16_t *d = p->base + (ty * Q8_PV_W + tx) * 3u;
        d[0] = clamp16(r);
        d[1] = clamp16(g);
        d[2] = clamp16(b);
        a[0] = a[1] = a[2] = 0;
    }
}

sl_status_t q8_preview_load(q8_preview *p, const sl_platform_t *pf, sl_file_t fd,
                            const sl_cr2src_t *s, int (*cancelled)(void *, unsigned), void *ctx) {
    uint32_t strip = 0;
    inv_init();
    sl_status_t st = find_ifd2(pf, fd, p->row, &strip);
    if (st != SL_OK) return st;
    memset(p->acc, 0, sizeof p->acc);
    unsigned band = 0, rows = 0;
    for (unsigned y = 0; y < Q8_IFD2_H; ++y) {
        if (cancelled && cancelled(ctx, y)) return SL_ERR_BUSY;
        st = read_exact(pf, fd, strip + (uint64_t)y * sizeof p->row, p->row, sizeof p->row);
        if (st != SL_OK) return st;
        unsigned ty = y * Q8_PV_H / Q8_IFD2_H;
        if (ty != band) { flush_band(p, band, rows, s); band = ty; rows = 0; }
        for (unsigned x = 0; x < Q8_IFD2_W; ++x) {
            uint32_t *a = p->acc + (x * Q8_PV_W / Q8_IFD2_W) * 3u;
            const uint8_t *px = p->row + x * 3u;
            a[0] += g_inv[px[0]];
            a[1] += g_inv[px[1]];
            a[2] += g_inv[px[2]];
        }
        rows++;
    }
    flush_band(p, band, rows, s);
    return SL_OK;
}

static sl_profile_t g_prof, g_pv_prof;
static sl_film_t g_film, g_pv_film;

static int spatial_row(int y, const unsigned char *rgb, int width, void *user) {
    q8_preview *p = user;
    if (y < 0 || y >= (int)Q8_PV_H || width != (int)Q8_PV_W) return -1;
    memcpy(p->rgb + (size_t)y * Q8_PV_W * 3u, rgb, Q8_PV_W * 3u);
    return 0;
}

/* Stocks with halation or bloom: the develop's own film stream (pixel stage + halation +
 * bloom) over the toned preview rows; grain off, halation radius scaled 288/3504. */
static int render_spatial(q8_preview *p) {
    g_pv_prof = g_prof;
    g_pv_prof.grain_intensity = 0;
    fx_t r = (fx_t)(((int64_t)g_prof.halation_radius * (int)Q8_PV_W) / 3504);
    g_pv_prof.halation_radius = fx_from_int(r < FX_ONE ? 1 : fx_to_int(r));
    g_pv_film = g_film;
    g_pv_film.p = &g_pv_prof;
    if (sl_film_stream_footprint((int)Q8_PV_W, (int)Q8_PV_H, &g_pv_film) > sizeof p->spatial) return -1;
    sl_film_stream_t *s = sl_film_stream_init(p->spatial, sizeof p->spatial, (int)Q8_PV_W, (int)Q8_PV_H,
                                              &g_pv_film, 0, spatial_row, p);
    if (!s) return -1;
    const uint16_t *b = p->base;
    for (unsigned y = 0; y < Q8_PV_H; ++y) {
        for (unsigned k = 0; k < Q8_PV_W * 3u; ++k) p->enc[k] = q8_look_lut[k % 3u][q8_job_encode(*b++)];
        if (sl_film_stream_push(s, (int)y, p->enc, (int)Q8_PV_W) != 0) return -1;
    }
    return sl_film_stream_finish(s) ? -1 : 0;
}

static void render_pixels(q8_preview *p) {
    const uint16_t *b = p->base;
    uint8_t *d = p->rgb;
    for (unsigned i = 0; i < Q8_PV_W * Q8_PV_H; ++i, b += 3, d += 3) {
        /* Exactly the full develop's per-pixel path: base+stock tone encode (render.c),
         * then the stock's look curves (develop.c), then film.c's stream stage: sRGB8 -> linear -> sl_film_pixel -> sRGB8. */
        fx_t r = sl_srgb8_to_linear(q8_look_lut[0][q8_job_encode(b[0])]);
        fx_t g = sl_srgb8_to_linear(q8_look_lut[1][q8_job_encode(b[1])]);
        fx_t bl = sl_srgb8_to_linear(q8_look_lut[2][q8_job_encode(b[2])]);
        sl_film_pixel(&g_film, &r, &g, &bl);
        d[0] = sl_linear_to_srgb8(r);
        d[1] = sl_linear_to_srgb8(g);
        d[2] = sl_linear_to_srgb8(bl);
    }
}

int q8_preview_render_cube(q8_preview *p, const uint8_t o[9], unsigned bend, const sl_lut3d_rows *cube) {
    if (q8_build_film(&g_prof, &g_film, o) != 0) return -1;
    q8_encode_mode(Q8_ENC_JOB);
    if (cube) {
        for (unsigned i = 0; i < sizeof p->rgb; ++i) p->rgb[i] = q8_job_encode(p->base[i]);
        sl_lut3d_apply_row(cube, p->rgb, Q8_PV_W * Q8_PV_H);
    } else if ((g_prof.halation_intensity <= 0 && g_prof.bloom <= 0) || render_spatial(p) != 0)
        render_pixels(p);
    if (bend) {
        for (unsigned y = 0; y < Q8_PV_H; ++y) {
            uint8_t *row = p->rgb + y * Q8_PV_W * 3u;
            q8_bend_row(p->enc, row, Q8_PV_W, Q8_PV_H, y, bend);
            memcpy(row, p->enc, sizeof p->enc);
        }
    }
    return 0;
}

int q8_preview_render(q8_preview *p, const uint8_t o[9], unsigned bend) {
    return q8_preview_render_cube(p, o, bend, NULL);
}

/* ---- 14-colour median cut over the 5:5:5 histogram, two k-means passes, diffused map ---- */

typedef struct { uint8_t lo[3], hi[3]; uint32_t n; } box_t;

#define Q8_HOT static inline __attribute__((always_inline)) /* per-pixel helpers: no calls */
Q8_HOT unsigned key555(const uint8_t *c) { return (unsigned)(c[0] >> 3) << 10 | (unsigned)(c[1] >> 3) << 5 | (c[2] >> 3); }

static void box_shrink(const q8_quant_work *p, box_t *b) {
    uint8_t lo[3] = {31, 31, 31}, hi[3] = {0, 0, 0};
    uint32_t n = 0;
    for (unsigned r = b->lo[0]; r <= b->hi[0]; ++r)
        for (unsigned g = b->lo[1]; g <= b->hi[1]; ++g)
            for (unsigned bl = b->lo[2]; bl <= b->hi[2]; ++bl) {
                uint32_t c = p->hist[r << 10 | g << 5 | bl];
                if (!c) continue;
                n += c;
                if (r < lo[0]) lo[0] = (uint8_t)r;
                if (r > hi[0]) hi[0] = (uint8_t)r;
                if (g < lo[1]) lo[1] = (uint8_t)g;
                if (g > hi[1]) hi[1] = (uint8_t)g;
                if (bl < lo[2]) lo[2] = (uint8_t)bl;
                if (bl > hi[2]) hi[2] = (uint8_t)bl;
            }
    b->n = n;
    if (n) { memcpy(b->lo, lo, 3); memcpy(b->hi, hi, 3); }
}

static int box_split(const q8_quant_work *p, box_t *b, box_t *out) {
    unsigned ax = 0, span = 0;
    for (unsigned k = 0; k < 3u; ++k) {
        unsigned s = (unsigned)(b->hi[k] - b->lo[k]) * (k == 1 ? 3u : 2u); /* weight green */
        if (s > span) { span = s; ax = k; }
    }
    if (b->hi[ax] == b->lo[ax]) return 0;
    uint32_t half = b->n / 2u, run = 0;
    unsigned cut = b->lo[ax];
    for (unsigned v = b->lo[ax]; v < b->hi[ax]; ++v) {
        box_t slab = *b;
        slab.lo[ax] = slab.hi[ax] = (uint8_t)v;
        box_shrink(p, &slab);
        run += slab.n;
        cut = v;
        if (run >= half) break;
    }
    *out = *b;
    b->hi[ax] = (uint8_t)cut;
    out->lo[ax] = (uint8_t)(cut + 1u);
    box_shrink(p, b);
    box_shrink(p, out);
    return b->n && out->n;
}

Q8_HOT unsigned dist3(const uint8_t *a, int r, int g, int b) {
    int dr = a[0] - r, dg = a[1] - g, db = a[2] - b;
    return (unsigned)(2 * dr * dr + 4 * dg * dg + 3 * db * db);
}

static unsigned nearest(const q8_quant_work *p, int r, int g, int b) {
    unsigned best = 0, bd = ~0u;
    for (unsigned i = 0; i < 16u; ++i) {
        unsigned d = dist3(p->pal[i], r, g, b);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

/* Error diffusion over the panel's 576x170 nibble grid (two nibbles per preview pixel).
 * Serpentine Floyd-Steinberg (7 | 3 5 1)/16 in sRGB code units. The carried error is
 * clamped to +-ED_CLAMP per channel, and a pick more than ED_GUARD (dist3 units: 20 codes
 * on every channel) further from the pixel than the pixel's own nearest entry is replaced
 * by that entry; both stop isolated off-colour dots on flat areas with a 14-colour palette.
 * Measured on EOS 30D CR2s against the 4x4 ordered dither it replaces: RESEARCH.md 4al. */
enum { ED_W = Q8_PV_W * 2u };
#ifndef Q8_MUTANT_ED_UNGUARDED
enum { ED_CLAMP = 16, ED_GUARD = 9 * 20 * 20 };
#else /* negative control: plain diffusion, no carry clamp and a guard beyond any dist3 */
enum { ED_CLAMP = 2048, ED_GUARD = 9 * 255 * 255 };
#endif

#ifndef Q8_MUTANT_BAYER_DITHER
/* Error entering a nibble (1/16 units: the row above plus 7/16 from the left), clamped. */
Q8_HOT int ed_in(int acc) {
    int e = (acc + 8) >> 4;
    return e < -ED_CLAMP ? -ED_CLAMP : e > ED_CLAMP ? ED_CLAMP : e;
}

Q8_HOT uint8_t ed_code(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void dither_rows(q8_quant_work *p, const uint8_t *rgb, uint8_t *packed) {
    memset(p->err[0], 0, sizeof p->err[0]);
    for (unsigned y = 0; y < Q8_PV_H; ++y) {
        /* cur: what the row above left for this row; nxt: written once per cell for the row
         * below. The 7/16 carry and the two still-open cells below stay in registers. */
        const int16_t (*cur)[3] = (const int16_t (*)[3])p->err[y & 1u] + 1;
        int16_t (*nxt)[3] = p->err[(y & 1u) ^ 1u] + 1;
        const uint8_t *src = rgb + y * Q8_PV_W * 3u;
        uint8_t *out = packed + y * Q8_PV_W; /* each byte is stored once, final */
        int dir = (y & 1u) ? -1 : 1, x = dir > 0 ? 0 : (int)ED_W - 1;
        int cr = 0, cg = 0, cb = 0, ar = 0, ag = 0, ab = 0, br = 0, bg = 0, bb = 0;
        for (unsigned px = 0; px < Q8_PV_W; ++px) {     /* one preview pixel = two nibbles */
            const uint8_t *c = src + (unsigned)(x >> 1) * 3u;
            unsigned q0 = p->lut[key555(c)], nib[2];
            unsigned far = dist3(p->pal[q0], c[0], c[1], c[2]) + ED_GUARD; /* guard bound */
            for (unsigned h = 0; h < 2u; ++h, x += dir) {
                int wr = c[0] + ed_in(cur[x][0] + cr), wg = c[1] + ed_in(cur[x][1] + cg),
                    wb = c[2] + ed_in(cur[x][2] + cb);
                uint8_t d[3] = {ed_code(wr), ed_code(wg), ed_code(wb)};
                unsigned q = p->lut[key555(d)];
                if (q != q0 && dist3(p->pal[q], c[0], c[1], c[2]) > far) q = q0;
                nib[x & 1] = q;
                int er = wr - p->pal[q][0], eg = wg - p->pal[q][1], eb = wb - p->pal[q][2];
                cr = 7 * er; cg = 7 * eg; cb = 7 * eb;
                nxt[x - dir][0] = (int16_t)(ar + 3 * er);   /* cell behind: now complete */
                nxt[x - dir][1] = (int16_t)(ag + 3 * eg);
                nxt[x - dir][2] = (int16_t)(ab + 3 * eb);
                ar = br + 5 * er; ag = bg + 5 * eg; ab = bb + 5 * eb; /* cell below */
                br = er; bg = eg; bb = eb;                  /* cell ahead */
            }
            out[(unsigned)(x - dir) >> 1] = (uint8_t)(nib[0] << 4 | nib[1]);
        }
        x -= dir; /* the last nibble: its cell below closes; the one ahead is the pad */
        nxt[x][0] = (int16_t)ar; nxt[x][1] = (int16_t)ag; nxt[x][2] = (int16_t)ab;
    }
}

#else /* negative control (tools/q8_preview_quality.py): the Q8.3b 4x4 ordered dither */
static void dither_rows(q8_quant_work *p, const uint8_t *rgb, uint8_t *packed) {
    static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    for (unsigned y = 0; y < Q8_PV_H; ++y)
        for (unsigned x = 0; x < Q8_PV_W; ++x) {
            const uint8_t *c = rgb + (y * Q8_PV_W + x) * 3u;
            unsigned nib[2];
            for (unsigned h = 0; h < 2u; ++h) {
                int t = (int)BAYER[y & 3u][(2u * x + h) & 3u] * 2 - 15;
                uint8_t d[3];
                for (unsigned k = 0; k < 3u; ++k) {
                    int v = c[k] + t;
                    d[k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
                }
                nib[h] = p->lut[key555(d)];
            }
            packed[y * Q8_PV_W + x] = (uint8_t)(nib[0] << 4 | nib[1]);
        }
}
#endif

void q8_quantize(q8_quant_work *p, const uint8_t *rgb, uint8_t *packed, uint8_t yuv[64], uint8_t flag) {
    const unsigned npx = Q8_PV_W * Q8_PV_H;
    memset(p->hist, 0, sizeof p->hist);
    for (unsigned i = 0; i < npx; ++i) {
        uint16_t *h = &p->hist[key555(rgb + i * 3u)];
        if (*h != 0xFFFFu) ++*h;
    }
    box_t boxes[14];
    unsigned nb = 1;
    boxes[0].lo[0] = boxes[0].lo[1] = boxes[0].lo[2] = 0;
    boxes[0].hi[0] = boxes[0].hi[1] = boxes[0].hi[2] = 31;
    box_shrink(p, &boxes[0]);
    while (nb < 14u) {
        unsigned pick = 14u;
        uint64_t score = 0;
        for (unsigned i = 0; i < nb; ++i) {
            unsigned vol = (unsigned)(boxes[i].hi[0] - boxes[i].lo[0]) + (boxes[i].hi[1] - boxes[i].lo[1]) +
                           (boxes[i].hi[2] - boxes[i].lo[2]);
            uint64_t s = (uint64_t)boxes[i].n * vol;
            if (s > score) { score = s; pick = i; }
        }
        if (pick == 14u || !box_split(p, &boxes[pick], &boxes[nb])) break;
        ++nb;
    }
    memset(p->pal, 0, sizeof p->pal);
    p->pal[1][0] = p->pal[1][1] = p->pal[1][2] = 255;
    for (unsigned iter = 0; iter < 3u; ++iter) {
        uint32_t sum[14][4];
        memset(sum, 0, sizeof sum);
        for (unsigned k = 0; k < 32768u; ++k) {
            uint32_t c = p->hist[k];
            if (!c) continue;
            unsigned r = k >> 10, g = (k >> 5) & 31u, b = k & 31u, i;
            if (iter == 0) {
                for (i = 0; i < nb; ++i)
                    if (r >= boxes[i].lo[0] && r <= boxes[i].hi[0] && g >= boxes[i].lo[1] &&
                        g <= boxes[i].hi[1] && b >= boxes[i].lo[2] && b <= boxes[i].hi[2]) break;
                if (i == nb) continue;
            } else {
                i = nearest(p, (int)(r * 8u + 4u), (int)(g * 8u + 4u), (int)(b * 8u + 4u));
                if (i < 2u) continue;
                i -= 2u;
            }
            sum[i][0] += c * (r * 8u + 4u);
            sum[i][1] += c * (g * 8u + 4u);
            sum[i][2] += c * (b * 8u + 4u);
            sum[i][3] += c;
        }
        for (unsigned i = 0; i < 14u; ++i) {
            if (!sum[i][3]) { if (iter == 0) { p->pal[2 + i][0] = p->pal[2 + i][1] = p->pal[2 + i][2] = 128; } continue; }
            for (unsigned k = 0; k < 3u; ++k)
                p->pal[2 + i][k] = (uint8_t)((sum[i][k] + sum[i][3] / 2u) / sum[i][3]);
        }
    }
    for (unsigned k = 0; k < 32768u; ++k)
        p->lut[k] = (uint8_t)nearest(p, (int)((k >> 10) * 8u + 4u), (int)(((k >> 5) & 31u) * 8u + 4u),
                                     (int)((k & 31u) * 8u + 4u));
    dither_rows(p, rgb, packed);
    for (unsigned i = 0; i < 16u; ++i) {
        int r = p->pal[i][0], g = p->pal[i][1], b = p->pal[i][2];
        int Y = (299 * r + 587 * g + 114 * b + 500) / 1000;
        int U = 128 + ((b - Y) * 564 + (b >= Y ? 500 : -500)) / 1000;
        int V = 128 + ((r - Y) * 713 + (r >= Y ? 500 : -500)) / 1000;
        yuv[i * 4u + 0] = flag;
        yuv[i * 4u + 1] = (uint8_t)(Y < 0 ? 0 : Y > 255 ? 255 : Y);
        yuv[i * 4u + 2] = (uint8_t)(U < 0 ? 0 : U > 255 ? 255 : U);
        yuv[i * 4u + 3] = (uint8_t)(V < 0 ? 0 : V > 255 ? 255 : V);
    }
}

void q8_preview_quantize(q8_preview *p, uint8_t *packed, uint8_t yuv[64], uint8_t flag) {
    q8_quantize(&p->quant, p->rgb, packed, yuv, flag);
}
