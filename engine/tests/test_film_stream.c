/* test_film_stream.c - streaming spatial film effects regression tests. [HOST] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../src/fixed.h"
#include "../src/color.h"
#include "../src/film.h"
#include "../src/profile_io.h"
#include "../src/image.h"
#include "../src/grain.h"
#include "../src/jpeg.h"
#include "../src/raw_dev.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { if (cond) { g_pass++; } else { g_fail++; printf("  FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); } } while(0)

typedef struct { unsigned char *buf; int w, h; } cap_t;
static int cap_emit(int y, const unsigned char *rgb, int w, void *u) {
    cap_t *c = (cap_t *)u;
    if (y < 0 || y >= c->h || w != c->w) return -1;
    memcpy(c->buf + (size_t)y * w * 3, rgb, (size_t)w * 3);
    return 0;
}

static void fill_pattern(unsigned char *buf, int w, int h, int seed) {
    int x, y;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
        int i = (y*w+x)*3;
        buf[i+0] = (unsigned char)((x*7 + y*13 + seed*3) & 0xFF);
        buf[i+1] = (unsigned char)((x*3 + y*17 + seed*5 + 50) & 0xFF);
        buf[i+2] = (unsigned char)((x*11 + y*5 + seed*7 + 100) & 0xFF);
    }
}

static int max_abs_diff(const unsigned char *a, const unsigned char *b, int n) {
    int i, m = 0;
    for (i = 0; i < n; i++) { int d = abs((int)a[i] - (int)b[i]); if (d > m) m = d; }
    return m;
}

static int run_stream(const sl_film_t *film, uint32_t seed, const unsigned char *in, int w, int h, unsigned char *out) {
    cap_t cap; sl_film_stream_t *fs; int y;
    cap.buf = out; cap.w = w; cap.h = h;
    fs = sl_film_stream_new(w, h, film, seed, cap_emit, &cap);
    if (!fs) return -1;
    for (y = 0; y < h; y++) {
        if (sl_film_stream_push(fs, y, in + (size_t)y*w*3, w) != 0) { sl_film_stream_free(fs); return -1; }
    }
    if (sl_film_stream_finish(fs) != 0) { sl_film_stream_free(fs); return -1; }
    sl_film_stream_free(fs);
    return 0;
}

static void render_full(const sl_film_t *film, uint32_t seed, const unsigned char *in, int w, int h, unsigned char *out) {
    sl_image *img = sl_image_new(w, h);
    if (!img) return;
    memcpy(img->data, in, (size_t)w*h*3);
    sl_film_render_image(film, img, seed);
    memcpy(out, img->data, (size_t)w*h*3);
    sl_image_free(img);
}

static void test_deterministic(void) {
    int w=64, h=48, n=w*h*3;
    unsigned char *in=malloc(n), *a=malloc(n), *b=malloc(n);
    sl_profile_t p; sl_film_t f;
    printf("deterministic output\n");
    sl_profile_defaults(&p);
    p.grain_intensity = FX_HALF;
    p.halation_intensity = (fx_t)((0.3)*(double)FX_ONE+0.5);
    p.halation_radius = fx_from_int(2);
    p.bloom = (fx_t)((0.2)*(double)FX_ONE+0.5);
    sl_film_compile(&f, &p);
    fill_pattern(in,w,h,1);
    CHECK(run_stream(&f, 123, in, w, h, a) == 0, "stream run a");
    CHECK(run_stream(&f, 123, in, w, h, b) == 0, "stream run b");
    CHECK(max_abs_diff(a,b,n) == 0, "same seed identical");
    CHECK(run_stream(&f, 124, in, w, h, b) == 0, "stream run different seed");
    CHECK(max_abs_diff(a,b,n) > 0, "different seed changes output (negative control)");
    free(in); free(a); free(b);
}

static void test_effects_independent_and_combined(void) {
    int w=72, h=56, n=w*h*3;
    unsigned char *in=malloc(n), *base=malloc(n), *out=malloc(n);
    sl_profile_t p; sl_film_t f;
    printf("effects independent and combined\n");
    fill_pattern(in,w,h,2);
    /* base: no spatial effects */
    sl_profile_defaults(&p);
    sl_film_compile(&f, &p);
    CHECK(run_stream(&f, 7, in, w, h, base) == 0, "base run");
    /* grain only */
    sl_profile_defaults(&p); p.grain_intensity = (fx_t)((0.4)*(double)FX_ONE+0.5); p.grain_size = FX_ONE;
    sl_film_compile(&f, &p);
    CHECK(run_stream(&f, 7, in, w, h, out) == 0, "grain run");
    CHECK(max_abs_diff(base,out,n) > 0, "grain alters output");
    /* halation only */
    sl_profile_defaults(&p); p.halation_intensity = (fx_t)((0.5)*(double)FX_ONE+0.5); p.halation_radius = fx_from_int(3);
    sl_film_compile(&f, &p);
    CHECK(run_stream(&f, 7, in, w, h, out) == 0, "halation run");
    CHECK(max_abs_diff(base,out,n) > 0, "halation alters output");
    /* bloom only */
    sl_profile_defaults(&p); p.bloom = (fx_t)((0.5)*(double)FX_ONE+0.5);
    sl_film_compile(&f, &p);
    CHECK(run_stream(&f, 7, in, w, h, out) == 0, "bloom run");
    CHECK(max_abs_diff(base,out,n) > 0, "bloom alters output");
    /* combined */
    sl_profile_defaults(&p);
    p.grain_intensity = (fx_t)((0.3)*(double)FX_ONE+0.5); p.grain_size = FX_ONE;
    p.halation_intensity = (fx_t)((0.4)*(double)FX_ONE+0.5); p.halation_radius = fx_from_int(2);
    p.bloom = (fx_t)((0.3)*(double)FX_ONE+0.5);
    sl_film_compile(&f, &p);
    CHECK(run_stream(&f, 7, in, w, h, out) == 0, "combined run");
    CHECK(max_abs_diff(base,out,n) > 0, "combined alters output");
    free(in); free(base); free(out);
}

