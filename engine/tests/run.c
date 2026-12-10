/* run.c — Silver Lantern host test suite (assert-based, no framework).
 *
 * Validates the portable image math. These are [HOST] tests only; passing them
 * says nothing about camera behaviour (see VERIFICATION.md).
 *
 * Focus: the invariants the mission calls out — real linear-light compositing,
 * multi-frame SNR, monotone tone, profile parsing, fixed-point bounds.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../src/fixed.h"
#include "../src/color.h"
#include "../src/film.h"
#include "../src/profile_io.h"
#include "../src/expo.h"
#include "../src/image.h"
#include "../src/grain.h"
#include "../src/denoise.h"
#include "../src/platform.h"
#include "../src/platform_host.h"
#include "../src/preview.h"
#include "../src/simulator.h"
#include "../src/tile.h"
#include "../src/calib.h"
#include "../src/lut3d.h"
#include "../src/align.h"
#include "../src/cr2_meta.h"
#include "../src/cr2_decode.h"
#include "../src/raw_dev.h"
#include "../src/lj92.h"
#include "../src/jpeg.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

/* Pixel snapshot for "the filter changed the image" checks. */
static uint8_t *img_copy(const sl_image *im) {
    uint8_t *c = (uint8_t *)malloc((size_t)im->w * im->h * 3);
    if (c) memcpy(c, im->data, (size_t)im->w * im->h * 3);
    return c;
}
static int img_changed(const sl_image *im, uint8_t *snap) {
    int changed = snap && memcmp(im->data, snap, (size_t)im->w * im->h * 3) != 0;
    free(snap);
    return changed;
}

static int approx(int a, int b, int tol) { return abs(a - b) <= tol; }

/* ---- fixed point ---- */
static void test_fixed(void) {
    printf("fixed-point\n");
    CHECK(fx_mul(FX_ONE, FX_ONE) == FX_ONE, "1*1==1");
    CHECK(fx_mul(FX_HALF, FX_HALF) == (FX_ONE/4), "0.5*0.5==0.25");
    CHECK(fx_div(FX_ONE, fx_from_int(2)) == FX_HALF, "1/2==0.5");
    CHECK(fx_clamp01(fx_from_int(2)) == FX_ONE, "clamp high");
    CHECK(fx_clamp01(-5) == 0, "clamp low");
    {
        fx_t lut[3]; lut[0]=0; lut[1]=FX_HALF; lut[2]=FX_ONE;
        CHECK(fx_lut_lookup(lut,3,0)==0, "lut@0");
        CHECK(fx_lut_lookup(lut,3,FX_ONE)==FX_ONE, "lut@1");
        CHECK(approx(fx_lut_lookup(lut,3,FX_HALF), FX_HALF, 64), "lut@0.5 interp");
    }
}

/* ---- color round trip + the linear-vs-gamma invariant ---- */
static void test_color(void) {
    int s, maxerr = 0;
    printf("color / linearity\n");
    for (s = 0; s < 256; s++) {
        uint8_t back = sl_linear_to_srgb8(sl_srgb8_to_linear((uint8_t)s));
        int e = abs(back - s); if (e > maxerr) maxerr = e;
    }
    CHECK(maxerr <= 2, "sRGB<->linear round trip within 2 codes");
    CHECK(sl_srgb8_to_linear(0)==0, "black linear==0");
    CHECK(sl_linear_to_srgb8(FX_ONE)==255, "white encodes 255");

    /* THE invariant: adding two mid-grey exposures in LINEAR light differs from,
     * and is brighter than, naive 8-bit gamma addition. 128 sRGB ~ 0.216 linear;
     * 0.216+0.216=0.432 linear -> ~179 sRGB. Naive 128+128 clips to 255. */
    {
        fx_t lin = sl_srgb8_to_linear(128);
        fx_t sum = fx_clamp01(lin + lin);
        uint8_t enc = sl_linear_to_srgb8(sum);
        CHECK(enc > 128 && enc < 220, "linear add of 2x mid-grey ~ 1 stop up, not clipped");
        CHECK(enc != 255, "linear add != naive gamma clip");
    }
}

/* ---- multiple-exposure compositor ---- */
static void test_expo(void) {
    enum { N = 4 };
    fx_t acc[3*N], frame[3*N]; int i;
    printf("compositor\n");

    /* AVG of identical frames == that frame */
    for (i = 0; i < 3*N; i++) frame[i] = FX_HALF;
    { sl_expo_t e; sl_expo_init(&e, acc, N, SL_BLEND_AVG);
      sl_expo_add_frame(&e, frame); sl_expo_add_frame(&e, frame); sl_expo_add_frame(&e, frame);
      sl_expo_finalize(&e);
      int ok = 1; for (i=0;i<3*N;i++) if (!approx(acc[i], FX_HALF, 4)) ok=0;
      CHECK(ok, "AVG of identical frames == frame"); }

    /* ADD stacks (two quarter-greys -> half) */
    for (i = 0; i < 3*N; i++) frame[i] = FX_ONE/4;
    { sl_expo_t e; sl_expo_init(&e, acc, N, SL_BLEND_ADD);
      sl_expo_add_frame(&e, frame); sl_expo_add_frame(&e, frame); sl_expo_finalize(&e);
      CHECK(approx(acc[0], FX_HALF, 4), "ADD 0.25+0.25==0.5"); }

    /* ADD clamps at 1.0 */
    for (i = 0; i < 3*N; i++) frame[i] = fx_mul(FX_ONE, 50000);
    { sl_expo_t e; sl_expo_init(&e, acc, N, SL_BLEND_ADD);
      sl_expo_add_frame(&e, frame); sl_expo_add_frame(&e, frame); sl_expo_finalize(&e);
      CHECK(acc[0] == FX_ONE, "ADD clamps at 1.0"); }

    /* LIGHTEN / DARKEN */
    { sl_expo_t e; fx_t lo[3*N], hi[3*N];
      for (i=0;i<3*N;i++){ lo[i]=FX_ONE/4; hi[i]=fx_mul(FX_ONE,49152); }
      sl_expo_init(&e, acc, N, SL_BLEND_LIGHTEN);
      sl_expo_add_frame(&e, lo); sl_expo_add_frame(&e, hi); sl_expo_finalize(&e);
      CHECK(approx(acc[0], fx_mul(FX_ONE,49152), 4), "LIGHTEN keeps max");
      sl_expo_init(&e, acc, N, SL_BLEND_DARKEN);
      sl_expo_add_frame(&e, lo); sl_expo_add_frame(&e, hi); sl_expo_finalize(&e);
      CHECK(approx(acc[0], FX_ONE/4, 4), "DARKEN keeps min"); }

    /* WEIGHTED endpoints */
    { sl_expo_t e; fx_t a[3*N], b[3*N];
      for (i=0;i<3*N;i++){ a[i]=0; b[i]=FX_ONE; }
      sl_expo_init(&e, acc, N, SL_BLEND_WEIGHTED); sl_expo_set_weight(&e, FX_ONE);
      sl_expo_add_frame(&e, a); sl_expo_add_frame(&e, b); sl_expo_finalize(&e);
      CHECK(approx(acc[0], FX_ONE, 4), "WEIGHTED w=1 -> last frame"); }
}

/* ---- multi-frame noise reduction actually reduces variance ~1/N ---- */
static void test_multiframe_snr(void) {
    enum { N = 1024, FR = 16 };
    static fx_t acc[3*N];
    fx_t frame[3*N];
    uint32_t rng = 12345u; int i, fr;
    double var_single = 0, var_merged = 0, mean = FX_HALF;
    printf("multi-frame SNR\n");
    sl_expo_t e; sl_expo_init(&e, acc, N, SL_BLEND_AVG);
    for (fr = 0; fr < FR; fr++) {
        for (i = 0; i < 3*N; i++) {
            rng = rng * 1664525u + 1013904223u;
            int noise = (int)((rng >> 16) & 0x3FFF) - 8192;   /* +-8192 Q16 */
            frame[i] = fx_clamp01(FX_HALF + noise);
            if (fr == 0) { double d = frame[i] - mean; var_single += d*d; }
        }
        sl_expo_add_frame(&e, frame);
    }
    sl_expo_finalize(&e);
    for (i = 0; i < 3*N; i++) { double d = acc[i] - mean; var_merged += d*d; }
    var_single /= (3*N); var_merged /= (3*N);
    /* expect ~1/16 of the variance; allow generous slack for clamping/rounding */
    CHECK(var_merged < var_single / 6.0, "16-frame merge cuts variance >6x");
    printf("    var single=%.0f merged=%.0f ratio=%.1f\n",
           var_single, var_merged, var_single/(var_merged+1));
}

/* ---- tone curve ---- */
static void test_tone(void) {
    sl_profile_t p; sl_film_t f; int i; int mono = 1;
    printf("tone curve\n");
    sl_profile_defaults(&p); p.contrast = fx_mul(FX_ONE, 78643); /* 1.2 */
    sl_film_compile(&f, &p);
    for (i = 1; i < SL_TONE_LUT_N; i++) if (f.tone[i] < f.tone[i-1]) mono = 0;
    CHECK(mono, "tone curve monotone non-decreasing");
    CHECK(f.tone[0] == 0, "tone(0)==0");
    CHECK(approx(f.tone[SL_TONE_LUT_N-1], FX_ONE, 256), "tone(1)~1");
}

/* ---- film pixel behaviours ---- */
static void test_film(void) {
    sl_profile_t p; sl_film_t f; fx_t r,g,b;
    printf("film pixel\n");
    /* push/pull brightens */
    sl_profile_defaults(&p); p.push_pull = FX_ONE; /* +1 stop */
    sl_film_compile(&f, &p);
    r=g=b=FX_ONE/4; sl_film_pixel(&f,&r,&g,&b);
    CHECK(r > FX_ONE/4, "+1 stop push brightens shadows");
    /* B&W yields equal channels */
    sl_profile_defaults(&p); p.is_bw = 1; sl_film_compile(&f,&p);
    r=fx_mul(FX_ONE,40000); g=fx_mul(FX_ONE,20000); b=fx_mul(FX_ONE,10000);
    sl_film_pixel(&f,&r,&g,&b);
    CHECK(r==g && g==b, "B&W profile -> R==G==B");
    /* black level subtracts (compare against no black level) */
    {
        sl_profile_t p0; sl_film_t f0, f1; fx_t r0=FX_HALF,g0=FX_HALF,b0=FX_HALF, r1=FX_HALF,g1=FX_HALF,b1=FX_HALF;
        sl_profile_defaults(&p0); sl_film_compile(&f0,&p0);
        sl_profile_defaults(&p); p.black_level = 4096; sl_film_compile(&f,&p);
        sl_film_pixel(&f0,&r0,&g0,&b0);
        sl_film_pixel(&f,&r1,&g1,&b1);
        CHECK(r1 <= r0, "black level does not brighten");
    }
    /* saturation>1 increases channel spread */
    sl_profile_defaults(&p); p.saturation = fx_mul(FX_ONE,98304); /* 1.5 */
    sl_film_compile(&f,&p);
    { fx_t r1=fx_mul(FX_ONE,45000), g1=FX_HALF, b1=fx_mul(FX_ONE,20000);
      fx_t spread0 = r1 - b1;
      sl_film_pixel(&f,&r1,&g1,&b1);
      CHECK((r1 - b1) >= spread0, "saturation 1.5 widens channel spread"); }
}

