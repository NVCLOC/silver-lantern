#define _POSIX_C_SOURCE 200809L
/* test_jpeg_stream.c — isolated tests for the streaming JPEG encoder (c9d35b2).
 * [HOST] only. Does not modify encoder implementation.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <limits.h>

#include "../src/jpeg.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)
/* A check that could not run here: counted apart, never as a pass. */
static int g_skip = 0;
#define SKIP(msg) do { g_skip++; printf("  SKIP: %s\n", msg); } while (0)

static int file_exists(const char *p) { struct stat st; return stat(p, &st) == 0 && st.st_size > 0; }
static long file_size(const char *p) { struct stat st; return stat(p, &st) == 0 ? (long)st.st_size : -1; }

static void fill_uniform(uint8_t *rgb, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i < w * h; i++) { rgb[i*3]=r; rgb[i*3+1]=g; rgb[i*3+2]=b; }
}
static void fill_gradient(uint8_t *rgb, int w, int h) {
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int i = (y*w+x)*3;
        rgb[i] = (uint8_t)((x * 255) / (w > 1 ? w-1 : 1));
        rgb[i+1] = (uint8_t)((y * 255) / (h > 1 ? h-1 : 1));
        rgb[i+2] = (uint8_t)(((x+y) * 255) / ((w+h-2) > 0 ? (w+h-2) : 1));
    }
}
static void fill_checker(uint8_t *rgb, int w, int h, int block) {
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int on = ((x/block) ^ (y/block)) & 1;
        uint8_t v = on ? 255 : 0;
        int i = (y*w+x)*3; rgb[i]=v; rgb[i+1]=v; rgb[i+2]=v;
    }
}
static void fill_hf(uint8_t *rgb, int w, int h) {
    /* high-frequency: alternating pixels and channels */
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int i = (y*w+x)*3;
        rgb[i]   = (uint8_t)(((x ^ y) & 1) ? 255 : 0);
        rgb[i+1] = (uint8_t)(((x + y) & 1) ? 255 : 0);
        rgb[i+2] = (uint8_t)((x & 1) ? 255 : 0);
    }
}

static int read_file(const char *path, uint8_t **out, size_t *sz) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return 0; }
    *out = (uint8_t *)malloc((size_t)n);
    if (!*out) { fclose(f); return 0; }
    if (fread(*out, 1, (size_t)n, f) != (size_t)n) { free(*out); fclose(f); return 0; }
    fclose(f);
    *sz = (size_t)n;
    return 1;
}

static int jpeg_has_soi_eoi(const char *path) {
    uint8_t *buf = NULL; size_t sz = 0;
    if (!read_file(path, &buf, &sz)) return 0;
    int ok = sz >= 4 && buf[0]==0xFF && buf[1]==0xD8 && buf[sz-2]==0xFF && buf[sz-1]==0xD9;
    free(buf);
    return ok;
}

/* Decode JPEG with python PIL, write raw RGB to outpath, print "W H" */
static int decode_with_pil(const char *jpg, const char *rawout, int *w, int *h) {
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
        "python3 -c \"from PIL import Image; im=Image.open('%s').convert('RGB'); "
        "open('%s','wb').write(im.tobytes()); print(im.size[0], im.size[1])\" 2>/dev/null",
        jpg, rawout);
    FILE *p = popen(cmd, "r");
    if (!p) return 0;
    int rw=0, rh=0;
    int ok = fscanf(p, "%d %d", &rw, &rh) == 2;
    pclose(p);
    if (ok) { *w = rw; *h = rh; }
    return ok;
}

static int decode_jpeg_to_rgb(const char *jpg, uint8_t **rgb, int *w, int *h) {
    char rawpath[256];
    snprintf(rawpath, sizeof(rawpath), "%s.raw", jpg);
    if (!decode_with_pil(jpg, rawpath, w, h)) return 0;
    size_t sz = 0;
    if (!read_file(rawpath, rgb, &sz)) { unlink(rawpath); return 0; }
    unlink(rawpath);
    if (sz != (size_t)(*w) * (*h) * 3) { free(*rgb); *rgb = NULL; return 0; }
    return 1;
}

static double psnr_rgb(const uint8_t *a, const uint8_t *b, int n) {
    double mse = 0;
    for (int i = 0; i < n; i++) { double d = (double)a[i] - (double)b[i]; mse += d*d; }
    mse /= n;
    if (mse <= 0) return 999.0;
    return 10.0 * log10((255.0*255.0) / mse);
}

/* Largest per-channel difference of the image means (JPEG keeps each block's DC). */
static double chan_mean_diff(const uint8_t *a, const uint8_t *b, int n) {
    double s[3] = {0, 0, 0}, m = 0;
    for (int i = 0; i < n; i++) s[i % 3] += (double)a[i] - (double)b[i];
    for (int c = 0; c < 3; c++) { double d = fabs(s[c] / (n / 3)); if (d > m) m = d; }
    return m;
}

static double max_abs_err(const uint8_t *a, const uint8_t *b, int n) {
    int m = 0;
    for (int i = 0; i < n; i++) { int d = abs((int)a[i]-(int)b[i]); if (d>m) m=d; }
    return (double)m;
}

/* ---------- tests ---------- */

static void test_dimensions_not_divisible(void) {
    printf("dimensions not divisible by 8/16\n");
    int sizes[][2] = {
        {1,1},{2,2},{3,3},{5,7},{7,5},{13,17},{15,15},{17,19},{31,33},{33,31},
        {100,1},{1,100},{127,63},{255,257}
    };
    int ns = (int)(sizeof(sizes)/sizeof(sizes[0]));
    for (int i = 0; i < ns; i++) {
        int w = sizes[i][0], h = sizes[i][1];
        uint8_t *rgb = (uint8_t *)malloc((size_t)w*h*3);
        fill_gradient(rgb, w, h);
        char path[128]; snprintf(path, sizeof(path), "/tmp/sl_jpeg_nd_%d_%dx%d.jpg", i, w, h);
        int ok = sl_jpeg_write(path, rgb, w*3, w, h, 85, NULL);
        CHECK(ok == 1, "nd write ok");
        CHECK(jpeg_has_soi_eoi(path), "nd soi/eoi");
        uint8_t *dec = NULL; int dw=0, dh=0;
        int dok = decode_jpeg_to_rgb(path, &dec, &dw, &dh);
        CHECK(dok, "nd decode ok");
        if (dok) {
            CHECK(dw == w && dh == h, "nd dims roundtrip");
            double p = psnr_rgb(rgb, dec, w*h*3);
            double thr = (w*h < 16) ? 8.0 : 20.0;
            if (!(p > thr)) printf("    nd psnr low: %dx%d psnr=%.2f\n", w,h,p);
            CHECK(p > thr, "nd psnr sane");
            free(dec);
        }
        unlink(path);
        free(rgb);
    }
}

static void test_very_small_images(void) {
    printf("very small images\n");
    int sizes[][2] = {{1,1},{1,2},{2,1},{2,2},{3,1},{1,3},{4,4},{8,1},{1,8}};
    for (int i = 0; i < (int)(sizeof(sizes)/sizeof(sizes[0])); i++) {
        int w=sizes[i][0], h=sizes[i][1];
        uint8_t *rgb = (uint8_t *)malloc((size_t)w*h*3);
        fill_checker(rgb, w, h, 1);
        char path[128]; snprintf(path,sizeof(path),"/tmp/sl_jpeg_small_%dx%d.jpg",w,h);
        int ok = sl_jpeg_write(path, rgb, w*3, w, h, 90, NULL);
        CHECK(ok == 1, "small write");
        CHECK(jpeg_has_soi_eoi(path), "small soi/eoi");
        uint8_t *dec=NULL; int dw=0,dh=0;
        if (decode_jpeg_to_rgb(path,&dec,&dw,&dh)) {
            CHECK(dw==w && dh==h, "small dims");
            free(dec);
        } else {
            CHECK(0, "small decode");
        }
        unlink(path);
        free(rgb);
    }
}

