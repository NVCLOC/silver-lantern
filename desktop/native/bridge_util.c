/* bridge_util.c - see bridge_util.h. GPLv2. Part of Silver Lantern. */
#include "bridge_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

char *bu_part_path(const char *out) {
    size_t n = strlen(out);
    char *p = (char *)malloc(n + 6);
    if (!p) return NULL;
    memcpy(p, out, n);
    memcpy(p + n, ".part", 6);
    return p;
}

int bu_commit_file(const char *part, const char *out) {
#ifdef _WIN32
    return MoveFileExA(part, out, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return rename(part, out) == 0;
#endif
}

int bu_write_ppm_atomic(const sl_image *img, const char *out) {
    char *part = bu_part_path(out);
    int ok;
    if (!part) return -1;
    if (sl_image_write_ppm(img, part) != 0) { remove(part); free(part); return -1; }
    ok = bu_commit_file(part, out);
    if (!ok) remove(part);
    free(part);
    return ok ? 0 : -1;
}

void bu_fit_dims(int sw, int sh, int maxw, int maxh, int *dw, int *dh) {
    double scale = 1.0;
    if (sw <= 0 || sh <= 0) { *dw = 1; *dh = 1; return; }
    if (maxw <= 0 || maxh <= 0) { *dw = sw; *dh = sh; return; }
    if (sw > maxw) scale = (double)maxw / (double)sw;
    if (sh * scale > maxh) scale = (double)maxh / (double)sh;
    *dw = (int)(sw * scale + 0.5);
    *dh = (int)(sh * scale + 0.5);
    if (*dw < 1) *dw = 1;
    if (*dh < 1) *dh = 1;
    if (*dw > sw) *dw = sw;
    if (*dh > sh) *dh = sh;
}
