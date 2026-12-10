/* cr2_frame.c - see cr2_frame.h. GPLv2. Part of Silver Lantern. */
#include "cr2_frame.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


static int frame_fail(char *err, size_t cap, const char *msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
    return -1;
}

int sl_cr2f_slice_count(const int slices[3], int width) {
    if (!slices || width <= 0) return -1;
    if (slices[0] == 0 && slices[1] == 0 && slices[2] == 0) return 1;
    if (slices[0] < 0 || slices[2] <= 0 || (slices[0] > 0 && slices[1] <= 0)) return -1;
    if ((long long)slices[0] * slices[1] + slices[2] != (long long)width) return -1;
    return slices[0] + 1;
}

void sl_cr2f_stream_pos(const int slices[3], int width, int height, size_t k,
                        int *x, int *y) {
    size_t first = (size_t)slices[1] * (size_t)height;   /* samples per full slice */
    size_t s;
    if (slices[0] == 0 && slices[2] == 0) {               /* unsliced: raster */
        *y = (int)(k / (size_t)width);
        *x = (int)(k % (size_t)width);
        return;
    }
    s = slices[0] > 0 ? k / first : 0;
    if ((int)s < slices[0]) {
        size_t r = k - s * first;
        *y = (int)(r / (size_t)slices[1]);
        *x = (int)(s * (size_t)slices[1] + r % (size_t)slices[1]);
    } else {
        size_t r = k - (size_t)slices[0] * first;
        *y = (int)(r / (size_t)slices[2]);
        *x = slices[0] * slices[1] + (int)(r % (size_t)slices[2]);
    }
}

int sl_cr2f_align_crop(int stored_w, int stored_h, int x, int y, int w, int h,
                       int *ox, int *oy, int *ow, int *oh) {
    int x1, y1;
    if (w <= 0 || h <= 0) return -1;
    if (x > INT_MAX - w || y > INT_MAX - h) return -1;   /* x+w / y+h must not wrap */
    x1 = x + w;
    y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > stored_w) x1 = stored_w;
    if (y1 > stored_h) y1 = stored_h;
    x = (x + 1) & ~1;
    y = (y + 1) & ~1;
    x1 &= ~1;
    y1 &= ~1;
    if (x1 - x < 2 || y1 - y < 2) return -1;
    *ox = x; *oy = y; *ow = x1 - x; *oh = y1 - y;
    return 0;
}

typedef struct {
    sl_cr2f_t *f;
    int slices[3];
    size_t k;
} place_ctx;

/* The decoder emits the stream as rows of `width` samples; each sample goes to
 * its sensor position. Unsliced files place row by row. */
static int place_row(int row, const uint16_t *px, int width, void *user) {
    place_ctx *c = (place_ctx *)user;
    sl_cr2f_t *f = c->f;
    size_t total = (size_t)f->stored_w * (size_t)f->stored_h;
    int i;
    (void)row;
    if (width != f->stored_w || c->k + (size_t)width > total) return -1;
    if (!f->sliced) {
        memcpy(f->raw + c->k, px, (size_t)width * sizeof(uint16_t));
        c->k += (size_t)width;
        return 0;
    }
    for (i = 0; i < width; i++) {
        int x, y;
        sl_cr2f_stream_pos(c->slices, f->stored_w, f->stored_h, c->k++, &x, &y);
        f->raw[(size_t)y * (size_t)f->stored_w + (size_t)x] = px[i];
    }
    return 0;
}

/* Replace each listed defect by the mean of its same-colour neighbours two
 * samples away (the RGGB period), ignoring neighbours that are defects too. */
static int repair_defects(sl_cr2f_t *f, const int *xy, int n) {
    static const int off[4][2] = {{-2, 0}, {2, 0}, {0, -2}, {0, 2}};
    int i, j, k, repaired = 0;
    for (i = 0; i < n; i++) {
        int x = xy[2 * i], y = xy[2 * i + 1], sum = 0, cnt = 0;
        if (x < 0 || y < 0 || x >= f->stored_w || y >= f->stored_h) continue;
        for (j = 0; j < 4; j++) {
            int nx = x + off[j][0], ny = y + off[j][1], bad = 0;
            if (nx < 0 || ny < 0 || nx >= f->stored_w || ny >= f->stored_h) continue;
            for (k = 0; k < n && !bad; k++) bad = xy[2 * k] == nx && xy[2 * k + 1] == ny;
            if (bad) continue;
            sum += f->raw[(size_t)ny * (size_t)f->stored_w + (size_t)nx];
            cnt++;
        }
        if (!cnt) continue;
        f->raw[(size_t)y * (size_t)f->stored_w + (size_t)x] = (uint16_t)((sum + cnt / 2) / cnt);
        repaired++;
    }
    return repaired;
}

static int frame_geometry(const sl_cr2_meta_t *m, const sl_cr2f_calib_t *cal,
                          int *sw, int *sh, int *x0, int *y0, int *w, int *h) {
    int comp = m->ljpeg.components > 0 ? m->ljpeg.components : 1;
    *sw = m->width * comp;
    *sh = m->height;
    if (*sw <= 0 || *sh <= 0) return -1;
    *x0 = 0; *y0 = 0; *w = *sw; *h = *sh;
    if (cal && cal->full_frame) return 0;
    if (cal && cal->crop_w > 0)
        return sl_cr2f_align_crop(*sw, *sh, cal->crop_x, cal->crop_y, cal->crop_w,
                                  cal->crop_h, x0, y0, w, h);
    if (m->crop_w > 0 && m->crop_h > 0)        /* SensorInfo active area */
        return sl_cr2f_align_crop(*sw, *sh, m->crop_l, m->crop_t, m->crop_w,
                                  m->crop_h, x0, y0, w, h);
    return 0;
}