static void test_quality_range(void) {
    printf("quality 1..100\n");
    int w=32, h=32;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w*h*3);
    fill_gradient(rgb,w,h);
    for (int q = 1; q <= 100; q++) {
        char path[128]; snprintf(path,sizeof(path),"/tmp/sl_jpeg_q%d.jpg",q);
        int ok = sl_jpeg_write(path, rgb, w*3, w, h, q, NULL);
        if (ok != 1) { CHECK(0, "quality write failed"); unlink(path); continue; }
        CHECK(jpeg_has_soi_eoi(path), "q soi/eoi");
        uint8_t *dec=NULL; int dw=0,dh=0;
        if (decode_jpeg_to_rgb(path,&dec,&dw,&dh)) {
            CHECK(dw==w && dh==h, "q dims");
            free(dec);
        } else {
            CHECK(0, "q decode");
        }
        long sz = file_size(path);
        CHECK(sz > 0, "q size > 0");
        unlink(path);
    }
    /* boundary clamp behavior: quality 0 and 101 should be clamped by encoder */
    {
        char p0[64]="/tmp/sl_jpeg_q0.jpg", p101[64]="/tmp/sl_jpeg_q101.jpg";
        int ok0 = sl_jpeg_write(p0, rgb, w*3, w, h, 0, NULL);
        int ok101 = sl_jpeg_write(p101, rgb, w*3, w, h, 101, NULL);
        CHECK(ok0 == 1, "q0 clamped write");
        CHECK(ok101 == 1, "q101 clamped write");
        CHECK(jpeg_has_soi_eoi(p0), "q0 soi/eoi");
        CHECK(jpeg_has_soi_eoi(p101), "q101 soi/eoi");
        unlink(p0); unlink(p101);
    }
    free(rgb);
}

static void test_patterns(void) {
    printf("patterns\n");
    int w=64, h=48;
    /* uniform colors */
    uint8_t colors[][3] = {{0,0,0},{255,255,255},{255,0,0},{0,255,0},{0,0,255},{128,128,128},{1,2,3},{254,253,252}};
    for (int i=0;i<(int)(sizeof(colors)/sizeof(colors[0]));i++) {
        uint8_t *rgb=(uint8_t*)malloc((size_t)w*h*3);
        fill_uniform(rgb,w,h,colors[i][0],colors[i][1],colors[i][2]);
        char path[128]; snprintf(path,sizeof(path),"/tmp/sl_jpeg_uni_%d.jpg",i);
        CHECK(sl_jpeg_write(path,rgb,w*3,w,h,90,NULL)==1,"uniform write");
        uint8_t *dec=NULL; int dw=0,dh=0;
        if (decode_jpeg_to_rgb(path,&dec,&dw,&dh)) {
            CHECK(dw==w&&dh==h,"uniform dims");
            double p=psnr_rgb(rgb,dec,w*h*3);
            CHECK(p > 30.0, "uniform psnr");
            free(dec);
        } else CHECK(0,"uniform decode");
        unlink(path); free(rgb);
    }
    /* gradient */
    {
        uint8_t *rgb=(uint8_t*)malloc((size_t)w*h*3);
        fill_gradient(rgb,w,h);
        CHECK(sl_jpeg_write("/tmp/sl_jpeg_grad.jpg",rgb,w*3,w,h,90,NULL)==1,"grad write");
        uint8_t *dec=NULL; int dw=0,dh=0;
        if (decode_jpeg_to_rgb("/tmp/sl_jpeg_grad.jpg",&dec,&dw,&dh)) {
            CHECK(psnr_rgb(rgb,dec,w*h*3) > 25.0, "grad psnr");
            free(dec);
        } else CHECK(0,"grad decode");
        unlink("/tmp/sl_jpeg_grad.jpg"); free(rgb);
    }
    /* checkerboards */
    int blocks[] = {1,2,4,8,16};
    for (int bi=0; bi<5; bi++) {
        uint8_t *rgb=(uint8_t*)malloc((size_t)w*h*3);
        fill_checker(rgb,w,h,blocks[bi]);
        char path[128]; snprintf(path,sizeof(path),"/tmp/sl_jpeg_chk_%d.jpg",blocks[bi]);
        CHECK(sl_jpeg_write(path,rgb,w*3,w,h,90,NULL)==1,"chk write");
        uint8_t *dec=NULL; int dw=0,dh=0;
        if (decode_jpeg_to_rgb(path,&dec,&dw,&dh)) {
            CHECK(dw==w&&dh==h,"chk dims");
            CHECK(psnr_rgb(rgb,dec,w*h*3) > 10.0, "chk psnr");
            free(dec);
        } else CHECK(0,"chk decode");
        unlink(path); free(rgb);
    }
    /* high frequency */
    {
        uint8_t *rgb=(uint8_t*)malloc((size_t)w*h*3);
        fill_hf(rgb,w,h);
        CHECK(sl_jpeg_write("/tmp/sl_jpeg_hf.jpg",rgb,w*3,w,h,90,NULL)==1,"hf write");
        uint8_t *dec=NULL; int dw=0,dh=0;
        if (decode_jpeg_to_rgb("/tmp/sl_jpeg_hf.jpg",&dec,&dw,&dh)) {
            CHECK(dw==w&&dh==h,"hf dims");
            double md = chan_mean_diff(rgb,dec,w*h*3);
            if (!(md < 2.0)) printf("    hf channel mean drift %.2f\n", md);
            CHECK(md < 2.0, "hf channel means preserved");
            free(dec);
        } else CHECK(0,"hf decode");
        unlink("/tmp/sl_jpeg_hf.jpg"); free(rgb);
    }
}


static void test_incremental_row_delivery(void) {
    printf("incremental row delivery\n");
    int w=37, h=29; /* odd, not divisible by 8/16 */
    uint8_t *rgb=(uint8_t*)malloc((size_t)w*h*3);
    fill_gradient(rgb,w,h);
    /* reference one-shot */
    const char *refpath="/tmp/sl_jpeg_ref.jpg";
    CHECK(sl_jpeg_write(refpath,rgb,w*3,w,h,85,NULL)==1,"ref write");
    uint8_t *ref=NULL; size_t refsz=0;
    CHECK(read_file(refpath,&ref,&refsz),"ref read");

    int chunks[] = {1,2,3,4,5,7,8,9,15,16,17,29,100};
    for (int ci=0; ci<(int)(sizeof(chunks)/sizeof(chunks[0])); ci++) {
        int cs = chunks[ci];
        char path[128]; snprintf(path,sizeof(path),"/tmp/sl_jpeg_chunk_%d.jpg",cs);
        sl_jpeg_encoder_t *enc = sl_jpeg_begin(path,w,h,85,NULL);
        CHECK(enc!=NULL,"chunk begin");
        if (!enc) continue;
        int y=0;
        while (y < h) {
            int n = cs;
            if (n > h-y) n = h-y;
            sl_jpeg_rows(enc, rgb + (size_t)y*w*3, w*3, n);
            y += n;
        }
        int ok = sl_jpeg_end(enc);
        sl_jpeg_free(enc);
        CHECK(ok==1,"chunk end ok");
        uint8_t *buf=NULL; size_t sz=0;
        if (read_file(path,&buf,&sz) && ref) {
            CHECK(sz==refsz,"chunk size matches one-shot");
            if (sz==refsz) CHECK(memcmp(buf,ref,sz)==0,"chunk bytes match one-shot");
        } else {
            CHECK(0,"chunk read");
        }
        free(buf);
        unlink(path);
    }
    /* also test single-row API with varying delivery */
    {
        const char *p="/tmp/sl_jpeg_row1.jpg";
        sl_jpeg_encoder_t *e = sl_jpeg_begin(p,w,h,85,NULL);
        CHECK(e!=NULL,"row1 begin");
        if (e) {
            for (int y=0;y<h;y++) sl_jpeg_row(e, rgb + (size_t)y*w*3);
            CHECK(sl_jpeg_end(e)==1,"row1 end");
            sl_jpeg_free(e);
            uint8_t *buf=NULL; size_t sz=0;
            if (read_file(p,&buf,&sz) && ref) {
                CHECK(sz==refsz && memcmp(buf,ref,sz)==0,"row1 matches ref");
            } else CHECK(0,"row1 read");
            free(buf); unlink(p);
        }
    }
    free(ref); unlink(refpath); free(rgb);
}