static void test_negative_controls_disabled(void) {
    int w=64, h=64, n=w*h*3;
    unsigned char *in=malloc(n), *a=malloc(n), *b=malloc(n);
    sl_profile_t p; sl_film_t f;
    printf("negative controls disabled\n");
    fill_pattern(in,w,h,3);
    /* grain disabled: changing seed must not change output */
    sl_profile_defaults(&p); p.grain_intensity = 0; p.halation_intensity = 0; p.bloom = 0;
    sl_film_compile(&f, &p);
    CHECK(run_stream(&f, 1, in, w, h, a) == 0, "disabled a");
    CHECK(run_stream(&f, 999, in, w, h, b) == 0, "disabled b");
    CHECK(max_abs_diff(a,b,n) == 0, "disabled grain seed no effect");
    /* halation disabled vs enabled on bright image */
    {
        int x,y; for(y=0;y<h;y++) for(x=0;x<w;x++){ int i=(y*w+x)*3; in[i]=250; in[i+1]=250; in[i+2]=250; }
        sl_profile_defaults(&p); p.halation_intensity = 0; sl_film_compile(&f,&p);
        CHECK(run_stream(&f, 0, in, w, h, a) == 0, "hal off");
        sl_profile_defaults(&p); p.halation_intensity = (fx_t)((0.5)*(double)FX_ONE+0.5); p.halation_radius=fx_from_int(2); sl_film_compile(&f,&p);
        CHECK(run_stream(&f, 0, in, w, h, b) == 0, "hal on");
        CHECK(max_abs_diff(a,b,n) > 0, "halation disabled!=enabled");
    }
    free(in); free(a); free(b);
}

static void test_match_full_image_all_profiles(void) {
    const char *profiles[] = {
        "profiles/portra160.film","profiles/portra400.film","profiles/ektar100.film",
        "profiles/velvia50.film","profiles/provia100f.film","profiles/superia400.film",
        "profiles/gold200.film","profiles/ultramax400.film","profiles/cinestill800t.film",
        "profiles/trix400.film","profiles/hp5plus.film","profiles/tmax3200.film","profiles/delta3200.film",NULL
    };
    int dims[][2] = {{64,48},{65,49},{128,96},{96,80},{17,19}};
    int di, pi;
    printf("match full-image for all profiles/dims\n");
    for (di=0; di<5; di++) {
        int w=dims[di][0], h=dims[di][1], n=w*h*3;
        unsigned char *in=malloc(n), *full=malloc(n), *stream=malloc(n);
        fill_pattern(in,w,h,di+10);
        for (pi=0; profiles[pi]; pi++) {
            sl_profile_t prof; sl_film_t film; int md;
            char msg[256];
            if (sl_profile_load_file(&prof, profiles[pi]) != 0) {
                char alt[256]; snprintf(alt,sizeof alt,"engine/%s",profiles[pi]);
                if (sl_profile_load_file(&prof, alt) != 0) { CHECK(0,"profile load"); continue; }
            }
            sl_film_compile(&film, &prof);
            render_full(&film, 42u+di, in, w, h, full);
            CHECK(run_stream(&film, 42u+di, in, w, h, stream) == 0, "stream run");
            md = max_abs_diff(full, stream, n);
            snprintf(msg, sizeof msg, "match %s %dx%d maxdiff=%d", profiles[pi], w, h, md);
            CHECK(md == 0, msg);
        }
        free(in); free(full); free(stream);
    }
}

