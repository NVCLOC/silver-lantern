/* test_jpeg_golden.c — byte-exact regression for the streaming JPEG encoder [HOST].
 *
 * The golden files in tests/golden/ were produced by the pre-change encoder (the
 * RGB band implementation, `git show 76193f3:engine/src/jpeg.c`) and are also
 * reproduced bit-for-bit by the current planar YCbCr band encoder (parity harness,
 * 504/504 cases incl. 1798x2360). They pin the two behaviours that are easy to
 * regress without any visual difference in a loose PSNR check:
 *   - partial-band vertical padding: missing rows repeat the last *pixel* row,
 *     so an even-height band pads chroma from the last row alone, not from the
 *     average of the final row pair;
 *   - right-edge padding of width and chroma to the 16-pixel MCU.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "../src/jpeg.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(c, m) do { if (c) g_pass++; else { g_fail++; printf("  FAIL: %s (%s:%d)\n", m, __FILE__, __LINE__); } } while (0)

#define GOLDEN_DIR "tests/golden/"

/* Must match the generator used to produce the golden files exactly. */
static void fill(uint8_t *rgb, int w, int h) {
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int i = (y * w + x) * 3;
        rgb[i]     = (uint8_t)((x * 255) / (w > 1 ? w - 1 : 1));
        rgb[i + 1] = (uint8_t)((y * 255) / (h > 1 ? h - 1 : 1));
        rgb[i + 2] = (uint8_t)(((x * 3 + y * 5) * 7) & 0xFF);
    }
}

static int read_file(const char *p, uint8_t **out, long *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET);
    *out = (uint8_t *)malloc((size_t)*n);
    if (!*out || fread(*out, 1, (size_t)*n, f) != (size_t)*n) { free(*out); *out = NULL; fclose(f); return 0; }
    fclose(f);
    return 1;
}

static void check_case(int w, int h, const char *golden, int mutate) {
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * h * 3);
    uint8_t *want = NULL, *got = NULL;
    long want_n = 0, got_n = 0;
    char path[256], msg[192];
    if (!rgb) { CHECK(0, "alloc rgb"); return; }
    fill(rgb, w, h);
    if (mutate) rgb[0] = (uint8_t)(rgb[0] ^ 0xFF);   /* negative control */

    snprintf(path, sizeof path, GOLDEN_DIR "%s", golden);
    CHECK(read_file(path, &want, &want_n), "read golden");

    snprintf(path, sizeof path, "/tmp/sl_jpeg_golden_%dx%d.jpg", w, h);
    CHECK(sl_jpeg_write(path, rgb, w * 3, w, h, 80, NULL) == 1, "encode");
    CHECK(read_file(path, &got, &got_n), "read encoded");

    snprintf(msg, sizeof msg, "%s %dx%d byte-identical", golden, w, h);
    if (want && got) {
        int same = (want_n == got_n) && memcmp(want, got, (size_t)want_n) == 0;
        CHECK(mutate ? !same : same, mutate ? "negative control differs" : msg);
    }
    free(want); free(got); free(rgb);
    remove(path);
}

int main(void) {
    printf("== JPEG golden regression ==\n");
    printf("legacy-identical bytes\n");
    check_case(40, 8,  "g_40x8_q80.jpg",  0);   /* even partial band */
    check_case(37, 29, "g_37x29_q80.jpg", 0);   /* odd partial band, odd width */
    check_case(33, 16, "g_33x16_q80.jpg", 0);   /* full band, padded width */
    printf("negative control\n");
    check_case(40, 8, "g_40x8_q80.jpg", 1);     /* one changed pixel must differ */
    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