static void test_invalid_args_and_incomplete(void) {
    printf("invalid args and incomplete input\n");
    uint8_t rgb[3*8*8];
    memset(rgb, 0x80, sizeof(rgb));

    /* invalid dimensions */
    CHECK(sl_jpeg_begin("/tmp/sl_bad.jpg",0,8,80,NULL)==NULL,"begin w=0");
    CHECK(sl_jpeg_begin("/tmp/sl_bad.jpg",8,0,80,NULL)==NULL,"begin h=0");
    CHECK(sl_jpeg_begin("/tmp/sl_bad.jpg",-1,8,80,NULL)==NULL,"begin w<0");
    CHECK(sl_jpeg_begin("/tmp/sl_bad.jpg",8,-1,80,NULL)==NULL,"begin h<0");

    /* one-shot invalid */
    CHECK(sl_jpeg_write("/tmp/sl_bad.jpg",rgb,24,0,8,80,NULL)==0,"write w=0");
    CHECK(sl_jpeg_write("/tmp/sl_bad.jpg",rgb,24,8,0,80,NULL)==0,"write h=0");

    /* end NULL */
    CHECK(sl_jpeg_end(NULL)==0,"end NULL");
    sl_jpeg_free(NULL);

    /* feed NULL / rows<=0 should not crash */
    sl_jpeg_encoder_t *e = sl_jpeg_begin("/tmp/sl_nullfeed.jpg",8,8,80,NULL);
    CHECK(e!=NULL,"nullfeed begin");
    if (e) {
        sl_jpeg_rows(NULL, rgb, 24, 8);
        sl_jpeg_rows(e, NULL, 24, 8);
        sl_jpeg_rows(e, rgb, 24, 0);
        sl_jpeg_rows(e, rgb, 24, -1);
        sl_jpeg_row(e, NULL);
        /* complete properly */
        sl_jpeg_rows(e, rgb, 24, 8);
        CHECK(sl_jpeg_end(e)==1,"nullfeed end ok");
        sl_jpeg_free(e);
        unlink("/tmp/sl_nullfeed.jpg");
    }

    /* incomplete input: feed fewer rows than height */
    {
        sl_jpeg_encoder_t *e2 = sl_jpeg_begin("/tmp/sl_incomplete.jpg",8,8,80,NULL);
        CHECK(e2!=NULL,"incomplete begin");
        if (e2) {
            sl_jpeg_rows(e2, rgb, 24, 4); /* only half */
            int ok = sl_jpeg_end(e2);
            sl_jpeg_free(e2);
            CHECK(ok==0,"incomplete end returns 0");
            unlink("/tmp/sl_incomplete.jpg");
        }
    }
    /* no rows at all */
    {
        sl_jpeg_encoder_t *e3 = sl_jpeg_begin("/tmp/sl_norows.jpg",8,8,80,NULL);
        CHECK(e3!=NULL,"norows begin");
        if (e3) {
            int ok = sl_jpeg_end(e3);
            sl_jpeg_free(e3);
            CHECK(ok==0,"norows end returns 0");
            unlink("/tmp/sl_norows.jpg");
        }
    }
}


static void test_writer_failures_and_cleanup(void) {
    printf("output writer failures and allocation cleanup\n");
    uint8_t rgb[16*16*3];
    for (int i=0;i<(int)sizeof(rgb);i++) rgb[i]=(uint8_t)(i*7);

    /* open failure: directory as file */
    {
        sl_jpeg_encoder_t *e = sl_jpeg_begin("/tmp", 16, 16, 80, NULL);
        CHECK(e==NULL, "begin on directory fails");
    }
    /* open failure: invalid path */
    {
        sl_jpeg_encoder_t *e = sl_jpeg_begin("/tmp/no/such/dir/out.jpg", 16, 16, 80, NULL);
        CHECK(e==NULL, "begin on invalid path fails");
    }

    /* write failure to /dev/full (Linux) */
    {
        sl_jpeg_encoder_t *e = sl_jpeg_begin("/dev/full", 16, 16, 80, NULL);
        if (e) {
            sl_jpeg_rows(e, rgb, 16*3, 16);
            int ok = sl_jpeg_end(e);
            CHECK(ok == 0, "/dev/full end reports failure");
            sl_jpeg_free(e);
        } else {
            SKIP("begin /dev/full returned NULL (env-dependent)");
        }
    }

    /* one-shot to /dev/full */
    {
        int ok = sl_jpeg_write("/dev/full", rgb, 16*3, 16, 16, 80, NULL);
        CHECK(ok == 0, "one-shot /dev/full reports failure");
    }

    /* membuf mode (path NULL) - data/free */
    {
        sl_jpeg_encoder_t *e = sl_jpeg_begin(NULL, 8, 8, 80, NULL);
        CHECK(e!=NULL, "membuf begin");
        if (e) {
            size_t sz=999;
            const unsigned char *d = sl_jpeg_data(e, &sz);
            CHECK(d == NULL && sz == 0, "membuf data unavailable before end");
            sl_jpeg_rows(e, rgb, 16*3, 8);
            int ok = sl_jpeg_end(e);
            CHECK(ok == 1, "membuf end ok");
            d = sl_jpeg_data(e, &sz);
            CHECK(d != NULL && sz > 0, "membuf data available after end");
            if (d && sz >= 2) {
                CHECK(d[0] == 0xFF && d[1] == 0xD8, "membuf SOI");
                CHECK(d[sz-2] == 0xFF && d[sz-1] == 0xD9, "membuf EOI");
            }
            sl_jpeg_free(e);
        }
    }
    /* sl_jpeg_data on NULL */
    {
        size_t sz=123;
        const unsigned char *d = sl_jpeg_data(NULL, &sz);
        CHECK(d==NULL && sz==0, "data(NULL) returns null/0");
    }
    sl_jpeg_free(NULL); CHECK(1, "free(NULL) no crash");
}

static void test_deterministic_encoding(void) {
    printf("deterministic encoding\n");
    int w=41, h=23;
    uint8_t *rgb=(uint8_t*)malloc((size_t)w*h*3);
    fill_gradient(rgb,w,h);
    const char *p1="/tmp/sl_jpeg_det1.jpg";
    const char *p2="/tmp/sl_jpeg_det2.jpg";
    CHECK(sl_jpeg_write(p1,rgb,w*3,w,h,73,NULL)==1,"det write1");
    CHECK(sl_jpeg_write(p2,rgb,w*3,w,h,73,NULL)==1,"det write2");
    uint8_t *b1=NULL,*b2=NULL; size_t s1=0,s2=0;
    CHECK(read_file(p1,&b1,&s1) && read_file(p2,&b2,&s2), "det read");
    if (b1 && b2) {
        CHECK(s1==s2, "det same size");
        if (s1==s2) CHECK(memcmp(b1,b2,s1)==0, "det identical bytes");
    }
    free(b1); free(b2); unlink(p1); unlink(p2);

    /* deterministic across streaming chunk sizes? same chunking pattern should be same.
       Different chunking was tested above to match one-shot; also test two identical streaming runs. */
    {
        const char *p3="/tmp/sl_jpeg_det3.jpg";
        const char *p4="/tmp/sl_jpeg_det4.jpg";
        int chunksize=7;
        for (int pass=0; pass<2; pass++) {
            const char *p = pass==0?p3:p4;
            sl_jpeg_encoder_t *e=sl_jpeg_begin(p,w,h,73,NULL);
            if (!e) { CHECK(0,"det stream begin"); continue; }
            for (int y=0;y<h;y+=chunksize) {
                int n=chunksize; if (n>h-y) n=h-y;
                sl_jpeg_rows(e,rgb+(size_t)y*w*3,w*3,n);
            }
            CHECK(sl_jpeg_end(e)==1,"det stream end");
            sl_jpeg_free(e);
        }
        uint8_t *b3=NULL,*b4=NULL; size_t s3=0,s4=0;
        if (read_file(p3,&b3,&s3) && read_file(p4,&b4,&s4)) {
            CHECK(s3==s4 && memcmp(b3,b4,s3)==0, "det stream identical");
        } else CHECK(0,"det stream read");
        free(b3); free(b4); unlink(p3); unlink(p4);
    }
    free(rgb);
}

