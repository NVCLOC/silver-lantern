/* sl_lutf.c - see sl_lutf.h. GPLv2. Part of Silver Lantern. */
#include "sl_lutf.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "sl_cube.h"

static int ends_with(const char *s, const char *ext) {
    size_t a = strlen(s), b = strlen(ext), i;
    if (a < b) return 0;
    for (i = 0; i < b; i++)
        if (tolower((unsigned char)s[a - b + i]) != ext[i]) return 0;
    return 1;
}

int sl_lutf_load(sl_lutf_t *l, const char *path) {
    if (!l || !path) return -1;
    l->n = 0;
    l->data = NULL;
    if (ends_with(path, ".cube")) return sl_cube_load_file_float(&l->n, &l->data, path);
    if (ends_with(path, ".sl3d")) {
        sl_lut3d_t *q = NULL;
        size_t i, count;
        if (sl_lut3d_load_file(&q, path) != 0 || !q) return -1;
        count = (size_t)q->n * (size_t)q->n * (size_t)q->n * 3u;
        l->data = (float *)malloc(count * sizeof(float));
        if (!l->data) { sl_lut3d_free(q); return -1; }
        for (i = 0; i < count; i++) l->data[i] = (float)q->data[i] / 255.0f;
        l->n = q->n;
        sl_lut3d_free(q);
        return 0;
    }
    return -1;
}

void sl_lutf_free(sl_lutf_t *l) {
    if (!l) return;
    free(l->data);
    l->data = NULL;
    l->n = 0;
}

void sl_lutf_apply(const sl_lutf_t *l, float rgb[3]) {
    const float *d = l->data;
    int n = l->n, c, r0, g0, b0, r1, g1, b1;
    size_t i0, i1, i2, i3;
    float fr, fg, fb, dr, dg, db, w0, w1, w2, w3, x[3];
    for (c = 0; c < 3; c++) {
        float v = rgb[c];
        x[c] = v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;   /* NaN -> 0 */
    }
    fr = x[0] * (float)(n - 1); fg = x[1] * (float)(n - 1); fb = x[2] * (float)(n - 1);
    r0 = (int)fr; g0 = (int)fg; b0 = (int)fb;
    if (r0 > n - 2) r0 = n - 2;
    if (g0 > n - 2) g0 = n - 2;
    if (b0 > n - 2) b0 = n - 2;
    dr = fr - (float)r0; dg = fg - (float)g0; db = fb - (float)b0;
    r1 = r0 + 1; g1 = g0 + 1; b1 = b0 + 1;
#define IX(r, g, b) ((((size_t)(r) * (size_t)n + (size_t)(g)) * (size_t)n + (size_t)(b)) * 3u)
    i0 = IX(r0, g0, b0);
    i3 = IX(r1, g1, b1);
    /* the engine's six tetrahedra, chosen by the order of the remainders */
    if (dr >= dg && dg >= db)      { i1 = IX(r1, g0, b0); i2 = IX(r1, g1, b0); w0 = 1 - dr; w1 = dr - dg; w2 = dg - db; w3 = db; }
    else if (dr >= db && db >= dg) { i1 = IX(r1, g0, b0); i2 = IX(r1, g0, b1); w0 = 1 - dr; w1 = dr - db; w2 = db - dg; w3 = dg; }
    else if (dg >= dr && dr >= db) { i1 = IX(r0, g1, b0); i2 = IX(r1, g1, b0); w0 = 1 - dg; w1 = dg - dr; w2 = dr - db; w3 = db; }
    else if (dg >= db && db >= dr) { i1 = IX(r0, g1, b0); i2 = IX(r0, g1, b1); w0 = 1 - dg; w1 = dg - db; w2 = db - dr; w3 = dr; }
    else if (db >= dr && dr >= dg) { i1 = IX(r0, g0, b1); i2 = IX(r1, g0, b1); w0 = 1 - db; w1 = db - dr; w2 = dr - dg; w3 = dg; }
    else                           { i1 = IX(r0, g0, b1); i2 = IX(r0, g1, b1); w0 = 1 - db; w1 = db - dg; w2 = dg - dr; w3 = dr; }
#undef IX
    for (c = 0; c < 3; c++)
        rgb[c] = d[i0 + c] * w0 + d[i1 + c] * w1 + d[i2 + c] * w2 + d[i3 + c] * w3;
}

void sl_lutf_apply_u16(const sl_lutf_t *l, uint16_t *rgb, int count) {
    int i, c;
    for (i = 0; i < count; i++) {
        float v[3];
        for (c = 0; c < 3; c++) v[c] = (float)rgb[3 * i + c] / 65535.0f;
        sl_lutf_apply(l, v);
        for (c = 0; c < 3; c++) {
            float q = v[c] * 65535.0f + 0.5f;
            rgb[3 * i + c] = (uint16_t)(q <= 0.0f ? 0 : (q >= 65535.0f ? 65535 : (int)q));
        }
    }
}

void sl_lutf_apply_u8(const sl_lutf_t *l, uint8_t *rgb, int count) {
    int i, c;
    for (i = 0; i < count; i++) {
        float v[3];
        for (c = 0; c < 3; c++) v[c] = (float)rgb[3 * i + c] / 255.0f;
        sl_lutf_apply(l, v);
        for (c = 0; c < 3; c++) {
            float q = v[c] * 255.0f + 0.5f;
            rgb[3 * i + c] = (uint8_t)(q <= 0.0f ? 0 : (q >= 255.0f ? 255 : (int)q));
        }
    }
}
