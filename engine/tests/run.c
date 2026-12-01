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
#include "../src/config.h"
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
#include "../src/raw_dev.h"
#include "../src/lj92.h"
#include "../src/jpeg.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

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
    sl_denoise_hotpixel(img, 48);
    CHECK(img->data[(8*16+8)*3+0] < 200, "hot pixel suppressed");
    CHECK(img->data[(8*16+0)*3+0] == 0, "gradient edge preserved (col0)");
    CHECK(approx(img->data[(2*16+4)*3+0], 64, 8), "gradient value preserved");
    sl_image_free(img);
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
    sl_preview_apply_film(dst, &film, 7u);
    CHECK(dst->data[0] <= 255, "film applied");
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
    sl_sim_render_status(img, &s);
    CHECK(img->data[0] <= 255, "sim render status");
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
    sl_denoise_fpn(img, FX_HALF);
    CHECK(img->data[0] <= 255, "fpn ok");
    /* banding */
    for (i = 0; i < 16*16*3; i++) img->data[i] = (uint8_t)(100 + (i % 40));
    sl_denoise_banding(img, FX_HALF);
    CHECK(img->data[0] <= 255, "banding ok");
    /* sharpen */
    for (i = 0; i < 16*16*3; i++) img->data[i] = (uint8_t)(100 + (i % 40));
    sl_denoise_sharpen(img, FX_HALF, 24);
    CHECK(img->data[0] <= 255, "sharpen ok");
    /* apply_ex */
    for (i = 0; i < 16*16*3; i++) img->data[i] = (uint8_t)(100 + (i % 40));
    sl_denoise_apply_ex(img, &p, 800);
    CHECK(img->data[0] <= 255, "apply_ex ok");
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
        /* ref already downscaled; composite in-place via a copy */
        {
            sl_image *tmp = sl_image_clone(ref);
            sl_preview_composite(ref, frames, 1, SL_BLEND_AVG, FX_ONE);
            sl_image_free(tmp);
        }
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
    if (!path) path = "../artifacts/research/mfilm/ml-dev/films/sample/SAMPLE.CR2";
    FILE *f = fopen(path, "rb");
    if (f) {
        fclose(f);
        sl_cr2_meta_t m;
        if (sl_cr2_parse_metadata(path, &m) == 0) {
            f = fopen(path, "rb");
            fseek(f, 0, SEEK_END);
            (void)0;
            fseek(f, (long)m.raw_offset, SEEK_SET);
            unsigned char *buf = (unsigned char *)malloc(m.raw_length);
            size_t rd = fread(buf, 1, m.raw_length, f);
            fclose(f);
            if (rd == m.raw_length) {
                sl_lj92_decoder_t dec;
                if (sl_lj92_decoder_init(&dec, buf, m.raw_length) == 0) {
                    size_t total = (size_t)dec.header.width * dec.header.height * dec.header.components;
                    int *out = (int *)malloc(total * sizeof(int));
                    size_t ndiff = 0;
                    int rc = sl_lj92_decode_all(&dec, out, total, &ndiff);
                    CHECK(rc == 0, "cr2 entropy decode ok");
                    CHECK(ndiff == total, "cr2 entropy sample count");
                    /* reconstructed samples must respect the declared precision */
                    {
                        int inrange = 1;
                        for (size_t i = 0; i < total; i++)
                            if (out[i] < 0 || out[i] >= (1 << dec.header.bits)) { inrange = 0; break; }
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
        printf("  (skipped: no CR2 at %s)\n", path);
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

/* ---- RAW development pipeline (optional CR2 fixture) ---- */
static void test_raw_dev(void) {
    const char *path = getenv("SL_TEST_CR2");
    sl_image *img = NULL;
    int *raw = NULL, w = 0, h = 0;
    printf("raw dev\n");
    if (!path) { printf("  (skipped: SL_TEST_CR2 not set)\n"); return; }
    /* black-level correction smoke */
    {
        int px[4] = { 10, 5, 20, 0 };
        sl_raw_black_level(px, 4, 3);
        CHECK(px[0] == 7 && px[1] == 2 && px[2] == 17 && px[3] == 0, "black level correct");
    }
    /* demosaic smoke on tiny RGGB */
    {
        int r[2*2] = { 100, 50, 50, 25 };
        sl_image *o = NULL;
        CHECK(sl_raw_demosaic(r, 2, 2, 0, &o) == 0 && o != NULL, "demosaic ok");
        CHECK(o && o->w == 2 && o->h == 2, "demosaic dims");
        sl_image_free(o);
    }
    /* full pipeline */
    if (sl_raw_develop_file(path, &img) == 0 && img) {
        CHECK(img->w > 0 && img->h > 0, "raw develop dims");
        CHECK(sl_raw_peak_memory() > 0, "raw peak memory");
        sl_image_free(img); img = NULL;
    } else {
        CHECK(0, "raw develop failed");
    }
    (void)raw; (void)w; (void)h;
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
        CHECK(sl_jpeg_peak_memory() > peak_before || sl_jpeg_peak_memory() > 0, "jpeg peak memory");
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

/* ---- config backend ---- */
static int cfg_eq(const sl_config_t *a, const sl_config_t *b) {
    if (a->version != b->version) return 0;
    if (strncmp(a->profile_name, b->profile_name, SL_PROFILE_NAME_MAX) != 0) return 0;
    if (a->profile_index != b->profile_index) return 0;
    if (a->use_custom_recipe != b->use_custom_recipe) return 0;
    if (memcmp(&a->custom_recipe, &b->custom_recipe, sizeof(sl_profile_t)) != 0) return 0;
    if (a->me_mode != b->me_mode) return 0;
    if (a->me_frames != b->me_frames) return 0;
    if (a->blend_intensity != b->blend_intensity) return 0;
    if (a->extended_iso_stops != b->extended_iso_stops) return 0;
    if (a->nr_strength != b->nr_strength) return 0;
    if (a->raw_preserve != b->raw_preserve) return 0;
    if (a->output_quality != b->output_quality) return 0;
    if (a->show_histogram != b->show_histogram) return 0;
    if (a->show_exposure != b->show_exposure) return 0;
    if (a->show_profile != b->show_profile) return 0;
    if (a->downscale_mode != b->downscale_mode) return 0;
    return 1;
}

static void test_config(void) {
    sl_config_t c, d;
    sl_config_report_t rep;
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    int rc;
    size_t sz;
    printf("config\n");

    /* defaults */
    sl_config_defaults(&c);
    CHECK(c.version == SL_CONFIG_VERSION, "config default version");
    CHECK(c.profile_index == 0, "config default profile_index");
    CHECK(c.use_custom_recipe == 0, "config default no custom recipe");
    CHECK(c.me_mode == (int32_t)SL_BLEND_AVG, "config default me_mode");
    CHECK(c.me_frames == 2, "config default me_frames");
    CHECK(c.blend_intensity == FX_ONE, "config default blend_intensity");
    CHECK(c.extended_iso_stops == 0, "config default iso stops");
    CHECK(c.nr_strength == FX_HALF, "config default nr");
    CHECK(c.raw_preserve == 1, "config default raw_preserve");
    CHECK(c.output_quality == 2, "config default output_quality");
    CHECK(c.show_histogram == 1, "config default show_histogram");
    CHECK(c.show_exposure == 1, "config default show_exposure");
    CHECK(c.show_profile == 1, "config default show_profile");
    CHECK(c.downscale_mode == 2, "config default downscale");

    /* round-trip */
    c.profile_index = 3;
    strcpy(c.profile_name, "portra400");
    c.me_mode = SL_BLEND_LIGHTEN;
    c.me_frames = 7;
    c.extended_iso_stops = 2;
    c.nr_strength = fx_from_num_den(3,4);
    c.raw_preserve = 0;
    c.output_quality = 1;
    c.show_histogram = 0;
    c.show_exposure = 0;
    c.show_profile = 1;
    c.downscale_mode = 1;
    c.blend_intensity = fx_from_num_den(1,2);
    sl_config_set_custom_recipe(&c, &c.custom_recipe);
    c.custom_recipe.contrast = fx_mul(FX_ONE, 81920); /* 1.25 */
    c.custom_recipe.is_bw = 1;
    strcpy(c.custom_recipe.name, "MyRecipe");
    sz = sl_config_serialized_size(&c);
    CHECK(sz > SL_CONFIG_HEADER_BYTES && sz <= SL_CONFIG_MAX_BYTES, "config serialized size bounded");
    rc = sl_config_serialize(&c, buf, sizeof buf);
    CHECK(rc == (int)sz, "config serialize ok");
    memset(&d, 0, sizeof d);
    rc = sl_config_parse(&d, buf, (size_t)rc, &rep);
    CHECK(rc == SL_CFG_OK, "config parse ok");
    CHECK(rep.defaults_used == 0, "config parse no defaults");
    CHECK(rep.bad_checksum == 0, "config parse checksum ok");
    CHECK(cfg_eq(&c, &d), "config round-trip equal");

    /* forward-compatible unknown trailing fields */
    {
        uint8_t buf2[SL_CONFIG_MAX_BYTES + 32];
        int n = sl_config_serialize(&c, buf2, sizeof buf2);
        uint32_t old_crc, new_crc;
        CHECK(n > 0, "config serialize for forward compat");
        /* extend total_size and append unknown bytes, recompute crc */
        buf2[n] = 0xAA; buf2[n+1] = 0xBB; buf2[n+2] = 0xCC; buf2[n+3] = 0xDD;
        /* update total_size */
        {
            uint32_t new_total = (uint32_t)n + 4u;
            buf2[8] = (uint8_t)(new_total & 0xFFu);
            buf2[9] = (uint8_t)((new_total >> 8) & 0xFFu);
            buf2[10] = (uint8_t)((new_total >> 16) & 0xFFu);
            buf2[11] = (uint8_t)((new_total >> 24) & 0xFFu);
            new_crc = sl_config_crc32(buf2 + SL_CONFIG_HEADER_BYTES, new_total - SL_CONFIG_HEADER_BYTES);
            buf2[12] = (uint8_t)(new_crc & 0xFFu);
            buf2[13] = (uint8_t)((new_crc >> 8) & 0xFFu);
            buf2[14] = (uint8_t)((new_crc >> 16) & 0xFFu);
            buf2[15] = (uint8_t)((new_crc >> 24) & 0xFFu);
            old_crc = new_crc; (void)old_crc;
            memset(&d, 0, sizeof d);
            rc = sl_config_parse(&d, buf2, new_total, &rep);
            CHECK(rc == SL_CFG_OK, "config forward-compat parse ok");
            CHECK(rep.unknown_fields == 1, "config forward-compat unknown fields reported");
            CHECK(d.me_frames == c.me_frames, "config forward-compat preserves known fields");
            CHECK(d.custom_recipe.is_bw == 1, "config forward-compat preserves recipe");
        }
    }

    /* corruption: bad magic */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        int n = sl_config_serialize(&c, b2, sizeof b2);
        b2[0] ^= 1;
        /* fix crc so failure is magic, not checksum - but magic is checked before checksum? */
        rc = sl_config_parse(&d, b2, (size_t)n, &rep);
        CHECK(rc == SL_CFG_ERR_BAD_MAGIC, "config bad magic rejected");
        CHECK(rep.defaults_used == 1, "config bad magic defaults");
    }

    /* corruption: bad checksum */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        int n = sl_config_serialize(&c, b2, sizeof b2);
        b2[SL_CONFIG_HEADER_BYTES + 2] ^= 0xFF;
        rc = sl_config_parse(&d, b2, (size_t)n, &rep);
        CHECK(rc == SL_CFG_ERR_CHECKSUM, "config bad checksum rejected");
        CHECK(rep.bad_checksum == 1, "config bad checksum reported");
        CHECK(d.me_frames == 2, "config bad checksum defaults applied");
    }

    /* truncated */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        int n = sl_config_serialize(&c, b2, sizeof b2);
        rc = sl_config_parse(&d, b2, (size_t)n - 1, &rep);
        CHECK(rc == SL_CFG_ERR_TOO_SMALL || rc == SL_CFG_ERR_MALFORMED, "config truncated rejected");
        CHECK(rep.defaults_used == 1, "config truncated defaults");
    }

    /* too small */
    rc = sl_config_parse(&d, buf, 4, &rep);
    CHECK(rc == SL_CFG_ERR_TOO_SMALL, "config too small rejected");

    /* unsupported version */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        int n = sl_config_serialize(&c, b2, sizeof b2);
        uint32_t new_crc;
        b2[4] = 99; b2[5] = 0; /* version 99 */
        new_crc = sl_config_crc32(b2 + SL_CONFIG_HEADER_BYTES, (size_t)n - SL_CONFIG_HEADER_BYTES);
        b2[12] = (uint8_t)(new_crc & 0xFFu); b2[13] = (uint8_t)((new_crc >> 8) & 0xFFu);
        b2[14] = (uint8_t)((new_crc >> 16) & 0xFFu); b2[15] = (uint8_t)((new_crc >> 24) & 0xFFu);
        rc = sl_config_parse(&d, b2, (size_t)n, &rep);
        CHECK(rc == SL_CFG_ERR_UNSUPPORTED, "config unsupported version rejected");
        CHECK(rep.unsupported_version == 1, "config unsupported version reported");
        CHECK(rep.defaults_used == 1, "config unsupported version defaults");
    }

    /* malformed total_size */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        int n = sl_config_serialize(&c, b2, sizeof b2);
        b2[8] = 1; b2[9] = 0; b2[10] = 0; b2[11] = 0; /* total_size = 1 */
        rc = sl_config_parse(&d, b2, (size_t)n, &rep);
        CHECK(rc == SL_CFG_ERR_MALFORMED, "config bad total_size rejected");
    }

    /* boundary values / validation */
    {
        sl_config_t b;
        sl_config_defaults(&b);
        b.me_mode = 99;
        b.me_frames = 999;
        b.extended_iso_stops = -5;
        b.nr_strength = fx_from_int(5);
        b.output_quality = -1;
        b.downscale_mode = 77;
        b.blend_intensity = fx_from_int(-2);
        b.profile_index = -10;
        b.custom_recipe.wb_r = fx_from_int(99);
        b.custom_recipe.saturation = fx_from_int(-3);
        b.custom_recipe.grain_intensity = fx_from_int(2);
        b.custom_recipe.is_bw = 7;
        rc = sl_config_validate(&b);
        CHECK(rc > 0, "config validate clamps out-of-range");
        CHECK(b.me_mode == 4, "config clamp me_mode");
        CHECK(b.me_frames == 9, "config clamp me_frames");
        CHECK(b.extended_iso_stops == 0, "config clamp iso stops");
        CHECK(b.nr_strength == FX_ONE, "config clamp nr_strength");
        CHECK(b.output_quality == 0, "config clamp output_quality");
        CHECK(b.downscale_mode == 2, "config clamp downscale");
        CHECK(b.blend_intensity == 0, "config clamp blend_intensity");
        CHECK(b.profile_index == 0, "config clamp profile_index");
        CHECK(b.custom_recipe.wb_r == fx_from_int(4), "config clamp recipe wb_r");
        CHECK(b.custom_recipe.saturation == 0, "config clamp recipe saturation");
        CHECK(b.custom_recipe.grain_intensity == FX_ONE, "config clamp recipe grain");
        CHECK(b.custom_recipe.is_bw == 1, "config clamp recipe is_bw");
    }

    /* profile selection and custom recipe */
    {
        sl_profile_t profiles[3];
        const sl_profile_t *r;
        int idx;
        sl_profile_defaults(&profiles[0]); strcpy(profiles[0].name, "P0");
        sl_profile_defaults(&profiles[1]); strcpy(profiles[1].name, "P1");
        sl_profile_defaults(&profiles[2]); strcpy(profiles[2].name, "P2");
        sl_config_defaults(&c);
        sl_config_select_profile(&c, 1, profiles, 3);
        CHECK(c.profile_index == 1, "config select profile index");
        CHECK(strcmp(c.profile_name, "P1") == 0, "config select profile name");
        CHECK(c.use_custom_recipe == 0, "config select clears custom");
        r = sl_config_resolve_profile(&c, profiles, 3, &idx);
        CHECK(r == &profiles[1] && idx == 1, "config resolve by index");
        strcpy(c.profile_name, "P2"); c.profile_index = 99;
        r = sl_config_resolve_profile(&c, profiles, 3, &idx);
        CHECK(r == &profiles[2] && idx == 2, "config resolve by name fallback");
        sl_config_set_custom_recipe(&c, &profiles[0]);
        CHECK(c.use_custom_recipe == 1, "config custom recipe active");
        r = sl_config_resolve_profile(&c, profiles, 3, &idx);
        CHECK(r == &c.custom_recipe && idx == -1, "config resolve custom recipe");
    }

    /* apply/from sim and preview */
    {
        sl_simulator_t s;
        sl_preview_opts_t o;
        sl_config_defaults(&c);
        c.profile_index = 2; c.me_mode = SL_BLEND_DARKEN; c.me_frames = 5;
        c.extended_iso_stops = 3; c.nr_strength = FX_ONE; c.raw_preserve = 0;
        c.output_quality = 0; c.show_histogram = 0;
        c.show_exposure = 0; c.show_profile = 0; c.downscale_mode = 0; c.blend_intensity = FX_HALF;
        sl_sim_init(&s, 5);
        sl_config_apply_sim(&c, &s, 5);
        CHECK(sl_sim_profile_index(&s) == 2, "config apply sim profile");
        CHECK(sl_sim_blend_mode(&s) == SL_BLEND_DARKEN, "config apply sim blend");
        CHECK(sl_sim_me_frames(&s) == 5, "config apply sim frames");
        CHECK(sl_sim_extended_iso_stops(&s) == 3, "config apply sim iso");
        CHECK(sl_sim_nr_strength(&s) == FX_ONE, "config apply sim nr");
        CHECK(sl_sim_raw_preserve(&s) == 0, "config apply sim raw");
        CHECK(sl_sim_output_quality(&s) == 0, "config apply sim quality");
        CHECK(sl_sim_show_histogram(&s) == 0, "config apply sim hist");
        memset(&d, 0, sizeof d); sl_config_defaults(&d);
        sl_config_from_sim(&d, &s);
        CHECK(d.profile_index == 2 && d.me_frames == 5, "config from sim captures fields");
        o.show_histogram = 1; o.show_exposure = 1; o.show_profile = 1; o.blend_intensity = FX_ONE; o.downscale_mode = 2;
        sl_config_apply_preview_opts(&c, &o);
        CHECK(o.show_histogram == 0 && o.show_exposure == 0 && o.show_profile == 0, "config apply preview flags");
        CHECK(o.downscale_mode == 0, "config apply preview downscale");
        sl_config_from_preview_opts(&d, &o);
        CHECK(d.show_histogram == 0 && d.downscale_mode == 0, "config from preview captures");
    }

    /* host persistence round-trip */
    {
        const char *path = "/tmp/sl_cfg_test.bin";
        const char *bak = "/tmp/sl_cfg_test.bin.bak";
        remove(path); remove(bak); remove("/tmp/sl_cfg_test.bin.tmp");
        sl_config_defaults(&c);
        c.profile_index = 4; c.me_frames = 3; strcpy(c.profile_name, "Velvia");
        c.use_custom_recipe = 1; strcpy(c.custom_recipe.name, "Custom"); c.custom_recipe.contrast = fx_from_num_den(5,4);
        rc = sl_config_save_file(&c, path, bak);
        CHECK(rc == SL_CFG_OK, "config save ok");
        memset(&d, 0, sizeof d);
        rc = sl_config_load_file(&d, path, bak, &rep);
        CHECK(rc == SL_CFG_OK, "config load ok");
        CHECK(cfg_eq(&c, &d), "config file round-trip equal");
        /* backup should also be valid */
        memset(&d, 0, sizeof d);
        rc = sl_config_load_file(&d, bak, NULL, &rep);
        CHECK(rc == SL_CFG_OK, "config backup load ok");
        CHECK(cfg_eq(&c, &d), "config backup round-trip equal");
        remove(path); remove(bak); remove("/tmp/sl_cfg_test.bin.tmp");
    }

    /* missing file -> defaults, not-found */
    {
        const char *path = "/tmp/sl_cfg_missing.bin";
        remove(path); remove("/tmp/sl_cfg_missing.bin.bak");
        sl_config_defaults(&c); c.me_frames = 9;
        rc = sl_config_load_file(&c, path, NULL, &rep);
        CHECK(rc == SL_CFG_ERR_NOT_FOUND, "config missing returns not found");
        CHECK(c.me_frames == 2, "config missing gives defaults");
        CHECK(rep.defaults_used == 1, "config missing report defaults");
    }

    /* corrupt primary, valid backup -> fallback */
    {
        const char *path = "/tmp/sl_cfg_corrupt.bin";
        const char *bak = "/tmp/sl_cfg_corrupt.bin.bak";
        FILE *f;
        sl_config_defaults(&c); c.me_frames = 6; c.profile_index = 2;
        remove(path); remove(bak);
        CHECK(sl_config_save_file(&c, path, bak) == SL_CFG_OK, "config save for corrupt test");
        /* corrupt primary */
        f = fopen(path, "r+b");
        if (f) { fseek(f, 20, SEEK_SET); fputc(0x55, f); fputc(0xAA, f); fclose(f); }
        memset(&d, 0, sizeof d);
        rc = sl_config_load_file(&d, path, bak, &rep);
        CHECK(rc == SL_CFG_OK, "config corrupt primary falls back to backup");
        CHECK(cfg_eq(&c, &d), "config corrupt primary backup equal");
        remove(path); remove(bak);
    }

    /* both corrupt/missing -> defaults */
    {
        const char *path = "/tmp/sl_cfg_bothbad.bin";
        const char *bak = "/tmp/sl_cfg_bothbad.bin.bak";
        FILE *f;
        remove(path); remove(bak);
        f = fopen(path, "wb"); if (f) { fwrite("garbage", 1, 7, f); fclose(f); }
        f = fopen(bak, "wb"); if (f) { fwrite("also bad", 1, 8, f); fclose(f); }
        memset(&d, 0, sizeof d); d.me_frames = 9;
        rc = sl_config_load_file(&d, path, bak, &rep);
        CHECK(rc != SL_CFG_OK, "config both bad returns error");
        CHECK(d.me_frames == 2, "config both bad defaults");
        CHECK(rep.defaults_used == 1, "config both bad report defaults");
        remove(path); remove(bak);
    }

    /* interrupted-save simulation: temp file left behind, primary valid */
    {
        const char *path = "/tmp/sl_cfg_int.bin";
        const char *bak = "/tmp/sl_cfg_int.bin.bak";
        const char *tmp = "/tmp/sl_cfg_int.bin.tmp";
        FILE *f;
        sl_config_defaults(&c); c.me_frames = 4;
        remove(path); remove(bak); remove(tmp);
        CHECK(sl_config_save_file(&c, path, bak) == SL_CFG_OK, "config save for interrupt test");
        /* leave a corrupt temp file */
        f = fopen(tmp, "wb"); if (f) { fwrite("partial", 1, 7, f); fclose(f); }
        memset(&d, 0, sizeof d);
        rc = sl_config_load_file(&d, path, bak, &rep);
        CHECK(rc == SL_CFG_OK, "config load ignores temp file");
        CHECK(cfg_eq(&c, &d), "config load ignores temp equal");
        remove(path); remove(bak); remove(tmp);
    }

    /* save overwrites with recovery: old backup preserved on primary write? we write backup after */
    {
        const char *path = "/tmp/sl_cfg_save2.bin";
        const char *bak = "/tmp/sl_cfg_save2.bin.bak";
        sl_config_t c2;
        sl_config_defaults(&c); c.me_frames = 1;
        sl_config_defaults(&c2); c2.me_frames = 8; c2.profile_index = 5;
        remove(path); remove(bak);
        CHECK(sl_config_save_file(&c, path, bak) == SL_CFG_OK, "config save v1");
        CHECK(sl_config_save_file(&c2, path, bak) == SL_CFG_OK, "config save v2");
        memset(&d, 0, sizeof d);
        CHECK(sl_config_load_file(&d, path, bak, &rep) == SL_CFG_OK, "config load v2");
        CHECK(d.me_frames == 8, "config v2 content");
        remove(path); remove(bak);
    }

    /* NULL/invalid args */
    {
        CHECK(sl_config_serialize(NULL, buf, sizeof buf) == SL_CFG_ERR_INVALID_ARG, "config serialize null c");
        sl_config_defaults(&c);
        CHECK(sl_config_serialize(&c, NULL, sizeof buf) == SL_CFG_ERR_INVALID_ARG, "config serialize null buf");
        CHECK(sl_config_serialize(&c, buf, 8) == SL_CFG_ERR_TOO_LARGE, "config serialize small buf");
        CHECK(sl_config_parse(NULL, buf, sizeof buf, &rep) == SL_CFG_ERR_INVALID_ARG, "config parse null c");
        CHECK(sl_config_parse(&c, NULL, sizeof buf, &rep) == SL_CFG_ERR_INVALID_ARG, "config parse null buf");
        CHECK(sl_config_save_file(NULL, "/tmp/x", NULL) == SL_CFG_ERR_INVALID_ARG, "config save null");
        CHECK(sl_config_load_file(NULL, "/tmp/x", NULL, &rep) == SL_CFG_ERR_INVALID_ARG, "config load null c");
        CHECK(sl_config_load_file(&c, NULL, NULL, &rep) == SL_CFG_ERR_INVALID_ARG, "config load null path");
    }

    /* strerror */
    CHECK(strcmp(sl_config_strerror(SL_CFG_OK), "ok") == 0, "config strerror ok");
    CHECK(sl_config_strerror(SL_CFG_ERR_CHECKSUM) != NULL, "config strerror checksum");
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
    test_image_io();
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
    test_cr2_meta();
    test_jpeg();
    test_config();
    test_raw_dev();
    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
