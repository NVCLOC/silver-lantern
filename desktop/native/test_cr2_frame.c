/* test_cr2_frame.c - slice-correct CR2 frame tests (host). GPLv2.
 *
 *   make test_cr2_frame && ./test_cr2_frame
 *   SL_TEST_CR2_DIR=/path/to/cr2s ./test_cr2_frame   genuine files vs dcraw
 *
 * Synthetic: slice-table validation, the stream->sensor mapping is a bijection
 * and differs from raster order (negative control), CFA-aligned crops.
 * Genuine (needs dcraw on PATH): every CR2 in SL_TEST_CR2_DIR decoded by
 * sl_cr2f_load(full_frame) equals `dcraw -E -4 -t 0` sample for sample, while
 * the frozen decoder's raster stream does not (negative control); the
 * metadata active-area crop, black re-reference and defect repair behave as
 * documented. */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cr2_frame.h"

static int g_pass, g_fail;
#define CHECK(c, msg) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, msg); } } while (0)

static void test_slices(void) {
    int a[3] = {1, 4, 4}, b[3] = {2, 3, 2}, u[3] = {0, 0, 0}, bad[3] = {1, 4, 3}, neg[3] = {-1, 4, 4};
    CHECK(sl_cr2f_slice_count(a, 8) == 2, "[1,4,4] on width 8 is two slices");
    CHECK(sl_cr2f_slice_count(b, 8) == 3, "[2,3,2] on width 8 is three slices");
    CHECK(sl_cr2f_slice_count(u, 8) == 1, "[0,0,0] is unsliced");
    CHECK(sl_cr2f_slice_count(bad, 8) == -1, "inconsistent table refused");
    CHECK(sl_cr2f_slice_count(neg, 8) == -1, "negative count refused");
    CHECK(sl_cr2f_slice_count(a, 0) == -1, "zero width refused");
}

static int mapping_ok(const int sl[3], int w, int h, int *differs_from_raster) {
    char *seen = (char *)calloc((size_t)w * h, 1);
    size_t k;
    int ok = 1;
    *differs_from_raster = 0;
    for (k = 0; k < (size_t)w * h; k++) {
        int x, y;
        sl_cr2f_stream_pos(sl, w, h, k, &x, &y);
        if (x < 0 || y < 0 || x >= w || y >= h || seen[(size_t)y * w + x]) { ok = 0; break; }
        seen[(size_t)y * w + x] = 1;
        if ((size_t)y * w + x != k) *differs_from_raster = 1;
    }
    free(seen);
    return ok;
}

static void test_mapping(void) {
    int a[3] = {1, 4, 4}, b[3] = {2, 3, 2}, u[3] = {0, 0, 0}, d, x, y;
    CHECK(mapping_ok(a, 8, 3, &d) && d, "[1,4,4] is a bijection and not raster");
    CHECK(mapping_ok(b, 8, 5, &d) && d, "[2,3,2] is a bijection and not raster");
    CHECK(mapping_ok(u, 8, 3, &d) && !d, "unsliced is raster");
    /* the second row of the stream is still the first slice */
    sl_cr2f_stream_pos(a, 8, 3, 4, &x, &y);
    CHECK(x == 0 && y == 1, "stream sample 4 is (0,1) in [1,4,4]");
    sl_cr2f_stream_pos(a, 8, 3, 12, &x, &y);
    CHECK(x == 4 && y == 0, "stream sample 12 starts the last slice at (4,0)");
}

static void test_crop(void) {
    int x, y, w, h;
    CHECK(sl_cr2f_align_crop(3596, 2360, 84, 19, 3504, 2336, &x, &y, &w, &h) == 0 &&
          x == 84 && y == 20 && w == 3504 && h == 2334, "30D active area aligned to the CFA");
    CHECK(sl_cr2f_align_crop(10, 10, 1, 1, 3, 3, &x, &y, &w, &h) == 0 &&
          x == 2 && y == 2 && w == 2 && h == 2, "odd crop rounds inward");
    CHECK(sl_cr2f_align_crop(10, 10, 9, 9, 4, 4, &x, &y, &w, &h) == -1, "empty crop refused");
    CHECK(sl_cr2f_align_crop(10, 10, -4, -4, 100, 100, &x, &y, &w, &h) == 0 &&
          x == 0 && y == 0 && w == 10 && h == 10, "crop clamped to the frame");
}

