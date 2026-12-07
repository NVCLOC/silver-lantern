/* test_hidpi.c - host tests for the experimental 16-bit desktop export path.
 * GPLv2. Part of Silver Lantern. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hidpi_dev.h"
#include "hidpi_writer.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_failures++; \
    } \
} while (0)

static sl_hidpi_dev_t identity_dev(int width, int black, int white) {
    sl_hidpi_dev_t d;
    int i;
    memset(&d, 0, sizeof d);
    d.width = width;
    d.height = 8;
    d.black = black;
    d.white = white;
    d.wb_r = FX_ONE;
    d.wb_g = FX_ONE;
    d.wb_b = FX_ONE;
    for (i = 0; i < 9; i++) d.ccm.m[i] = (i % 4 == 0) ? FX_ONE : 0;
    return d;
}

/* A constant RAW field reconstructs to one known linear value, and the value
 * carries the full 16-bit fraction rather than an 8-bit multiple. */
static void test_constant_raw_exact(void) {
    enum { W = 8 };
    uint16_t rows[3][W];
    fx_t linear[3 * W];
    uint16_t out[3 * W];
    sl_hidpi_dev_t d = identity_dev(W, 128, 4095);
    double expected_lin;
    int x, i;

    for (i = 0; i < 3; i++)
        for (x = 0; x < W; x++) rows[i][x] = 2048;
    sl_hidpi_demosaic_row(rows[0], rows[1], rows[2], 0, &d, linear);
    sl_hidpi_render_row(&d, linear, W, out, 0);

    expected_lin = 65535.0 * (2048.0 - 128.0) / (4095.0 - 128.0);
    for (i = 0; i < 3 * W; i++)
        CHECK(fabs((double)out[i] - expected_lin) <= 1.0);
    CHECK(out[0] % 257 != 0);       /* not an expanded 8-bit sample */
}

/* The reconstruction is ordered and has far more than 256 distinct levels. */
static void test_gradient_is_16_bit(void) {
    enum { W = 256 };
    uint16_t rows[3][W];
    fx_t linear[3 * W];
    uint16_t out[3 * W];
    sl_hidpi_dev_t d = identity_dev(W, 128, 4095);
    unsigned char seen[65536];
    int x, i, distinct = 0;

    for (i = 0; i < 3; i++)
        for (x = 0; x < W; x++) rows[i][x] = (uint16_t)(200 + x * 12);
    memset(seen, 0, sizeof seen);
    for (i = 0; i < 4; i++) {
        sl_hidpi_demosaic_row(rows[0], rows[1], rows[2], i, &d, linear);
        sl_hidpi_render_row(&d, linear, W, out, 0);
        for (x = 0; x < 3 * W; x++) seen[out[x]] = 1;
    }
    for (i = 0; i < 65536; i++) distinct += seen[i] ? 1 : 0;
    CHECK(distinct > 256);
}

/* White balance and sRGB encoding are applied from Q16 linear samples. */
static void test_white_balance_and_srgb(void) {
    enum { W = 4 };
    fx_t linear[3 * W];
    uint16_t out[3 * W];
    sl_hidpi_dev_t d = identity_dev(W, 0, 65535);
    fx_t v = FX_ONE / 4;
    int i;
    d.wb_r = 2 * FX_ONE;
    d.wb_b = FX_ONE / 2;
    for (i = 0; i < W; i++) {
        linear[i * 3 + 0] = v;
        linear[i * 3 + 1] = v;
        linear[i * 3 + 2] = v;
    }
    sl_hidpi_render_row(&d, linear, W, out, 1);
    CHECK(out[0] == sl_hidpi_fx_to_srgb16(FX_ONE / 2));
    CHECK(out[1] == sl_hidpi_fx_to_srgb16(FX_ONE / 4));
    CHECK(out[2] == sl_hidpi_fx_to_srgb16(FX_ONE / 8));
}

static void test_writer_layout_and_limits(void) {
    const char *tif = "hidpi_test.tif";
    const char *dng = "hidpi_test.dng";
    sl_hidpi_meta_t m;
    sl_hidpi_writer_t *w;
    uint16_t row[12];
    unsigned char hdr[8];
    long size;
    FILE *f;
    int i;

    memset(&m, 0, sizeof m);
    snprintf(m.model, sizeof m.model, "Canon EOS 30D");
    snprintf(m.make, sizeof m.make, "Canon");
    snprintf(m.captured_at, sizeof m.captured_at, "2026:11:30 12:00:00");
    m.wb_r_q16 = 2 * 65536u;
    m.wb_g_q16 = 65536u;
    m.wb_b_q16 = 65536u;
    m.exposure_seconds = 0.008;
    m.fnumber = 8.0;
    m.iso = 200;
    m.frames = 1;
    m.black_level = 128;
    m.white_level = 4095;
    m.source_bits = 12;

    for (i = 0; i < 12; i++) row[i] = (uint16_t)(i * 4096);

    w = sl_hidpi_begin(tif, 4, 3, SL_HIDPI_TIFF16, &m);
    CHECK(w != NULL);
    if (w) {
        CHECK(sl_hidpi_data_bytes(w) == 4u * 3u * 3u * 2u);
        CHECK(sl_hidpi_data_offset(w) >= 8u);
        for (i = 0; i < 3; i++) CHECK(sl_hidpi_row(w, row) == 0);
        CHECK(sl_hidpi_row(w, row) != 0);     /* negative control: too many rows */
        CHECK(sl_hidpi_end(w) == 0);
    }
    f = fopen(tif, "rb");
    CHECK(f != NULL);
    if (f) {
        CHECK(fread(hdr, 1, 8, f) == 8);
        CHECK(hdr[0] == 'I' && hdr[1] == 'I');
        CHECK(hdr[2] == 42 && hdr[3] == 0);
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fclose(f);
        CHECK(size > 1024);
    }
    remove(tif);

    w = sl_hidpi_begin(dng, 4, 3, SL_HIDPI_DNG, &m);
    CHECK(w != NULL);
    if (w) {
        unsigned long off = sl_hidpi_data_offset(w);
        for (i = 0; i < 3; i++) CHECK(sl_hidpi_row(w, row) == 0);
        CHECK(sl_hidpi_end(w) == 1);
        f = fopen(dng, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            size = ftell(f);
            fclose(f);
            CHECK((unsigned long)size == off + 4u * 3u * 3u * 2u);
        } else {
            CHECK(0);
        }
    }
    remove(dng);

    /* Negative controls: impossible geometry and a short file. */
    CHECK(sl_hidpi_begin(tif, 0, 3, SL_HIDPI_TIFF16, &m) == NULL);
    CHECK(sl_hidpi_begin(NULL, 4, 3, SL_HIDPI_TIFF16, &m) == NULL);
    w = sl_hidpi_begin(tif, 4, 3, SL_HIDPI_TIFF16, &m);
    CHECK(w != NULL);
    if (w) {
        CHECK(sl_hidpi_row(w, row) == 0);
        CHECK(sl_hidpi_end(w) == 0);          /* only one of three rows */
    }
    remove(tif);
    sl_hidpi_abort(NULL);
}

int main(void) {
    test_constant_raw_exact();
    test_gradient_is_16_bit();
    test_white_balance_and_srgb();
    test_writer_layout_and_limits();
    if (g_failures) {
        fprintf(stderr, "%d hidpi check(s) failed\n", g_failures);
        return 1;
    }
    printf("hidpi: all checks passed\n");
    return 0;
}
