/* test_hdr_seq.c — Host tests for EXIF exposure parsing, exposure-normalised
 * HDR sequence reconstruction (hdr_seq.c), and HDR preview compositing
 * (preview_reg.c).
 *
 * Includes positive tests and explicit negative controls:
 *   - EXIF exposure ratio extraction (shutter, aperture, ISO, APEX fallbacks,
 *     manual-lens aperture-absent mode, and refusal of missing/partial tags)
 *   - Synthetic 12-bit RGGB Bayer HDR bracket (-2 / 0 / +2 EV) with known
 *     subpixel translation + rotation and a local moving object: verifies
 *     alignment accuracy, highlight recovery, deghosting vs deghost-off
 *     negative control, wrong-exposure negative control, tone-map reactivity,
 *     DNG <-> TIFF16 colour-space contract, 16-bit LUT + sl_fx16 precision,
 *     and camera-policy (<= 8) vs desktop (> 8) enforcement
 *   - Preview HDR registration + cache reuse + tone mapping
 *   - Genuine EOS 30D CR2 full-resolution test when SL_TEST_CR2 / SL_TEST_CR2_DIR
 *     is set (clearly distinguished from synthetic brackets; includes
 *     different-scene refusal negative control)
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <unistd.h>
#define MKDIR(p) mkdir((p), 0755)
#endif

#include "color.h"
#include "image.h"
#include "cr2_exif.h"
#include "hdr_seq.h"
#include "preview_reg.h"
#include "sl_fx.h"
#include "sl_fx16.h"
#include "sl_lutf.h"
#include "sl_hdr.h"

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); } \
} while (0)

static double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* ----------------------------------------------------- minimal TIFF readers */

static uint16_t rd16le(const uint8_t *p) {
    return (uint16_t)((unsigned)p[0] | ((unsigned)p[1] << 8));
}
static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}
static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* Read uncompressed 16-bit RGB TIFF/DNG written by sl_hidpi_writer. */
static uint16_t *read_tiff16(const char *path, int *out_w, int *out_h,
                             double *baseline_ev, double wb_neutral[3]) {
    FILE *f = fopen(path, "rb");
    long fsz;
    uint8_t *buf;
    uint32_t ifd, strip_off = 0, strip_bytes = 0, w = 0, h = 0;
    uint16_t nent, i;
    uint16_t *pixels = NULL;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz < 16) { fclose(f); return NULL; }
    buf = (uint8_t *)malloc((size_t)fsz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)fsz, f) != (size_t)fsz) { free(buf); fclose(f); return NULL; }
    fclose(f);
    if (buf[0] != 'I' || buf[1] != 'I' || rd16le(buf + 2) != 42) { free(buf); return NULL; }
    ifd = rd32le(buf + 4);
    if (ifd + 2 > (uint32_t)fsz) { free(buf); return NULL; }
    nent = rd16le(buf + ifd);
    if (baseline_ev) *baseline_ev = 0.0;
    if (wb_neutral) { wb_neutral[0] = wb_neutral[1] = wb_neutral[2] = 1.0; }
    for (i = 0; i < nent; i++) {
        const uint8_t *e = buf + ifd + 2 + (size_t)i * 12u;
        uint16_t tag, typ;
        uint32_t cnt, val;
        if (e + 12 > buf + fsz) break;
        tag = rd16le(e);
        typ = rd16le(e + 2);
        cnt = rd32le(e + 4);
        val = rd32le(e + 8);
        if (tag == 256) w = (typ == 3) ? rd16le(e + 8) : val;
        else if (tag == 257) h = (typ == 3) ? rd16le(e + 8) : val;
        else if (tag == 273) strip_off = (cnt == 1) ? val : rd32le(buf + val);
        else if (tag == 279) strip_bytes = (cnt == 1) ? val : rd32le(buf + val);
        else if (tag == 50730 && typ == 10 && baseline_ev && val + 8 <= (uint32_t)fsz) {
            int32_t num = (int32_t)rd32le(buf + val);
            int32_t den = (int32_t)rd32le(buf + val + 4);
            if (den != 0) *baseline_ev = (double)num / (double)den;
        } else if (tag == 50728 && typ == 5 && cnt == 3 && wb_neutral && val + 24 <= (uint32_t)fsz) {
            int k;
            for (k = 0; k < 3; k++) {
                uint32_t num = rd32le(buf + val + (size_t)k * 8u);
                uint32_t den = rd32le(buf + val + (size_t)k * 8u + 4u);
                wb_neutral[k] = den ? ((double)num / (double)den) : 1.0;
            }
        }
    }
    if (!w || !h || !strip_off) { free(buf); return NULL; }
    {
        size_t need = (size_t)w * (size_t)h * 3u * sizeof(uint16_t);
        if ((size_t)strip_off + need > (size_t)fsz) { free(buf); return NULL; }
        (void)strip_bytes;
        pixels = (uint16_t *)malloc(need);
        if (pixels) {
            size_t j;
            for (j = 0; j < (size_t)w * (size_t)h * 3u; j++)
                pixels[j] = rd16le(buf + strip_off + j * 2u);
        }
    }
    free(buf);
    if (out_w) *out_w = (int)w;
    if (out_h) *out_h = (int)h;
    return pixels;
}

/* ----------------------------------------------------- synthetic EXIF files */

