/* image.h — simple 8-bit RGB image buffer + PPM (P6) I/O for the host path.
 * On-camera the same stages operate on Canon's YUV/RGB buffers; PPM is host-only.
 * GPLv2. Part of Silver Lantern. */
#ifndef SL_IMAGE_H
#define SL_IMAGE_H

#include <stdint.h>

typedef struct sl_image {
    int w, h;
    uint8_t *data;   /* w*h*3, interleaved RGB */
} sl_image;

sl_image *sl_image_new(int w, int h);
void      sl_image_free(sl_image *img);
sl_image *sl_image_read_ppm(const char *path);      /* P6 binary */
int       sl_image_write_ppm(const sl_image *img, const char *path);
sl_image *sl_image_clone(const sl_image *img);

#endif
