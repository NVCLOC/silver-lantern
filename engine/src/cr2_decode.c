/* cr2_decode.c �?" host-side CR2 decoding via dcraw. */
#include "cr2_decode.h"
#include "cr2_meta.h"
#include "lj92.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

int sl_cr2_decode_file(const char *path, sl_image **out) {
    char cmd[1024];
    char tmp[] = "/tmp/_sl_cr2.ppm";
    sl_image *img;
    if (!path || !out) return -1;
    snprintf(cmd, sizeof(cmd), "dcraw -w -c '%s' > %s 2>/dev/null", path, tmp);
    if (system(cmd) != 0) return -1;
    img = sl_image_read_ppm(tmp);
    if (!img) return -1;
    *out = img;
    remove(tmp);
    return 0;
}

int sl_cr2_decode_raw(const char *path, int **out, int *w, int *h) {
    sl_cr2_meta_t m;
    FILE *f;
    unsigned char *buf;
    sl_lj92_decoder_t dec;
    size_t total, ndiff;
    int *samples;
    if (!path || !out || !w || !h) return -1;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    if (!m.raw_offset || !m.raw_length) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    buf = (unsigned char *)malloc(m.raw_length);
    if (!buf) { fclose(f); return -1; }
    if (fseek(f, (long)m.raw_offset, SEEK_SET) != 0 || fread(buf, 1, m.raw_length, f) != m.raw_length) {
        free(buf); fclose(f); return -1;
    }
    fclose(f);
    if (sl_lj92_decoder_init(&dec, buf, m.raw_length) != 0) { free(buf); return -1; }
    total = (size_t)dec.header.width * (size_t)dec.header.height * (size_t)dec.header.components;
    samples = (int *)malloc(total * sizeof(int));
    if (!samples) { free(buf); return -1; }
    if (sl_lj92_decode_all(&dec, samples, total, &ndiff) != 0) {
        free(samples); free(buf); return -1;
    }
    free(buf);
    *out = samples;
    *w = dec.header.width * dec.header.components;
    *h = dec.header.height;
    return 0;
}