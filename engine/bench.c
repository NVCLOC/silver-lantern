#define _POSIX_C_SOURCE 200809L
/* bench.c — host benchmarks for Silver Lantern engine (portra400 @ 640x480). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "src/image.h"
#include "src/color.h"
#include "src/film.h"
#include "src/profile_io.h"
#include "src/preview.h"
#include "src/tile.h"

#define NRUN 25
#define DROUNDS 5
#define DSAMPLES 100

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec*1000.0 + ts.tv_nsec/1e6;
}

static long peak_rss_kb(void) {
    FILE *f=fopen("/proc/self/statm","r");
    long pages=0; if (f){ if(fscanf(f,"%*s %ld",&pages)!=1) pages=0; fclose(f);}
    return pages*4; /* 4KB pages */
}

static void sample_sort(double *v, int n) {
    int i, j;
    for (i = 1; i < n; i++) {
        double x = v[i]; j = i - 1;
        while (j >= 0 && v[j] > x) { v[j+1] = v[j]; j--; }
        v[j+1] = x;
    }
}

int main(void) {
    const int W=640, H=480;
    sl_image *img, *a, *b, *c;
    sl_profile_t p; sl_film_t f;
    size_t nb=(size_t)W*H*3;
    double s[NRUN], t0, t1;
    int t, r;

    sl_color_init();
    if (sl_profile_load_file(&p,"profiles/portra400.film")!=0) { fprintf(stderr,"profile missing\n"); return 1; }
    sl_film_compile(&f,&p);
    img=sl_image_new(W,H);
    a=sl_image_new(W,H); b=sl_image_new(W,H);
    for (t=0;t<(int)nb;t++){ img->data[t]=(uint8_t)(t%256); a->data[t]=(uint8_t)(t%256); b->data[t]=(uint8_t)((t+37)%256);}
    c=sl_image_clone(img);
    printf("image %dx%d\n", W,H);
    printf("[HOST] stream footprint: %zu bytes (sizeof stream=%zu)\n",
           sl_film_stream_footprint(W,H,&f), sizeof(sl_film_stream_t));

    for (t=0;t<NRUN;t++) {
        memcpy(c->data, img->data, nb);
        t0=now_ms();
        sl_film_render_image(&f,c,1u);
        t1=now_ms();
        s[t]=t1-t0;
    }
    sample_sort(s,NRUN);
    printf("[HOST] film render full: min %.2f med %.2f ms (n=%d)  peakRSS %ld KB\n",
           s[0], s[NRUN/2], NRUN, peak_rss_kb());

    for (t=0;t<NRUN;t++) {
        memcpy(c->data, img->data, nb);
        t0=now_ms();
        sl_film_render_image_tiled(&f,c,1u,16);
        t1=now_ms();
        s[t]=t1-t0;
    }
    sample_sort(s,NRUN);
    printf("[HOST] film render tiled(16): min %.2f med %.2f ms (n=%d)\n", s[0], s[NRUN/2], NRUN);

    /* ME composite full-res */
    {
        sl_image *acc=sl_image_new(W,H);
        for (t=0;t<NRUN;t++) {
            t0=now_ms();
            sl_me_composite_tiled(acc, (sl_image*[]){a,b}, 2, SL_BLEND_AVG, FX_ONE, 16);
            t1=now_ms();
            s[t]=t1-t0;
        }
        sample_sort(s,NRUN);
        printf("[HOST] ME composite tiled(16): min %.2f med %.2f ms (n=%d)\n", s[0], s[NRUN/2], NRUN);
        sl_image_free(acc);
    }

    /* downscale modes: best-of-DROUNDS rounds of DSAMPLES each */
    {
        sl_image *d=sl_image_new(W/2,H/2);
        double rr[DROUNDS];
        for (r=0;r<DROUNDS;r++) {
            t0=now_ms(); for(t=0;t<DSAMPLES;t++) sl_preview_downscale(img,d); t1=now_ms();
            rr[r]=t1-t0;
        }
        sample_sort(rr,DROUNDS);
        printf("[HOST] downscale nearest x%d: min %.2f med %.2f ms per round\n", DSAMPLES, rr[0], rr[DROUNDS/2]);
        for (r=0;r<DROUNDS;r++) {
            t0=now_ms(); for(t=0;t<DSAMPLES;t++) sl_preview_downscale_bilinear(img,d); t1=now_ms();
            rr[r]=t1-t0;
        }
        sample_sort(rr,DROUNDS);
        printf("[HOST] downscale bilinear x%d: min %.2f med %.2f ms per round\n", DSAMPLES, rr[0], rr[DROUNDS/2]);
        for (r=0;r<DROUNDS;r++) {
            t0=now_ms(); for(t=0;t<DSAMPLES;t++) sl_preview_downscale_area(img,d); t1=now_ms();
            rr[r]=t1-t0;
        }
        sample_sort(rr,DROUNDS);
        printf("[HOST] downscale area x%d: min %.2f med %.2f ms per round\n", DSAMPLES, rr[0], rr[DROUNDS/2]);
        sl_image_free(d);
    }

    sl_image_free(img); sl_image_free(a); sl_image_free(b); sl_image_free(c);
    return 0;
}