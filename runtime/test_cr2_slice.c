/* Host and ARM test-only entry points for the portable and desktop row sources. GPLv2. */
#include "sl_cr2src.h"
#include "sl_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef SL_DESKTOP_REFERENCE
#include "cr2_frame.h"

static int rgb_row(int y, const unsigned char *rgb, int width, void *user) {
    (void)y;
    return fwrite(rgb, 3, (size_t)width, user) == (size_t)width ? 0 : -1;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    sl_color_init();
    return sl_cr2f_develop_stream(argv[1], NULL, rgb_row, stdout) != 0;
}

#else

typedef struct {
    FILE *file;
    uint64_t start, end, read_bytes;
    size_t max_read, calls, short_cap;
    int fail;
} TestFile;

static sl_status_t read_at(void *user, sl_file_t fd, uint64_t off, void *buf,
                           size_t n, size_t *got) {
    TestFile *f = user;
    (void)fd;
    if (f->start) {
        if (off < f->start || off > f->end || n > f->end - off || n > SL_CR2SRC_WINDOW)
            return SL_ERR_INVALID_ARG;
        if (f->fail) return SL_ERR_IO;
        if (n > f->max_read) f->max_read = n;
        f->calls++;
    }
    if (f->short_cap && n > f->short_cap) n = f->short_cap;
    if (off > 0x7fffffffUL || fseek(f->file, (long)off, SEEK_SET)) return SL_ERR_IO;
    *got = fread(buf, 1, n, f->file);
    if (f->start) f->read_bytes += *got;
    return ferror(f->file) ? SL_ERR_IO : SL_OK;
}

int main(int argc, char **argv) {
    static char output_buffer[65536];      /* test transport only, outside the product */
    TestFile f = {0};
    sl_platform_t pf = {0};
    sl_cr2src_t src;
    SlArena mem = {0};
    uint8_t header[SL_CR2SRC_HEADER];
    size_t len = 0, bytes;
    int raw, height, emitted = 0, steps = 0;
    sl_status_t st;
    if (argc < 3 || argc > 4) return 2;
    if (argc == 4) {
        f.fail = strcmp(argv[3], "io") == 0;
        if (!f.fail) f.short_cap = (size_t)atoi(argv[3]);
    }
    raw = strcmp(argv[1], "raw") == 0;
    if (!raw && strcmp(argv[1], "rgb") != 0) return 2;
    f.file = fopen(argv[2], "rb");
    if (!f.file) return 2;
    if (setvbuf(stdout, output_buffer, _IOFBF, sizeof output_buffer) != 0) return 2;
    pf.ctx = &f;
    pf.file_read_at = read_at;
    sl_color_init();
    st = sl_cr2src_probe(&src, &pf, 0, header, sizeof header, &len);
    if (st != SL_OK) {
        fprintf(stderr, "probe=%d\n", st);
        fclose(f.file);
        return 1;
    }

    f.start = src.meta.raw_offset;
    f.end = f.start + src.meta.raw_length;
    mem.size = sl_cr2src_footprint(&src);
    mem.base = malloc(mem.size);
    bytes = raw ? (size_t)src.stored_width * 2u : (size_t)src.width * 3u;
    void *row = calloc(1, bytes);
    if (!mem.base || !row) return 2;
    mem.size--;
    if (sl_cr2src_start(&src, &mem, header, len) != SL_ERR_NOMEM || mem.used != 0)
        return 2;
    mem.size++;
    st = sl_cr2src_start(&src, &mem, header, len);
    if (st != SL_OK || mem.used != mem.size) return 2;

    height = raw ? src.meta.height : src.height;
    while (st == SL_OK && emitted < height && steps < 2 * src.meta.height + 1) {
        int produced;
        st = raw ? sl_cr2src_raw_row(&src, row, &produced) : sl_cr2src_row(&src, row, &produced);
        steps++;
        if (st == SL_OK && produced) {
            if (fwrite(row, 1, bytes, stdout) != bytes) return 2;
            emitted++;
        }
    }
    int overrun;
    if (st == SL_OK && emitted == height) {
        sl_status_t more = raw ? sl_cr2src_raw_row(&src, row, &overrun)
                               : sl_cr2src_row(&src, row, &overrun);
        if (more != SL_ERR_INVALID_ARG || overrun) return 2;
    }
    fprintf(stderr, "rows=%d steps=%d %dx%d crop=%d,%d source=%lu decoder=%lu arena=%lu "
                    "reads=%lu max_request=%lu read_bytes=%lu status=%d\n",
            emitted, steps, src.width, src.height, src.crop_x, src.crop_y,
            (unsigned long)sizeof src, (unsigned long)sizeof(sl_lj92_decoder_t),
            (unsigned long)mem.used, (unsigned long)f.calls, (unsigned long)f.max_read,
            (unsigned long)f.read_bytes, st);
    free(row);
    free(mem.base);
    fclose(f.file);
    return st != SL_OK || emitted != height || fflush(stdout) != 0;
}
#endif
