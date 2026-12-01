#define _POSIX_C_SOURCE 200809L
/* test_film_jpeg.c — tests for streaming film row adapter (photo/film-row-adapter).
 * [HOST] only. Verifies canonical JPEG API usage, buffer ownership, input
 * immutability, deterministic output, error propagation, and all 13 profiles.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>
#include <unistd.h>

#include "../src/film_jpeg.h"
#include "../src/profile_io.h"
#include "../src/color.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

static void fill_gradient(uint8_t *rgb, int w, int h) {
    int x, y;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
        int i = (y * w + x) * 3;
        rgb[i + 0] = (uint8_t)((x * 255) / (w > 1 ? w - 1 : 1));
        rgb[i + 1] = (uint8_t)((y * 255) / (h > 1 ? h - 1 : 1));
        rgb[i + 2] = (uint8_t)(((x + y) * 127) / ((w + h - 2) > 0 ? (w + h - 2) : 1));
    }
}

static void fill_pattern(uint8_t *rgb, int w, int h, uint32_t seed) {
    uint32_t s = seed;
    int i, n = w * h * 3;
    for (i = 0; i < n; i++) {
        s = s * 1664525u + 1013904223u;
        rgb[i] = (uint8_t)(s >> 24);
    }
}

static int jpeg_has_soi_eoi(const unsigned char *buf, size_t sz) {
    return buf && sz >= 4 && buf[0] == 0xFF && buf[1] == 0xD8 &&
           buf[sz - 2] == 0xFF && buf[sz - 1] == 0xD9;
}

/* Encode a full RGB buffer through the row adapter into memory. */
static int encode_with_adapter(const uint8_t *rgb, int w, int h, int quality,
                               const sl_film_t *film,
                               unsigned char **out, size_t *out_sz) {
    sl_jpeg_encoder_t *enc;
    sl_film_row_adapter_t ad;
    int y, ok;
    *out = NULL; *out_sz = 0;
    enc = sl_jpeg_begin(NULL, w, h, quality, NULL);
    if (!enc) return 0;
    if (sl_film_row_adapter_init(&ad, enc, film, w) != 0) {
        sl_jpeg_free(enc);
        return 0;
    }
    for (y = 0; y < h; y++) {
        if (sl_film_row_adapter_cb(y, rgb + (size_t)y * w * 3, w, &ad) != 0) {
            sl_film_row_adapter_free(&ad);
            sl_jpeg_end(enc);
            sl_jpeg_free(enc);
            return 0;
        }
    }
    ok = sl_jpeg_end(enc);
    if (ok) {
        const unsigned char *data = sl_jpeg_data(enc, out_sz);
        if (data && *out_sz > 0) {
            *out = (unsigned char *)malloc(*out_sz);
            if (*out) memcpy(*out, data, *out_sz);
            else { *out_sz = 0; ok = 0; }
        } else {
            ok = 0;
        }
    }
    sl_film_row_adapter_free(&ad);
    sl_jpeg_free(enc);
    return ok;
}

/* ---- tests ---- */

static void test_init_validation(void) {
    sl_film_row_adapter_t a;
    sl_jpeg_encoder_t *enc;
    printf("init validation\n");
    CHECK(sl_film_row_adapter_init(NULL, NULL, NULL, 0) == -1, "init null adapter");
    memset(&a, 0xAA, sizeof(a));
    CHECK(sl_film_row_adapter_init(&a, NULL, NULL, 8) == -1, "init null enc");
    CHECK(a.enc == NULL && a.scratch == NULL && a.width == 0, "init null enc zeroed");
    enc = sl_jpeg_begin(NULL, 8, 8, 85, NULL);
    CHECK(enc != NULL, "begin for init test");
    if (enc) {
        CHECK(sl_film_row_adapter_init(&a, enc, NULL, 0) == -1, "init width 0");
        CHECK(a.scratch == NULL, "init width 0 zeroed");
        CHECK(sl_film_row_adapter_init(&a, enc, NULL, -1) == -1, "init width -1");
        sl_jpeg_end(enc);
        sl_jpeg_free(enc);
    }
}

