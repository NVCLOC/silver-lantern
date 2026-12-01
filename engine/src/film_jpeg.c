/* film_jpeg.c — streaming film row adapter. GPLv2. Part of Silver Lantern. */
#include "film_jpeg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cr2_meta.h"

int sl_film_row_adapter_init(sl_film_row_adapter_t *a, sl_jpeg_encoder_t *enc,
                             const sl_film_t *film, int width) {
    size_t bytes;
    if (!a) return -1;
    a->enc = NULL;
    a->film = NULL;
    a->scratch = NULL;
    a->width = 0;
    if (!enc || width <= 0) return -1;
    bytes = (size_t)width * 3u;
    a->scratch = (unsigned char *)malloc(bytes);
    if (!a->scratch) return -1;
    a->enc = enc;
    a->film = film;
    a->width = width;
    return 0;
}

void sl_film_row_adapter_free(sl_film_row_adapter_t *a) {
    if (!a) return;
    free(a->scratch);
    a->scratch = NULL;
    a->enc = NULL;
    a->film = NULL;
    a->width = 0;
}

int sl_film_row_adapter_cb(int row, const unsigned char *rgb, int width, void *user) {
    sl_film_row_adapter_t *a = (sl_film_row_adapter_t *)user;
    int x;
    size_t bytes;
    (void)row;
    if (!a || !a->enc || !rgb || width <= 0) return -1;
    if (width != a->width) return -1;
    bytes = (size_t)width * 3u;

    /* Copy input to adapter-owned scratch; never mutate caller buffer. */
    memcpy(a->scratch, rgb, bytes);

    /* Apply film per pixel in fixed-point (Q16). No spatial effects.
     * Black level is owned by raw_dev demosaic; do not subtract here. */
    if (a->film) {
        for (x = 0; x < width; x++) {
            unsigned char *p = a->scratch + (size_t)x * 3u;
            fx_t r = sl_srgb8_to_linear(p[0]);
            fx_t g = sl_srgb8_to_linear(p[1]);
            fx_t b = sl_srgb8_to_linear(p[2]);
            sl_film_pixel(a->film, &r, &g, &b);
            p[0] = sl_linear_to_srgb8(r);
            p[1] = sl_linear_to_srgb8(g);
            p[2] = sl_linear_to_srgb8(b);
        }
    }

    sl_jpeg_rows(a->enc, a->scratch, width * 3, 1);
    return sl_jpeg_ok(a->enc) ? 0 : -1;
}

int sl_raw_develop_film_to_jpeg(const char *raw_path, const char *jpeg_path,
                                int quality, const sl_film_t *film) {
    sl_cr2_meta_t meta;
    sl_jpeg_encoder_t *enc;
    sl_film_row_adapter_t adapter;
    char *tmp_path;
    int width, height, rc, ok;

    if (!raw_path || !jpeg_path) return -1;
    if (sl_cr2_parse_metadata(raw_path, &meta) != 0) return -1;
    if (meta.width <= 0 || meta.height <= 0) return -1;
    width = meta.width * meta.ljpeg.components;
    if (width <= 0) width = meta.width;
    height = meta.height;

    tmp_path = sl_jpeg_tmp_path(jpeg_path);
    if (!tmp_path) return -1;
    enc = sl_jpeg_begin(tmp_path, width, height, quality, NULL);
    if (!enc) {
        remove(tmp_path);
        free(tmp_path);
        return -1;
    }

    if (sl_film_row_adapter_init(&adapter, enc, film, width) != 0) {
        sl_jpeg_free(enc);
        remove(tmp_path);
        free(tmp_path);
        return -1;
    }

    rc = sl_raw_develop_stream(raw_path, sl_film_row_adapter_cb, &adapter);
    ok = sl_jpeg_end(enc);

    sl_film_row_adapter_free(&adapter);
    sl_jpeg_free(enc);

    /* Only a complete JPEG reaches jpeg_path; a failed develop leaves nothing behind. */
    if (rc != 0 || !ok || rename(tmp_path, jpeg_path) != 0) {
        remove(tmp_path);
        free(tmp_path);
        return -1;
    }
    free(tmp_path);
    return 0;
}