static int write_synth_exif(const char *path, int has_t, uint32_t t_num, uint32_t t_den,
                            int has_f, uint32_t f_num, uint32_t f_den,
                            int has_iso, uint16_t iso,
                            int use_apex, int32_t tv_num, int32_t tv_den,
                            int32_t av_num, int32_t av_den) {
    uint8_t buf[1024];
    uint32_t ifd0 = 8;
    uint32_t exif_ifd = 8 + 2 + 12 + 4;
    uint32_t data_off = 256;
    uint16_t nent = 0;
    uint8_t *ep;
    FILE *f;

    memset(buf, 0, sizeof buf);
    buf[0] = 'I'; buf[1] = 'I';
    wr16le(buf + 2, 42);
    wr32le(buf + 4, ifd0);
    /* IFD0: 1 entry pointing to ExifIFD (34665) */
    wr16le(buf + ifd0, 1);
    wr16le(buf + ifd0 + 2, 34665);
    wr16le(buf + ifd0 + 4, 4);
    wr32le(buf + ifd0 + 6, 1);
    wr32le(buf + ifd0 + 10, exif_ifd);

    ep = buf + exif_ifd + 2;
    if (has_t && !use_apex) {
        wr16le(ep, 33434); wr16le(ep + 2, 5); wr32le(ep + 4, 1); wr32le(ep + 8, data_off);
        wr32le(buf + data_off, t_num); wr32le(buf + data_off + 4, t_den);
        data_off += 8; ep += 12; nent++;
    }
    if (has_f && !use_apex) {
        wr16le(ep, 33437); wr16le(ep + 2, 5); wr32le(ep + 4, 1); wr32le(ep + 8, data_off);
        wr32le(buf + data_off, f_num); wr32le(buf + data_off + 4, f_den);
        data_off += 8; ep += 12; nent++;
    }
    if (has_iso) {
        wr16le(ep, 34855); wr16le(ep + 2, 3); wr32le(ep + 4, 1); wr16le(ep + 8, iso);
        ep += 12; nent++;
    }
    if (use_apex && has_t) {
        wr16le(ep, 37377); wr16le(ep + 2, 10); wr32le(ep + 4, 1); wr32le(ep + 8, data_off);
        wr32le(buf + data_off, (uint32_t)tv_num); wr32le(buf + data_off + 4, (uint32_t)tv_den);
        data_off += 8; ep += 12; nent++;
    }
    if (use_apex && has_f) {
        wr16le(ep, 37378); wr16le(ep + 2, 5); wr32le(ep + 4, 1); wr32le(ep + 8, data_off);
        wr32le(buf + data_off, (uint32_t)av_num); wr32le(buf + data_off + 4, (uint32_t)av_den);
        data_off += 8; ep += 12; nent++;
    }
    /* DateTimeOriginal */
    {
        const char *dt = "2026:12:02 12:34:56";
        wr16le(ep, 36867); wr16le(ep + 2, 2); wr32le(ep + 4, 20); wr32le(ep + 8, data_off);
        memcpy(buf + data_off, dt, 20);
        data_off += 20; ep += 12; nent++;
    }
    wr16le(buf + exif_ifd, nent);
    f = fopen(path, "wb");
    if (!f) return -1;
    if (fwrite(buf, 1, data_off, f) != data_off) { fclose(f); return -1; }
    fclose(f);
    return 0;
}

static void test_exif_parsing(const char *dir) {
    char p0[512], p1[512], p2[512], pbad[512], pman0[512], pman1[512], papex[512];
    sl_cr2_exif_t ex[3];
    double rel[3];
    int app_assumed = -1;
    char err[256];

    snprintf(p0, sizeof p0, "%s/ex0.tif", dir);
    snprintf(p1, sizeof p1, "%s/ex1.tif", dir);
    snprintf(p2, sizeof p2, "%s/ex2.tif", dir);
    snprintf(pbad, sizeof pbad, "%s/ex_bad.tif", dir);
    snprintf(pman0, sizeof pman0, "%s/ex_man0.tif", dir);
    snprintf(pman1, sizeof pman1, "%s/ex_man1.tif", dir);
    snprintf(papex, sizeof papex, "%s/ex_apex.tif", dir);

    CHECK(write_synth_exif(p0, 1, 1, 400, 1, 40, 10, 1, 100, 0, 0, 1, 0, 1) == 0, "write ex0");
    CHECK(write_synth_exif(p1, 1, 1, 100, 1, 40, 10, 1, 100, 0, 0, 1, 0, 1) == 0, "write ex1");
    CHECK(write_synth_exif(p2, 1, 1, 25,  1, 40, 10, 1, 100, 0, 0, 1, 0, 1) == 0, "write ex2");

    CHECK(sl_cr2_exif_read(p0, &ex[0]) == 0, "read ex0");
    CHECK(sl_cr2_exif_read(p1, &ex[1]) == 0, "read ex1");
    CHECK(sl_cr2_exif_read(p2, &ex[2]) == 0, "read ex2");
    CHECK(fabs(ex[0].exposure_seconds - 0.0025) < 1e-9, "ex0 shutter 1/400");
    CHECK(fabs(ex[0].fnumber - 4.0) < 1e-9, "ex0 f/4");
    CHECK(ex[0].iso == 100, "ex0 iso 100");
    CHECK(strcmp(ex[0].captured_at, "2026:12:02 12:34:56") == 0, "ex0 datetime");

    CHECK(sl_cr2_exif_relative_exposures(ex, 3, 1, rel, &app_assumed, err, sizeof err) == 0,
          "relative exposures -2/0/+2 EV");
    CHECK(app_assumed == 0, "aperture not assumed when present");
    CHECK(fabs(rel[0] - 0.25) < 1e-6 && fabs(rel[1] - 1.0) < 1e-6 && fabs(rel[2] - 4.0) < 1e-6,
          "exact 0.25 / 1.0 / 4.0 ratios");

    /* APEX fallback: Tv = 8 -> 1/256s, Av = 4 -> f/4.0 */
    CHECK(write_synth_exif(papex, 1, 0, 1, 1, 0, 1, 1, 200, 1, 8, 1, 4, 1) == 0, "write apex");
    CHECK(sl_cr2_exif_read(papex, &ex[0]) == 0, "read apex");
    CHECK(fabs(ex[0].exposure_seconds - (1.0 / 256.0)) < 1e-7, "apex shutter 1/256");
    CHECK(fabs(ex[0].fnumber - 4.0) < 1e-6, "apex aperture f/4");

    /* Manual lens (no aperture on any frame) -> accepted with aperture_assumed=1 */
    CHECK(write_synth_exif(pman0, 1, 1, 200, 0, 0, 1, 1, 100, 0, 0, 1, 0, 1) == 0, "write man0");
    CHECK(write_synth_exif(pman1, 1, 1, 50,  0, 0, 1, 1, 200, 0, 0, 1, 0, 1) == 0, "write man1");
    CHECK(sl_cr2_exif_read(pman0, &ex[0]) == 0 && sl_cr2_exif_read(pman1, &ex[1]) == 0, "read manual");
    CHECK(sl_cr2_exif_relative_exposures(ex, 2, 0, rel, &app_assumed, err, sizeof err) == 0,
          "manual lens relative exposures");
    CHECK(app_assumed == 1, "aperture_assumed=1 when absent everywhere");
    CHECK(fabs(rel[1] - 8.0) < 1e-6, "manual lens ratio t*ISO = 4*2 = 8");

    /* Negative control: partial aperture (one frame has f/4, other has none) -> refused */
    CHECK(sl_cr2_exif_read(p1, &ex[0]) == 0 && sl_cr2_exif_read(pman0, &ex[1]) == 0, "read partial");
    CHECK(sl_cr2_exif_relative_exposures(ex, 2, 0, rel, &app_assumed, err, sizeof err) != 0,
          "negative control: partial aperture refused");

    /* Negative control: missing ISO -> refused */
    CHECK(write_synth_exif(pbad, 1, 1, 100, 1, 40, 10, 0, 0, 0, 0, 1, 0, 1) == 0, "write no-iso");
    CHECK(sl_cr2_exif_read(pbad, &ex[1]) == 0, "read no-iso");
    CHECK(sl_cr2_exif_relative_exposures(ex, 2, 0, rel, &app_assumed, err, sizeof err) != 0,
          "negative control: missing ISO refused");

    /* Negative control: missing shutter -> refused */
    CHECK(write_synth_exif(pbad, 0, 0, 1, 1, 40, 10, 1, 100, 0, 0, 1, 0, 1) == 0, "write no-shutter");
    CHECK(sl_cr2_exif_read(pbad, &ex[1]) == 0, "read no-shutter");
    CHECK(sl_cr2_exif_relative_exposures(ex, 2, 0, rel, &app_assumed, err, sizeof err) != 0,
          "negative control: missing shutter refused");

    /* Real EOS 30D CR2 EXIF check when SL_TEST_CR2 or SL_TEST_CR2_DIR is set */
    {
        const char *cr2 = getenv("SL_TEST_CR2");
        if (cr2 && *cr2) {
            sl_cr2_exif_t real;
            CHECK(sl_cr2_exif_read(cr2, &real) == 0, "read genuine EOS 30D CR2 EXIF");
            CHECK(real.has_shutter && real.exposure_seconds > 0.0, "genuine CR2 has shutter");
            CHECK(real.has_fnumber && real.fnumber > 0.0, "genuine CR2 has fnumber");
            CHECK(real.has_iso && real.iso > 0, "genuine CR2 has ISO");
            CHECK(real.captured_at[0] != '\0', "genuine CR2 has DateTimeOriginal");
        }
        const char *cr2_dir = getenv("SL_TEST_CR2_DIR");
        if (cr2_dir && *cr2_dir) {
            char p8676[600], p9013[600], p9963[600];
            sl_cr2_exif_t e8, e9, e6;
            snprintf(p8676, sizeof p8676, "%s/IMG_8676.CR2", cr2_dir);
            snprintf(p9013, sizeof p9013, "%s/IMG_9013.CR2", cr2_dir);
            snprintf(p9963, sizeof p9963, "%s/IMG_9963.CR2", cr2_dir);
            if (sl_cr2_exif_read(p8676, &e8) == 0) {
                CHECK(fabs(e8.exposure_seconds - 1.0 / 640.0) < 1e-6, "IMG_8676 shutter 1/640");
                CHECK(fabs(e8.fnumber - 5.6) < 0.05, "IMG_8676 f/5.6");
                CHECK(e8.iso == 100, "IMG_8676 ISO 100");
            }
            if (sl_cr2_exif_read(p9013, &e9) == 0) {
                CHECK(fabs(e9.exposure_seconds - 5.0) < 1e-4, "IMG_9013 shutter 5.0s");
                CHECK(fabs(e9.fnumber - 5.6) < 0.05, "IMG_9013 f/5.6");
                CHECK(e9.iso == 100, "IMG_9013 ISO 100");
            }
            if (sl_cr2_exif_read(p9963, &e6) == 0) {
                CHECK(fabs(e6.exposure_seconds - 1.0 / 4000.0) < 1e-6, "IMG_9963 shutter 1/4000");
                CHECK(fabs(e6.fnumber - 5.6) < 0.05, "IMG_9963 f/5.6");
                CHECK(e6.iso == 1600, "IMG_9963 ISO 1600");
            }
        }
    }
}