static void test_jpeg_boundaries_and_dimensions(void) {
    /* exercise sizes that stress 16-row MCU boundaries */
    int dims[][2] = {{16,16},{17,17},{31,33},{32,32},{64,65},{80,79}};
    int di;
    printf("jpeg boundaries and dimensions\n");
    for (di=0; di<6; di++) {
        int w=dims[di][0], h=dims[di][1], n=w*h*3;
        unsigned char *in=malloc(n), *out=malloc(n), *full=malloc(n);
        sl_profile_t p; sl_film_t f;
        fill_pattern(in,w,h,di+20);
        sl_profile_defaults(&p);
        p.grain_intensity = (fx_t)((0.25)*(double)FX_ONE+0.5);
        p.halation_intensity = (fx_t)((0.2)*(double)FX_ONE+0.5);
        p.halation_radius = fx_from_int(2);
        p.bloom = (fx_t)((0.15)*(double)FX_ONE+0.5);
        sl_film_compile(&f,&p);
        CHECK(run_stream(&f, 9, in, w, h, out)==0, "stream dim");
        render_full(&f, 9, in, w, h, full);
        CHECK(max_abs_diff(out,full,n)==0, "dim matches full");
        /* encode to JPEG and ensure it succeeds (no boundary crash/corruption) */
        {
            sl_jpeg_encoder_t *j = sl_jpeg_begin(NULL, w, h, 90, NULL);
            int y, ok;
            CHECK(j != NULL, "jpeg begin");
            if (j) {
                for (y=0;y<h;y++) sl_jpeg_rows(j, out + (size_t)y*w*3, w*3, 1);
                ok = sl_jpeg_end(j);
                CHECK(ok == 1, "jpeg end");
                CHECK(sl_jpeg_data(j, (size_t*)&y) != NULL, "jpeg data");
                sl_jpeg_free(j);
            }
        }
        free(in); free(out); free(full);
    }
}

static void test_spatial_spread(void) {
    /* halation should bleed into neighboring pixels (spatial, not per-pixel only) */
    int w=64,h=64,n=w*h*3;
    unsigned char *in=calloc(1,(size_t)n), *out=calloc(1,(size_t)n), *base=calloc(1,(size_t)n);
    sl_profile_t p; sl_film_t f; int y,x,spread=0;
    printf("spatial spread\n");
    for(y=28;y<36;y++) for(x=28;x<36;x++){ int i=(y*w+x)*3; in[i]=255; in[i+1]=255; in[i+2]=255; }
    sl_profile_defaults(&p); sl_film_compile(&f,&p);
    CHECK(run_stream(&f,0,in,w,h,base)==0,"base");
    sl_profile_defaults(&p); p.halation_intensity=(fx_t)(0.6*(double)FX_ONE+0.5); p.halation_radius=fx_from_int(3);
    sl_film_compile(&f,&p);
    CHECK(run_stream(&f,0,in,w,h,out)==0,"hal");
    for(y=20;y<44;y++) for(x=20;x<44;x++){
        if(y>=28&&y<36&&x>=28&&x<36) continue;
        { int i=(y*w+x)*3;
          if(out[i]!=base[i] || out[i+1]!=base[i+1] || out[i+2]!=base[i+2]) spread++; }
    }
    CHECK(spread > 0, "halation spreads beyond bright pixels");
    free(in); free(out); free(base);
}

