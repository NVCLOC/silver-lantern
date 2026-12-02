/* sl_cube.c — see sl_cube.h. GPLv2. Part of Silver Lantern. */
#include "sl_cube.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CUBE_LINE_MAX 512

typedef struct {
    int n;
    long entries;
    long expected;
    int seen_size;
    uint8_t *data;   /* n*n*n*3 while building, NULL until size is known */
} cube_state_t;

static int cube_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

/* Copy a NUL-terminated logical line, dropping a trailing '\r'. */
static int cube_copy_line(const char *s, size_t n, char *dst, size_t cap) {
    if (n >= cap) return -1;
    memcpy(dst, s, n);
    dst[n] = '\0';
    return 0;
}

static int cube_parse_triple(const char *s, double v[3]) {
    char *end;
    int i;
    for (i = 0; i < 3; i++) {
        v[i] = strtod(s, &end);
        if (end == s) return -1;
        s = end;
    }
    while (cube_is_space(*s)) s++;
    return *s == '\0' ? 0 : -1;
}

/* Store one data line. .cube files list red fastest; sl_lut3d_t indexes
 * (r*n*n + g*n + b)*3, i.e. blue fastest, so the index is transposed here. */
static int cube_store(cube_state_t *st, const double v[3]) {
    long i = st->entries;
    long r = i % st->n;
    long g = (i / st->n) % st->n;
    long b = i / ((long)st->n * st->n);
    long idx;
    int c;
    if (st->entries >= st->expected) return -1;
    idx = (r * st->n * st->n + g * st->n + b) * 3;
    for (c = 0; c < 3; c++) {
        double x = v[c];
        int q;
        /* Rejects NaN as well as out-of-range: both comparisons fail for NaN. */
        if (!(x >= -1e-4 && x <= 1.0 + 1e-4)) return -1;
        if (x < 0.0) x = 0.0;
        if (x > 1.0) x = 1.0;
        q = (int)(x * 255.0 + 0.5);
        st->data[idx + c] = (uint8_t)(q < 0 ? 0 : (q > 255 ? 255 : q));
    }
    st->entries++;
    return 0;
}

int sl_cube_parse(sl_lut3d_t **out, const char *text, size_t len) {
    cube_state_t st;
    sl_lut3d_t *lut = NULL;
    size_t pos = 0;
    int rc = -1;

    if (!out || !text) return -1;
    memset(&st, 0, sizeof st);

    while (pos < len) {
        size_t start = pos;
        size_t n;
        const char *line;
        char buf[CUBE_LINE_MAX];
        const char *p;
        char key[64];
        size_t kn = 0;

        while (pos < len && text[pos] != '\n') pos++;
        n = pos - start;
        if (pos < len) pos++;              /* skip '\n' */
        if (cube_copy_line(text + start, n, buf, sizeof buf) != 0) goto done;
        line = buf;
        while (cube_is_space(*line)) line++;
        if (*line == '\0' || *line == '#') continue;

        p = line;
        while (*p && !cube_is_space(*p)) {
            if (kn + 1 < sizeof key) key[kn++] = *p;
            p++;
        }
        key[kn] = '\0';
        while (cube_is_space(*p)) p++;

        if (!strcmp(key, "TITLE")) {
            continue;
        } else if (!strcmp(key, "LUT_1D_SIZE")) {
            /* A 1D shaper LUT cannot be applied by the 3D engine. */
            goto done;
        } else if (!strcmp(key, "LUT_3D_SIZE")) {
            char *end;
            long n2;
            if (st.seen_size || *p == '\0') goto done;
            n2 = strtol(p, &end, 10);
            while (cube_is_space(*end)) end++;
            if (end == p || *end != '\0') goto done;
            if (n2 < 2 || n2 > 65) goto done;
            st.n = (int)n2;
            st.expected = (long)n2 * n2 * n2;
            st.data = (uint8_t *)calloc((size_t)st.expected * 3u, 1);
            if (!st.data) goto done;
            st.seen_size = 1;
        } else if (!strcmp(key, "DOMAIN_MIN") || !strcmp(key, "DOMAIN_MAX")) {
            double v[3];
            double want = !strcmp(key, "DOMAIN_MIN") ? 0.0 : 1.0;
            int i;
            if (cube_parse_triple(p, v) != 0) goto done;
            for (i = 0; i < 3; i++)
                if (v[i] < want - 1e-6 || v[i] > want + 1e-6) goto done;
        } else if ((key[0] >= '0' && key[0] <= '9') || key[0] == '-' || key[0] == '+' || key[0] == '.') {
            double v[3];
            if (!st.seen_size || cube_parse_triple(line, v) != 0) goto done;
            if (cube_store(&st, v) != 0) goto done;
        } else {
            /* Unknown directive: refuse rather than silently misapply. */
            goto done;
        }
    }

    if (!st.seen_size || st.entries != st.expected) goto done;
    lut = sl_lut3d_new(st.n);
    if (!lut) goto done;
    memcpy(lut->data, st.data, (size_t)st.expected * 3u);
    *out = lut;
    lut = NULL;
    rc = 0;

done:
    free(st.data);
    sl_lut3d_free(lut);
    return rc;
}

int sl_cube_load_file(sl_lut3d_t **out, const char *path) {
    FILE *fp;
    char *buf = NULL;
    long size;
    int rc;

    if (!out || !path) return -1;
    fp = fopen(path, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -1; }
    size = ftell(fp);
    if (size < 0 || size > (16L * 1024L * 1024L)) { fclose(fp); return -1; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return -1; }
    buf = (char *)malloc((size_t)size + 1u);
    if (!buf) { fclose(fp); return -1; }
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) { free(buf); fclose(fp); return -1; }
    fclose(fp);
    buf[size] = '\0';
    /* Embedded NUL bytes mean this is not a text cube file. */
    if (strlen(buf) != (size_t)size) { free(buf); return -1; }
    rc = sl_cube_parse(out, buf, (size_t)size);
    free(buf);
    return rc;
}
