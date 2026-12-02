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
    float *data;     /* n*n*n*3 while building, NULL until size is known */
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
        /* Rejects NaN as well as out-of-range: both comparisons fail for NaN. */
        if (!(x >= -1e-4 && x <= 1.0 + 1e-4)) return -1;
        if (x < 0.0) x = 0.0;
        if (x > 1.0) x = 1.0;
        st->data[idx + c] = (float)x;
    }
    st->entries++;
    return 0;
}

/* A declared input or output colour space must be display sRGB: Silver Lantern
 * applies cube LUTs to IEC 61966-2-1 encoded values. Undeclared means sRGB. */
static int cube_space_ok(const char *comment) {
    static const char *const keys[2] = {"Input Color Space:", "Output Color Space:"};
    int k;
    for (k = 0; k < 2; k++) {
        const char *at = strstr(comment, keys[k]);
        const char *v;
        if (!at) continue;
        v = at + strlen(keys[k]);
        while (cube_is_space(*v)) v++;
        if (!((v[0] == 's' || v[0] == 'S') && (v[1] == 'R' || v[1] == 'r') &&
              (v[2] == 'G' || v[2] == 'g') && (v[3] == 'B' || v[3] == 'b')))
            return 0;
        v += 4;
        if ((*v >= 'A' && *v <= 'Z') || (*v >= 'a' && *v <= 'z') || *v == '-' || *v == '_')
            return 0;
    }
    return 1;
}

int sl_cube_parse_float(int *n_out, float **table_out, const char *text, size_t len) {
    cube_state_t st;
    size_t pos = 0;
    int rc = -1;

    if (!n_out || !table_out || !text) return -1;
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
        if (*line == '#' && !cube_space_ok(line)) goto done;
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
            st.data = (float *)calloc((size_t)st.expected * 3u, sizeof(float));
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
    *n_out = st.n;
    *table_out = st.data;
    st.data = NULL;
    rc = 0;

done:
    free(st.data);
    return rc;
}

int sl_cube_parse(sl_lut3d_t **out, const char *text, size_t len) {
    sl_lut3d_t *lut;
    float *table = NULL;
    size_t i, count;
    int n = 0;

    if (!out || !text) return -1;
    if (sl_cube_parse_float(&n, &table, text, len) != 0) return -1;
    lut = sl_lut3d_new(n);
    if (!lut) { free(table); return -1; }
    count = (size_t)n * (size_t)n * (size_t)n * 3u;
    for (i = 0; i < count; i++) {
        int q = (int)((double)table[i] * 255.0 + 0.5);   /* table[] is clamped to [0,1] */
        lut->data[i] = (uint8_t)(q < 0 ? 0 : (q > 255 ? 255 : q));
    }
    free(table);
    *out = lut;
    return 0;
}

/* Read a whole text file: at most 16 MiB and no embedded NUL (not a text cube). */
static char *cube_read_text(const char *path, size_t *len) {
    FILE *fp;
    char *buf;
    long size;
    fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    size = ftell(fp);
    if (size < 0 || size > (16L * 1024L * 1024L)) { fclose(fp); return NULL; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }
    buf = (char *)malloc((size_t)size + 1u);
    if (!buf) { fclose(fp); return NULL; }
    if (fread(buf, 1, (size_t)size, fp) != (size_t)size) { free(buf); fclose(fp); return NULL; }
    fclose(fp);
    buf[size] = '\0';
    if (strlen(buf) != (size_t)size) { free(buf); return NULL; }
    *len = (size_t)size;
    return buf;
}

int sl_cube_load_file_float(int *n, float **table, const char *path) {
    size_t len = 0;
    char *buf;
    int rc;
    if (!n || !table || !path) return -1;
    buf = cube_read_text(path, &len);
    if (!buf) return -1;
    rc = sl_cube_parse_float(n, table, buf, len);
    free(buf);
    return rc;
}

int sl_cube_load_file(sl_lut3d_t **out, const char *path) {
    size_t len = 0;
    char *buf;
    int rc;
    if (!out || !path) return -1;
    buf = cube_read_text(path, &len);
    if (!buf) return -1;
    rc = sl_cube_parse(out, buf, len);
    free(buf);
    return rc;
}