static void test_memory_accounting(void) {
    int w=256, h=128, n=w*h*3;
    unsigned char *in=malloc(n), *out=malloc(n);
    sl_profile_t p; sl_film_t f;
    sl_film_stream_t *fs;
    cap_t cap; int y;
    size_t peak;
    printf("memory accounting\n");
    fill_pattern(in,w,h,5);
    sl_profile_defaults(&p);
    p.grain_intensity = (fx_t)((0.3)*(double)FX_ONE+0.5);
    p.halation_intensity = (fx_t)((0.3)*(double)FX_ONE+0.5);
    p.halation_radius = fx_from_int(3);
    p.bloom = (fx_t)((0.2)*(double)FX_ONE+0.5);
    sl_film_compile(&f,&p);
    cap.buf=out; cap.w=w; cap.h=h;
    fs = sl_film_stream_new(w,h,&f,1,cap_emit,&cap);
    CHECK(fs != NULL, "stream new");
    for (y=0;y<h;y++) CHECK(sl_film_stream_push(fs,y,in+(size_t)y*w*3,w)==0, "push");
    CHECK(sl_film_stream_finish(fs)==0, "finish");
    peak = sl_film_stream_peak_memory(fs);
    /* Should be bounded: much less than full image (w*h*3 = 98304) plus some overhead.
     * For r_h=3, r_b=4: hal rgb (4 rows)*256*3=3072, hm (7)*256=1792, scratch 256 = 5120
     * bloom rgb (5)*256*3=3840, hm (9)*256=2304, scratch 256 = 6400
     * plus row_scratch 768 + struct overhead. Total < 20KB. Full image is 98304. */
    CHECK(peak > 0, "peak > 0");
    CHECK(peak < (size_t)w*h*3, "peak < full image");
    sl_film_stream_free(fs);
    /* no-spatial should be even smaller */
    sl_profile_defaults(&p); p.grain_intensity = (fx_t)((0.2)*(double)FX_ONE+0.5);
    sl_film_compile(&f,&p);
    fs = sl_film_stream_new(w,h,&f,1,cap_emit,&cap);
    for (y=0;y<h;y++) sl_film_stream_push(fs,y,in+(size_t)y*w*3,w);
    sl_film_stream_finish(fs);
    {
        size_t peak2 = sl_film_stream_peak_memory(fs);
        CHECK(peak2 > 0, "grain-only peak>0");
        CHECK(peak2 < peak, "grain-only < spatial peak");
    }
    sl_film_stream_free(fs);
    free(in); free(out);
}

static void test_arena_backed_matches_heap(void) {
    int w=80, h=64, n=w*h*3, y;
    unsigned char *in=malloc(n), *heap=malloc(n), *arena=malloc(n);
    unsigned char *mem;
    sl_profile_t p; sl_film_t f;
    sl_film_stream_t *fs;
    cap_t cap;
    size_t need;
    printf("arena-backed stream\n");
    fill_pattern(in,w,h,6);
    sl_profile_defaults(&p);
    p.grain_intensity = (fx_t)((0.3)*(double)FX_ONE+0.5);
    p.halation_intensity = (fx_t)((0.4)*(double)FX_ONE+0.5);
    p.halation_radius = fx_from_int(3);
    p.bloom = (fx_t)((0.25)*(double)FX_ONE+0.5);
    sl_film_compile(&f,&p);

    need = sl_film_stream_footprint(w,h,&f);
    CHECK(need > 0, "footprint > 0");
    CHECK(sl_film_stream_footprint(0,h,&f) == 0, "footprint rejects width 0");
    CHECK(sl_film_stream_footprint(w,h,NULL) == 0, "footprint rejects NULL film");
    mem = malloc(need);
    CHECK(mem != NULL, "arena block allocated");

    /* negative controls: a short buffer and an unaligned pointer are refused */
    CHECK(sl_film_stream_init(mem, need - 1, w, h, &f, 7, cap_emit, &cap) == NULL,
          "short arena refused");
    CHECK(sl_film_stream_init(mem + 1, need - 1, w, h, &f, 7, cap_emit, &cap) == NULL,
          "unaligned arena refused");

    cap.buf = arena; cap.w = w; cap.h = h;
    fs = sl_film_stream_init(mem, need, w, h, &f, 7, cap_emit, &cap);
    CHECK(fs != NULL, "arena stream init");
    if (fs) {
        for (y=0; y<h; y++) CHECK(sl_film_stream_push(fs,y,in+(size_t)y*w*3,w) == 0, "arena push");
        CHECK(sl_film_stream_finish(fs) == 0, "arena finish");
        CHECK(sl_film_stream_peak_memory(fs) == need, "arena peak == footprint");
        sl_film_stream_free(fs);   /* caller memory: must be a no-op */
    }
    CHECK(run_stream(&f, 7, in, w, h, heap) == 0, "heap reference");
    CHECK(max_abs_diff(arena, heap, n) == 0, "arena == heap");
    free(mem); free(in); free(heap); free(arena);
}

int main(void) {
    sl_color_init();
    printf("== film stream spatial tests ==\n");
    test_deterministic();
    test_effects_independent_and_combined();
    test_negative_controls_disabled();
    test_match_full_image_all_profiles();
    test_jpeg_boundaries_and_dimensions();
    test_spatial_spread();
    test_memory_accounting();
    test_arena_backed_matches_heap();
    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