/* ---- profile parsing ---- */
static void test_profile_parse(void) {
    sl_profile_t p;
    const char *txt =
        "# comment\nname TestStock\nsaturation 1.25\ncontrast 0.90\n"
        "wb_r 1.05\nis_bw 0\nccm 1.1 -0.05 -0.05 0 1 0 0 0 1\ngrain_intensity 0.30\n";
    printf("profile parse\n");
    sl_profile_parse(&p, txt);
    CHECK(strcmp(p.name,"TestStock")==0, "name parsed");
    CHECK(approx(p.saturation, fx_mul(FX_ONE,81920), 64), "saturation 1.25 -> Q16");
    CHECK(approx(p.wb_r, fx_mul(FX_ONE,68813), 64), "wb_r 1.05");
    CHECK(approx(p.ccm.m[0], fx_mul(FX_ONE,72090), 128), "ccm[0] 1.1");
    CHECK(p.ccm.m[1] < 0, "ccm[1] negative parsed");
    CHECK(approx(p.grain_intensity, fx_mul(FX_ONE,19660), 64), "grain 0.30");
    /* unknown key ignored, defaults preserved */
    sl_profile_parse(&p, "name X\nunknown_key 99\n");
    CHECK(p.contrast == FX_ONE, "unknown key ignored, default contrast kept");
}

/* ---- denoise ---- */
static void test_denoise(void) {
    sl_image *img = sl_image_new(16, 16);
    int x, y;
    printf("denoise\n");
    /* smooth gradient + one hot pixel */
    for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) {
        int v = x * 16;
        img->data[(y*16+x)*3+0] = (uint8_t)iclamp(v,0,255);
        img->data[(y*16+x)*3+1] = (uint8_t)iclamp(v,0,255);
        img->data[(y*16+x)*3+2] = (uint8_t)iclamp(v,0,255);
    }
    img->data[(8*16+8)*3+0] = 255; img->data[(8*16+8)*3+1] = 255; img->data[(8*16+8)*3+2] = 255;
    /* regression: the old sliding window skipped row 2 entirely */
    img->data[(2*16+3)*3+0] = 255; img->data[(2*16+3)*3+1] = 255; img->data[(2*16+3)*3+2] = 255;
    sl_denoise_hotpixel(img, 48);
    CHECK(img->data[(8*16+8)*3+0] < 200, "hot pixel suppressed");
    CHECK(img->data[(2*16+3)*3+0] < 200, "row-2 hot pixel suppressed");
    CHECK(img->data[(8*16+0)*3+0] == 0, "gradient edge preserved (col0)");
    CHECK(approx(img->data[(2*16+4)*3+0], 64, 8), "gradient value preserved");
    sl_image_free(img);
}

/* ---- chroma NR must not clip saturated colours (R-Y, B-Y span -255..255) ---- */
static void test_denoise_chroma_saturated(void) {
    static const uint8_t cols[2][3] = { {255,0,0}, {0,0,255} };
    int k, i;
    printf("denoise chroma saturated\n");
    for (k = 0; k < 2; k++) {
        sl_image *img = sl_image_new(16, 16);
        int ok = 1;
        for (i = 0; i < 16*16; i++) memcpy(img->data + 3*i, cols[k], 3);
        sl_denoise_chroma(img, FX_HALF);
        for (i = 0; i < 16*16*3; i++)
            if (!approx(img->data[i], cols[k][i % 3], 1)) { ok = 0; break; }
        CHECK(ok, k == 0 ? "flat pure red passes chroma NR within 1"
                         : "flat pure blue passes chroma NR within 1");
        sl_image_free(img);
    }
}

/* ---- image I/O round trip ---- */
static void test_image_io(void) {
    sl_image *a = sl_image_new(8, 5), *b; int i, ok = 1;
    printf("image I/O\n");
    for (i = 0; i < 8*5*3; i++) a->data[i] = (uint8_t)(i * 7);
    sl_image_write_ppm(a, "tests/_tmp.ppm");
    b = sl_image_read_ppm("tests/_tmp.ppm");
    CHECK(b && b->w==8 && b->h==5, "PPM dims round-trip");
    if (b) { for (i=0;i<8*5*3;i++) if (a->data[i]!=b->data[i]) ok=0; CHECK(ok,"PPM bytes round-trip"); }
    remove("tests/_tmp.ppm");
    sl_image_free(a); sl_image_free(b);
}

/* ---- writers must report short writes (Linux /dev/full fails on flush) ---- */
static void test_write_errors(void) {
    sl_image *img = sl_image_new(8, 5);
    sl_lut3d_t *l = sl_lut3d_new(4);
    FILE *probe;
    printf("write error reporting\n");
    probe = fopen("/dev/full", "wb");
    if (probe) {
        fclose(probe);
        CHECK(sl_image_write_ppm(img, "/dev/full") != 0, "PPM short write reports error");
        CHECK(sl_lut3d_save_file(l, "/dev/full") != 0, "LUT short write reports error");
    } else {
        printf("  (skipped: /dev/full not available)\n");
    }
    sl_image_free(img);
    sl_lut3d_free(l);
}

/* ---- host CR2 decode must not let a path break out of the shell command ---- */
static void test_cr2_shell_quoting(void) {
    const char *marker = "tests/_cr2_inj_marker";
    const char *evil = "x'; touch tests/_cr2_inj_marker; echo '";
    sl_image *img = NULL;
    FILE *f;
    printf("cr2 shell quoting\n");
    remove(marker);
    CHECK(sl_cr2_decode_file(evil, &img) != 0 && img == NULL, "quote in path rejected");
    f = fopen(marker, "rb");
    CHECK(f == NULL, "quote in path does not run injected command");
    if (f) fclose(f);
    remove(marker);
    CHECK(sl_cr2_decode_file("a\nb.CR2", &img) != 0 && img == NULL, "newline in path rejected");
    /* A failed dcraw run must not leave its temp file (the shell redirect creates it). */
#define SL_TMP "\"${TMPDIR:-${TEMP:-${TMP:-/tmp}}}\""
    if (system("rm -f " SL_TMP "/_sl_cr2.ppm") != 0) printf("  note: could not clear legacy temp\n");
    CHECK(sl_cr2_decode_file("tests/_no_such_file.CR2", &img) != 0 && img == NULL, "missing CR2 fails");
    CHECK(system("ls " SL_TMP "/_sl_cr2* >/dev/null 2>&1") != 0, "failed decode removes its temp file");
#undef SL_TMP
    sl_image_free(img);
}

/* ---- platform host doubles ---- */
static void test_platform_host(void) {
    ExposureInfo e;
    InputEvent q[2];
    int fd; char buf[8] = {0};
    printf("platform host\n");
    platform_host_reset();
    platform_host_set_free_ram(12345);
    CHECK(platform_free_ram() == 12345, "free_ram round-trip");
    {
        CapabilitySet c = platform_get_capabilities();
        CHECK(c.has_live_view == 0, "30D has no live view");
        CHECK(c.raw_width == 3504, "raw width");
    }
    e.iso = 400; e.shutter_us = 1000; e.aperture_x10 = 28; e.wb_kelvin = 5500;
    platform_host_set_exposure(&e);
    CHECK(platform_get_exposure(&e) == 0 && e.iso == 400, "exposure round-trip");
    q[0] = INPUT_UP; q[1] = INPUT_DOWN;
    platform_host_set_input_queue(q, 2);
    CHECK(platform_poll_input() == INPUT_UP, "input queue 1");
    CHECK(platform_poll_input() == INPUT_DOWN, "input queue 2");
    CHECK(platform_poll_input() == INPUT_NONE, "input queue empty");
    CHECK(platform_frame_available() == 0, "frame available false");
    fd = platform_file_open("tests/_phost.txt", 1);
    CHECK(fd >= 0, "file open write");
    {
        const char *msg = "hi";
        CHECK(platform_file_write(fd, msg, 2) == 2, "file write");
    }
    platform_file_close(fd);
    CHECK(platform_file_exists("tests/_phost.txt"), "file exists");
    fd = platform_file_open("tests/_phost.txt", 0);
    CHECK(fd >= 0, "file open read");
    CHECK(platform_file_read(fd, buf, 2) == 2, "file read");
    platform_file_close(fd);
    CHECK(buf[0] == 'h' && buf[1] == 'i', "file contents");
    remove("tests/_phost.txt");
    CHECK(platform_malloc(64) != NULL, "platform_malloc");
}

/* ---- preview renderer ---- */
static void test_preview(void) {
    sl_image *src = sl_image_new(10, 8);
    sl_image *dst = sl_image_new(16, 12);
    sl_image *f1 = sl_image_new(SL_PREVIEW_W, SL_PREVIEW_H);
    sl_image *f2 = sl_image_new(SL_PREVIEW_W, SL_PREVIEW_H);
    sl_image *out = sl_image_new(160, 120);
    sl_profile_t p; sl_film_t film;
    sl_preview_opts_t opts;
    sl_image **frames;
    int i, rc;
    printf("preview\n");
    for (i = 0; i < 10*8*3; i++) src->data[i] = (uint8_t)(i * 5);
    sl_preview_downscale(src, dst);
    CHECK(dst->w == 16 && dst->h == 12, "downscale dims");
    for (i = 0; i < SL_PREVIEW_W * SL_PREVIEW_H * 3; i++) { f1->data[i] = (uint8_t)(i % 256); f2->data[i] = (uint8_t)((i + 50) % 256); }
    frames = (sl_image **)malloc(sizeof(sl_image *) * 2);
    frames[0] = f1; frames[1] = f2;
    rc = sl_preview_composite(dst, frames, 2, SL_BLEND_AVG, FX_ONE);
    CHECK(rc == -1, "composite rejects size mismatch");
    sl_image_free(dst);
    dst = sl_image_new(SL_PREVIEW_W, SL_PREVIEW_H);
    rc = sl_preview_composite(dst, frames, 2, SL_BLEND_AVG, FX_ONE);
    CHECK(rc == 0, "composite ok");
    /* consistency: preview apply film uses shared pipeline */
    sl_profile_defaults(&p);
    sl_film_compile(&film, &p);
    {
        uint8_t *snap = img_copy(dst);
        sl_preview_apply_film(dst, &film, 7u);
        CHECK(img_changed(dst, snap), "film applied");
    }
    sl_preview_draw_histogram(dst, f1);
    sl_preview_draw_exposure(dst, 400, 1000, 28, 5500);
    sl_preview_draw_profile(dst, "Neutral");
    sl_preview_draw_text(dst, 0, 0, "ABC 123");
    /* full pipeline with downscale */
    {
        sl_image *sarr[1]; sarr[0] = src;
        opts.show_histogram = 1; opts.show_exposure = 1; opts.show_profile = 1; opts.blend_intensity = FX_ONE;
        rc = sl_preview_render(out, sarr, 1, SL_BLEND_AVG, &film, &opts, 400, 1000, 28, 5500, 9u);
        CHECK(rc == 0 && out->w == 160 && out->h == 120, "preview render");
    }
    free(frames);
    sl_image_free(src); sl_image_free(dst); sl_image_free(f1); sl_image_free(f2); sl_image_free(out);
}

