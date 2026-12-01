#define _POSIX_C_SOURCE 200809L
/* bench.c — host benchmarks for Silver Lantern engine. */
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

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec*1000.0 + ts.tv_nsec/1e6;
}

static long peak_rss_kb(void) {
    FILE *f=fopen("/proc/self/statm","r");
    long pages=0; if (f){ if(fscanf(f,"%*s %ld",&pages)==1){} fclose(f);} 
    return pages*4; /* 4KB pages */
}

int main(int argc, char **argv) {
    int W=640, H=480;
    sl_image *img, *out, *a, *b;
    sl_profile_t p; sl_film_t f;
    double t0,t1;
    sl_color_init();
    if (sl_profile_load_file(&p,"profiles/portra400.film")!=0) { fprintf(stderr,"profile missing\n"); return 1; }
    sl_film_compile(&f,&p);
    img=sl_image_new(W,H);
    out=sl_image_new(320,240);
    a=sl_image_new(W,H); b=sl_image_new(W,H);
    for (int i=0;i<W*H*3;i++){ img->data[i]=(uint8_t)(i%256); a->data[i]=(uint8_t)(i%256); b->data[i]=(uint8_t)((i+37)%256);}
    printf("image %dx%d\n", W,H);

    sl_image *c=sl_image_clone(img);
    t0=now_ms();
    sl_film_render_image(&f,c,1u);
    t1=now_ms();
    printf("[HOST] film render full: %.2f ms  peakRSS %ld KB\n", t1-t0, peak_rss_kb());
    sl_image_free(c);

    t0=now_ms();
    c=sl_image_clone(img);
    sl_film_render_image_tiled(&f,c,1u,16);
    t1=now_ms();
    printf("[HOST] film render tiled(16): %.2f ms\n", t1-t0);
    sl_image_free(c);

    (void)out;

    /* ME composite full-res */
    {
        sl_image *acc=sl_image_new(W,H);
        /* use sl_me_composite_tiled into acc */
        t0=now_ms();
        sl_me_composite_tiled(acc, (sl_image*[]){a,b}, 2, SL_BLEND_AVG, FX_ONE, 16);
        t1=now_ms();
        printf("[HOST] ME composite tiled(16): %.2f ms\n", t1-t0);
        sl_image_free(acc);
    }

    /* downscale modes */
    {
        sl_image *d=sl_image_new(320,240);
        t0=now_ms(); for(int i=0;i<100;i++) sl_preview_downscale(img,d); t1=now_ms();
        printf("[HOST] downscale nearest x100: %.2f ms\n", (t1-t0));
        t0=now_ms(); for(int i=0;i<100;i++) sl_preview_downscale_bilinear(img,d); t1=now_ms();
        printf("[HOST] downscale bilinear x100: %.2f ms\n", (t1-t0));
        t0=now_ms(); for(int i=0;i<100;i++) sl_preview_downscale_area(img,d); t1=now_ms();
        printf("[HOST] downscale area x100: %.2f ms\n", (t1-t0));
        sl_image_free(d);
    }
    sl_image_free(img); sl_image_free(out); sl_image_free(a); sl_image_free(b);
    return 0;
}