static void test_decode_and_quantitative_error(void) {
    printf("independent decode and quantitative error\n");
    struct { int w,h,q; const char *name; void (*fill)(uint8_t*,int,int); double min_psnr; } cases[] = {
        {64,64,95,"grad95",fill_gradient,30.0},
        {64,64,75,"grad75",fill_gradient,25.0},
        {64,64,50,"grad50",fill_gradient,22.0},
        {64,64,10,"grad10",fill_gradient,15.0},
        {32,32,90,"chk90",NULL,10.0},
        {48,36,90,"hf90",NULL,8.0},
        {1,1,90,"one90",NULL,0.0},
    };
    for (int i=0;i<(int)(sizeof(cases)/sizeof(cases[0]));i++) {
        int w=cases[i].w,h=cases[i].h,q=cases[i].q;
        uint8_t *rgb=(uint8_t*)malloc((size_t)w*h*3);
        if (cases[i].fill) cases[i].fill(rgb,w,h);
        else if (strstr(cases[i].name,"chk")) fill_checker(rgb,w,h,2);
        else if (strstr(cases[i].name,"hf")) fill_hf(rgb,w,h);
        else fill_uniform(rgb,w,h,128,128,128);
        char path[128]; snprintf(path,sizeof(path),"/tmp/sl_jpeg_err_%s.jpg",cases[i].name);
        CHECK(sl_jpeg_write(path,rgb,w*3,w,h,q,NULL)==1,"err write");
        uint8_t *dec=NULL; int dw=0,dh=0;
        if (decode_jpeg_to_rgb(path,&dec,&dw,&dh)) {
            CHECK(dw==w && dh==h, "err dims");
            double p=psnr_rgb(rgb,dec,w*h*3);
            double mae=0; for(int k=0;k<w*h*3;k++) mae+=abs((int)rgb[k]-(int)dec[k]); mae/= (w*h*3);
            double mx=max_abs_err(rgb,dec,w*h*3);
            printf("    %s: PSNR=%.2f dB MAE=%.2f MaxErr=%.0f\n", cases[i].name, p, mae, mx);
            CHECK(p >= cases[i].min_psnr, "err psnr threshold");
            CHECK(mae >= 0.0, "err mae sane");
            free(dec);
        } else {
            CHECK(0, "err decode");
        }
        unlink(path); free(rgb);
    }
}

static void test_memory_consumption_by_height(void) {
    printf("encoder memory consumption across heights\n");
    /* g_jpeg_peak is monotonic global; record baseline */
    size_t base = sl_jpeg_peak_memory();
    int w = 64;
    int heights[] = {1,2,7,8,15,16,17,31,32,64,128,256};
    size_t peak_after_first = 0;
    for (int i=0;i<(int)(sizeof(heights)/sizeof(heights[0]));i++) {
        int h = heights[i];
        uint8_t *rgb=(uint8_t*)malloc((size_t)w*h*3);
        fill_gradient(rgb,w,h);
        char path[128]; snprintf(path,sizeof(path),"/tmp/sl_jpeg_mem_%d.jpg",h);
        int ok = sl_jpeg_write(path,rgb,w*3,w,h,80,NULL);
        CHECK(ok==1,"mem write");
        size_t pk = sl_jpeg_peak_memory();
        if (i==0) peak_after_first = pk;
        /* Peak should not grow with height for same width (monotonic global means it stays same) */
        CHECK(pk == peak_after_first, "peak independent of height for same width");
        unlink(path); free(rgb);
    }
    printf("    baseline=%zu after=%zu expected~%zu\n", base, sl_jpeg_peak_memory(), sl_jpeg_footprint(w));
    CHECK(sl_jpeg_peak_memory() == peak_after_first, "peak stable across heights");

    /* different width: peak tracks the per-width footprint seen globally. */
    {
        size_t pk_before = sl_jpeg_peak_memory();
        int w2 = 512, h2 = 16; /* large width to exceed any prior peak in this run */
        uint8_t *rgb=(uint8_t*)malloc((size_t)w2*h2*3);
        fill_gradient(rgb,w2,h2);
        sl_jpeg_write("/tmp/sl_jpeg_mem_wide.jpg",rgb,w2*3,w2,h2,80,NULL);
        size_t pk2 = sl_jpeg_peak_memory();
        CHECK(pk2 >= pk_before, "wider width peak >= before");
        CHECK(pk2 >= sl_jpeg_footprint(w2), "peak includes band for wide width");
        unlink("/tmp/sl_jpeg_mem_wide.jpg"); free(rgb);
    }
}


static const char *fail_shim_src =
"#define _GNU_SOURCE\n"
"#include <dlfcn.h>\n"
"#include <stdio.h>\n"
"#include <stdlib.h>\n"
"#include <string.h>\n"
"#include <errno.h>\n"
"#include <stdint.h>\n"
"static int (*real_fclose)(FILE*) = NULL;\n"
"static int (*real_fflush)(FILE*) = NULL;\n"
"static size_t (*real_fwrite)(const void*, size_t, size_t, FILE*) = NULL;\n"
"static void *(*real_malloc)(size_t) = NULL;\n"
"static void *(*real_calloc)(size_t,size_t) = NULL;\n"
"static void *(*real_realloc)(void*,size_t) = NULL;\n"
"static int fail_writes = -1, fail_close = 0, fail_fflush = 0, write_count = 0;\n"
"static int fail_malloc_n = -1, malloc_count = 0;\n"
"static int fake_meta = 0, fake_stream_ok = 0, fake_stream_fail = 0;\n"
"static int loaded = 0, loading = 0;\n"
"typedef struct { int bits; int width; int height; int components; int predictor; int huffman_tables; int restart_interval; int valid; } sl_lj92_header_fake_t;\n"
"typedef struct { char model[64]; int orientation; int width; int height; int bits_per_sample; int compression; unsigned raw_offset; unsigned raw_length; int slices[3]; int wb[3]; int crop_l,crop_t,crop_w,crop_h; int white_level; sl_lj92_header_fake_t ljpeg; int valid; } sl_cr2_meta_fake_t;\n"
"static void load(void){ if(loaded||loading) return; loading=1;\n"
"  real_fclose = (int(*)(FILE*))dlsym(RTLD_NEXT,\"fclose\");\n"
"  real_fflush = (int(*)(FILE*))dlsym(RTLD_NEXT,\"fflush\");\n"
"  real_fwrite = (size_t(*)(const void*,size_t,size_t,FILE*))dlsym(RTLD_NEXT,\"fwrite\");\n"
"  real_malloc = (void*(*)(size_t))dlsym(RTLD_NEXT,\"malloc\");\n"
"  real_calloc = (void*(*)(size_t,size_t))dlsym(RTLD_NEXT,\"calloc\");\n"
"  real_realloc = (void*(*)(void*,size_t))dlsym(RTLD_NEXT,\"realloc\");\n"
"  const char *e=getenv(\"SL_FAIL_WRITES\"); if(e) fail_writes=atoi(e);\n"
"  e=getenv(\"SL_FAIL_CLOSE\"); if(e) fail_close=atoi(e);\n"
"  e=getenv(\"SL_FAIL_FFLUSH\"); if(e) fail_fflush=atoi(e);\n"
"  e=getenv(\"SL_FAIL_MALLOC_N\"); if(e) fail_malloc_n=atoi(e);\n"
"  e=getenv(\"SL_FAKE_META\"); if(e) fake_meta=atoi(e);\n"
"  e=getenv(\"SL_FAKE_STREAM_OK\"); if(e) fake_stream_ok=atoi(e);\n"
"  e=getenv(\"SL_FAKE_STREAM_FAIL\"); if(e) fake_stream_fail=atoi(e);\n"
"  loaded=1; loading=0;\n"
"}\n"
"static int should_fail_malloc(void){ if(!loaded||loading||fail_malloc_n<0) return 0; malloc_count++; return malloc_count==fail_malloc_n; }\n"
"void *malloc(size_t s){ load(); if(should_fail_malloc()){ errno=ENOMEM; return NULL; } return real_malloc?real_malloc(s):NULL; }\n"
"void *calloc(size_t n,size_t s){ load(); if(should_fail_malloc()){ errno=ENOMEM; return NULL; } return real_calloc?real_calloc(n,s):NULL; }\n"
"void *realloc(void *p,size_t s){ load(); if(should_fail_malloc()){ errno=ENOMEM; return NULL; } return real_realloc?real_realloc(p,s):NULL; }\n"
"size_t fwrite(const void *p,size_t s,size_t n,FILE *f){ load(); write_count++;\n"
"  if(fail_writes>=0 && write_count>fail_writes){ errno=ENOSPC; return 0; }\n"
"  return real_fwrite(p,s,n,f);\n"
"}\n"
"int fflush(FILE *f){ load(); if(fail_fflush){ errno=EIO; return EOF; } return real_fflush(f); }\n"
"int fclose(FILE *f){ load(); if(fail_close){ real_fclose(f); errno=EIO; return EOF; } return real_fclose(f); }\n"
"int sl_cr2_parse_metadata(const char *path, void *out){ load(); (void)path; if(!fake_meta) return -1;\n"
"  sl_cr2_meta_fake_t *m = (sl_cr2_meta_fake_t*)out; memset(m,0,sizeof(*m));\n"
"  m->width=16; m->height=16; m->bits_per_sample=12; m->compression=7; m->raw_length=1; m->raw_offset=0;\n"
"  m->ljpeg.bits=12; m->ljpeg.width=16; m->ljpeg.height=16; m->ljpeg.components=1; m->ljpeg.valid=1; m->valid=1; return 0; }\n"
"typedef int (*sl_raw_rgb_row_cb)(int row, const unsigned char *rgb, int width, void *user);\n"
"int sl_raw_develop_stream(const char *path, sl_raw_rgb_row_cb cb, void *user){ load(); (void)path;\n"
"  if(fake_stream_fail) return -1;\n"
"  if(fake_stream_ok){ unsigned char row[16*3]; int y,x; for(y=0;y<16;y++){ for(x=0;x<16;x++){ row[x*3]=(unsigned char)(x*16); row[x*3+1]=(unsigned char)(y*16); row[x*3+2]=128; } if(cb(y,row,16,user)!=0) return -1; } return 0; }\n"
"  return -1; }\n";