/* ---- simulator ---- */
static void test_simulator(void) {
    sl_simulator_t s;
    sl_image *img;
    printf("simulator\n");
    sl_sim_init(&s, 5);
    CHECK(sl_sim_profile_index(&s) == 0, "sim default profile");
    CHECK(sl_sim_me_frames(&s) == 2, "sim default frames");
    CHECK(sl_sim_raw_preserve(&s) == 1, "sim raw preserve");
    sl_sim_handle_input(&s, INPUT_MENU);
    CHECK(sl_sim_menu_open(&s) == 1, "sim menu open");
    sl_sim_handle_input(&s, INPUT_DOWN);
    sl_sim_handle_input(&s, INPUT_RIGHT);
    CHECK(sl_sim_blend_mode(&s) >= 0, "sim blend mode");
    sl_sim_handle_input(&s, INPUT_MENU);
    CHECK(sl_sim_menu_open(&s) == 0, "sim menu close");
    img = sl_image_new(320, 240);
    {
        uint8_t *snap = img_copy(img);
        sl_sim_render_status(img, &s);
        CHECK(img_changed(img, snap), "sim render status");
    }
    sl_image_free(img);
}

/* ---- tile processing consistency ---- */
static void test_tile(void) {
    sl_image *a = sl_image_new(32, 24), *b = sl_image_new(32, 24);
    sl_image *m1 = sl_image_new(32, 24), *m2 = sl_image_new(32, 24);
    sl_profile_t p; sl_film_t f; sl_image **ins;
    int i, ok = 1;
    printf("tile\n");
    for (i = 0; i < 32*24*3; i++) a->data[i] = (uint8_t)(i * 3);
    for (i = 0; i < 32*24*3; i++) b->data[i] = (uint8_t)((i * 5) % 256);
    /* film tiled == whole */
    memcpy(m1->data, a->data, 32*24*3);
    memcpy(m2->data, a->data, 32*24*3);
    sl_profile_defaults(&p); sl_film_compile(&f, &p);
    sl_film_render_image(&f, m1, 123u);
    sl_film_render_image_tiled(&f, m2, 123u, 4);
    for (i = 0; i < 32*24*3; i++) if (m1->data[i] != m2->data[i]) ok = 0;
    CHECK(ok, "tiled film matches whole");
    /* ME tiled == whole */
    {
        sl_image *outw = sl_image_new(32, 24), *outt = sl_image_new(32, 24);
        ins = (sl_image **)malloc(sizeof(sl_image *) * 2);
        ins[0] = a; ins[1] = b;
        /* whole via preview composite */
        sl_preview_composite(outw, ins, 2, SL_BLEND_AVG, FX_ONE);
        sl_me_composite_tiled(outt, ins, 2, SL_BLEND_AVG, FX_ONE, 4);
        ok = 1;
        for (i = 0; i < 32*24*3; i++) if (outw->data[i] != outt->data[i]) ok = 0;
        CHECK(ok, "tiled ME matches whole");
        sl_image_free(outw); sl_image_free(outt);
        free(ins);
    }
    sl_image_free(a); sl_image_free(b); sl_image_free(m1); sl_image_free(m2);
    /* RAM budget -> rows: free_ram / (w * bpp), clamped to [1, 256] */
    CHECK(sl_tile_height_for_ram(100, 3000, 3) == 10, "tile height is the row count");
    CHECK(sl_tile_height_for_ram(100, 1, 3) == 1, "tile height at least 1");
    CHECK(sl_tile_height_for_ram(100, (size_t)1 << 30, 3) == 256, "tile height capped at 256");
}

/* ---- downscale quality (smoke) ---- */
static void test_downscale(void) {
    sl_image *src = sl_image_new(64, 48), *d0 = sl_image_new(16, 12), *d1 = sl_image_new(16, 12), *d2 = sl_image_new(16, 12);
    int i;
    printf("downscale\n");
    for (i = 0; i < 64*48*3; i++) src->data[i] = (uint8_t)(i % 256);
    sl_preview_downscale(src, d0);
    sl_preview_downscale_bilinear(src, d1);
    sl_preview_downscale_area(src, d2);
    CHECK(d0->w == 16 && d1->w == 16 && d2->w == 16, "downscale dims");
    /* area should differ from nearest (not identical) */
    CHECK(memcmp(d0->data, d2->data, 16*12*3) != 0, "area differs from nearest");
    sl_image_free(src); sl_image_free(d0); sl_image_free(d1); sl_image_free(d2);
}

/* ---- denoise enhancements ---- */
static void test_denoise_ex(void) {
    sl_image *img = sl_image_new(16, 16);
    sl_profile_t p;
    int i;
    printf("denoise ex\n");
    for (i = 0; i < 16*16*3; i++) img->data[i] = (uint8_t)(100 + (i % 40));
    sl_profile_defaults(&p);
    { uint8_t *snap = img_copy(img); sl_denoise_fpn(img, FX_HALF); CHECK(img_changed(img, snap), "fpn ok"); }
    /* banding */
    for (i = 0; i < 16*16*3; i++) img->data[i] = (uint8_t)(100 + (i % 40));
    { uint8_t *snap = img_copy(img); sl_denoise_banding(img, FX_HALF); CHECK(img_changed(img, snap), "banding ok"); }
    /* sharpen */
    for (i = 0; i < 16*16*3; i++) img->data[i] = (uint8_t)(100 + (i % 40));
    { uint8_t *snap = img_copy(img); sl_denoise_sharpen(img, FX_HALF, 24); CHECK(img_changed(img, snap), "sharpen ok"); }
    /* sharpen gates every channel on the pixel's own luma: rows alternate between two
     * colours of equal luma (100), so the gate is open everywhere and G changes too. */
    for (i = 0; i < 16*16; i++) {
        static const uint8_t ca[3] = {100, 100, 100}, cb[3] = {255, 0, 206};
        memcpy(img->data + 3*i, ((i / 16) & 1) ? cb : ca, 3);
    }
    sl_denoise_sharpen(img, FX_HALF, 24);
    CHECK(img->data[(2*16+5)*3+1] != 100, "sharpen G gated on own-pixel luma");
    /* apply_ex */
    for (i = 0; i < 16*16*3; i++) img->data[i] = (uint8_t)(100 + (i % 40));
    { uint8_t *snap = img_copy(img); sl_denoise_apply_ex(img, &p, 800); CHECK(img_changed(img, snap), "apply_ex ok"); }
    sl_image_free(img);
}

/* ---- calibration ---- */
static void test_calib(void) {
    fx_t src[3*4], dst[3*4];
    sl_ccm_t ccm;
    fx_t mean, sd;
    int i, rc;
    printf("calib\n");
    /* well-conditioned samples: basis + white */
    src[0]=FX_ONE; src[1]=0; src[2]=0;
    src[3]=0; src[4]=FX_ONE; src[5]=0;
    src[6]=0; src[7]=0; src[8]=FX_ONE;
    src[9]=FX_ONE; src[10]=FX_ONE; src[11]=FX_ONE;
    for (i = 0; i < 4; i++) { dst[3*i+0]=src[3*i+0]; dst[3*i+1]=src[3*i+1]; dst[3*i+2]=src[3*i+2]; }
    rc = sl_calib_fit_ccm(src, dst, 4, &ccm);
    CHECK(rc == 0, "ccm fit ok");
    /* diagonal should be ~1 */
    CHECK(approx(ccm.m[0], FX_ONE, 2000) && approx(ccm.m[4], FX_ONE, 2000) && approx(ccm.m[8], FX_ONE, 2000), "ccm identity diag");
    /* non-symmetric cross term: dst R = src R + 0.5*src G */
    for (i = 0; i < 4; i++) {
        dst[3*i+0] = src[3*i+0] + src[3*i+1]/2;
        dst[3*i+1] = src[3*i+1];
        dst[3*i+2] = src[3*i+2];
    }
    rc = sl_calib_fit_ccm(src, dst, 4, &ccm);
    CHECK(rc == 0, "ccm cross fit ok");
    CHECK(approx(ccm.m[1], FX_ONE/2, 2000), "ccm cross term m[0,1]~0.5");
    /* noise stats */
    {
        fx_t samples[8];
        for (i = 0; i < 8; i++) samples[i] = FX_HALF;
        sl_calib_noise_stats(samples, 8, &mean, &sd);
        CHECK(mean == FX_HALF && sd == 0, "noise stats constant");
    }
}

/* ---- preview/final consistency ---- */
static void test_preview_final_consistency(void) {
    sl_image *src = sl_image_new(64, 48);
    sl_image *ref = sl_image_new(32, 24), *out = sl_image_new(32, 24);
    sl_profile_t p; sl_film_t f;
    int i, ok = 1;
    printf("preview/final consistency\n");
    for (i = 0; i < 64*48*3; i++) src->data[i] = (uint8_t)(i % 256);
    sl_profile_defaults(&p); p.saturation = fx_mul(FX_ONE, 81920);
    sl_film_compile(&f, &p);
    /* reference: downscale then composite then film */
    {
        sl_image *frames[1];
        sl_preview_downscale_area(src, ref);
        frames[0] = ref;
        /* ref already downscaled; composite in place */
        sl_preview_composite(ref, frames, 1, SL_BLEND_AVG, FX_ONE);
        sl_film_render_image(&f, ref, 777u);
    }
    /* preview path performs downscale internally */
    {
        sl_image *frames[1]; frames[0] = src;
        sl_preview_opts_t opts; opts.show_histogram=0; opts.show_exposure=0; opts.show_profile=0; opts.blend_intensity=FX_ONE; opts.downscale_mode=2;
        sl_preview_render(out, frames, 1, SL_BLEND_AVG, &f, &opts, 0,0,0,0, 777u);
    }
    for (i = 0; i < 32*24*3; i++) if (ref->data[i] != out->data[i]) ok = 0;
    CHECK(ok, "preview matches final across resolutions");
    sl_image_free(src); sl_image_free(ref); sl_image_free(out);
}

/* ---- 3D LUT ---- */
static void test_lut3d(void) {
    sl_lut3d_t *l = sl_lut3d_new(4);
    sl_image *img = sl_image_new(8, 8);
    int i;
    printf("lut3d\n");
    CHECK(l != NULL, "lut new");
    sl_lut3d_identity(l);
    /* save/load round trip */
    sl_lut3d_save_file(l, "tests/_lut.s3d");
    {
        sl_lut3d_t *l2 = NULL;
        CHECK(sl_lut3d_load_file(&l2, "tests/_lut.s3d") == 0, "lut load");
        CHECK(l2 && l2->n == 4, "lut dims");
        sl_lut3d_free(l2);
    }
    remove("tests/_lut.s3d");
    /* identity apply should leave image unchanged */
    for (i = 0; i < 8*8*3; i++) img->data[i] = (uint8_t)(i % 256);
    {
        sl_image *clone = sl_image_clone(img);
        sl_lut3d_apply_image(l, img);
        {
            int ok = 1;
            for (i = 0; i < 8*8*3; i++) if (clone->data[i] != img->data[i]) { ok = 0; break; }
            CHECK(ok, "identity lut preserves image");
        }
        sl_image_free(clone);
    }
    sl_lut3d_free(l);
    sl_image_free(img);

    /* A nonlinear 2³ cube, with weights 55/60/90/50 for each tetrahedron. */
    const uint8_t cube[8][3] = {
        {3,5,7}, {29,11,101}, {139,63,17}, {59,121,207},
        {203,31,71}, {113,181,97}, {241,73,43}, {233,199,157}
    };
    uint8_t samples[][3] = {
        {200,140,50}, {200,50,140}, {140,200,50},
        {50,200,140}, {140,50,200}, {50,140,200},
        {0,0,0}, {255,255,255}, {255,0,255}
    };
    const uint8_t expect[][3] = {
        {179,73,64}, {133,111,83}, {164,80,51},
        {99,97,109}, {93,106,90}, {73,85,129},
        {3,5,7}, {233,199,157}, {113,181,97}
    };
    sl_lut3d_rows rows;
    CHECK(sl_lut3d_prepare_rows(&rows, &cube[0][0], 2) == 0, "nonlinear cube prepares");
    sl_lut3d_apply_row(&rows, &samples[0][0], sizeof samples / sizeof samples[0]);
    CHECK(memcmp(samples, expect, sizeof expect) == 0, "six tetrahedra and three exact endpoints");
}