/* ----------------------------------------------------- synthetic HDR scene */

typedef struct {
    int w, h;
    int black, white;
    int n;
    double exps[16];
    double tx[16];
    double ty[16];
    double theta[16];
    int ghost_frame;
    double wb[3];
} synth_hdr_ctx_t;

/* Deterministic high-dynamic-range scene radiance in linear camera RGB (before WB).
 * Rich multi-frequency texture for subpixel registration + bright highlight
 * patch (rad=3.2) that saturates 0 EV and +2 EV + dark shadow patch (rad=0.04). */
static void scene_radiance(double x, double y, int w, int h, double rgb[3]) {
    double u = x / (double)w;
    double v = y / (double)h;
    /* Textured midtone background around 0.05..0.26. Kept below 0.25 so the
     * +2 EV frame retains usable (unclipped) texture for registration, as a
     * realistic bracket does; only the HDR highlight window clips. */
    double base = 0.135
        + 0.040 * sin(x * 0.19) * cos(y * 0.17)
        + 0.030 * sin((x + y) * 0.11)
        + 0.022 * cos((x - 1.3 * y) * 0.23);
    int gx = (int)floor(x / 19.0);
    int gy = (int)floor(y / 17.0);
    if (((gx + gy) & 1) == 0) base += 0.030;
    /* Fine aperiodic hash-like modulation so phase correlation is razor sharp */
    {
        double m = sin(x * 0.41 + y * 0.29) + cos(x * 0.37 - y * 0.53);
        base += 0.016 * m;
    }
    base = clampd(base, 0.025, 0.28);
    rgb[0] = base * (0.95 + 0.12 * u);
    rgb[1] = base * (1.00);
    rgb[2] = base * (0.85 + 0.15 * v);

    /* Bright HDR highlight window (x in [24..56], y in [20..48]): rad ~ 3.0
     * (clips at 0 EV and +2 EV; unclipped at -2 EV since 3.0*0.25 = 0.75 < 1.0) */
    if (x >= 24.0 && x < 56.0 && y >= 20.0 && y < 48.0) {
        rgb[0] = 2.80;
        rgb[1] = 3.00;
        rgb[2] = 2.40;
    }
    /* Deep shadow patch (x in [104..136], y in [72..100]): rad ~ 0.035 */
    if (x >= 104.0 && x < 136.0 && y >= 72.0 && y < 100.0) {
        rgb[0] = 0.032;
        rgb[1] = 0.035;
        rgb[2] = 0.040;
    }
}