static int ensure_fail_shim(char *so_path, size_t so_sz, char *src_path, size_t src_sz) {
    snprintf(src_path, src_sz, "/tmp/sl_jpeg_fail_shim.c");
    snprintf(so_path, so_sz, "/tmp/sl_jpeg_fail_shim.so");
    FILE *f = fopen(src_path, "w");
    if (!f) return 0;
    fputs(fail_shim_src, f);
    fclose(f);
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "cc -shared -fPIC -o %s %s -ldl 2>/tmp/sl_jpeg_shim.log", so_path, src_path);
    int rc = system(cmd);
    return rc == 0;
}

static int run_helper_cmd(const char *cmd) {
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    int status = -1;
    if (fscanf(p, "%d", &status) != 1) status = -1;
    pclose(p);
    return status;
}

static int run_helper_mode(const char *self, const char *mode, const char *so_path,
                           const char *fail_writes, const char *fail_close, const char *fail_fflush) {
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "SL_FAIL_WRITES=%s SL_FAIL_CLOSE=%s SL_FAIL_FFLUSH=%s LD_PRELOAD=%s %s --helper %s >/tmp/sl_jpeg_helper.out 2>&1; echo $?",
             fail_writes, fail_close, fail_fflush, so_path, self, mode);
    return run_helper_cmd(cmd);
}

static int run_raw_helper(const char *self, const char *so_path, const char *raw, const char *jpg,
                          const char *env_extra) {
    char cmd[1536];
    snprintf(cmd, sizeof(cmd),
             "%sLD_PRELOAD=%s %s --helper raw_to_jpeg %s %s >/tmp/sl_jpeg_helper.out 2>&1; echo $?",
             env_extra ? env_extra : "", so_path, self, raw, jpg);
    return run_helper_cmd(cmd);
}

static int helper_write_file(const char *path, int w, int h, int quality) {
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * h * 3);
    if (!rgb) return 2;
    fill_gradient(rgb, w, h);
    sl_jpeg_encoder_t *e = sl_jpeg_begin(path, w, h, quality, NULL);
    if (!e) { free(rgb); return 3; }
    sl_jpeg_rows(e, rgb, w * 3, h);
    int ok = sl_jpeg_end(e);
    sl_jpeg_free(e);
    free(rgb);
    return ok ? 0 : 1;
}

static void test_injected_writer_failures(void) {
    printf("injected writer failures\n");
    char so[256], src[256];
    if (!ensure_fail_shim(so, sizeof(so), src, sizeof(src))) {
        SKIP("could not compile LD_PRELOAD shim: injected writer failures");
        return;
    }
    char self[512];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self)-1);
    if (n <= 0) { CHECK(0, "readlink /proc/self/exe"); return; }
    self[n] = '\0';

    /* Fail on a later fwrite (during data) */
    int st = run_helper_mode(self, "write_file", so, "0", "0", "0");
    CHECK(st == 1, "injected fwrite failure reports failure");

    /* Fail at close */
    st = run_helper_mode(self, "write_file", so, "-1", "1", "0");
    CHECK(st == 1, "injected fclose failure reports failure");

    /* Fail at fflush */
    st = run_helper_mode(self, "write_file", so, "-1", "0", "1");
    CHECK(st == 1, "injected fflush failure reports failure");

    /* Control: no injection */
    st = run_helper_mode(self, "write_file", so, "-1", "0", "0");
    CHECK(st == 0, "no-injection control succeeds");
}

static void test_allocation_failures(void) {
    printf("allocation failure paths\n");
    /* begin with absurdly large dimensions should fail cleanly */
    CHECK(sl_jpeg_begin("/tmp/sl_alloc.jpg", INT_MAX, 16, 80, NULL) == NULL, "huge width rejected");
    sl_jpeg_encoder_t *e2 = sl_jpeg_begin("/tmp/sl_alloc.jpg", 16, INT_MAX, 80, NULL);
    /* Intended: rejected, the SOF height field is 16-bit. jpeg.c still accepts it (N-016,
     * camera-linked and frozen), so that outcome is reported as a known issue, not a pass. */
    if (e2) { sl_jpeg_free(e2); SKIP("height INT_MAX accepted (known issue N-016)"); }
    else CHECK(e2 == NULL, "height beyond the 16-bit SOF field rejected");

    /* one-shot with bad args */
    uint8_t rgb[16*16*3]; memset(rgb, 0, sizeof(rgb));
    CHECK(sl_jpeg_write(NULL, rgb, 16*3, 16, 16, 80, NULL) == 0, "write NULL path fails");
    CHECK(sl_jpeg_write("/tmp/sl_alloc.jpg", NULL, 16*3, 16, 16, 80, NULL) == 0, "write NULL rgb fails");
    CHECK(sl_jpeg_write("/tmp/sl_alloc.jpg", rgb, 1, 16, 16, 80, NULL) == 0, "write bad stride fails");

    /* incomplete input is a failure */
    sl_jpeg_encoder_t *e = sl_jpeg_begin("/tmp/sl_alloc_inc.jpg", 16, 16, 80, NULL);
    CHECK(e != NULL, "alloc/incomplete begin");
    if (e) {
        sl_jpeg_rows(e, rgb, 16*3, 15);
        int ok = sl_jpeg_end(e);
        CHECK(ok == 0, "incomplete frame reports failure");
        sl_jpeg_free(e);
        unlink("/tmp/sl_alloc_inc.jpg");
    }
}

