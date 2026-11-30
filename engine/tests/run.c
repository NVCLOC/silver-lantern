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
    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