/* dcraw -E -4 -t 0 -c: binary PGM, 16-bit big-endian. */
static uint16_t *dcraw_frame(const char *path, int *w, int *h) {
    char cmd[2048];
    FILE *p;
    int maxv;
    uint16_t *px = NULL;
    size_t n, i;
    unsigned char *b;
    snprintf(cmd, sizeof cmd, "dcraw -E -4 -t 0 -c '%s' 2>/dev/null", path);
    p = popen(cmd, "r");
    if (!p) return NULL;
    if (fscanf(p, "P5 %d %d %d", w, h, &maxv) != 3 || fgetc(p) == EOF || maxv != 65535) {
        pclose(p);
        return NULL;
    }
    n = (size_t)*w * (size_t)*h;
    b = (unsigned char *)malloc(n * 2u);
    px = (uint16_t *)malloc(n * sizeof(uint16_t));
    if (!b || !px || fread(b, 2, n, p) != n) { free(b); free(px); pclose(p); return NULL; }
    pclose(p);
    for (i = 0; i < n; i++) px[i] = (uint16_t)(b[2 * i] << 8 | b[2 * i + 1]);
    free(b);
    return px;
}

typedef struct { uint16_t *dst; int w; } raster_ctx;
static int raster_row(int row, const uint16_t *px, int width, void *user) {
    raster_ctx *r = (raster_ctx *)user;
    if (width != r->w) return -1;
    memcpy(r->dst + (size_t)row * width, px, (size_t)width * sizeof(uint16_t));
    return 0;
}

typedef struct { const sl_cr2f_t *f; int rows, bad; } stream_ctx;
static int stream_row(int row, const uint16_t *px, int width, void *user) {
    stream_ctx *s = (stream_ctx *)user;
    if (width != s->f->width || memcmp(px, sl_cr2f_row(s->f, row), (size_t)width * 2u)) s->bad = 1;
    s->rows++;
    return 0;
}