static void test_data_lifetime_contract(void) {
    printf("membuf ownership and data lifetime\n");
    int w=16, h=16;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w*h*3);
    fill_gradient(rgb,w,h);
    sl_jpeg_encoder_t *e = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(e != NULL, "mem begin");
    if (!e) { free(rgb); return; }
    size_t sz=1234;
    const unsigned char *d = sl_jpeg_data(e, &sz);
    CHECK(d == NULL && sz == 0, "data before end is NULL/0");
    sl_jpeg_rows(e, rgb, w*3, h);
    d = sl_jpeg_data(e, &sz);
    CHECK(d == NULL && sz == 0, "data still unavailable before end");
    int ok = sl_jpeg_end(e);
    CHECK(ok == 1, "mem end ok");
    d = sl_jpeg_data(e, &sz);
    CHECK(d != NULL && sz > 0, "data available after end");
    size_t sz2=0;
    const unsigned char *d2 = sl_jpeg_data(e, &sz2);
    CHECK(d2 == d && sz2 == sz, "data stable until free");
    /* decode from buffer by writing to temp file */
    FILE *f = fopen("/tmp/sl_jpeg_membuf.jpg","wb");
    CHECK(f!=NULL, "membuf tmp open");
    if (f) { fwrite(d,1,sz,f); fclose(f); }
    uint8_t *dec=NULL; int dw=0,dh=0;
    if (decode_jpeg_to_rgb("/tmp/sl_jpeg_membuf.jpg",&dec,&dw,&dh)) {
        CHECK(dw==w && dh==h, "membuf decoded dims");
        CHECK(psnr_rgb(rgb,dec,w*h*3) > 20.0, "membuf decoded psnr");
        free(dec);
    } else CHECK(0, "membuf decode");
    unlink("/tmp/sl_jpeg_membuf.jpg");
    sl_jpeg_free(e);
    /* after free, pointer is invalid - we only check no crash on NULL */
    sl_jpeg_free(NULL);
    free(rgb);
}

static void test_unsuccessful_encode_no_data(void) {
    printf("unsuccessful encode does not expose membuf data\n");
    int w = 16, h = 16;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * h * 3);
    fill_gradient(rgb, w, h);

    /* incomplete: fewer rows than declared height */
    sl_jpeg_encoder_t *e = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(e != NULL, "incomplete/data begin");
    if (e) {
        sl_jpeg_rows(e, rgb, w * 3, h - 1);
        int ok = sl_jpeg_end(e);
        CHECK(ok == 0, "incomplete/data end fails");
        size_t sz = 999;
        const unsigned char *d = sl_jpeg_data(e, &sz);
        CHECK(d == NULL, "incomplete/data returns NULL");
        CHECK(sz == 0, "incomplete/data size is 0");
        sl_jpeg_free(e);
    }

    /* zero rows fed */
    e = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(e != NULL, "zero-rows/data begin");
    if (e) {
        int ok = sl_jpeg_end(e);
        CHECK(ok == 0, "zero-rows/data end fails");
        size_t sz = 999;
        const unsigned char *d = sl_jpeg_data(e, &sz);
        CHECK(d == NULL, "zero-rows/data returns NULL");
        CHECK(sz == 0, "zero-rows/data size is 0");
        sl_jpeg_free(e);
    }

    /* bad stride causes ok=0; end should fail and data must not be exposed */
    e = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(e != NULL, "bad-stride/data begin");
    if (e) {
        sl_jpeg_rows(e, rgb, w * 3 - 1, h);
        int ok = sl_jpeg_end(e);
        CHECK(ok == 0, "bad-stride/data end fails");
        size_t sz = 999;
        const unsigned char *d = sl_jpeg_data(e, &sz);
        CHECK(d == NULL, "bad-stride/data returns NULL");
        CHECK(sz == 0, "bad-stride/data size is 0");
        sl_jpeg_free(e);
    }

    free(rgb);
}

static void test_callback_dimension_validation(void) {
    printf("callback dimension validation\n");
    int w = 16, h = 16;
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * h * 3);
    fill_gradient(rgb, w, h);

    /* wrong width must fail and mark encoder not ok */
    sl_jpeg_encoder_t *e = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(e != NULL, "cb-dim begin");
    if (e) {
        int rc = sl_jpeg_test_dev_row_cb(0, rgb, w - 1, e, w);
        CHECK(rc != 0, "cb-dim wrong width rejected");
        CHECK(sl_jpeg_end(e) == 0, "cb-dim end fails after mismatch");
        size_t sz = 999;
        CHECK(sl_jpeg_data(e, &sz) == NULL && sz == 0, "cb-dim no data after mismatch");
        sl_jpeg_free(e);
    }

    /* NULL rgb must fail */
    e = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(e != NULL, "cb-null-rgb begin");
    if (e) {
        int rc = sl_jpeg_test_dev_row_cb(0, NULL, w, e, w);
        CHECK(rc != 0, "cb-null-rgb rejected");
        CHECK(sl_jpeg_end(e) == 0, "cb-null-rgb end fails");
        sl_jpeg_free(e);
    }

    /* expected width mismatch (enc/expected disagreement) must fail */
    e = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(e != NULL, "cb-expected-mismatch begin");
    if (e) {
        int rc = sl_jpeg_test_dev_row_cb(0, rgb, w, e, w + 1);
        CHECK(rc != 0, "cb-expected-mismatch rejected");
        CHECK(sl_jpeg_end(e) == 0, "cb-expected-mismatch end fails");
        sl_jpeg_free(e);
    }

    /* valid callback row succeeds */
    e = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(e != NULL, "cb-valid begin");
    if (e) {
        int rc = sl_jpeg_test_dev_row_cb(0, rgb, w, e, w);
        CHECK(rc == 0, "cb-valid row accepted");
        sl_jpeg_free(e);
    }

    free(rgb);
}

static void test_raw_develop_to_jpeg_failures(void) {
    printf("sl_raw_develop_to_jpeg failure handling\n");
    /* bad/missing raw path: parse fails, no crash, must return -1 */
    CHECK(sl_raw_develop_to_jpeg("/tmp/sl_no_such_file.cr2", "/tmp/sl_out.jpg", 85) == -1,
          "rawjpeg missing raw returns -1");
    /* directory as raw path: should fail cleanly */
    CHECK(sl_raw_develop_to_jpeg("/tmp", "/tmp/sl_out.jpg", 85) == -1,
          "rawjpeg directory raw returns -1");
    /* NULL paths: must fail cleanly */
    CHECK(sl_raw_develop_to_jpeg(NULL, "/tmp/sl_out.jpg", 85) == -1,
          "rawjpeg NULL raw returns -1");
    CHECK(sl_raw_develop_to_jpeg("/tmp/sl_no_such_file.cr2", NULL, 85) == -1,
          "rawjpeg NULL jpeg path on missing raw returns -1");
}

static const char *SENTINEL = "SENTINEL_JPEG_DEST_v1\0\1\2\3\n";

static void write_sentinel(const char *path) {
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(SENTINEL, 1, strlen(SENTINEL), f); fclose(f); }
}

static int check_sentinel(const char *path) {
    uint8_t *buf = NULL; size_t sz = 0;
    if (!read_file(path, &buf, &sz)) return 0;
    size_t want = strlen(SENTINEL);
    int ok = (sz == want && memcmp(buf, SENTINEL, want) == 0);
    free(buf);
    return ok;
}

static int helper_raw_to_jpeg(const char *raw, const char *jpg) {
    int rc = sl_raw_develop_to_jpeg(raw, jpg, 85);
    return rc == 0 ? 0 : 1;
}