/* ---- alignment ---- */
static void test_align(void) {
    sl_image *a = sl_image_new(32, 24), *b = sl_image_new(32, 24);
    int dx, dy, i;
    printf("align\n");
    for (i = 0; i < 32*24*3; i++) a->data[i] = (uint8_t)(i % 256);
    /* shift b by (+2,-1) */
    for (i = 0; i < 32*24*3; i++) b->data[i] = 0;
    {
        int y, x;
        for (y = 0; y < 24; y++) for (x = 0; x < 32; x++) {
            int sx = x - 2, sy = y + 1;
            if (sx >= 0 && sx < 32 && sy >= 0 && sy < 24) {
                b->data[(y*32+x)*3+0] = a->data[(sy*32+sx)*3+0];
                b->data[(y*32+x)*3+1] = a->data[(sy*32+sx)*3+1];
                b->data[(y*32+x)*3+2] = a->data[(sy*32+sx)*3+2];
            }
        }
    }
    CHECK(sl_align_translation(b, a, 4, &dx, &dy) == 0, "align ok");
    CHECK(sl_align_translation(b, a, 16, &dx, &dy) == -1, "align rejects empty overlap");
    CHECK(dx == 2 && dy == -1, "align recovers shift");
    sl_image_free(a); sl_image_free(b);
}

/* ---- LJ92 entropy decoder ---- */
static void putbit(unsigned char *data, int *bp, int *bitp, int bit) {
    if (*bitp == 8) { (*bp)++; *bitp = 0; }
    if (bit) data[*bp] |= (unsigned char)(1 << (7 - *bitp));
    (*bitp)++;
}

static void test_lj92_entropy(void) {
    printf("lj92 entropy\n");
    uint8_t bits[16];
    memset(bits, 0, sizeof bits);
    bits[0] = 1; /* one code of length 1 */
    bits[1] = 2; /* two codes of length 2 */
    uint8_t vals[3] = { 0, 1, 2 };
    sl_lj92_huff_t h;
    CHECK(sl_lj92_huff_build(&h, bits, vals, 3) == 0, "huff build ok");
    /* malformed: bad count */
    uint8_t badbits[16]; memset(badbits,0,sizeof badbits); badbits[0]=3; /* three codes of length 1 impossible */
    uint8_t badvals[3] = { 0, 1, 2 };
    sl_lj92_huff_t hb;
    CHECK(sl_lj92_huff_build(&hb, badbits, badvals, 3) != 0, "huff bad count fails");

    /* encode known differences */
    unsigned char enc[64];
    memset(enc, 0, sizeof enc);
    int bp = 0, bitp = 0;
    /* diff 0: symbol 0 -> code "0" */
    putbit(enc, &bp, &bitp, 0);
    /* diff +1: symbol 1 -> "10" + extra 1 */
    putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 0); putbit(enc, &bp, &bitp, 1);
    /* diff -1: symbol 1 -> "10" + extra 0 */
    putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 0); putbit(enc, &bp, &bitp, 0);
    /* diff +3: symbol 2 -> "11" + extra 11 (3) */
    putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 1);
    /* diff -3: symbol 2 -> "11" + extra 00 */
    putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 0); putbit(enc, &bp, &bitp, 0);
    /* diff +2: symbol 2 -> "11" + extra 10 */
    putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 1); putbit(enc, &bp, &bitp, 0);
    int nbytes = bp + (bitp > 0 ? 1 : 0);

    sl_lj92_bitstream_t bs;
    sl_lj92_bitstream_init(&bs, enc, (size_t)nbytes);
    int d0,d1,d2,d3,d4,d5;
    CHECK(sl_lj92_decode_diff(&h, &bs, &d0) == 0 && d0 == 0, "decode diff 0");
    CHECK(sl_lj92_decode_diff(&h, &bs, &d1) == 0 && d1 == 1, "decode diff +1");
    CHECK(sl_lj92_decode_diff(&h, &bs, &d2) == 0 && d2 == -1, "decode diff -1");
    CHECK(sl_lj92_decode_diff(&h, &bs, &d3) == 0 && d3 == 3, "decode diff +3");
    CHECK(sl_lj92_decode_diff(&h, &bs, &d4) == 0 && d4 == -3, "decode diff -3");
    CHECK(sl_lj92_decode_diff(&h, &bs, &d5) == 0 && d5 == 2, "decode diff +2");

    /* byte stuffing */
    unsigned char stuffed[3] = { 0xFF, 0x00, 0xAB };
    sl_lj92_bitstream_t bs2;
    sl_lj92_bitstream_init(&bs2, stuffed, 3);
    uint32_t v = 0;
    CHECK(sl_lj92_bitstream_read_bits(&bs2, 16, &v) == 0 && v == 0xFFAB, "byte stuffing read");

    /* malformed: truncated input */
    unsigned char empty[1] = { 0 };
    sl_lj92_bitstream_t bs3;
    sl_lj92_bitstream_init(&bs3, empty, 0);
    uint32_t x = 0;
    CHECK(sl_lj92_bitstream_read_bits(&bs3, 1, &x) != 0, "truncated read fails");

    /* real EOS 30D CR2 entropy stream */
    const char *path = getenv("SL_TEST_CR2");
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (f) {
        fclose(f);
        sl_cr2_meta_t m;
        if (sl_cr2_parse_metadata(path, &m) == 0) {
            f = fopen(path, "rb");
            unsigned char *buf = (unsigned char *)malloc(m.raw_length);
            size_t rd = 0;
            if (f && buf && fseek(f, (long)m.raw_offset, SEEK_SET) == 0)
                rd = fread(buf, 1, m.raw_length, f);
            if (f) fclose(f);
            if (rd == m.raw_length) {
                sl_lj92_decoder_t dec;
                if (sl_lj92_decoder_init(&dec, buf, m.raw_length) == 0) {
                    size_t total = (size_t)dec.header.width * dec.header.height * dec.header.components;
                    uint16_t *out = (uint16_t *)malloc(total * sizeof(uint16_t));
                    size_t ndiff = 0;
                    CHECK(out != NULL, "cr2 entropy output alloc");
                    int rc = out ? sl_lj92_decode_all(&dec, out, total, &ndiff) : -1;
                    CHECK(rc == 0, "cr2 entropy decode ok");
                    CHECK(ndiff == total, "cr2 entropy sample count");
                    /* reconstructed samples must respect the declared precision */
                    {
                        int inrange = 1;
                        for (size_t i = 0; out && i < total; i++)
                            if (out[i] >= (uint16_t)(1u << dec.header.bits)) { inrange = 0; break; }
                        CHECK(inrange, "cr2 reconstructed samples in precision range");
                    }
                    free(out);
                } else {
                    CHECK(0, "cr2 decoder init");
                }
            } else {
                CHECK(0, "cr2 raw read");
            }
            free(buf);
        } else {
            CHECK(0, "cr2 meta parse");
        }
    } else {
        printf("  (skipped: SL_TEST_CR2 not set or unreadable)\n");
    }
}

/* ---- LJ92 incremental bounded marker parsing ---- */
static int write_bytes_file(const char *path, const unsigned char *buf, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (fwrite(buf, 1, n, f) != n) { fclose(f); return -1; }
    fclose(f);
    return 0;
}

static size_t build_min_lj92(unsigned char *out, size_t cap, int w, int h, int comp) {
    /* Minimal valid lossless JPEG: SOI, SOF3, DHT(id=0, sym 0), SOS, 1 byte entropy, EOI */
    size_t p = 0;
    unsigned char dht_counts[16];
    memset(dht_counts, 0, sizeof dht_counts);
    dht_counts[0] = 1; /* one symbol of length 1 */
    if (cap < 64) return 0;
    out[p++]=0xFF; out[p++]=0xD8; /* SOI */
    /* SOF3 */
    out[p++]=0xFF; out[p++]=0xC3; out[p++]=0x00; out[p++]=0x0B;
    out[p++]=0x0C; /* precision 12 */
    out[p++]=(unsigned char)(h>>8); out[p++]=(unsigned char)(h&0xFF);
    out[p++]=(unsigned char)(w>>8); out[p++]=(unsigned char)(w&0xFF);
    out[p++]=(unsigned char)comp;
    out[p++]=0x01; out[p++]=0x11; out[p++]=0x00; /* Ci, sampling, Tq */
    /* DHT: id 0, 1 symbol (0) */
    out[p++]=0xFF; out[p++]=0xC4; out[p++]=0x00; out[p++]=0x14; /* len = 2+1+16+1 = 20 */
    out[p++]=0x00; /* class 0, id 0 */
    { int i; for (i=0;i<16;i++) out[p++]=dht_counts[i]; }
    out[p++]=0x00; /* symbol 0 */
    /* SOS */
    out[p++]=0xFF; out[p++]=0xDA; out[p++]=0x00; out[p++]=0x08; /* len=8 */
    out[p++]=0x01; /* ns */
    out[p++]=0x01; out[p++]=0x00; /* comp1 id, td/ta */
    out[p++]=0x01; /* psv */
    out[p++]=0x00; /* se */
    out[p++]=0x00; /* ah/al */
    /* entropy: symbol 0 is code '0', pad with zeros */
    out[p++]=0x00;
    out[p++]=0xFF; out[p++]=0xD9;
    (void)cap;
    return p;
}