static void test_input_immutability(void) {
    sl_jpeg_encoder_t *enc;
    sl_film_row_adapter_t ad;
    sl_profile_t p;
    sl_film_t f;
    uint8_t *rgb, *copy;
    int w = 33, h = 17; /* odd sizes */
    int y;
    printf("input-buffer immutability\n");

    rgb = (uint8_t *)malloc((size_t)w * h * 3);
    copy = (uint8_t *)malloc((size_t)w * h * 3);
    CHECK(rgb && copy, "immutability alloc");
    if (!rgb || !copy) { free(rgb); free(copy); return; }
    fill_pattern(rgb, w, h, 0x1234u);
    memcpy(copy, rgb, (size_t)w * h * 3);

    sl_profile_defaults(&p);
    p.saturation = fx_mul(FX_ONE, 98304); /* 1.5 */
    p.contrast = fx_mul(FX_ONE, 78643);   /* 1.2 */
    sl_film_compile(&f, &p);

    enc = sl_jpeg_begin(NULL, w, h, 85, NULL);
    CHECK(enc != NULL, "immutability begin");
    if (enc) {
        CHECK(sl_film_row_adapter_init(&ad, enc, &f, w) == 0, "immutability init");
        for (y = 0; y < h; y++) {
            int rc = sl_film_row_adapter_cb(y, rgb + (size_t)y * w * 3, w, &ad);
            CHECK(rc == 0, "immutability cb rc");
        }
        CHECK(memcmp(rgb, copy, (size_t)w * h * 3) == 0, "input buffer unchanged with film");
        sl_jpeg_end(enc);
        sl_film_row_adapter_free(&ad);
        sl_jpeg_free(enc);
    }

    /* also with NULL film (pass-through path should not mutate) */
    fill_pattern(rgb, w, h, 0x5678u);
    memcpy(copy, rgb, (size_t)w * h * 3);
    enc = sl_jpeg_begin(NULL, w, h, 85, NULL);
    if (enc) {
        CHECK(sl_film_row_adapter_init(&ad, enc, NULL, w) == 0, "immutability null-film init");
        for (y = 0; y < h; y++) {
            sl_film_row_adapter_cb(y, rgb + (size_t)y * w * 3, w, &ad);
        }
        CHECK(memcmp(rgb, copy, (size_t)w * h * 3) == 0, "input buffer unchanged with null film");
        sl_jpeg_end(enc);
        sl_film_row_adapter_free(&ad);
        sl_jpeg_free(enc);
    }
    free(rgb); free(copy);
}

static void test_error_propagation(void) {
    sl_jpeg_encoder_t *enc;
    sl_film_row_adapter_t ad;
    uint8_t rgb[3 * 8];
    int i;
    printf("error propagation\n");

    for (i = 0; i < 3 * 8; i++) rgb[i] = (uint8_t)i;

    /* cb arg validation */
    CHECK(sl_film_row_adapter_cb(0, rgb, 8, NULL) == -1, "cb null user");
    enc = sl_jpeg_begin(NULL, 8, 8, 85, NULL);
    if (enc) {
        CHECK(sl_film_row_adapter_init(&ad, enc, NULL, 8) == 0, "err init");
        CHECK(sl_film_row_adapter_cb(0, NULL, 8, &ad) == -1, "cb null rgb");
        CHECK(sl_film_row_adapter_cb(0, rgb, 0, &ad) == -1, "cb width 0");
        CHECK(sl_film_row_adapter_cb(0, rgb, 7, &ad) == -1, "cb width mismatch");
        /* encoder already finalized / ended with error state: feed becomes no-op in encoder,
         * but adapter should see ok state; first feed valid row */
        CHECK(sl_film_row_adapter_cb(0, rgb, 8, &ad) == 0, "cb valid after bad args");
        sl_jpeg_end(enc);
        sl_film_row_adapter_free(&ad);
        sl_jpeg_free(enc);
    }

    /* Write failure propagation: /dev/full on Linux/WSL */
    {
        FILE *probe = fopen("/dev/full", "wb");
        if (probe) {
            fclose(probe);
            enc = sl_jpeg_begin("/dev/full", 8, 8, 85, NULL);
            if (enc) {
                int saw_err = 0;
                CHECK(sl_film_row_adapter_init(&ad, enc, NULL, 8) == 0, "devfull init");
                for (i = 0; i < 8; i++) {
                    /* feed enough rows to trigger flush; small 8x8 may be buffered */
                    if (sl_film_row_adapter_cb(i, rgb, 8, &ad) != 0) { saw_err = 1; break; }
                }
                /* either callback saw error or end reports error */
                {
                    int end_ok = sl_jpeg_end(enc);
                    CHECK(saw_err || !end_ok, "devfull error propagated");
                }
                sl_film_row_adapter_free(&ad);
                sl_jpeg_free(enc);
            }
        } else {
            printf("  SKIP: /dev/full not available\n");
        }
    }
}