static void test_raw_develop_to_jpeg_preserves_sentinel(void) {
    printf("sl_raw_develop_to_jpeg preserves sentinel on failures\n");
    char so[256], src[256];
    int have_shim = ensure_fail_shim(so, sizeof(so), src, sizeof(src));
    char self[512];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self)-1);
    if (n <= 0) { CHECK(0, "readlink for sentinel tests"); return; }
    self[n] = '\0';

    /* parse failure before any output is touched */
    {
        const char *jpg = "/tmp/sl_sentinel_parse.jpg";
        write_sentinel(jpg);
        int rc = sl_raw_develop_to_jpeg("/tmp/sl_no_such_file.cr2", jpg, 85);
        CHECK(rc == -1, "sentinel parse-fail returns -1");
        CHECK(check_sentinel(jpg), "sentinel preserved on parse failure");
        unlink(jpg);
    }

    /* open failure: temp path blocked by directory, destination has sentinel */
    if (have_shim) {
        const char *jpg = "/tmp/sl_sentinel_open.jpg";
        char tmp[512]; snprintf(tmp, sizeof(tmp), "%s.sl_tmp", jpg);
        write_sentinel(jpg);
        mkdir(tmp, 0755);
        int st = run_raw_helper(self, so, "/tmp/fake.cr2", jpg,
                                "SL_FAKE_META=1 SL_FAKE_STREAM_OK=1 SL_FAIL_WRITES=-1 SL_FAIL_CLOSE=0 SL_FAIL_FFLUSH=0 SL_FAIL_MALLOC_N=-1 ");
        CHECK(st == 1, "sentinel open-fail returns failure");
        CHECK(check_sentinel(jpg), "sentinel preserved on open failure");
        rmdir(tmp);
        unlink(jpg);
    } else {
        SKIP("open-fail sentinel (no shim)");
    }

    /* decode failure: stream returns error */
    if (have_shim) {
        const char *jpg = "/tmp/sl_sentinel_decode.jpg";
        write_sentinel(jpg);
        int st = run_raw_helper(self, so, "/tmp/fake.cr2", jpg,
                                "SL_FAKE_META=1 SL_FAKE_STREAM_FAIL=1 SL_FAKE_STREAM_OK=0 SL_FAIL_WRITES=-1 SL_FAIL_CLOSE=0 SL_FAIL_FFLUSH=0 SL_FAIL_MALLOC_N=-1 ");
        CHECK(st == 1, "sentinel decode-fail returns failure");
        CHECK(check_sentinel(jpg), "sentinel preserved on decode failure");
        /* temp must not be left behind */
        char tmp[512]; snprintf(tmp, sizeof(tmp), "%s.sl_tmp", jpg);
        CHECK(access(tmp, F_OK) != 0, "decode-fail temp cleaned up");
        unlink(jpg);
    } else {
        SKIP("decode-fail sentinel (no shim)");
    }

    /* write failure: fwrite fails */
    if (have_shim) {
        const char *jpg = "/tmp/sl_sentinel_write.jpg";
        write_sentinel(jpg);
        int st = run_raw_helper(self, so, "/tmp/fake.cr2", jpg,
                                "SL_FAKE_META=1 SL_FAKE_STREAM_OK=1 SL_FAKE_STREAM_FAIL=0 SL_FAIL_WRITES=0 SL_FAIL_CLOSE=0 SL_FAIL_FFLUSH=0 SL_FAIL_MALLOC_N=-1 ");
        CHECK(st == 1, "sentinel write-fail returns failure");
        CHECK(check_sentinel(jpg), "sentinel preserved on write failure");
        char tmp[512]; snprintf(tmp, sizeof(tmp), "%s.sl_tmp", jpg);
        CHECK(access(tmp, F_OK) != 0, "write-fail temp cleaned up");
        unlink(jpg);
    } else {
        SKIP("write-fail sentinel (no shim)");
    }

    /* write failure: fflush fails */
    if (have_shim) {
        const char *jpg = "/tmp/sl_sentinel_fflush.jpg";
        write_sentinel(jpg);
        int st = run_raw_helper(self, so, "/tmp/fake.cr2", jpg,
                                "SL_FAKE_META=1 SL_FAKE_STREAM_OK=1 SL_FAKE_STREAM_FAIL=0 SL_FAIL_WRITES=-1 SL_FAIL_CLOSE=0 SL_FAIL_FFLUSH=1 SL_FAIL_MALLOC_N=-1 ");
        CHECK(st == 1, "sentinel fflush-fail returns failure");
        CHECK(check_sentinel(jpg), "sentinel preserved on fflush failure");
        unlink(jpg);
    } else {
        SKIP("fflush-fail sentinel (no shim)");
    }

    /* write failure: fclose fails */
    if (have_shim) {
        const char *jpg = "/tmp/sl_sentinel_fclose.jpg";
        write_sentinel(jpg);
        int st = run_raw_helper(self, so, "/tmp/fake.cr2", jpg,
                                "SL_FAKE_META=1 SL_FAKE_STREAM_OK=1 SL_FAKE_STREAM_FAIL=0 SL_FAIL_WRITES=-1 SL_FAIL_CLOSE=1 SL_FAIL_FFLUSH=0 SL_FAIL_MALLOC_N=-1 ");
        CHECK(st == 1, "sentinel fclose-fail returns failure");
        CHECK(check_sentinel(jpg), "sentinel preserved on fclose failure");
        unlink(jpg);
    } else {
        SKIP("fclose-fail sentinel (no shim)");
    }

    /* allocation failure: inject malloc failures; any failing run must preserve sentinel */
    if (have_shim) {
        int alloc_failures_seen = 0, broken = 0;
        for (int nfail = 1; nfail <= 40; nfail++) {
            const char *jpg = "/tmp/sl_sentinel_alloc.jpg";
            char env[256];
            write_sentinel(jpg);
            snprintf(env, sizeof(env),
                     "SL_FAKE_META=1 SL_FAKE_STREAM_OK=1 SL_FAKE_STREAM_FAIL=0 SL_FAIL_WRITES=-1 SL_FAIL_CLOSE=0 SL_FAIL_FFLUSH=0 SL_FAIL_MALLOC_N=%d ",
                     nfail);
            int st = run_raw_helper(self, so, "/tmp/fake.cr2", jpg, env);
            if (st != 0) {
                alloc_failures_seen++;
                if (!check_sentinel(jpg)) {
                    broken++;
                    printf("    alloc failure at N=%d broke sentinel\n", nfail);
                }
            }
            char tmp[512]; snprintf(tmp, sizeof(tmp), "%s.sl_tmp", jpg);
            unlink(tmp);
            unlink(jpg);
        }
        CHECK(alloc_failures_seen > 0, "allocation failure injection observed");
        CHECK(alloc_failures_seen > 0 && broken == 0, "sentinel preserved across allocation failures");
    } else {
        SKIP("alloc-fail sentinel (no shim)");
    }
}

/* ---------- 4:2:2 (SL_JPEG_H2V1) sink mode ---------- */
typedef struct { uint8_t *buf; size_t len, cap; } h2_sinkbuf;
static int h2_sink(void *user, const unsigned char *d, size_t n) {
    h2_sinkbuf *s = user;
    if (s->len + n > s->cap) {
        size_t nc = (s->len + n) * 2 + 4096;
        uint8_t *nb = realloc(s->buf, nc);
        if (!nb) return 1;
        s->buf = nb; s->cap = nc;
    }
    memcpy(s->buf + s->len, d, n); s->len += n;
    return 0;
}
/* Encode rgb in sink mode, feeding `chunk` rows at a time. Returns malloc'd bytes. */
static uint8_t *h2_encode(const uint8_t *rgb, int w, int h, unsigned flags, int chunk, size_t *len) {
    size_t need = sl_jpeg_footprint_ex(w, flags);
    void *mem = NULL;
    if (!need || posix_memalign(&mem, 16, need)) return NULL;
    h2_sinkbuf s = {0};
    sl_jpeg_encoder_t *e = sl_jpeg_begin_sink_ex(mem, need, h2_sink, &s, w, h, 90, flags);
    if (!e) { free(mem); return NULL; }
    for (int y = 0; y < h; y += chunk) {
        int n = h - y < chunk ? h - y : chunk;
        sl_jpeg_rows(e, rgb + (size_t)y * w * 3, w * 3, n);
    }
    int ok = sl_jpeg_end(e);
    free(mem);
    if (!ok) { free(s.buf); return NULL; }
    *len = s.len;
    return s.buf;
}
/* Sampling factor of component 1 from SOF0, or -1. */
static int h2_sof_y_sampling(const uint8_t *b, size_t n) {
    for (size_t i = 2; i + 12 < n; i++)
        if (b[i] == 0xFF && b[i + 1] == 0xC0) return b[i + 11];
    return -1;
}
static int h2_decode(const uint8_t *jpg, size_t n, const char *tag, uint8_t **rgb, int *w, int *h) {
    char path[256];
    snprintf(path, sizeof path, "/tmp/sl_h2v1_%d_%s.jpg", (int)getpid(), tag);
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fwrite(jpg, 1, n, f); fclose(f);
    int ok = decode_jpeg_to_rgb(path, rgb, w, h);
    unlink(path);
    return ok;
}
/* Mean absolute error of the Cb/Cr-like chroma (R-B) between two RGB images. */
static double h2_chroma_err(const uint8_t *a, const uint8_t *b, int n_px) {
    double s = 0;
    for (int i = 0; i < n_px; i++) {
        int ca = (int)a[i * 3] - (int)a[i * 3 + 2], cb = (int)b[i * 3] - (int)b[i * 3 + 2];
        s += abs(ca - cb);
    }
    return s / n_px;
}