static void test_lj92_incremental_parse(void) {
    printf("lj92 incremental parse\n");
    /* 1) Large APP segment before SOF3 - should be skipped without big alloc */
    {
        unsigned char *buf;
        size_t cap = 70000u, p = 0;
        size_t app_payload = 65533u; /* max JPEG segment payload */
        buf = (unsigned char *)malloc(cap);
        CHECK(buf != NULL, "alloc large app buf");
        if (buf) {
            unsigned char tail[64];
            size_t tail_n;
            sl_lj92_header_t h;
            int rc;
            buf[p++]=0xFF; buf[p++]=0xD8; /* SOI */
            /* APP1 with large payload */
            buf[p++]=0xFF; buf[p++]=0xE1;
            buf[p++]=(unsigned char)(((app_payload+2)>>8)&0xFF);
            buf[p++]=(unsigned char)((app_payload+2)&0xFF);
            memset(buf+p, 0x41, app_payload);
            p += app_payload;
            tail_n = build_min_lj92(tail, sizeof tail, 2, 2, 1);
            /* build_min_lj92 includes SOI; skip it */
            CHECK(tail_n > 2, "tail built");
            memcpy(buf+p, tail+2, tail_n-2);
            p += tail_n-2;
            sl_lj92_reset_peak_memory();
            rc = sl_lj92_parse_buffer(buf, p, &h);
            CHECK(rc == 0 && h.valid, "large APP parse_buffer ok");
            /* parse_file incremental */
            CHECK(write_bytes_file("/tmp/sl_lj92_bigapp.jpg", buf, p) == 0, "write bigapp");
            sl_lj92_reset_peak_memory();
            memset(&h, 0, sizeof h);
            rc = sl_lj92_parse_file("/tmp/sl_lj92_bigapp.jpg", 0, (unsigned)p, &h);
            CHECK(rc == 0 && h.valid == 1, "large APP parse_file ok");
            CHECK(h.width == 2 && h.height == 2 && h.components == 1, "large APP dims");
            CHECK(sl_lj92_peak_memory() < 65536u, "large APP parse peak bounded");
            /* decoder init file should also work and not allocate huge header buf */
            {
                sl_lj92_decoder_t dec;
                sl_lj92_reset_peak_memory();
                rc = sl_lj92_decoder_init_file(&dec, "/tmp/sl_lj92_bigapp.jpg", 0, (unsigned)p, 4096);
                CHECK(rc == 0, "large APP decoder_init_file ok");
                CHECK(sl_lj92_peak_memory() < 65536u + 8192u, "large APP decoder init peak bounded");
                sl_lj92_decoder_close(&dec);
            }
            free(buf);
        }
    }

    /* 2) Multiple large APP segments */
    {
        unsigned char *buf;
        size_t cap = 140000u, p = 0;
        size_t app_payload = 60000u;
        buf = (unsigned char *)malloc(cap);
        CHECK(buf != NULL, "alloc multi app buf");
        if (buf) {
            unsigned char tail[64]; size_t tail_n; sl_lj92_header_t h; int rc; int k;
            buf[p++]=0xFF; buf[p++]=0xD8;
            for (k = 0; k < 2; k++) {
                uint16_t seg = (uint16_t)(app_payload + 2);
                buf[p++]=0xFF; buf[p++]=(unsigned char)(0xE0 + k);
                buf[p++]=(unsigned char)(seg>>8); buf[p++]=(unsigned char)(seg&0xFF);
                memset(buf+p, (int)(0x30 + k), app_payload);
                p += app_payload;
            }
            tail_n = build_min_lj92(tail, sizeof tail, 4, 3, 1);
            memcpy(buf+p, tail+2, tail_n-2); p += tail_n-2;
            CHECK(write_bytes_file("/tmp/sl_lj92_multiapp.jpg", buf, p) == 0, "write multiapp");
            sl_lj92_reset_peak_memory();
            rc = sl_lj92_parse_file("/tmp/sl_lj92_multiapp.jpg", 0, (unsigned)p, &h);
            CHECK(rc == 0 && h.width == 4 && h.height == 3, "multi APP parse ok");
            CHECK(sl_lj92_peak_memory() < 65536u, "multi APP parse peak bounded");
            free(buf);
        }
    }

    /* 3) Malformed headers */
    {
        unsigned char bad[32];
        sl_lj92_header_t h;
        /* truncated / no SOI */
        memset(bad, 0, sizeof bad);
        CHECK(sl_lj92_parse_buffer(bad, 4, &h) != 0, "truncated parse fails");
        /* wrong SOI */
        bad[0]=0xFF; bad[1]=0xD9; bad[2]=0xFF; bad[3]=0xD9;
        CHECK(sl_lj92_parse_buffer(bad, 4, &h) != 0, "wrong SOI fails");
        /* segment length too small */
        {
            unsigned char m[16] = {0xFF,0xD8, 0xFF,0xE1, 0x00,0x01, 0xFF,0xD9};
            CHECK(sl_lj92_parse_buffer(m, sizeof m, &h) != 0, "seglen<2 fails");
        }
        /* segment extends beyond buffer */
        {
            unsigned char m[12] = {0xFF,0xD8, 0xFF,0xE1, 0x00,0x10, 0,0,0,0, 0xFF,0xD9};
            CHECK(sl_lj92_parse_buffer(m, sizeof m, &h) != 0, "seg extends beyond fails");
        }
        /* missing SOS: a stream that parses at the 64-byte minimum, then its SOS marker
         * turned into APP0, so only the missing SOS can make it fail */
        {
            unsigned char m[64];
            size_t n = build_min_lj92(m, sizeof m, 1, 1, 1), i;
            memset(m + n, 0, sizeof m - n);
            CHECK(sl_lj92_parse_buffer(m, sizeof m, &h) == 0, "padded minimal stream parses");
            for (i = 2; i + 1 < n; i++) if (m[i] == 0xFF && m[i + 1] == 0xDA) { m[i + 1] = 0xE0; break; }
            CHECK(i + 1 < n, "SOS marker found");
            CHECK(sl_lj92_parse_buffer(m, sizeof m, &h) != 0, "missing SOS fails");
        }
        /* missing SOF3 */
        {
            unsigned char m[64];
            size_t p = 0;
            m[p++]=0xFF; m[p++]=0xD8;
            m[p++]=0xFF; m[p++]=0xC4; m[p++]=0x00; m[p++]=0x14; m[p++]=0x00;
            { int i; unsigned char cnt[16]; memset(cnt,0,sizeof cnt); cnt[0]=1; for(i=0;i<16;i++) m[p++]=cnt[i]; m[p++]=0; }
            m[p++]=0xFF; m[p++]=0xDA; m[p++]=0x00; m[p++]=0x08; m[p++]=0x01; m[p++]=0x01; m[p++]=0x00; m[p++]=0x01; m[p++]=0x00; m[p++]=0x00;
            m[p++]=0x00; m[p++]=0xFF; m[p++]=0xD9;
            CHECK(sl_lj92_parse_buffer(m, p, &h) != 0, "missing SOF3 fails");
        }
        /* DHT bad count */
        {
            unsigned char m[64]; size_t p=0;
            m[p++]=0xFF; m[p++]=0xD8;
            m[p++]=0xFF; m[p++]=0xC3; m[p++]=0x00; m[p++]=0x0B; m[p++]=0x0C; m[p++]=0; m[p++]=1; m[p++]=0; m[p++]=1; m[p++]=1; m[p++]=0x01; m[p++]=0x11; m[p++]=0;
            m[p++]=0xFF; m[p++]=0xC4; m[p++]=0x00; m[p++]=0x13; /* len 19, but count sum will be 0 - bad */
            m[p++]=0x00; { int i; for(i=0;i<16;i++) m[p++]=0; }
            m[p++]=0xFF; m[p++]=0xDA; m[p++]=0x00; m[p++]=0x08; m[p++]=1; m[p++]=1; m[p++]=0; m[p++]=1; m[p++]=0; m[p++]=0;
            m[p++]=0; m[p++]=0xFF; m[p++]=0xD9;
            CHECK(sl_lj92_parse_buffer(m, p, &h) != 0, "DHT bad count fails");
        }
    }

    /* 4) Malformed file: truncated APP extends beyond file */
    {
        unsigned char hdr[16];
        FILE *f = fopen("/tmp/sl_lj92_trunc_app.jpg", "wb");
        CHECK(f != NULL, "open trunc app");
        if (f) {
            sl_lj92_header_t h; int rc;
            hdr[0]=0xFF; hdr[1]=0xD8; hdr[2]=0xFF; hdr[3]=0xE1; hdr[4]=0xFF; hdr[5]=0xFF; /* seglen 65535 */
            memset(hdr+6, 0, 10);
            fwrite(hdr, 1, 16, f);
            fclose(f);
            rc = sl_lj92_parse_file("/tmp/sl_lj92_trunc_app.jpg", 0, 16, &h);
            CHECK(rc != 0, "truncated APP segment fails safely");
        }
    }

    /* 6) Oversized SOS header rejected without dynamic allocation */
    {
        unsigned char m[128];
        size_t n = build_min_lj92(m, sizeof m, 1, 1, 1);
        sl_lj92_header_t h;
        int rc;
        /* build_min_lj92: ... SOS at n-6? Find SOS marker 0xFF 0xDA */
        size_t sos = 0;
        size_t i;
        for (i = 0; i + 1 < n; i++) {
            if (m[i] == 0xFF && m[i+1] == 0xDA) { sos = i; break; }
        }
        CHECK(sos != 0, "found SOS in min lj92");
        if (sos != 0) {
            /* Rebuild with oversized SOS payload_len = 64 (> 32). Valid Ns=1 but
             * segment is oversized/invalid for bounded parser; must reject without
             * dynamic allocation. */
            unsigned char big[256];
            size_t p = 0;
            /* copy up to SOS */
            memcpy(big, m, sos); p = sos;
            big[p++] = 0xFF; big[p++] = 0xDA;
            big[p++] = 0x00; big[p++] = 66; /* seglen = 2 + 64 */
            big[p++] = 0x01; /* ns */
            big[p++] = 0x01; big[p++] = 0x00; /* comp */
            big[p++] = 0x01; /* psv */
            big[p++] = 0x00; /* se */
            big[p++] = 0x00; /* ah/al */
            /* pad to 64 bytes payload */
            while (p < sos + 2 + 66) big[p++] = 0x00;
            big[p++] = 0x00; /* entropy */
            big[p++] = 0xFF; big[p++] = 0xD9;
            sl_lj92_reset_peak_memory();
            rc = sl_lj92_parse_buffer(big, p, &h);
            /* parse_buffer is in-memory; oversize rejection applies to incremental scanner. */
            (void)rc;
            CHECK(write_bytes_file("/tmp/sl_lj92_big_sos.jpg", big, p) == 0, "write big sos");
            sl_lj92_reset_peak_memory();
            memset(&h, 0, sizeof h);
            rc = sl_lj92_parse_file("/tmp/sl_lj92_big_sos.jpg", 0, (unsigned)p, &h);
            CHECK(rc != 0, "oversized SOS parse_file rejected");
            /* No dynamic allocation for oversized SOS: peak should be only scan scratch. */
            CHECK(sl_lj92_peak_memory() <= SL_LJ92_SCAN_BUF, "oversized SOS no dyn alloc");

            sl_lj92_reset_peak_memory();
            {
                sl_lj92_decoder_t dec;
                rc = sl_lj92_decoder_init_file(&dec, "/tmp/sl_lj92_big_sos.jpg", 0, (unsigned)p, 4096);
                CHECK(rc != 0, "oversized SOS decoder_init_file rejected");
                CHECK(sl_lj92_peak_memory() <= SL_LJ92_SCAN_BUF, "oversized SOS init no dyn alloc");
                if (rc == 0) sl_lj92_decoder_close(&dec);
            }
        }
    }

    /* 7) Allocation-lifetime peak accounting: scan scratch does not overlap input buf */
    {
        unsigned char *buf;
        size_t cap = 70000u, p = 0;
        size_t app_payload = 65533u;
        buf = (unsigned char *)malloc(cap);
        CHECK(buf != NULL, "alloc peak acct buf");
        if (buf) {
            unsigned char tail[64]; size_t tail_n; sl_lj92_header_t h; int rc;
            buf[p++]=0xFF; buf[p++]=0xD8;
            buf[p++]=0xFF; buf[p++]=0xE1;
            buf[p++]=(unsigned char)(((app_payload+2)>>8)&0xFF);
            buf[p++]=(unsigned char)((app_payload+2)&0xFF);
            memset(buf+p, 0x41, app_payload); p += app_payload;
            tail_n = build_min_lj92(tail, sizeof tail, 2, 2, 1);
            memcpy(buf+p, tail+2, tail_n-2); p += tail_n-2;
            CHECK(write_bytes_file("/tmp/sl_lj92_peakacct.jpg", buf, p) == 0, "write peakacct");

            sl_lj92_reset_peak_memory();
            memset(&h, 0, sizeof h);
            rc = sl_lj92_parse_file("/tmp/sl_lj92_peakacct.jpg", 0, (unsigned)p, &h);
            CHECK(rc == 0, "peakacct parse_file ok");
            CHECK(sl_lj92_peak_memory() == SL_LJ92_SCAN_BUF, "parse_file peak == scan scratch");

            {
                sl_lj92_decoder_t dec;
                sl_lj92_reset_peak_memory();
                rc = sl_lj92_decoder_init_file(&dec, "/tmp/sl_lj92_peakacct.jpg", 0, (unsigned)p, 4096);
                CHECK(rc == 0, "peakacct decoder_init_file ok");
                /* scan scratch freed before input_buf alloc: peak is max(scan, input), not sum */
                CHECK(sl_lj92_peak_memory() == (SL_LJ92_SCAN_BUF > 4096u ? SL_LJ92_SCAN_BUF : 4096u),
                      "decoder init peak no overlap");
                CHECK(sl_lj92_peak_memory() < SL_LJ92_SCAN_BUF + 4096u, "decoder init peak not sum");
                sl_lj92_decoder_close(&dec);
            }
            {
                sl_lj92_decoder_t dec;
                sl_lj92_reset_peak_memory();
                rc = sl_lj92_decoder_init_file(&dec, "/tmp/sl_lj92_peakacct.jpg", 0, (unsigned)p, 8192);
                CHECK(rc == 0, "peakacct decoder_init_file 8k ok");
                {
                    size_t expect = SL_LJ92_SCAN_BUF > sl_lj92_decoder_input_buf_size(&dec)
                                  ? SL_LJ92_SCAN_BUF : sl_lj92_decoder_input_buf_size(&dec);
                    CHECK(sl_lj92_peak_memory() == expect, "decoder init peak == max(scan,input)");
                }
                CHECK(sl_lj92_peak_memory() < SL_LJ92_SCAN_BUF + 8192u, "decoder init peak not sum (8k)");
                sl_lj92_decoder_close(&dec);
            }
            free(buf);
        }
    }

    /* 5) Genuine RAW fixtures (when available) */
    {
        const char *p14 = getenv("SL_TEST_CR2_14BIT");
        const char *p12 = getenv("SL_TEST_CR2");
        const char *paths[2]; int i;
        paths[0] = p12; paths[1] = p14;
        for (i = 0; i < 2; i++) {
            const char *path = paths[i];
            sl_cr2_meta_t m;
            if (!path) continue;
            if (sl_cr2_parse_metadata(path, &m) == 0 && m.ljpeg.valid) {
                sl_lj92_header_t h2;
                sl_lj92_decoder_t dec;
                int rc;
                sl_lj92_reset_peak_memory();
                rc = sl_lj92_parse_file(path, m.raw_offset, m.raw_length, &h2);
                CHECK(rc == 0 && h2.valid, "fixture parse_file ok");
                CHECK(h2.width == m.ljpeg.width && h2.height == m.ljpeg.height, "fixture dims match");
                /* peak should be bounded (no 64KB-1MB header buffer) */
                CHECK(sl_lj92_peak_memory() < 65536u, "fixture parse peak bounded");
                sl_lj92_reset_peak_memory();
                rc = sl_lj92_decoder_init_file(&dec, path, m.raw_offset, m.raw_length, 8192);
                CHECK(rc == 0, "fixture decoder_init_file ok");
                /* init overlap: scan buf + input buf should be small */
                CHECK(sl_lj92_peak_memory() < 65536u, "fixture decoder init peak bounded");
                sl_lj92_decoder_close(&dec);
            }
        }
        if (!p12 && !p14) printf("  (genuine RAW fixtures skipped: env not set)\n");
    }
}