static void test_deterministic_output(void) {
    sl_profile_t p;
    sl_film_t f;
    uint8_t *rgb;
    unsigned char *a = NULL, *b = NULL;
    size_t asz = 0, bsz = 0;
    int w = 64, h = 48, ok1, ok2;
    printf("deterministic output\n");

    rgb = (uint8_t *)malloc((size_t)w * h * 3);
    CHECK(rgb != NULL, "det alloc");
    if (!rgb) return;
    fill_gradient(rgb, w, h);

    sl_profile_defaults(&p);
    p.contrast = fx_mul(FX_ONE, 72090); /* 1.1 */
    p.saturation = fx_mul(FX_ONE, 78643); /* 1.2 */
    sl_film_compile(&f, &p);

    ok1 = encode_with_adapter(rgb, w, h, 90, &f, &a, &asz);
    ok2 = encode_with_adapter(rgb, w, h, 90, &f, &b, &bsz);
    CHECK(ok1 && ok2, "det encode ok");
    if (ok1 && ok2) {
        CHECK(asz == bsz, "det same size");
        CHECK(asz > 0 && memcmp(a, b, asz) == 0, "det same bytes");
        CHECK(jpeg_has_soi_eoi(a, asz), "det soi/eoi");
    }
    free(a); free(b);

    /* no-film deterministic too */
    a = b = NULL; asz = bsz = 0;
    ok1 = encode_with_adapter(rgb, w, h, 90, NULL, &a, &asz);
    ok2 = encode_with_adapter(rgb, w, h, 90, NULL, &b, &bsz);
    CHECK(ok1 && ok2, "det no-film encode ok");
    if (ok1 && ok2) {
        CHECK(asz == bsz && memcmp(a, b, asz) == 0, "det no-film same bytes");
    }
    free(a); free(b);
    free(rgb);
}

static void test_no_double_black_level(void) {
    sl_profile_t p0, pbl;
    sl_film_t f0, fbl;
    fx_t r0, g0, b0, r1, g1, b1;
    printf("no double black-level subtraction\n");

    /* film_pixel at this base must not subtract profile black_level.
     * Two profiles differing only in black_level must produce identical pixel output. */
    sl_profile_defaults(&p0);
    sl_profile_defaults(&pbl);
    pbl.black_level = 4096;
    sl_film_compile(&f0, &p0);
    sl_film_compile(&fbl, &pbl);

    r0 = FX_HALF; g0 = FX_HALF; b0 = FX_HALF;
    r1 = FX_HALF; g1 = FX_HALF; b1 = FX_HALF;
    sl_film_pixel(&f0, &r0, &g0, &b0);
    sl_film_pixel(&fbl, &r1, &g1, &b1);
    CHECK(r0 == r1 && g0 == g1 && b0 == b1, "black_level does not affect sl_film_pixel");

    /* also check across a range of values */
    {
        int i, same = 1;
        for (i = 0; i <= 16; i++) {
            fx_t v = (fx_t)((long)i * FX_ONE / 16);
            fx_t ra=v, ga=v, ba=v, rb=v, gb=v, bb=v;
            sl_film_pixel(&f0, &ra, &ga, &ba);
            sl_film_pixel(&fbl, &rb, &gb, &bb);
            if (ra != rb || ga != gb || ba != bb) { same = 0; break; }
        }
        CHECK(same, "black_level no-op across range");
    }
}