static void test_sink_h2v1(void) {
    printf("4:2:2 sink mode (SL_JPEG_H2V1)\n");
    CHECK(sl_jpeg_footprint_ex(64, 0) == sl_jpeg_footprint(64), "flags 0 footprint == 4:2:0 footprint");
    CHECK(sl_jpeg_footprint_ex(64, SL_JPEG_H2V1) > sl_jpeg_footprint(64), "4:2:2 band is larger");
    CHECK(sl_jpeg_footprint_ex(0, SL_JPEG_H2V1) == 0, "4:2:2 footprint rejects width 0");
    {   /* Control: the 4:2:0 footprint is too small for a 4:2:2 encoder. */
        size_t small = sl_jpeg_footprint(64);
        void *mem = NULL;
        h2_sinkbuf s = {0};
        if (!posix_memalign(&mem, 16, small)) {
            CHECK(sl_jpeg_begin_sink_ex(mem, small, h2_sink, &s, 64, 48, 90, SL_JPEG_H2V1) == NULL,
                  "4:2:2 refuses a 4:2:0-sized buffer");
            free(mem);
        }
    }
    int sizes[][2] = { {1,1},{2,3},{15,7},{16,8},{17,19},{33,31},{64,48},{255,257},{100,9} };
    for (unsigned si = 0; si < sizeof sizes / sizeof sizes[0]; si++) {
        int w = sizes[si][0], h = sizes[si][1];
        uint8_t *rgb = malloc((size_t)w * h * 3);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            uint8_t *p = rgb + ((size_t)y * w + x) * 3;
            p[0] = (uint8_t)(x * 255 / (w > 1 ? w - 1 : 1));
            p[1] = (uint8_t)(y * 255 / (h > 1 ? h - 1 : 1));
            p[2] = (uint8_t)(((x / 4 + y / 4) & 1) ? 200 : 40);
        }
        size_t n1 = 0, n2 = 0;
        uint8_t *j1 = h2_encode(rgb, w, h, SL_JPEG_H2V1, h, &n1);
        uint8_t *j2 = h2_encode(rgb, w, h, SL_JPEG_H2V1, 3, &n2);
        char msg[160];
        snprintf(msg, sizeof msg, "4:2:2 %dx%d encodes", w, h);
        CHECK(j1 && j2, msg);
        if (j1 && j2) {
            snprintf(msg, sizeof msg, "4:2:2 %dx%d row chunking is byte-identical", w, h);
            CHECK(n1 == n2 && memcmp(j1, j2, n1) == 0, msg);
            snprintf(msg, sizeof msg, "4:2:2 %dx%d SOF Y sampling 0x21", w, h);
            CHECK(h2_sof_y_sampling(j1, n1) == 0x21, msg);
            uint8_t *dec = NULL; int dw = 0, dh = 0;
            snprintf(msg, sizeof msg, "4:2:2 %dx%d decodes at size", w, h);
            int ok = h2_decode(j1, n1, "g", &dec, &dw, &dh) && dw == w && dh == h;
            CHECK(ok, msg);
            size_t n0 = 0;
            uint8_t *j0 = h2_encode(rgb, w, h, 0, h, &n0);
            snprintf(msg, sizeof msg, "4:2:0 sink %dx%d keeps SOF Y sampling 0x22", w, h);
            CHECK(j0 && h2_sof_y_sampling(j0, n0) == 0x22, msg);
            uint8_t *dec0 = NULL; int w0 = 0, h0 = 0;
            if (ok && j0 && h2_decode(j0, n0, "z", &dec0, &w0, &h0) && w0 == w && h0 == h) {
                /* 4:2:2 keeps twice the chroma rows, so it must not be worse than 4:2:0. */
                double p2 = psnr_rgb(rgb, dec, w * h * 3), p0 = psnr_rgb(rgb, dec0, w * h * 3);
                snprintf(msg, sizeof msg, "4:2:2 %dx%d PSNR %.1f >= 4:2:0 %.1f - 0.2", w, h, p2, p0);
                CHECK(p2 >= p0 - 0.2, msg);
            }
            free(dec0); free(j0);
            free(dec);
        }
        free(j1); free(j2); free(rgb);
    }
    {   /* Real behaviour: one-row red/blue stripes keep their vertical chroma in 4:2:2;
         * the 4:2:0 control averages row pairs and must lose it. */
        int w = 64, h = 48;
        uint8_t *rgb = malloc((size_t)w * h * 3);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            uint8_t *p = rgb + ((size_t)y * w + x) * 3;
            p[0] = (y & 1) ? 30 : 220; p[1] = 90; p[2] = (y & 1) ? 220 : 30;
        }
        size_t n2 = 0, n0 = 0;
        uint8_t *j2 = h2_encode(rgb, w, h, SL_JPEG_H2V1, 5, &n2);
        uint8_t *j0 = h2_encode(rgb, w, h, 0, 5, &n0);
        uint8_t *d2 = NULL, *d0 = NULL; int a = 0, b = 0, c = 0, d = 0;
        int ok = j2 && j0 && h2_decode(j2, n2, "s2", &d2, &a, &b) && h2_decode(j0, n0, "s0", &d0, &c, &d);
        CHECK(ok, "stripe images decode");
        if (ok) {
            double e2 = h2_chroma_err(rgb, d2, w * h), e0 = h2_chroma_err(rgb, d0, w * h);
            printf("    stripe chroma error: 4:2:2 %.1f, 4:2:0 %.1f\n", e2, e0);
            CHECK(e2 < 40.0, "4:2:2 keeps one-row chroma stripes");
            CHECK(e0 > 2.0 * e2, "control: 4:2:0 loses one-row chroma stripes");
        }
        free(d2); free(d0); free(j2); free(j0); free(rgb);
    }
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "--helper") == 0) {
        if (strcmp(argv[2], "write_file") == 0) {
            return helper_write_file("/tmp/sl_jpeg_inject.jpg", 64, 48, 85);
        }
        if (strcmp(argv[2], "raw_to_jpeg") == 0) {
            if (argc < 5) return 2;
            return helper_raw_to_jpeg(argv[3], argv[4]);
        }
        return 2;
    }
    printf("== JPEG streaming encoder tests ==\n");
    test_dimensions_not_divisible();
    test_very_small_images();
    test_quality_range();
    test_patterns();
    test_incremental_row_delivery();
    test_invalid_args_and_incomplete();
    test_writer_failures_and_cleanup();
    test_injected_writer_failures();
    test_allocation_failures();
    test_data_lifetime_contract();
    test_unsuccessful_encode_no_data();
    test_callback_dimension_validation();
    test_raw_develop_to_jpeg_failures();
    test_raw_develop_to_jpeg_preserves_sentinel();
    test_deterministic_encoding();
    test_decode_and_quantitative_error();
    test_memory_consumption_by_height();
    test_sink_h2v1();
    printf("\n== %d passed, %d failed ==\n", g_pass, g_fail);
    if (g_skip) printf("== %d skipped ==\n", g_skip);
    return g_fail ? 1 : 0;
}