/* ---- CR2 metadata (optional, requires SL_TEST_CR2 env var) ---- */
static void test_cr2_meta(void) {
    const char *path = getenv("SL_TEST_CR2");
    sl_cr2_meta_t m;
    printf("cr2 meta\n");
    if (!path) { printf("  (skipped: SL_TEST_CR2 not set)\n"); return; }
    if (sl_cr2_parse_metadata(path, &m) != 0) { CHECK(0, "cr2 parse failed"); return; }
    CHECK(m.valid == 1, "cr2 valid");
    CHECK(m.width > 0 && m.height > 0, "cr2 dimensions");
    CHECK(m.bits_per_sample == 12 || m.bits_per_sample == 14, "cr2 12/14-bit");
    CHECK(m.ljpeg.valid == 1, "lj92 valid");
    CHECK(m.ljpeg.predictor == 1, "lj92 predictor");
}

static int raw_dev_count_cb(int row, const unsigned char *rgb, int width, void *user) {
    (void)row; (void)rgb; (void)width;
    (*(int *)user)++;
    return 0;
}

/* ---- RAW development pipeline (optional CR2 fixture) ---- */
static void test_raw_dev(void) {
    const char *path = getenv("SL_TEST_CR2");
    sl_image *img = NULL;
    printf("raw dev\n");
    /* black-level correction smoke */
    {
        uint16_t px[4] = { 10, 5, 20, 0 };
        sl_raw_black_level(px, 4, 3);
        CHECK(px[0] == 7 && px[1] == 2 && px[2] == 17 && px[3] == 0, "black level correct");
    }
    /* demosaic smoke on tiny RGGB */
    {
        uint16_t r[2*2] = { 100, 50, 50, 25 };
        sl_image *o = NULL;
        CHECK(sl_raw_demosaic(r, 2, 2, 0, &o) == 0 && o != NULL, "demosaic ok");
        CHECK(o && o->w == 2 && o->h == 2, "demosaic dims");
        sl_image_free(o);
    }
    /* tile-boundary regression: row 7 must see row 8 as below neighbor */
    {
        int w = 4, h = 16, i;
        uint16_t *raw = (uint16_t *)calloc((size_t)w * h, sizeof(uint16_t));
        sl_image *o = NULL;
        if (raw) {
            /* Set row 8, col 0 (even,even = R in RGGB) high; neighbors zero.
             * Demosaicing row 7 col 0 (odd,even = G site) computes R from
             * (prev_row[0] + next_row[0]) / 2 = (row6[0] + row8[0]) / 2. */
            raw[8 * w + 0] = 4095;
            CHECK(sl_raw_demosaic(raw, w, h, 0, &o) == 0 && o != NULL, "boundary demosaic ok");
            if (o) {
                /* row 7, col 0, R channel should be bright (not zero) */
                int rch = o->data[(7 * w + 0) * 3 + 0];
                CHECK(rch > 30, "boundary uses next row below tile edge");
                sl_image_free(o);
            }
            /* Also test the symmetric case: row 8 should see row 7 above. */
            for (i = 0; i < w*h; i++) raw[i] = 0;
            raw[7 * w + 0] = 4095; /* row 7 col 0 is G site; row 8 col 0 is R site */
            o = NULL;
            CHECK(sl_raw_demosaic(raw, w, h, 0, &o) == 0 && o != NULL, "boundary demosaic ok 2");
            if (o) {
                /* row 8, col 0 is R site: rv = curr[0]=0, but G is averaged from
                 * above/below. row 8 col 0 (even,even)=R: gv = (horiz_avg + (prev[0]+next[0])/2)/2
                 * prev=row7 has 4095 at col0. So G should be bright. */
                int gch = o->data[(8 * w + 0) * 3 + 1];
                CHECK(gch > 30, "boundary uses prev row above tile edge");
                sl_image_free(o);
            }
            free(raw);
        }
    }
    /* full pipeline (requires CR2 fixture) */
    if (path) {
        sl_cr2_meta_t meta;
        int meta_ok = (sl_cr2_parse_metadata(path, &meta) == 0);
        if (sl_raw_develop_file(path, &img) == 0 && img) {
            size_t peak = sl_raw_peak_memory();
            CHECK(img->w > 0 && img->h > 0, "raw develop dims");
            CHECK(peak > 0, "raw peak memory");
            if (meta_ok && meta.raw_length > 0) {
                size_t in_buf = sl_cr2_get_input_buf_size();
                if (in_buf > (size_t)meta.raw_length) in_buf = (size_t)meta.raw_length;
                {
                    size_t min_peak = (size_t)img->w * img->h * 3 + in_buf
                        + 3u * (size_t)img->w * sizeof(uint16_t) + (size_t)img->w * 3u
                        + 2u * (size_t)img->w * sizeof(uint16_t);
                    CHECK(peak >= min_peak, "file peak includes bounded input + output");
                }
                CHECK(peak < (size_t)img->w * img->h * 3 + (size_t)meta.raw_length ||
                      (size_t)meta.raw_length <= in_buf,
                      "file peak does not require full compressed segment");
            }
            sl_image_free(img); img = NULL;
        } else {
            CHECK(0, "raw develop failed");
        }
        {
            int rows = 0;
            int rc = sl_raw_develop_stream(path, raw_dev_count_cb, &rows);
            size_t peak = sl_raw_peak_memory();
            CHECK(rc == 0, "raw stream develop ok");
            if (meta_ok) CHECK(rows == meta.height, "raw stream row count");
            if (meta_ok && meta.raw_length > 0) {
                size_t in_buf = sl_cr2_get_input_buf_size();
                if (in_buf > (size_t)meta.raw_length) in_buf = (size_t)meta.raw_length;
                CHECK(peak >= in_buf, "stream peak includes bounded compressed input");
                CHECK(peak < (size_t)meta.raw_length ||
                      (size_t)meta.raw_length <= in_buf,
                      "stream peak does not require full compressed segment");
            }
        }
    } else {
        printf("  (CR2 fixture skipped: SL_TEST_CR2 not set)\n");
    }
}

