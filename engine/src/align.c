/* align.c — see align.h. GPLv2. Part of Silver Lantern. */
#include "align.h"
#include <stdlib.h>

static int luma_at(const sl_image *im, int x, int y) {
    int idx;
    if (x < 0) x = 0; if (y < 0) y = 0;
    if (x >= im->w) x = im->w - 1; if (y >= im->h) y = im->h - 1;
    idx = (y * im->w + x) * 3;
    return (im->data[idx]*77 + im->data[idx+1]*150 + im->data[idx+2]*29) >> 8;
}

int sl_align_translation(const sl_image *src, const sl_image *ref, int search, int *dx, int *dy) {
    int best_dx = 0, best_dy = 0;
    int64_t best_sad = -1;
    int ddx, ddy, x, y;
    if (!src || !ref || src->w != ref->w || src->h != ref->h || !dx || !dy) return -1;
    if (search < 0) search = 0;
    if (search > 16) search = 16;
    if (src->w <= 2 * search || src->h <= 2 * search) return -1;   /* no sample overlap */
    for (ddy = -search; ddy <= search; ddy++) {
        for (ddx = -search; ddx <= search; ddx++) {
            int64_t sad = 0;
            for (y = search; y < src->h - search; y++) {
                for (x = search; x < src->w - search; x++) {
                    int a = luma_at(src, x + ddx, y + ddy);
                    int b = luma_at(ref, x, y);
                    sad += abs(a - b);
                }
            }
            if (best_sad < 0 || sad < best_sad) {
                best_sad = sad; best_dx = ddx; best_dy = ddy;
            }
        }
    }
    *dx = best_dx; *dy = best_dy;
    return 0;
}