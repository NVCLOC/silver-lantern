/* image.c — see image.h. GPLv2. Part of Silver Lantern. */
#include "image.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

sl_image *sl_image_new(int w, int h) {
    sl_image *img;
    /* w*h*3 must fit in size_t: on a 32-bit build it would wrap and under-allocate. */
    if (w <= 0 || h <= 0 || (size_t)w > SIZE_MAX / 3 / (size_t)h) return NULL;
    img = (sl_image *)malloc(sizeof *img);
    if (!img) return NULL;
    img->w = w; img->h = h;
    img->data = (uint8_t *)calloc((size_t)w * h * 3, 1);
    if (!img->data) { free(img); return NULL; }
    return img;
}

void sl_image_free(sl_image *img) {
    if (!img) return;
    free(img->data);
    free(img);
}

sl_image *sl_image_clone(const sl_image *s) {
    sl_image *d;
    if (!s) return NULL;
    d = sl_image_new(s->w, s->h);
    if (d) memcpy(d->data, s->data, (size_t)s->w * s->h * 3);
    return d;
}

static int skip_ws_comments(FILE *f) {
    int c;
    for (;;) {
        c = fgetc(f);
        if (c == '#') { while (c != '\n' && c != EOF) c = fgetc(f); }
        else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
        else { ungetc(c, f); return 0; }
        if (c == EOF) return -1;
    }
}

sl_image *sl_image_read_ppm(const char *path) {
    FILE *f = fopen(path, "rb");
    sl_image *img; int w, h, maxv; char magic[3] = {0};
    if (!f) return NULL;
    if (fscanf(f, "%2s", magic) != 1 || strcmp(magic, "P6") != 0) { fclose(f); return NULL; }
    if (skip_ws_comments(f) || fscanf(f, "%d", &w) != 1) { fclose(f); return NULL; }
    if (skip_ws_comments(f) || fscanf(f, "%d", &h) != 1) { fclose(f); return NULL; }
    if (skip_ws_comments(f) || fscanf(f, "%d", &maxv) != 1 || maxv != 255) { fclose(f); return NULL; }
    fgetc(f); /* single whitespace after maxval */
    img = sl_image_new(w, h);
    if (!img) { fclose(f); return NULL; }
    if (fread(img->data, 1, (size_t)w * h * 3, f) != (size_t)w * h * 3) {
        sl_image_free(img); fclose(f); return NULL;
    }
    fclose(f);
    return img;
}

int sl_image_write_ppm(const sl_image *img, const char *path) {
    FILE *f;
    size_t n;
    if (!img) return -1;
    f = fopen(path, "wb");
    if (!f) return -1;
    n = (size_t)img->w * img->h * 3;
    if (fprintf(f, "P6\n%d %d\n255\n", img->w, img->h) < 0 || fwrite(img->data, 1, n, f) != n) {
        fclose(f);
        return -1;
    }
    return fclose(f) == 0 ? 0 : -1;  /* fclose reports the flush of buffered data */
}