/* ---- JPEG encoder ---- */
static void test_jpeg(void) {
    printf("jpeg\n");
    {
        int w = 16, h = 16;
        unsigned char *rgb = malloc(w * h * 3);
        for (int i = 0; i < w * h * 3; i++) rgb[i] = (unsigned char)(i % 256);
        size_t peak_before = sl_jpeg_peak_memory();
        int ok = sl_jpeg_write("/tmp/sl_test.jpg", rgb, w * 3, w, h, 75, NULL);
        CHECK(ok == 1, "jpeg write ok");
        /* high-water mark: must at least cover this encoder's 16-row luma band */
        CHECK(sl_jpeg_peak_memory() >= peak_before && sl_jpeg_peak_memory() >= (size_t)16 * w, "jpeg peak memory");
        /* check magic */
        FILE *f = fopen("/tmp/sl_test.jpg", "rb");
        CHECK(f != NULL, "jpeg file exists");
        if (f) {
            unsigned char hdr[2];
            size_t n = fread(hdr, 1, 2, f);
            CHECK(n == 2 && hdr[0] == 0xFF && hdr[1] == 0xD8, "jpeg SOI");
            /* seek end */
            fseek(f, -2, SEEK_END);
            unsigned char tail[2];
            fread(tail, 1, 2, f);
            CHECK(tail[0] == 0xFF && tail[1] == 0xD9, "jpeg EOI");
            fclose(f);
        }
        free(rgb);
    }
    /* streaming row-by-row */
    {
        int w = 8, h = 12;
        unsigned char *rgb = malloc(w * h * 3);
        for (int i = 0; i < w * h * 3; i++) rgb[i] = (unsigned char)((i * 7) % 256);
        sl_jpeg_encoder_t *e = sl_jpeg_begin("/tmp/sl_stream.jpg", w, h, 60, NULL);
        CHECK(e != NULL, "jpeg begin");
        if (e) {
            for (int y = 0; y < h; y++) sl_jpeg_row(e, rgb + y * w * 3);
            int ok = sl_jpeg_end(e);
            CHECK(ok == 1, "jpeg stream ok");
            sl_jpeg_free(e);
        }
        free(rgb);
    }
    /* quality affects size */
    {
        int w = 32, h = 32;
        unsigned char *rgb = malloc(w * h * 3);
        for (int i = 0; i < w * h * 3; i++) rgb[i] = (unsigned char)(i % 256);
        sl_jpeg_write("/tmp/sl_q10.jpg", rgb, w * 3, w, h, 10, NULL);
        sl_jpeg_write("/tmp/sl_q90.jpg", rgb, w * 3, w, h, 90, NULL);
        FILE *a = fopen("/tmp/sl_q10.jpg", "rb");
        FILE *b = fopen("/tmp/sl_q90.jpg", "rb");
        if (a && b) {
            fseek(a, 0, SEEK_END); fseek(b, 0, SEEK_END);
            long sa = ftell(a), sb = ftell(b);
            CHECK(sb >= sa, "higher quality not smaller file");
            /* just ensure both >0 */
            CHECK(sa > 0 && sb > 0, "quality files nonempty");
        }
        if (a) fclose(a);
        if (b) fclose(b);
        free(rgb);
    }
}

/* ---- Bounded compressed RAW input ---- */
static int raw_count_cb(int row, const uint16_t *row_pixels, int width, void *user) {
    (void)row; (void)row_pixels; (void)width;
    (*(int *)user)++;
    return 0;
}

static void test_bounded_raw_input(void) {
    const char *path = getenv("SL_TEST_CR2");
    const char *p14 = getenv("SL_TEST_CR2_14BIT");
    printf("bounded raw input\n");
    /* invalid/edge cases (no fixture required) */
    {
        int rows = 0;
        CHECK(sl_cr2_decode_raw_stream(NULL, raw_count_cb, &rows) != 0, "null path fails");
    }
    CHECK(sl_cr2_decode_raw(NULL, NULL, NULL, NULL) != 0, "null args fail");
    {
        size_t old = sl_cr2_get_input_buf_size();
        sl_cr2_set_input_buf_size(0);
        CHECK(sl_cr2_get_input_buf_size() == SL_LJ92_DEFAULT_INPUT_BUF, "buf size 0 resets default");
        sl_cr2_set_input_buf_size(100);
        CHECK(sl_cr2_get_input_buf_size() >= SL_LJ92_MIN_INPUT_BUF, "buf size clamps to min");
        sl_cr2_set_input_buf_size(old);
    }
    /* malformed / truncated / invalid offset */
    {
        FILE *f = fopen("/tmp/sl_bad.cr2", "wb");
        if (f) { unsigned char bad[64]; memset(bad, 0, sizeof bad); fwrite(bad,1,sizeof bad,f); fclose(f); }
        { int rows = 0; CHECK(sl_cr2_decode_raw_stream("/tmp/sl_bad.cr2", raw_count_cb, &rows) != 0, "malformed CR2 fails"); }
        CHECK(sl_cr2_decode_raw("/tmp/sl_bad.cr2", NULL, NULL, NULL) != 0, "malformed CR2 raw fails");
    }
    {
        /* file that is too short / invalid offset */
        FILE *f = fopen("/tmp/sl_trunc.cr2", "wb");
        if (f) {
            unsigned char h[16] = {'I','I',42,0, 8,0,0,0, 'C','R',2,0, 0,0,0,0};
            fwrite(h,1,16,f); fclose(f);
        }
        { int rows = 0; CHECK(sl_cr2_decode_raw_stream("/tmp/sl_trunc.cr2", raw_count_cb, &rows) != 0, "truncated CR2 fails"); }
    }

    if (!path) printf("  (CR2 fixture skipped: SL_TEST_CR2 not set)\n");
    else {
        sl_cr2_meta_t m;
        uint16_t *ref = NULL; int w = 0, h = 0;
        size_t total, bufs[] = {4096, 8192, 16384, 65536, 131072, 0};
        int i;
        if (sl_cr2_parse_metadata(path, &m) != 0) { CHECK(0, "bounded: meta parse"); return; }
        if (sl_cr2_decode_raw(path, &ref, &w, &h) != 0) { CHECK(0, "bounded: ref decode"); return; }
        total = (size_t)w * h;
        for (i = 0; bufs[i] != 0; i++) {
            int tw = 0, th = 0; uint16_t *dec2 = NULL;
            size_t old = sl_cr2_get_input_buf_size();
            sl_cr2_set_input_buf_size(bufs[i]);
            {
                /* use raw decode which uses configured buffer */
                if (sl_cr2_decode_raw(path, &dec2, &tw, &th) == 0 && dec2) {
                    CHECK(tw == w && th == h, "bounded buf dims match");
                    CHECK(memcmp(ref, dec2, total * sizeof(uint16_t)) == 0, "bounded buf byte-identical");
                    free(dec2);
                } else {
                    CHECK(0, "bounded buf decode failed");
                }
            }
            sl_cr2_set_input_buf_size(old);
        }
        /* truncated real file */
        {
            FILE *src = fopen(path, "rb");
            FILE *dst = fopen("/tmp/sl_trunc_real.cr2", "wb");
            if (src && dst) {
                size_t copy = (size_t)m.raw_offset + (size_t)m.raw_length / 2;
                unsigned char buf[4096]; size_t left = copy, n;
                while (left > 0 && (n = fread(buf,1,left < sizeof buf ? left : sizeof buf, src)) > 0) {
                    fwrite(buf,1,n,dst); left -= n;
                }
                fclose(src); fclose(dst);
                { int rows = 0; CHECK(sl_cr2_decode_raw_stream("/tmp/sl_trunc_real.cr2", raw_count_cb, &rows) != 0,
                      "truncated real CR2 fails safely"); }
            } else { if(src) fclose(src); if(dst) fclose(dst); }
        }
        /* invalid offset */
        {
            FILE *src = fopen(path, "rb");
            FILE *dst = fopen("/tmp/sl_badoff.cr2", "wb");
            if (src && dst) {
                unsigned char *all; long sz;
                fseek(src,0,SEEK_END); sz = ftell(src); fseek(src,0,SEEK_SET);
                all = (unsigned char*)malloc((size_t)sz);
                if (all && fread(all,1,(size_t)sz,src)==(size_t)sz) {
                    /* corrupt raw IFD strip offset tag value at raw_ifd+2+... hard to find; instead corrupt SOI in raw segment */
                    if ((size_t)m.raw_offset + 2 < (size_t)sz) { all[m.raw_offset] = 0x00; all[m.raw_offset+1] = 0x00; }
                    fwrite(all,1,(size_t)sz,dst);
                }
                free(all); fclose(src); fclose(dst);
                { int rows = 0; CHECK(sl_cr2_decode_raw_stream("/tmp/sl_badoff.cr2", raw_count_cb, &rows) != 0,
                      "corrupted raw segment fails safely"); }
            } else { if(src) fclose(src); if(dst) fclose(dst); }
        }
        free(ref);
    }
    /* 14-bit fixture */
    if (p14) {
        uint16_t *ref = NULL, *dec2 = NULL; int w=0,h=0,tw=0,th=0;
        size_t total, old = sl_cr2_get_input_buf_size();
        if (sl_cr2_decode_raw(p14, &ref, &w, &h) == 0 && ref) {
            total = (size_t)w*h;
            sl_cr2_set_input_buf_size(8192);
            if (sl_cr2_decode_raw(p14, &dec2, &tw, &th) == 0 && dec2) {
                CHECK(tw==w && th==h, "14-bit dims match");
                CHECK(memcmp(ref, dec2, total*sizeof(uint16_t)) == 0, "14-bit byte-identical");
                free(dec2);
            } else { CHECK(0, "14-bit bounded decode failed"); }
            sl_cr2_set_input_buf_size(old);
            free(ref);
        } else { CHECK(0, "14-bit ref decode failed"); }
    } else {
        printf("  (14-bit fixture skipped: SL_TEST_CR2_14BIT not set)\n");
    }
}

/* ---- LJ92 restart markers and FF00 stuffing across input-buffer boundaries ----
 * Regression tests for audit 939efc8 findings (BOUNDED_RAW_DECODER_56f4d91_AUDIT.md):
 * restart-marker and byte-stuffing refill-boundary cases were flagged as untested.
 *
 * These tests use independently known expected samples derived from the LJ92
 * predictor/bitstream construction, not decoder-to-decoder comparisons.
 * Production code is not modified; failures are documented.
 */

static void lj92_put_u16(unsigned char *b, size_t *p, unsigned v) {
    b[(*p)++] = (unsigned char)(v >> 8);
    b[(*p)++] = (unsigned char)(v & 0xFF);
}

/* Build a minimal valid lossless JPEG (SOF3, predictor 1) with optional DRI.
 * Entropy is provided as pre-encoded bytes (including any FF00 stuffing and
 * restart markers). Returns malloc'd buffer. */