static void test_all_profiles(void) {
    static const char *profiles[] = {
        "profiles/cinestill800t.film",
        "profiles/delta3200.film",
        "profiles/ektar100.film",
        "profiles/gold200.film",
        "profiles/hp5plus.film",
        "profiles/portra160.film",
        "profiles/portra400.film",
        "profiles/provia100f.film",
        "profiles/superia400.film",
        "profiles/tmax3200.film",
        "profiles/trix400.film",
        "profiles/ultramax400.film",
        "profiles/velvia50.film"
    };
    int nprofiles = (int)(sizeof(profiles) / sizeof(profiles[0]));
    uint8_t *rgb;
    unsigned char *ref = NULL, *out = NULL;
    size_t ref_sz = 0, out_sz = 0;
    int w = 48, h = 32;
    int i;
    printf("all 13 profiles\n");
    CHECK(nprofiles == 13, "profile list has 13 entries");

    rgb = (uint8_t *)malloc((size_t)w * h * 3);
    CHECK(rgb != NULL, "profiles alloc rgb");
    if (!rgb) return;
    fill_gradient(rgb, w, h);

    /* reference: no film */
    CHECK(encode_with_adapter(rgb, w, h, 90, NULL, &ref, &ref_sz), "no-film reference encodes");
    CHECK(ref && jpeg_has_soi_eoi(ref, ref_sz), "no-film reference valid jpeg");

    for (i = 0; i < nprofiles; i++) {
        sl_profile_t prof;
        sl_film_t film;
        unsigned char *a = NULL, *b = NULL;
        size_t asz = 0, bsz = 0;
        int rc, ok_a, ok_b;
        char msg[256];

        rc = sl_profile_load_file(&prof, profiles[i]);
        snprintf(msg, sizeof(msg), "load %s", profiles[i]);
        CHECK(rc == 0, msg);
        if (rc != 0) continue;

        sl_film_compile(&film, &prof);

        ok_a = encode_with_adapter(rgb, w, h, 90, &film, &a, &asz);
        ok_b = encode_with_adapter(rgb, w, h, 90, &film, &b, &bsz);
        snprintf(msg, sizeof(msg), "encode %s", profiles[i]);
        CHECK(ok_a && ok_b, msg);
        if (ok_a && ok_b) {
            snprintf(msg, sizeof(msg), "deterministic %s", profiles[i]);
            CHECK(asz == bsz && memcmp(a, b, asz) == 0, msg);
            snprintf(msg, sizeof(msg), "soi/eoi %s", profiles[i]);
            CHECK(jpeg_has_soi_eoi(a, asz), msg);
            /* profile should produce some output (size > 0); most should differ from no-film */
            snprintf(msg, sizeof(msg), "non-empty %s", profiles[i]);
            CHECK(asz > 32, msg);
        }
        free(a); free(b);
        (void)out; (void)out_sz;
    }

    /* Verify profiles actually differ from identity/no-film for at least most profiles.
     * (A neutral profile could match, but none of these 13 are neutral.) */
    {
        int differ = 0;
        for (i = 0; i < nprofiles; i++) {
            sl_profile_t prof;
            sl_film_t film;
            unsigned char *a = NULL;
            size_t asz = 0;
            if (sl_profile_load_file(&prof, profiles[i]) != 0) continue;
            sl_film_compile(&film, &prof);
            if (encode_with_adapter(rgb, w, h, 90, &film, &a, &asz)) {
                if (!ref || asz != ref_sz || memcmp(a, ref, asz) != 0) differ++;
            }
            free(a);
        }
        CHECK(differ >= 10, "most profiles differ from no-film");
    }

    free(ref);
    free(rgb);
}

static void test_cb_width_mismatch_no_mutation(void) {
    sl_jpeg_encoder_t *enc;
    sl_film_row_adapter_t ad;
    uint8_t row[3 * 8], copy[3 * 8];
    int i;
    printf("cb width mismatch does not mutate\n");
    for (i = 0; i < 3 * 8; i++) row[i] = (uint8_t)(i + 1);
    memcpy(copy, row, sizeof(row));
    enc = sl_jpeg_begin(NULL, 8, 8, 85, NULL);
    if (!enc) { CHECK(0, "begin"); return; }
    CHECK(sl_film_row_adapter_init(&ad, enc, NULL, 8) == 0, "init");
    CHECK(sl_film_row_adapter_cb(0, row, 9, &ad) == -1, "width mismatch returns -1");
    CHECK(memcmp(row, copy, sizeof(row)) == 0, "mismatch does not mutate input");
    sl_film_row_adapter_free(&ad);
    sl_jpeg_end(enc);
    sl_jpeg_free(enc);
}