static int synth_raw_source(void *user, int index, int *w, int *h, int *black, int *white,
                            fx_t wb[3], sl_cr2_exif_t *exif, uint16_t **out_bayer) {
    const synth_hdr_ctx_t *s = (const synth_hdr_ctx_t *)user;
    uint16_t *b;
    int x, y;
    double cx = 0.5 * (double)s->w;
    double cy = 0.5 * (double)s->h;
    double ct = cos(s->theta[index]);
    double st = sin(s->theta[index]);
    double exp_s = s->exps[index];

    if (index < 0 || index >= s->n) return -1;
    b = (uint16_t *)malloc((size_t)s->w * (size_t)s->h * sizeof(uint16_t));
    if (!b) return -1;

    for (y = 0; y < s->h; y++) {
        for (x = 0; x < s->w; x++) {
            /* Forward warp: src(x,y) observes ref at inverse of (tx, ty, theta).
             * In sl_register: src_x = cx + ct*(rx - cx) - st*(ry - cy) + tx.
             * So ref_x = cx + ct*(x - tx - cx) + st*(y - ty - cy). */
            double dx = (double)x - s->tx[index] - cx;
            double dy = (double)y - s->ty[index] - cy;
            double rx = cx + ct * dx + st * dy;
            double ry = cy - st * dx + ct * dy;
            double rgb[3];
            int ch;
            double v;

            rx = clampd(rx, 0.0, (double)(s->w - 1));
            ry = clampd(ry, 0.0, (double)(s->h - 1));
            scene_radiance(rx, ry, s->w, s->h, rgb);

            /* Moving ghost object only in ghost_frame: bright block at [68..96, 48..76] */
            if (index == s->ghost_frame &&
                rx >= 68.0 && rx < 96.0 && ry >= 48.0 && ry < 76.0) {
                rgb[0] = 0.02;
                rgb[1] = 0.02;
                rgb[2] = 0.02;
            }

            /* RGGB Bayer colour selection */
            if ((y & 1) == 0 && (x & 1) == 0) ch = 0;
            else if ((y & 1) == 1 && (x & 1) == 1) ch = 2;
            else ch = 1;

            /* Sensor DN = black + clamp(rad * exp_s, 0, 1) * (white - black) */
            v = clampd(rgb[ch] * exp_s, 0.0, 1.0);
            b[(size_t)y * (size_t)s->w + (size_t)x] =
                (uint16_t)llround((double)s->black + v * (double)(s->white - s->black));
        }
    }

    *w = s->w;
    *h = s->h;
    *black = s->black;
    *white = s->white;
    wb[0] = (fx_t)llround(s->wb[0] * 65536.0);
    wb[1] = (fx_t)llround(s->wb[1] * 65536.0);
    wb[2] = (fx_t)llround(s->wb[2] * 65536.0);
    memset(exif, 0, sizeof *exif);
    exif->has_shutter = 1;
    exif->exposure_seconds = 0.01 * exp_s;
    exif->has_fnumber = 1;
    exif->fnumber = 5.6;
    exif->has_iso = 1;
    exif->iso = 100;
    snprintf(exif->captured_at, sizeof exif->captured_at, "2026:12:02 15:00:0%d", index % 10);
    *out_bayer = b;
    return 0;
}

static double srgb16_to_lin(uint16_t u) {
    double s = (double)u / 65535.0;
    return (s <= 0.04045) ? (s / 12.92) : pow((s + 0.055) / 1.055, 2.4);
}

static double patch_mean_ch(const uint16_t *img, int w, int x0, int y0, int x1, int y1, int ch) {
    double sum = 0.0;
    int cnt = 0, x, y;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            sum += (double)img[((size_t)y * (size_t)w + (size_t)x) * 3u + (size_t)ch];
            cnt++;
        }
    return cnt ? (sum / (double)cnt) : 0.0;
}