static unsigned char *lj92_build_stream(int w, int h, int comps, int bits,
                                        int restart_interval,
                                        const uint8_t dht_bits[16],
                                        const uint8_t *dht_vals, int dht_nvals,
                                        const unsigned char *entropy, size_t entropy_len,
                                        size_t *out_len) {
    size_t cap = 256 + (size_t)comps * 3 + 32 + dht_nvals + entropy_len + 16;
    unsigned char *b = (unsigned char *)malloc(cap);
    size_t p = 0;
    if (!b) return NULL;
    /* SOI */
    b[p++] = 0xFF; b[p++] = 0xD8;
    /* SOF3 */
    b[p++] = 0xFF; b[p++] = 0xC3;
    lj92_put_u16(b, &p, (unsigned)(8 + 3 * comps));
    b[p++] = (unsigned char)bits;
    lj92_put_u16(b, &p, (unsigned)h);
    lj92_put_u16(b, &p, (unsigned)w);
    b[p++] = (unsigned char)comps;
    {
        int c;
        for (c = 0; c < comps; c++) {
            b[p++] = (unsigned char)(c + 1);
            b[p++] = 0x11; /* H=1,V=1 */
            b[p++] = 0x00; /* Tq */
        }
    }
    /* DHT (one table, class 0, id 0) */
    b[p++] = 0xFF; b[p++] = 0xC4;
    lj92_put_u16(b, &p, (unsigned)(3 + 16 + dht_nvals));
    b[p++] = 0x00; /* Tc=0, Th=0 */
    memcpy(b + p, dht_bits, 16); p += 16;
    memcpy(b + p, dht_vals, (size_t)dht_nvals); p += (size_t)dht_nvals;
    /* DRI */
    if (restart_interval > 0) {
        b[p++] = 0xFF; b[p++] = 0xDD;
        lj92_put_u16(b, &p, 4);
        lj92_put_u16(b, &p, (unsigned)restart_interval);
    }
    /* SOS */
    b[p++] = 0xFF; b[p++] = 0xDA;
    lj92_put_u16(b, &p, (unsigned)(6 + 2 * comps));
    b[p++] = (unsigned char)comps;
    {
        int c;
        for (c = 0; c < comps; c++) {
            b[p++] = (unsigned char)(c + 1);
            b[p++] = 0x00; /* Td=0, Ta=0 */
        }
    }
    b[p++] = 1; /* Ss = predictor 1 */
    b[p++] = 0; /* Se */
    b[p++] = 0; /* Ah|Al */
    /* entropy + EOI */
    memcpy(b + p, entropy, entropy_len); p += entropy_len;
    b[p++] = 0xFF; b[p++] = 0xD9;
    while (p < 64) b[p++] = 0x00; /* parse_buffer requires n>=64 */
    *out_len = p;
    return b;
}

static void test_lj92_restart_and_stuffing_boundaries(void) {
    printf("lj92 restart/stuffing buffer boundaries\n");

    /* DHT: symbol 0 -> 1-bit code "0", symbol 1 -> 1-bit code "1".
     * This is the minimal 2-symbol table (canonical, fills length 1). */
    uint8_t dht_bits[16];
    uint8_t dht_vals[2] = { 0, 1 };
    memset(dht_bits, 0, sizeof dht_bits);
    dht_bits[0] = 2;

    /* ------------------------------------------------------------------
     * Case 1: Restart marker (RST0 = FF D0) crossing file-buffer boundary.
     *
     * Image: 1x2, 1 component, 8-bit, predictor 1, restart interval 1 MCU.
     * Independently known expected samples (derived from LJ92 spec):
     *   vpred starts at 1<<(8-1)=128.
     *   Row 0, col 0: diff=0, sym 0 ("0"), sample = 128+0 = 128.
     *   Restart at row 1: vpred reset to 128, RST0 skipped.
     *   Row 1, col 0: diff=1, sym 1 ("1") + extra bit 1, sample = 128+1 = 129.
     * Expected: [128, 129].
     *
     * Entropy bytes (hand-constructed, verified below):
     *   0x7F  - row0: bit 0 + 7 padding 1s = 0111_1111
     *   0xFF 0xD0 - RST0 restart marker (byte-aligned after padding)
     *   0xC0  - row1: bits 1,1 + 6 padding 0s = 1100_0000
     * ------------------------------------------------------------------ */
    {
        static const unsigned char entropy[] = { 0x7F, 0xFF, 0xD0, 0xC0 };
        static const int expected[2] = { 128, 129 };
        size_t slen = 0;
        unsigned char *stream = lj92_build_stream(1, 2, 1, 8, 1,
                                                   dht_bits, dht_vals, 2,
                                                   entropy, sizeof entropy, &slen);
        CHECK(stream != NULL, "restart: stream build");
        if (stream) {
            /* Verify known sample via memory decode (independent expected check). */
            sl_lj92_decoder_t dec;
            uint16_t out[2] = { 0xFFFF, 0xFFFF };
            size_t ndiff = 0;
            int rc = sl_lj92_decoder_init(&dec, stream, slen);
            CHECK(rc == 0, "restart: memory init");
            if (rc == 0) {
                rc = sl_lj92_decode_all(&dec, out, 2, &ndiff);
                CHECK(rc == 0, "restart: memory decode ok");
                CHECK(ndiff == 2, "restart: memory ndiff==2");
                CHECK(out[0] == expected[0] && out[1] == expected[1],
                      "restart: memory matches independently known [128,129]");
            }

            /* File-backed decode across buffer sizes. The RST0 bytes (FF D0)
             * appear at entropy offsets 1,2 within the JPEG entropy section;
             * small buffer sizes force refill boundaries around them. */
            {
                FILE *f = fopen("/tmp/sl_lj92_restart.lj92", "wb");
                CHECK(f != NULL, "restart: tmp file open");
                if (f) {
                    size_t wr = fwrite(stream, 1, slen, f);
                    fclose(f);
                    CHECK(wr == slen, "restart: tmp file write");
                    if (wr == slen) {
                        static const size_t bufs[] = {4,5,6,7,8,9,10,11,12,16,32,64,256,0};
                        int bi;
                        for (bi = 0; bufs[bi]; bi++) {
                            sl_lj92_decoder_t fd2;
                            uint16_t fout[2] = { 0xFFFF, 0xFFFF };
                            size_t fnd = 0;
                            int frc = sl_lj92_decoder_init_file(&fd2, "/tmp/sl_lj92_restart.lj92",
                                                                0, (unsigned)slen, bufs[bi]);
                            if (frc == 0) {
                                frc = sl_lj92_decode_all(&fd2, fout, 2, &fnd);
                                if (frc != 0 || fnd != 2 || fout[0] != expected[0] || fout[1] != expected[1]) {
                                    char msg[128];
                                    snprintf(msg, sizeof msg,
                                             "restart: file buf=%u matches [128,129] (got rc=%d nd=%u out=[%d,%d])",
                                             (unsigned)bufs[bi], frc, (unsigned)fnd, fout[0], fout[1]);
                                    CHECK(0, msg);
                                } else {
                                    CHECK(1, "restart: file buf boundary ok");
                                }
                                sl_lj92_decoder_close(&fd2);
                            } else {
                                char msg[96];
                                snprintf(msg, sizeof msg, "restart: file init buf=%u", (unsigned)bufs[bi]);
                                CHECK(0, msg);
                            }
                        }
                    }
                    remove("/tmp/sl_lj92_restart.lj92");
                }
            }
            free(stream);
        }
    }

    /* ------------------------------------------------------------------
     * Case 2: FF00 byte stuffing crossing file-buffer boundary.
     *
     * Image: 1x4, 1 component, 8-bit, predictor 1, no restart.
     * Independently known expected samples (derived from LJ92 spec):
     *   vpred starts at 128.
     *   col 0: diff=+1, sym 1 ("1")+extra 1 -> sample 129, vpred=129
     *   col 1: diff=+1, pred=129,             -> sample 130
     *   col 2: diff=+1, pred=130,             -> sample 131
     *   col 3: diff=+1, pred=131,             -> sample 132
     * Expected: [129,130,131,132].
     *
     * Entropy bits: "11 11 11 11" = 11111111 = 0xFF. In JPEG entropy a
     * literal 0xFF data byte must be byte-stuffed as FF 00. Small
     * file-backed buffer sizes force the FF/00 pair across refill boundaries.
     * ------------------------------------------------------------------ */
    {
        static const unsigned char entropy[] = { 0xFF, 0x00 };
        static const int expected[4] = { 129, 130, 131, 132 };
        size_t slen = 0;
        unsigned char *stream = lj92_build_stream(1, 4, 1, 8, 0,
                                                   dht_bits, dht_vals, 2,
                                                   entropy, sizeof entropy, &slen);
        CHECK(stream != NULL, "stuffing: stream build");
        if (stream) {
            sl_lj92_decoder_t dec;
            uint16_t out[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
            size_t ndiff = 0;
            int rc = sl_lj92_decoder_init(&dec, stream, slen);
            CHECK(rc == 0, "stuffing: memory init");
            if (rc == 0) {
                rc = sl_lj92_decode_all(&dec, out, 4, &ndiff);
                CHECK(rc == 0, "stuffing: memory decode ok");
                CHECK(ndiff == 4, "stuffing: memory ndiff==4");
                CHECK(out[0]==expected[0] && out[1]==expected[1] && out[2]==expected[2] && out[3]==expected[3],
                      "stuffing: memory matches independently known [129,130,131,132]");
            }
            {
                FILE *f = fopen("/tmp/sl_lj92_stuff.lj92", "wb");
                CHECK(f != NULL, "stuffing: tmp file open");
                if (f) {
                    size_t wr = fwrite(stream, 1, slen, f);
                    fclose(f);
                    CHECK(wr == slen, "stuffing: tmp file write");
                    if (wr == slen) {
                        static const size_t bufs[] = {4,5,6,7,8,9,10,11,12,16,32,64,256,0};
                        int bi;
                        for (bi = 0; bufs[bi]; bi++) {
                            sl_lj92_decoder_t fd2;
                            uint16_t fout[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
                            size_t fnd = 0;
                            int frc = sl_lj92_decoder_init_file(&fd2, "/tmp/sl_lj92_stuff.lj92",
                                                                0, (unsigned)slen, bufs[bi]);
                            if (frc == 0) {
                                frc = sl_lj92_decode_all(&fd2, fout, 4, &fnd);
                                if (frc != 0 || fnd != 4 ||
                                    fout[0]!=expected[0] || fout[1]!=expected[1] ||
                                    fout[2]!=expected[2] || fout[3]!=expected[3]) {
                                    char msg[160];
                                    snprintf(msg, sizeof msg,
                                             "stuffing: file buf=%u matches [129,130,131,132] (rc=%d nd=%u out=[%d,%d,%d,%d])",
                                             (unsigned)bufs[bi], frc, (unsigned)fnd, fout[0],fout[1],fout[2],fout[3]);
                                    CHECK(0, msg);
                                } else {
                                    CHECK(1, "stuffing: file buf boundary ok");
                                }
                                sl_lj92_decoder_close(&fd2);
                            } else {
                                char msg[96];
                                snprintf(msg, sizeof msg, "stuffing: file init buf=%u", (unsigned)bufs[bi]);
                                CHECK(0, msg);
                            }
                        }
                    }
                    remove("/tmp/sl_lj92_stuff.lj92");
                }
            }
            free(stream);
        }
    }
}

int main(void) {
    sl_color_init();
    test_fixed();
    test_color();
    test_expo();
    test_multiframe_snr();
    test_tone();
    test_film();
    test_profile_parse();
    test_denoise();
    test_denoise_chroma_saturated();
    test_image_io();
    test_write_errors();
    test_platform_host();
    test_preview();
    test_simulator();
    test_tile();
    test_downscale();
    test_denoise_ex();
    test_calib();
    test_preview_final_consistency();
    test_lut3d();
    test_align();
    test_lj92_entropy();
    test_lj92_incremental_parse();
    test_lj92_restart_and_stuffing_boundaries();
    test_cr2_meta();
    test_cr2_shell_quoting();
    test_jpeg();
    test_raw_dev();
    test_bounded_raw_input();
    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
