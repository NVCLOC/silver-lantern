/* hidpi_dev.c - see hidpi_dev.h. GPLv2. Part of Silver Lantern. */
#include "hidpi_dev.h"

#include <math.h>
#include <string.h>

#include "raw_dev.h"

static uint16_t s_srgb16[65536];
static int s_srgb16_ready = 0;

static double srgb_encode(double c) {
    return (c <= 0.0031308) ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

static void srgb16_build(void) {
    int i;
    if (s_srgb16_ready) return;
    for (i = 0; i < 65536; i++) {
        double enc = srgb_encode((double)i / 65535.0);
        long v = (long)(enc * 65535.0 + 0.5);
        if (v < 0) v = 0;
        if (v > 65535) v = 65535;
        s_srgb16[i] = (uint16_t)v;
    }
    s_srgb16_ready = 1;
}

void sl_hidpi_dev_init(sl_hidpi_dev_t *d, const sl_cr2_meta_t *m) {
    sl_raw_dev_opts_t o;
    if (!d || !m) return;
    memset(d, 0, sizeof *d);
    sl_raw_dev_defaults(&o, m);
    sl_raw_levels(m, &d->black, &d->white);
    d->wb_r = o.wb_r;
    d->wb_g = o.wb_g;
    d->wb_b = o.wb_b;
    d->ccm = o.ccm;
    d->width = m->width * (m->ljpeg.components > 0 ? m->ljpeg.components : 1);
    d->height = m->height;
}

/* Identical to the engine's raw_to_linear(). */
static fx_t raw_to_linear(int v, int black, int white) {
    int range;
    if (v < black) v = black;
    if (v > white) v = white;
    range = white - black;
    if (range <= 0) range = 1;
    return sl_lin16_to_fx((uint16_t)(v - black), (uint16_t)range);
}

uint16_t sl_hidpi_fx_to_linear16(fx_t v) {
    int64_t n;
    if (v <= 0) return 0;
    if (v >= FX_ONE) return 65535;
    n = ((int64_t)v * 65535 + (FX_ONE / 2)) >> FX_SHIFT;
    return (uint16_t)iclamp((int32_t)n, 0, 65535);
}

uint16_t sl_hidpi_linear16_to_srgb16(uint16_t linear16) {
    srgb16_build();
    return s_srgb16[linear16];
}

uint16_t sl_hidpi_fx_to_srgb16(fx_t v) {
    return sl_hidpi_linear16_to_srgb16(sl_hidpi_fx_to_linear16(v));
}

void sl_hidpi_demosaic_row(const uint16_t *prev, const uint16_t *curr, const uint16_t *next,
                           int y, const sl_hidpi_dev_t *d, fx_t *out) {
    int x, width;
    if (!prev || !curr || !next || !d || !out || d->width <= 0) return;
    width = d->width;
    for (x = 0; x < width; x++) {
        int is_even_row = (y % 2 == 0);
        int is_even_col = (x % 2 == 0);
        int xl = x > 0 ? x - 1 : 0;
        int xr = x < width - 1 ? x + 1 : width - 1;
        int rv, gv, bv;
        if (is_even_row && is_even_col) {                       /* R */
            rv = curr[x];
            gv = ((curr[xl] + curr[xr]) / 2 + (prev[x] + next[x]) / 2) / 2;
            bv = (prev[xl] + prev[xr] + next[xl] + next[xr]) / 4;
        } else if (is_even_row && !is_even_col) {               /* G on a red row */
            gv = curr[x];
            rv = (curr[xl] + curr[xr]) / 2;
            bv = (prev[x] + next[x]) / 2;
        } else if (!is_even_row && is_even_col) {               /* G on a blue row */
            gv = curr[x];
            bv = (curr[xl] + curr[xr]) / 2;
            rv = (prev[x] + next[x]) / 2;
        } else {                                                /* B */
            bv = curr[x];
            gv = ((curr[xl] + curr[xr]) / 2 + (prev[x] + next[x]) / 2) / 2;
            rv = (prev[xl] + prev[xr] + next[xl] + next[xr]) / 4;
        }
        out[x * 3 + 0] = raw_to_linear(rv, d->black, d->white);
        out[x * 3 + 1] = raw_to_linear(gv, d->black, d->white);
        out[x * 3 + 2] = raw_to_linear(bv, d->black, d->white);
    }
}

void sl_hidpi_render_row(const sl_hidpi_dev_t *d, const fx_t *linear, int width,
                         uint16_t *out, int srgb) {
    int i;
    if (!d || !linear || !out || width <= 0) return;
    if (!srgb) {
        for (i = 0; i < 3 * width; i++) out[i] = sl_hidpi_fx_to_linear16(linear[i]);
        return;
    }
    for (i = 0; i < width; i++) {
        fx_t r = linear[i * 3 + 0];
        fx_t g = linear[i * 3 + 1];
        fx_t b = linear[i * 3 + 2];
        sl_wb_apply(d->wb_r, d->wb_g, d->wb_b, &r, &g, &b);
        sl_ccm_apply(&d->ccm, &r, &g, &b);
        out[i * 3 + 0] = sl_hidpi_fx_to_srgb16(r);
        out[i * 3 + 1] = sl_hidpi_fx_to_srgb16(g);
        out[i * 3 + 2] = sl_hidpi_fx_to_srgb16(b);
    }
}