static void test_hdr_synthetic(const char *dir) {
    synth_hdr_ctx_t ctx;
    hdr_seq_job_t job;
    hdr_seq_report_t rep;
    char err[512];
    char work[512], p_dng[512], p_t16_lin[512], p_t16_rh[512], p_t16_fm[512],
         p_t16_ev[512], p_t16_fx[512], p_t16_lutfx[512], p_t16_noghost[512],
         p_dng_wrong[512], p_jpg[512], p_pv[512];
    uint16_t *dng = NULL, *t16_lin = NULL, *t16_rh = NULL, *t16_fm = NULL,
             *t16_ev = NULL, *t16_fx = NULL, *t16_lutfx = NULL, *t16_noghost = NULL,
             *dng_wrong = NULL;
    int rw = 0, rh = 0;
    double base_ev = 0.0, wb_n[3];

    memset(&ctx, 0, sizeof ctx);
    ctx.w = 160;
    ctx.h = 120;
    ctx.black = 128;
    ctx.white = 4095;
    ctx.n = 3;
    ctx.exps[0] = 0.25; ctx.tx[0] = 2.4;  ctx.ty[0] = -1.7; ctx.theta[0] = 0.012;
    ctx.exps[1] = 1.00; ctx.tx[1] = 0.0;  ctx.ty[1] = 0.0;  ctx.theta[1] = 0.0;
    ctx.exps[2] = 4.00; ctx.tx[2] = -1.8; ctx.ty[2] = 2.3;  ctx.theta[2] = -0.008;
    ctx.ghost_frame = 2;
    ctx.wb[0] = 1.0; ctx.wb[1] = 1.0; ctx.wb[2] = 1.0; /* neutral WB for clean DNG/TIFF check */

    snprintf(work, sizeof work, "%s/work", dir);
    snprintf(p_dng, sizeof p_dng, "%s/hdr.dng", dir);
    snprintf(p_t16_lin, sizeof p_t16_lin, "%s/hdr_lin.tif", dir);
    snprintf(p_t16_rh, sizeof p_t16_rh, "%s/hdr_rh.tif", dir);
    snprintf(p_t16_fm, sizeof p_t16_fm, "%s/hdr_fm.tif", dir);
    snprintf(p_t16_ev, sizeof p_t16_ev, "%s/hdr_ev.tif", dir);
    snprintf(p_t16_fx, sizeof p_t16_fx, "%s/hdr_fx.tif", dir);
    snprintf(p_t16_lutfx, sizeof p_t16_lutfx, "%s/hdr_lutfx.tif", dir);
    snprintf(p_t16_noghost, sizeof p_t16_noghost, "%s/hdr_noghost.tif", dir);
    snprintf(p_dng_wrong, sizeof p_dng_wrong, "%s/hdr_wrong.dng", dir);
    snprintf(p_jpg, sizeof p_jpg, "%s/hdr.jpg", dir);
    snprintf(p_pv, sizeof p_pv, "%s/hdr_pv.ppm", dir);

    /* 1. Linear DNG HDR reconstruction with subpixel translation+rotation+deghost */
    memset(&job, 0, sizeof job);
    job.n = 3;
    job.reference = 1;
    job.tonemap = SL_HDR_TONEMAP_REINHARD;
    job.tonemap_white = 4.0;
    job.enable_deghost = 1;
    job.enable_motion_tiles = 1;
    job.ram_budget = 64u * 1024u * 1024u;
    job.reg_downsample = 1;
    job.work_root = work;
    job.out_path = p_dng;
    job.format = "dng";
    job.test_raw_source = synth_raw_source;
    job.test_raw_user = &ctx;

    CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, err[0] ? err : "HDR DNG run");
    if (rep.frames_used < 3) {
        int di;
        for (di = 0; di < rep.nframes; di++)
            fprintf(stderr, "  HDR frame %d: used=%d conf=%d motion=%d textured=%d inliers=%d "
                            "ev=%.3f dx=%.3f dy=%.3f th=%.5f reason=%s\n",
                    di, rep.frames[di].used, rep.frames[di].confidence,
                    rep.frames[di].motion_milli, rep.frames[di].textured,
                    rep.frames[di].inliers, rep.frames[di].ev,
                    rep.frames[di].tx, rep.frames[di].ty, rep.frames[di].theta,
                    rep.frames[di].reason ? rep.frames[di].reason : "-");
    }
    CHECK(rep.frames_used == 3, "all 3 bracketed exposures registered");
    CHECK(rep.mem_frame_window > 0 && rep.mem_hdr_working > 0,
          "HDR reports bounded frame-window and HDR working memory");
    CHECK(rep.reference == 1, "reference frame = 1");
    CHECK(fabs(rep.frames[0].tx - 2.4) < 0.45 && fabs(rep.frames[0].ty - (-1.7)) < 0.45,
          "subpixel translation recovered on -2 EV frame");
    CHECK(fabs(rep.frames[0].theta - 0.012) < 0.008, "rotation recovered on -2 EV frame");
    CHECK(rep.frames[0].warp == 1, "warp enabled for shifted+rotated frame");
    CHECK(fabs(rep.frames[2].tx - (-1.8)) < 0.45 && fabs(rep.frames[2].ty - 2.3) < 0.45,
          "subpixel translation recovered on +2 EV frame");
    CHECK(rep.dng_scale >= 3.99 && rep.dng_baseline_ev >= 1.99,
          "DNG headroom scale >= 4.0 (+2 EV BaselineExposure)");

    dng = read_tiff16(p_dng, &rw, &rh, &base_ev, wb_n);
    CHECK(dng != NULL && rw == ctx.w && rh == ctx.h, "read HDR linear DNG");
    CHECK(fabs(base_ev - 2.0) < 0.05, "DNG BaselineExposure tag = +2.0 EV");
    if (dng) {
        /* Highlight patch G true radiance = 3.0; stored as 3.0 / dng_scale * 65535 = 0.75 * 65535 = 49151 */
        double hi_g = patch_mean_ch(dng, rw, 28, 24, 52, 44, 1);
        double hi_rad = (hi_g / 65535.0) * rep.dng_scale;
        /* Shadow patch G true radiance = 0.035 */
        double sh_g = patch_mean_ch(dng, rw, 108, 76, 132, 96, 1);
        double sh_rad = (sh_g / 65535.0) * rep.dng_scale;
        /* Moving ghost patch [72..92, 52..72]: compare against the actual
         * reference scene radiance, since the ghost frame carries 0.02 there. */
        double gh_g = patch_mean_ch(dng, rw, 72, 52, 92, 72, 1);
        double gh_rad = (gh_g / 65535.0) * rep.dng_scale;
        double gh_expected = 0.0;
        int gx, gy, gn = 0;
        for (gy = 52; gy < 72; gy++) {
            for (gx = 72; gx < 92; gx++) {
                double rgb[3];
                scene_radiance((double)gx, (double)gy, rw, rh, rgb);
                gh_expected += rgb[1];
                gn++;
            }
        }
        if (gn) gh_expected /= (double)gn;
        CHECK(hi_g < 64000.0 && fabs(hi_rad - 3.0) < 0.12,
              "HDR highlight recovery reproduces true radiance 3.0 without clipping");
        CHECK(fabs(sh_rad - 0.035) < 0.010,
              "HDR shadow region reproduces true radiance 0.035");
        CHECK(fabs(gh_rad - gh_expected) < 0.03,
              "HDR deghosting preserves reference scene in moving-object patch");
    }
    hdr_seq_report_free(&rep);

    /* 2. Negative control: wrong exposures {1, 1, 1} fail highlight radiance accuracy */
    {
        double wrong_exp[3] = {1.0, 1.0, 1.0};
        job.out_path = p_dng_wrong;
        job.explicit_exposures = wrong_exp;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "wrong-exposure control runs");
        dng_wrong = read_tiff16(p_dng_wrong, &rw, &rh, NULL, NULL);
        CHECK(dng_wrong != NULL, "read wrong-exposure DNG");
        if (dng_wrong) {
            double hi_rad_wrong = (patch_mean_ch(dng_wrong, rw, 28, 24, 52, 44, 1) / 65535.0) * rep.dng_scale;
            CHECK(fabs(hi_rad_wrong - 3.0) > 1.5,
                  "negative control: wrong exposures fail to recover radiance 3.0");
        }
        hdr_seq_report_free(&rep);
        job.explicit_exposures = NULL;
    }

    /* 3. Negative control: deghosting OFF degrades moving-object patch vs deghosting ON */
    {
        job.out_path = p_t16_lin;
        job.format = "tiff16";
        job.tonemap = SL_HDR_TONEMAP_LINEAR;
        job.tonemap_exposure_ev = 0.0;
        job.tonemap_white = 1.0;
        job.enable_deghost = 1;
        job.enable_motion_tiles = 1;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "HDR linear TIFF16 (deghost ON)");
        t16_lin = read_tiff16(p_t16_lin, &rw, &rh, NULL, NULL);
        CHECK(t16_lin != NULL, "read HDR linear TIFF16");
        hdr_seq_report_free(&rep);

        job.out_path = p_t16_noghost;
        job.enable_deghost = 0;
        job.enable_motion_tiles = 0;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "HDR linear TIFF16 (deghost OFF)");
        t16_noghost = read_tiff16(p_t16_noghost, &rw, &rh, NULL, NULL);
        CHECK(t16_noghost != NULL, "read HDR no-ghost TIFF16");
        hdr_seq_report_free(&rep);

        if (t16_lin && t16_noghost && dng) {
            double gh_on = srgb16_to_lin((uint16_t)llround(patch_mean_ch(t16_lin, rw, 72, 52, 92, 72, 1)));
            double gh_off = srgb16_to_lin((uint16_t)llround(patch_mean_ch(t16_noghost, rw, 72, 52, 92, 72, 1)));
            /* Without deghosting, frame 2's dark ghost (0.02) pulls down the patch strongly */
            CHECK(gh_on - gh_off > 0.04,
                  "negative control: disabling deghosting introduces ghost darkening in moving patch");

            /* DNG <-> linear TIFF16 numerical agreement on unclipped midtone pixels */
            double sum_err = 0.0;
            int cnt = 0, x, y;
            for (y = 8; y < rh - 8; y++) {
                for (x = 8; x < rw - 8; x++) {
                    size_t idx = ((size_t)y * (size_t)rw + (size_t)x) * 3u + 1u;
                    double rad_dng = ((double)dng[idx] / 65535.0) * 4.0;
                    if (rad_dng < 0.90) {
                        double rad_t16 = srgb16_to_lin(t16_lin[idx]);
                        sum_err += fabs(rad_dng - rad_t16);
                        cnt++;
                    }
                }
            }
            CHECK(cnt > 5000 && (sum_err / (double)cnt) < 0.002,
                  "DNG linear radiance and linear-tonemapped TIFF16 agree (<0.002 MAE)");
        }
    }

    /* 4. Adjustable tone mapping: Reinhard vs Filmic vs +1.5 EV exposure */
    job.enable_deghost = 1;
    job.enable_motion_tiles = 1;
    job.tonemap = SL_HDR_TONEMAP_REINHARD;
    job.tonemap_exposure_ev = 0.0;
    job.tonemap_white = 4.0;
    job.out_path = p_t16_rh;
    CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "HDR Reinhard TIFF16");
    hdr_seq_report_free(&rep);
    t16_rh = read_tiff16(p_t16_rh, &rw, &rh, NULL, NULL);

    job.tonemap = SL_HDR_TONEMAP_FILMIC;
    job.out_path = p_t16_fm;
    CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "HDR Filmic TIFF16");
    hdr_seq_report_free(&rep);
    t16_fm = read_tiff16(p_t16_fm, &rw, &rh, NULL, NULL);

    job.tonemap = SL_HDR_TONEMAP_REINHARD;
    job.tonemap_exposure_ev = 1.5;
    job.out_path = p_t16_ev;
    CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "HDR Reinhard +1.5 EV TIFF16");
    hdr_seq_report_free(&rep);
    t16_ev = read_tiff16(p_t16_ev, &rw, &rh, NULL, NULL);

    if (t16_rh && t16_fm && t16_ev) {
        double m_rh = patch_mean_ch(t16_rh, rw, 8, 8, 152, 112, 1);
        double m_fm = patch_mean_ch(t16_fm, rw, 8, 8, 152, 112, 1);
        double m_ev = patch_mean_ch(t16_ev, rw, 8, 8, 152, 112, 1);
        CHECK(fabs(m_rh - m_fm) > 100.0, "Reinhard and Filmic tone maps produce distinct output");
        CHECK(m_ev > m_rh + 2000.0, "+1.5 EV tone map increases brightness monotonically");
    }

    /* 5. Colour-space contracts: DNG refuses LUT & film; TIFF16 refuses legacy film */
    {
        sl_fx_params_t fxp;
        sl_fx_t fx;
        sl_profile_t prof;
        sl_film_t legacy;
        sl_lutf_t lut;
        char lut_path[512];
        FILE *lf;

        sl_fx_defaults(&fxp);
        sl_fx_apply_look(&fxp, SL_FX_LOOK_WARM_PRINT);
        fxp.grain_intensity = (fx_t)(0.20 * 65536.0);
        fxp.halation_intensity = (fx_t)(0.35 * 65536.0);
        fxp.bloom_intensity = (fx_t)(0.25 * 65536.0);
        fxp.bloom_veil = (fx_t)(0.20 * 65536.0);
        sl_fx_compile(&fx, &fxp);

        sl_profile_defaults(&prof);
        sl_film_compile(&legacy, &prof);

        /* Warm-shift 2x2x2 .cube LUT */
        snprintf(lut_path, sizeof lut_path, "%s/warm.cube", dir);
        lf = fopen(lut_path, "wb");
        CHECK(lf != NULL, "create warm.cube");
        if (lf) {
            int bi, gi, ri;
            fprintf(lf, "# Input Color Space: sRGB\nLUT_3D_SIZE 2\n");
            for (bi = 0; bi < 2; bi++)
                for (gi = 0; gi < 2; gi++)
                    for (ri = 0; ri < 2; ri++)
                        fprintf(lf, "%.6f %.6f %.6f\n",
                                ri ? 1.0 : 0.08, gi ? 0.92 : 0.0, bi ? 0.78 : 0.0);
            fclose(lf);
        }
        CHECK(sl_lutf_load(&lut, lut_path) == 0, "load warm.cube");

        /* DNG + LUT refused */
        job.format = "dng";
        job.out_path = p_dng;
        job.lut = &lut;
        job.fx = NULL;
        job.legacy_film = NULL;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) != 0,
              "negative control: HDR DNG refuses LUT");
        hdr_seq_report_free(&rep);

        /* DNG + film refused */
        job.lut = NULL;
        job.fx = &fx;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) != 0,
              "negative control: HDR DNG refuses advanced film");
        hdr_seq_report_free(&rep);

        /* TIFF16 + legacy 8-bit film refused */
        job.format = "tiff16";
        job.out_path = p_t16_fx;
        job.fx = NULL;
        job.legacy_film = &legacy;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) != 0,
              "negative control: HDR TIFF16 refuses 8-bit legacy film");
        hdr_seq_report_free(&rep);
        job.legacy_film = NULL;

        /* TIFF16 + advanced 16-bit film (no LUT) */
        job.tonemap_exposure_ev = 0.0;
        job.fx = &fx;
        job.lut = NULL;
        job.seed = 42;
        job.out_path = p_t16_fx;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "HDR TIFF16 + sl_fx16");
        hdr_seq_report_free(&rep);
        t16_fx = read_tiff16(p_t16_fx, &rw, &rh, NULL, NULL);

        /* TIFF16 + LUT + advanced 16-bit film */
        job.lut = &lut;
        job.out_path = p_t16_lutfx;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "HDR TIFF16 + LUT + sl_fx16");
        hdr_seq_report_free(&rep);
        t16_lutfx = read_tiff16(p_t16_lutfx, &rw, &rh, NULL, NULL);

        if (t16_fx && t16_lutfx) {
            /* Check >1000 distinct 16-bit values (proving genuine 16-bit precision, not 8-bit expanded) */
            uint8_t *seen = (uint8_t *)calloc(65536, 1);
            int uniq = 0, not_div257 = 0, interior = 0;
            size_t j, total = (size_t)rw * (size_t)rh * 3u;
            double diff_sum = 0.0;
            for (j = 0; j < total; j++) {
                uint16_t v = t16_lutfx[j];
                if (!seen[v]) { seen[v] = 1; uniq++; }
                if (v > 0 && v < 65535) {
                    interior++;
                    if (v % 257 != 0) not_div257++;
                }
                diff_sum += fabs((double)t16_lutfx[j] - (double)t16_fx[j]);
            }
            free(seen);
            CHECK(uniq > 1000, "HDR TIFF16 + LUT + sl_fx16 has >1000 distinct 16-bit codes");
            CHECK(interior > 0 && (double)not_div257 / (double)interior > 0.95,
                  "HDR TIFF16 + LUT + sl_fx16 is genuine 16-bit (not 8-bit expanded)");
            CHECK(diff_sum / (double)total > 1000.0,
                  "HDR TIFF16 LUT+film differs substantially from film-only");
        }

        /* 8-bit JPEG + advanced film + output preview PPM */
        job.format = "jpeg";
        job.quality = 92;
        job.out_path = p_jpg;
        job.preview_path = p_pv;
        job.preview_w = 80;
        job.preview_h = 60;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, "HDR JPEG + LUT + sl_fx + preview");
        {
            struct stat st;
            CHECK(stat(p_jpg, &st) == 0 && st.st_size > 100, "HDR JPEG file written");
            CHECK(stat(p_pv, &st) == 0 && st.st_size > 100, "HDR output preview PPM written");
        }
        hdr_seq_report_free(&rep);
        sl_lutf_free(&lut);
    }

    /* 6. Camera policy (<= 8) vs Desktop (> 8) enforcement */
    {
        synth_hdr_ctx_t ctx9 = ctx;
        int k;
        ctx9.n = 9;
        for (k = 0; k < 9; k++) {
            ctx9.exps[k] = (k % 3 == 0) ? 0.5 : (k % 3 == 1 ? 1.0 : 2.0);
            ctx9.tx[k] = 0.0; ctx9.ty[k] = 0.0; ctx9.theta[k] = 0.0;
        }
        ctx9.ghost_frame = -1;
        memset(&job, 0, sizeof job);
        job.n = 9;
        job.reference = 4;
        job.camera = 1;
        job.tonemap = SL_HDR_TONEMAP_REINHARD;
        job.tonemap_white = 4.0;
        job.enable_deghost = 1;
        job.enable_motion_tiles = 1;
        job.ram_budget = 64u * 1024u * 1024u;
        job.reg_downsample = 1;
        job.work_root = work;
        job.out_path = p_t16_rh;
        job.format = "tiff16";
        job.test_raw_source = synth_raw_source;
        job.test_raw_user = &ctx9;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) != 0,
              "negative control: camera policy refuses 9 HDR frames");
        hdr_seq_report_free(&rep);

        job.camera = 0;
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0 && rep.frames_used == 9,
              "desktop policy accepts 9 HDR frames");
        hdr_seq_report_free(&rep);
    }

    free(dng); free(t16_lin); free(t16_rh); free(t16_fm); free(t16_ev);
    free(t16_fx); free(t16_lutfx); free(t16_noghost); free(dng_wrong);
}