static void test_passthrough_matches_direct(void) {
    /* NULL film through adapter should produce identical JPEG to direct encoding
     * of the same RGB rows (adapter copies to scratch but does not alter pixels). */
    sl_jpeg_encoder_t *enc_direct, *enc_ad;
    sl_film_row_adapter_t ad;
    uint8_t *rgb;
    unsigned char *d=NULL,*a=NULL; size_t dsz=0,asz=0;
    const unsigned char *data;
    int w=32,h=24,y,ok_d,ok_a;
    printf("passthrough matches direct\n");
    rgb=(uint8_t*)malloc((size_t)w*h*3);
    CHECK(rgb!=NULL,"pt alloc");
    if(!rgb) return;
    fill_gradient(rgb,w,h);

    enc_direct=sl_jpeg_begin(NULL,w,h,90,NULL);
    CHECK(enc_direct!=NULL,"pt direct begin");
    if(enc_direct){
        for(y=0;y<h;y++) sl_jpeg_rows(enc_direct,rgb+(size_t)y*w*3,w*3,1);
        ok_d=sl_jpeg_end(enc_direct);
        data=sl_jpeg_data(enc_direct,&dsz);
        if(ok_d && data){ d=(unsigned char*)malloc(dsz); if(d) memcpy(d,data,dsz); }
        sl_jpeg_free(enc_direct);
    }

    enc_ad=sl_jpeg_begin(NULL,w,h,90,NULL);
    CHECK(enc_ad!=NULL,"pt adapter begin");
    if(enc_ad){
        CHECK(sl_film_row_adapter_init(&ad,enc_ad,NULL,w)==0,"pt init");
        for(y=0;y<h;y++) CHECK(sl_film_row_adapter_cb(y,rgb+(size_t)y*w*3,w,&ad)==0,"pt cb");
        ok_a=sl_jpeg_end(enc_ad);
        data=sl_jpeg_data(enc_ad,&asz);
        if(ok_a && data){ a=(unsigned char*)malloc(asz); if(a) memcpy(a,data,asz); }
        sl_film_row_adapter_free(&ad);
        sl_jpeg_free(enc_ad);
    }
    CHECK(d && a && dsz==asz && memcmp(d,a,dsz)==0,"null-film adapter identical to direct");
    free(d); free(a); free(rgb);
}

static void test_convenience_error_paths(void) {
    sl_film_t film;
    sl_profile_t p;
    printf("convenience error paths\n");
    sl_profile_defaults(&p);
    sl_film_compile(&film,&p);
    CHECK(sl_raw_develop_film_to_jpeg(NULL,"/tmp/x.jpg",90,&film)==-1,"conv null raw");
    CHECK(sl_raw_develop_film_to_jpeg("nope.cr2",NULL,90,&film)==-1,"conv null out");
    CHECK(sl_raw_develop_film_to_jpeg("/tmp/does_not_exist_sl.cr2","/tmp/out.jpg",90,&film)==-1,"conv missing file");
}

static void test_adapter_free_null_safe(void) {
    printf("adapter free null safe\n");
    sl_film_row_adapter_free(NULL);
    {
        sl_film_row_adapter_t a;
        memset(&a, 0, sizeof(a));
        sl_film_row_adapter_free(&a); /* zeroed */
        sl_film_row_adapter_free(&a); /* idempotent */
        CHECK(a.scratch == NULL, "zeroed remains null");
    }
    g_pass++; /* reached without crash */
}

int main(void) {
    printf("test_film_jpeg.c\n");
    test_init_validation();
    test_input_immutability();
    test_error_propagation();
    test_deterministic_output();
    test_no_double_black_level();
    test_all_profiles();
    test_cb_width_mismatch_no_mutation();
    test_passthrough_matches_direct();
    test_convenience_error_paths();
    test_adapter_free_null_safe();
    printf("film_jpeg: %d pass, %d fail\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