/* Exact re-reference of a measured black level onto the engine's: samples map
 * linearly [cal, white] -> [black, white], rounded; below cal clamps to 0. */
static void rereference_black(sl_cr2f_t *f, int cal) {
    size_t i, n = (size_t)f->stored_w * (size_t)f->stored_h;
    double k = (double)(f->white - f->black) / (double)(f->white - cal);
    for (i = 0; i < n; i++) {
        double v = f->black + ((double)f->raw[i] - cal) * k;
        f->raw[i] = (uint16_t)(v <= 0.0 ? 0 : (v >= 65535.0 ? 65535 : (int)(v + 0.5)));
    }
}

int sl_cr2f_dims(const char *path, const sl_cr2f_calib_t *cal, int *w, int *h) {
    sl_cr2_meta_t m;
    int sw, sh, x0, y0;
    if (!path || !w || !h) return -1;
    if (sl_cr2_parse_metadata(path, &m) != 0 || !m.valid) return -1;
    return frame_geometry(&m, cal, &sw, &sh, &x0, &y0, w, h);
}

int sl_cr2f_load(const char *path, const sl_cr2f_calib_t *cal, sl_cr2f_t *f,
                 char *err, size_t errcap) {
    place_ctx pc;
    int nslices;
    if (!path || !f) return frame_fail(err, errcap, "no CR2 path");
    memset(f, 0, sizeof *f);
    if (sl_cr2_parse_metadata(path, &f->meta) != 0 || !f->meta.valid)
        return frame_fail(err, errcap, "not a readable CR2 file");
    if (frame_geometry(&f->meta, cal, &f->stored_w, &f->stored_h, &f->x0, &f->y0,
                       &f->width, &f->height) != 0)
        return frame_fail(err, errcap, "CR2 dimensions or calibration crop are invalid");
    nslices = sl_cr2f_slice_count(f->meta.slices, f->stored_w);
    if (nslices < 0)
        return frame_fail(err, errcap, "CR2 slice table does not match the frame width");
    f->sliced = !(f->meta.slices[0] == 0 && f->meta.slices[1] == 0 && f->meta.slices[2] == 0);
    sl_raw_levels(&f->meta, &f->black, &f->white);
    if (cal && cal->black > 0 && cal->black >= f->white)
        return frame_fail(err, errcap, "calibration black level is above white");
    f->raw = (uint16_t *)malloc((size_t)f->stored_w * (size_t)f->stored_h * sizeof(uint16_t));
    if (!f->raw) return frame_fail(err, errcap, "out of memory for the RAW frame");
    pc.f = f;
    memcpy(pc.slices, f->meta.slices, sizeof pc.slices);
    pc.k = 0;
    if (sl_cr2_decode_raw_stream(path, place_row, &pc) != 0 ||
        pc.k != (size_t)f->stored_w * (size_t)f->stored_h) {
        sl_cr2f_free(f);
        return frame_fail(err, errcap, "CR2 RAW decode failed or the stream is incomplete");
    }
    if (cal && cal->defects && cal->ndefects > 0)
        f->defects_repaired = repair_defects(f, cal->defects, cal->ndefects);
    if (cal && cal->black > 0 && cal->black != f->black)
        rereference_black(f, cal->black);
    return 0;
}

int sl_cr2f_stream(const char *path, const sl_cr2f_calib_t *cal, sl_cr2_row_cb cb,
                   void *user) {
    sl_cr2f_t f;
    int y, rc = 0;
    if (!cb || sl_cr2f_load(path, cal, &f, NULL, 0) != 0) return -1;
    for (y = 0; y < f.height && rc == 0; y++)
        rc = cb(y, sl_cr2f_row(&f, y), f.width, user) != 0 ? -1 : 0;
    sl_cr2f_free(&f);
    return rc;
}

int sl_cr2f_develop_stream(const char *path, const sl_cr2f_calib_t *cal,
                           sl_raw_rgb_row_cb cb, void *user) {
    sl_cr2f_t f;
    sl_raw_dev_opts_t o;
    unsigned char *rgb;
    int y, rc = 0;
    if (!cb || sl_cr2f_load(path, cal, &f, NULL, 0) != 0) return -1;
    rgb = (unsigned char *)malloc((size_t)f.width * 3u);
    if (!rgb) { sl_cr2f_free(&f); return -1; }
    sl_raw_dev_defaults(&o, &f.meta);
    for (y = 0; y < f.height && rc == 0; y++) {
        const uint16_t *curr = sl_cr2f_row(&f, y);
        const uint16_t *prev = y > 0 ? sl_cr2f_row(&f, y - 1) : curr;
        const uint16_t *next = y + 1 < f.height ? sl_cr2f_row(&f, y + 1) : curr;
        sl_raw_demosaic_row(prev, curr, next, y, f.width, f.black, f.white,
                            o.wb_r, o.wb_g, o.wb_b, &o.ccm, rgb);
        rc = cb(y, rgb, f.width, user) != 0 ? -1 : 0;
    }
    free(rgb);
    sl_cr2f_free(&f);
    return rc;
}

void sl_cr2f_free(sl_cr2f_t *f) {
    if (!f) return;
    free(f->raw);
    f->raw = NULL;
}