/* ----------------------------------------------------- preview HDR adapter */

static void test_preview_hdr(const char *dir) {
    int w = 160, h = 120, x, y, i;
    sl_image *frames[3];
    sl_image *out_rh, *out_fm, *mask;
    double exps[3] = {0.5, 1.0, 2.0};
    int shifts[3][2] = {{3, -2}, {0, 0}, {-2, 3}};
    sl_preview_regs_t regs;
    sl_hdr_stats_t st_rh, st_fm;
    char cache_path[512];
    double diff = 0.0;

    snprintf(cache_path, sizeof cache_path, "%s/pv_hdr_reg.txt", dir);
    remove(cache_path);
    for (i = 0; i < 3; i++) {
        frames[i] = sl_image_new(w, h);
        CHECK(frames[i] != NULL, "alloc preview frame");
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                int rx = x - shifts[i][0];
                int ry = y - shifts[i][1];
                double rgb[3];
                int ch;
                if (rx < 0) rx = 0;
                if (rx >= w) rx = w - 1;
                if (ry < 0) ry = 0;
                if (ry >= h) ry = h - 1;
                scene_radiance((double)rx, (double)ry, w, h, rgb);
                for (ch = 0; ch < 3; ch++) {
                    double v = clampd(rgb[ch] * exps[i], 0.0, 1.0);
                    frames[i]->data[((size_t)y * (size_t)w + (size_t)x) * 3u + (size_t)ch] =
                        sl_linear_to_srgb8((fx_t)llround(v * 65536.0));
                }
            }
        }
    }

    sl_preview_regs_init(&regs);
    CHECK(sl_preview_register_ex(frames, 3, 1, 160, exps, cache_path, &regs, NULL, 0) == 0,
          "preview HDR registration");
    if (regs.frames_used < 3) {
        for (i = 0; i < regs.n; i++)
            fprintf(stderr, "  preview frame %d: used=%d conf=%d motion=%d textured=%d\n",
                    i, regs.frames[i].used, regs.frames[i].confidence,
                    regs.frames[i].motion_milli, regs.frames[i].textured);
    }
    CHECK(regs.frames_used == 3 && regs.cached == 0, "preview HDR registers all 3 frames (uncached)");
    CHECK(fabs(regs.frames[0].tx - 3.0) < 0.6 && fabs(regs.frames[0].ty - (-2.0)) < 0.6,
          "preview HDR shift recovered on -1 EV proxy");

    out_rh = sl_image_new(w, h);
    out_fm = sl_image_new(w, h);
    mask = sl_image_new(w, h);
    CHECK(sl_preview_composite_hdr(out_rh, frames, &regs, exps,
                                   SL_HDR_TONEMAP_REINHARD, 0.0, 4.0, 1, mask, &st_rh) == 0,
          "preview HDR composite (Reinhard)");
    CHECK(sl_preview_composite_hdr(out_fm, frames, &regs, exps,
                                   SL_HDR_TONEMAP_FILMIC, 0.0, 4.0, 1, NULL, &st_fm) == 0,
          "preview HDR composite (Filmic)");
    for (i = 0; i < w * h * 3; i++) diff += fabs((double)out_rh->data[i] - (double)out_fm->data[i]);
    CHECK(diff / (double)(w * h * 3) > 1.0, "preview HDR Reinhard vs Filmic differ");
    sl_preview_regs_free(&regs);

    /* Second call with same cache_path + exposures must reuse cached transforms */
    sl_preview_regs_init(&regs);
    CHECK(sl_preview_register_ex(frames, 3, 1, 160, exps, cache_path, &regs, NULL, 0) == 0,
          "preview HDR registration cache hit");
    CHECK(regs.cached == 1 && regs.frames_used == 3, "preview HDR cache reused");
    sl_preview_regs_free(&regs);

    /* Different exposures must invalidate the registration cache */
    {
        double exps2[3] = {0.25, 1.0, 4.0};
        sl_preview_regs_init(&regs);
        CHECK(sl_preview_register_ex(frames, 3, 1, 160, exps2, cache_path, &regs, NULL, 0) == 0,
              "preview HDR registration after exposure change");
        CHECK(regs.cached == 0, "changing exposures invalidates preview registration cache");
        sl_preview_regs_free(&regs);
    }

    for (i = 0; i < 3; i++) sl_image_free(frames[i]);
    sl_image_free(out_rh);
    sl_image_free(out_fm);
    sl_image_free(mask);
}