static void test_genuine(const char *path) {
    sl_cr2f_calib_t full;
    sl_cr2f_t f, c, g;
    int dw = 0, dh = 0, i;
    uint16_t *ref, *raster;
    raster_ctx rc;
    stream_ctx sc;
    size_t n, k, mism = 0;
    char err[200];

    memset(&full, 0, sizeof full);
    full.full_frame = 1;
    printf("genuine %s\n", path);
    if (sl_cr2f_load(path, &full, &f, err, sizeof err) != 0) { CHECK(0, err); return; }
    CHECK(f.sliced, "the 30D file is sliced");
    ref = dcraw_frame(path, &dw, &dh);
    if (!ref) { printf("  dcraw unavailable: genuine comparison skipped\n"); sl_cr2f_free(&f); return; }
    CHECK(dw == f.stored_w && dh == f.stored_h, "dcraw and the loader agree on the stored frame");
    n = (size_t)dw * (size_t)dh;
    if (dw == f.stored_w && dh == f.stored_h)
        for (k = 0; k < n; k++) mism += ref[k] != f.raw[k];
    printf("  %dx%d, %zu samples differ from dcraw\n", dw, dh, mism);
    CHECK(mism == 0, "slice-correct frame equals dcraw -E -4 -t 0 byte for byte");

    /* Negative control: the frozen decoder's raster stream is not the sensor frame. */
    raster = (uint16_t *)malloc(n * sizeof(uint16_t));
    rc.dst = raster; rc.w = f.stored_w;
    mism = 0;
    if (raster && sl_cr2_decode_raw_stream(path, raster_row, &rc) == 0)
        for (k = 0; k < n; k++) mism += ref[k] != raster[k];
    printf("  frozen raster stream: %zu samples differ from dcraw\n", mism);
    /* any difference fails the control; a mostly clipped frame differs less */
    CHECK(raster && mism > 0, "negative control: raster placement is wrong for 30D files");
    free(raster);

    /* Default geometry is the CFA-aligned SensorInfo active area. */
    if (sl_cr2f_load(path, NULL, &c, err, sizeof err) == 0) {
        CHECK(c.width == 3504 && c.height == 2334 && c.x0 == 84 && c.y0 == 20,
              "default crop is the aligned 30D active area");
        CHECK(sl_cr2f_row(&c, 0)[0] == f.raw[(size_t)20 * f.stored_w + 84],
              "cropped row 0 starts at the active-area origin");
        sc.f = &c; sc.rows = 0; sc.bad = 0;
        CHECK(sl_cr2f_stream(path, NULL, stream_row, &sc) == 0 && sc.rows == c.height && !sc.bad,
              "sl_cr2f_stream emits the cropped sensor rows");
        sl_cr2f_free(&c);
    } else CHECK(0, err);

    /* Black re-reference: cal maps to the engine black, white stays white. */
    {
        sl_cr2f_calib_t cb = full;
        cb.black = 130;
        if (sl_cr2f_load(path, &cb, &g, err, sizeof err) == 0) {
            int okb = 1, okw = 1, seen_b = 0, seen_w = 0;
            for (k = 0; k < n; k++) {
                if (f.raw[k] == 130) { seen_b = 1; okb &= g.raw[k] == g.black; }
                if (f.raw[k] == 4095) { seen_w = 1; okw &= g.raw[k] == 4095; }
            }
            CHECK(seen_b && okb, "calibrated black maps onto the engine black");
            CHECK(!seen_w || okw, "white stays white under black re-reference");
            sl_cr2f_free(&g);
        } else CHECK(0, err);
        cb.black = 5000;
        CHECK(sl_cr2f_load(path, &cb, &g, err, sizeof err) != 0, "black above white refused");
    }

    /* Defect repair: mean of the four same-colour neighbours. */
    {
        int d[4] = {200, 300, 202, 300};   /* two adjacent same-colour defects */
        sl_cr2f_calib_t cd = full;
        cd.defects = d; cd.ndefects = 2;
        if (sl_cr2f_load(path, &cd, &g, err, sizeof err) == 0) {
            int W = f.stored_w;
            int want = (f.raw[300 * W + 198] + f.raw[298 * W + 200] + f.raw[302 * W + 200] + 1) / 3;
            CHECK(g.defects_repaired == 2, "both defects repaired");
            CHECK(g.raw[300 * W + 200] == want, "repair skips the neighbouring defect");
            for (i = 0, mism = 0; i < (int)n; i++)
                if (i != 300 * W + 200 && i != 300 * W + 202) mism += g.raw[i] != f.raw[i];
            CHECK(mism == 0, "repair touches only the listed samples");
            sl_cr2f_free(&g);
        } else CHECK(0, err);
    }
    free(ref);
    sl_cr2f_free(&f);
}

int main(void) {
    const char *dir = getenv("SL_TEST_CR2_DIR");
    test_slices();
    test_mapping();
    test_crop();
    if (dir) {
        DIR *d = opendir(dir);
        struct dirent *e;
        int files = 0;
        while (d && (e = readdir(d)) != NULL) {
            size_t L = strlen(e->d_name);
            char path[1024];
            if (L < 4 || (strcmp(e->d_name + L - 4, ".CR2") && strcmp(e->d_name + L - 4, ".cr2"))) continue;
            snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
            test_genuine(path);
            files++;
        }
        if (d) closedir(d);
        CHECK(files > 0, "SL_TEST_CR2_DIR holds CR2 files");
    } else {
        printf("SL_TEST_CR2_DIR not set: genuine comparison skipped\n");
    }
    printf("== %d passed, %d failed ==\n", g_pass, g_fail);
    printf("NOTE: [HOST] evidence only; not EOS 30D camera evidence.\n");
    return g_fail ? 1 : 0;
}