/* ----------------------------------------------------- genuine EOS 30D CR2 */

static void test_genuine_cr2_hdr(const char *dir) {
    const char *cr2 = getenv("SL_TEST_CR2");
    const char *cr2_dir = getenv("SL_TEST_CR2_DIR");
    if (!cr2 || !*cr2) return;

    {
        const char *paths[2] = { cr2, cr2 };
        hdr_seq_job_t job;
        hdr_seq_report_t rep;
        sl_fx_params_t fxp;
        sl_fx_t fx;
        char err[512], work[512], out_t16[512], out_dng[512];
        struct stat st;

        snprintf(work, sizeof work, "%s/work_cr2", dir);
        snprintf(out_t16, sizeof out_t16, "%s/cr2_hdr.tif", dir);
        snprintf(out_dng, sizeof out_dng, "%s/cr2_hdr.dng", dir);
        sl_fx_defaults(&fxp);
        sl_fx_apply_look(&fxp, SL_FX_LOOK_WARM_PRINT);
        fxp.halation_intensity = (fx_t)(0.20 * 65536.0);
        fxp.grain_intensity = (fx_t)(0.12 * 65536.0);
        sl_fx_compile(&fx, &fxp);

        memset(&job, 0, sizeof job);
        job.cr2_paths = paths;
        job.n = 2;
        job.reference = 0;
        job.tonemap = SL_HDR_TONEMAP_REINHARD;
        job.tonemap_white = 4.0;
        job.enable_deghost = 1;
        job.enable_motion_tiles = 1;
        job.ram_budget = 256u * 1024u * 1024u;
        job.reg_downsample = 4;
        job.work_root = work;
        job.fx = &fx;
        job.seed = 7;
        job.out_path = out_t16;
        job.format = "tiff16";

        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, err[0] ? err : "genuine EOS 30D HDR TIFF16 + sl_fx16");
        CHECK(rep.width == 3504 && rep.height == 2334, "genuine EOS 30D full-res dimensions");
        CHECK(rep.frames_used == 2, "genuine EOS 30D identical pair registered");
        CHECK(rep.peak_rss > 0 && rep.peak_rss < (size_t)1536u * 1024u * 1024u,
              "genuine EOS 30D full-res HDR peak RSS stays under 1.5 GiB");
        CHECK(stat(out_t16, &st) == 0 && st.st_size > 40000000L, "genuine EOS 30D 16-bit TIFF size > 40 MB");
        hdr_seq_report_free(&rep);

        /* Linear DNG without film */
        job.fx = NULL;
        job.out_path = out_dng;
        job.format = "dng";
        CHECK(hdr_seq_run(&job, &rep, err, sizeof err) == 0, err[0] ? err : "genuine EOS 30D HDR DNG");
        CHECK(stat(out_dng, &st) == 0 && st.st_size > 40000000L, "genuine EOS 30D HDR DNG size > 40 MB");
        hdr_seq_report_free(&rep);
    }

    /* Negative control on genuine mismatched scenes: IMG_8676 + IMG_9013 must refuse registration */
    if (cr2_dir && *cr2_dir) {
        char p1[600], p2[600], work[512], out[512], err[512];
        struct stat st1, st2;
        snprintf(p1, sizeof p1, "%s/IMG_8676.CR2", cr2_dir);
        snprintf(p2, sizeof p2, "%s/IMG_9013.CR2", cr2_dir);
        if (stat(p1, &st1) == 0 && stat(p2, &st2) == 0) {
            const char *paths[2] = { p1, p2 };
            hdr_seq_job_t job;
            hdr_seq_report_t rep;
            snprintf(work, sizeof work, "%s/work_mismatch", dir);
            snprintf(out, sizeof out, "%s/mismatch.tif", dir);
            memset(&job, 0, sizeof job);
            job.cr2_paths = paths;
            job.n = 2;
            job.reference = 0;
            job.tonemap = SL_HDR_TONEMAP_REINHARD;
            job.tonemap_white = 4.0;
            job.enable_deghost = 1;
            job.enable_motion_tiles = 1;
            job.ram_budget = 256u * 1024u * 1024u;
            job.reg_downsample = 4;
            job.work_root = work;
            job.out_path = out;
            job.format = "tiff16";
            CHECK(hdr_seq_run(&job, &rep, err, sizeof err) != 0,
                  "negative control: mismatched real EOS 30D scenes (IMG_8676 + IMG_9013) refused");
            hdr_seq_report_free(&rep);
        }
    }
}

int main(void) {
    char tmpdir[256];
    sl_color_init();
#ifdef _WIN32
    snprintf(tmpdir, sizeof tmpdir, "hdr_seq_test_tmp");
#else
    snprintf(tmpdir, sizeof tmpdir, "/tmp/sl_test_hdr_seq_%ld", (long)getpid());
#endif
    MKDIR(tmpdir);

    test_exif_parsing(tmpdir);
    test_hdr_synthetic(tmpdir);
    test_preview_hdr(tmpdir);
    test_genuine_cr2_hdr(tmpdir);

    printf("test_hdr_seq: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
