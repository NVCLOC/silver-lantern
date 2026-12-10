#define _POSIX_C_SOURCE 200809L
/* validate_raw.c - genuine RAW validation for Silver Lantern [HOST].
 * Produces per-profile JPEGs (per-pixel and spatial), timing, and memory reports.
 * Usage: validate_raw <output_dir> <profile_dir> <cr2> [cr2...]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <errno.h>
#include <unistd.h>

#include "../src/color.h"
#include "../src/image.h"
#include "../src/film.h"
#include "../src/grain.h"
#include "../src/profile_io.h"
#include "../src/raw_dev.h"
#include "../src/cr2_meta.h"
#include "../src/jpeg.h"
#include "../src/film_jpeg.h"

typedef struct {
    sl_jpeg_encoder_t *enc;
    int ok;
} jpeg_sink_t;

static int jpeg_sink_emit(int y, const unsigned char *rgb, int width, void *user) {
    jpeg_sink_t *s = (jpeg_sink_t *)user;
    (void)y;
    if (!s || !s->enc || !s->ok) return -1;
    sl_jpeg_rows(s->enc, rgb, width * 3, 1);
    if (!sl_jpeg_ok(s->enc)) { s->ok = 0; return -1; }
    return 0;
}

typedef struct {
    sl_film_stream_t *fs;
    jpeg_sink_t *sink;
    int ok;
} raw_to_film_t;

static int raw_to_film_cb(int row, const unsigned char *rgb, int width, void *user) {
    raw_to_film_t *r = (raw_to_film_t *)user;
    if (!r || !r->fs || !r->ok) return -1;
    if (sl_film_stream_push(r->fs, row, rgb, width) != 0) { r->ok = 0; return -1; }
    return 0;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1000000.0;
}

static long peak_rss_kb(void) {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
#ifdef __APPLE__
        return (long)(ru.ru_maxrss / 1024);
#else
        return (long)ru.ru_maxrss; /* Linux: KB */
#endif
    }
    return -1;
}

static int mkdir_p(const char *path) {
    char tmp[1024];
    size_t len;
    char *p;
    if (!path || !*path) return -1;
    snprintf(tmp, sizeof(tmp), "%s", path);
    len = strlen(tmp);
    if (len == 0) return -1;
    if (tmp[len-1] == '/') tmp[len-1] = 0;
    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

static const char *basename_noext(const char *path, char *out, size_t outsz) {
    const char *b = strrchr(path, '/');
    const char *b2 = strrchr(path, '\\');
    size_t n;
    if (b2 && (!b || b2 > b)) b = b2;
    b = b ? b + 1 : path;
    snprintf(out, outsz, "%s", b);
    n = strlen(out);
    if (n > 4 && (strcmp(out+n-4, ".CR2")==0 || strcmp(out+n-4, ".cr2")==0)) out[n-4] = 0;
    return out;
}

static int file_size_bytes(const char *path, long *out) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    *out = (long)st.st_size;
    return 0;
}

typedef struct {
    char name[64];
    char path[512];
} profile_entry_t;

static int cmp_profile(const void *a, const void *b) {
    const profile_entry_t *pa=a, *pb=b;
    return strcmp(pa->name, pb->name);
}

int main(int argc, char **argv) {
    const char *out_dir;
    const char *profile_dir;
    int nraw;
    char **raws;
    profile_entry_t profiles[32];
    int nprof = 0;
    FILE *report;
    char report_path[1024];
    int i, r, failures = 0;

    if (argc < 4) {
        fprintf(stderr, "usage: %s <output_dir> <profile_dir> <cr2> [cr2...]\n", argv[0]);
        return 2;
    }
    out_dir = argv[1];
    profile_dir = argv[2];
    raws = argv + 3;
    nraw = argc - 3;

    sl_color_init();
    mkdir_p(out_dir);

    /* discover profiles */
    {
        static const char *names[] = {
            "cinestill800t","delta3200","ektar100","gold200","hp5plus",
            "portra160","portra400","provia100f","superia400","tmax3200",
            "trix400","ultramax400","velvia50",NULL
        };
        for (i=0; names[i]; i++) {
            snprintf(profiles[nprof].path, sizeof(profiles[nprof].path), "%s/%s.film", profile_dir, names[i]);
            snprintf(profiles[nprof].name, sizeof(profiles[nprof].name), "%s", names[i]);
            nprof++;
        }
    }
    qsort(profiles, nprof, sizeof(profiles[0]), cmp_profile);

    snprintf(report_path, sizeof(report_path), "%s/validation_report.txt", out_dir);
    report = fopen(report_path, "w");
    if (!report) { perror("report"); return 1; }
    fprintf(report, "Silver Lantern RAW validation report\n");
    fprintf(report, "profiles=%d raws=%d\n\n", nprof, nraw);
    printf("profiles=%d raws=%d out=%s\n", nprof, nraw, out_dir);

    for (r = 0; r < nraw; r++) {
        const char *cr2 = raws[r];
        sl_cr2_meta_t meta;
        char stem[256];
        char raw_dir[1024];
        double t0, t1;
        long rss0, rss1;
        basename_noext(cr2, stem, sizeof(stem));
        snprintf(raw_dir, sizeof(raw_dir), "%s/%s", out_dir, stem);
        mkdir_p(raw_dir);

        printf("\n== RAW: %s ==\n", cr2);
        fprintf(report, "== RAW: %s ==\n", cr2);
        if (sl_cr2_parse_metadata(cr2, &meta) != 0) {
            printf("  FAIL: parse metadata\n");
            fprintf(report, "  FAIL: parse metadata\n");
            failures++;
            continue;
        }
        printf("  meta: %dx%d ljpeg=%ux%u comps=%d bits=%d\n", meta.width, meta.height, (unsigned)meta.ljpeg.width, (unsigned)meta.ljpeg.height, meta.ljpeg.components, meta.ljpeg.bits);
        fprintf(report, "  meta: %dx%d ljpeg=%ux%u comps=%d bits=%d\n", meta.width, meta.height, (unsigned)meta.ljpeg.width, (unsigned)meta.ljpeg.height, meta.ljpeg.components, meta.ljpeg.bits);

        /* Baseline: no film, per-pixel develop to JPEG */
        {
            char out_jpg[1024];
            int rc;
            long sz = 0;
            snprintf(out_jpg, sizeof(out_jpg), "%s/%s__nofilm.jpg", raw_dir, stem);
            rss0 = peak_rss_kb();
            t0 = now_ms();
            rc = sl_raw_develop_film_to_jpeg(cr2, out_jpg, 92, NULL);
            t1 = now_ms();
            rss1 = peak_rss_kb();
            file_size_bytes(out_jpg, &sz);
            printf("  nofilm: rc=%d time_ms=%.1f peak_rss_kb=%ld size=%ld\n", rc, t1-t0, rss1, sz);
            fprintf(report, "  nofilm: rc=%d time_ms=%.1f peak_rss_kb=%ld size=%ld\n", rc, t1-t0, rss1, sz);
            if (rc != 0) failures++;
        }

        for (i = 0; i < nprof; i++) {
            sl_profile_t prof;
            sl_film_t film;
            char out_jpg[1024];
            char out_sp[1024];
            int rc;
            long sz = 0;

            if (sl_profile_load_file(&prof, profiles[i].path) != 0) {
                printf("  %s: FAIL load\n", profiles[i].name);
                fprintf(report, "  %s: FAIL load\n", profiles[i].name);
                failures++;
                continue;
            }
            sl_film_compile(&film, &prof);

            /* Per-pixel film -> JPEG (no spatial) */
            snprintf(out_jpg, sizeof(out_jpg), "%s/%s__%s__pixel.jpg", raw_dir, stem, profiles[i].name);
            rss0 = peak_rss_kb();
            t0 = now_ms();
            rc = sl_raw_develop_film_to_jpeg(cr2, out_jpg, 92, &film);
            t1 = now_ms();
            rss1 = peak_rss_kb();
            file_size_bytes(out_jpg, &sz);
            printf("  %-14s pixel:   rc=%d time_ms=%7.1f peak_rss_kb=%7ld size=%8ld\n", profiles[i].name, rc, t1-t0, rss1, sz);
            fprintf(report, "  %s pixel: rc=%d time_ms=%.1f peak_rss_kb=%ld size=%ld\n", profiles[i].name, rc, t1-t0, rss1, sz);
            if (rc != 0) { fprintf(report, "    ERROR pixel\n"); failures++; }

            /* Spatial film + JPEG (streaming) */
            snprintf(out_sp, sizeof(out_sp), "%s/%s__%s__spatial.jpg", raw_dir, stem, profiles[i].name);
            rss0 = peak_rss_kb();
            t0 = now_ms();
            {
                sl_jpeg_encoder_t *enc = sl_jpeg_begin(out_sp, meta.width * meta.ljpeg.components, meta.height, 92, NULL);
                jpeg_sink_t sink;
                raw_to_film_t rt;
                int ok2 = 1;
                if (!enc) { rc = -1; }
                else {
                    sink.enc = enc; sink.ok = 1;
                    rt.fs = sl_film_stream_new(meta.width * meta.ljpeg.components, meta.height, &film, 0x5177a1u, jpeg_sink_emit, &sink);
                    rt.sink = &sink; rt.ok = 1;
                    if (!rt.fs) { rc = -1; ok2 = 0; }
                    else {
                        rc = sl_raw_develop_stream(cr2, raw_to_film_cb, &rt);
                        if (rc == 0) rc = sl_film_stream_finish(rt.fs);
                        if (rc != 0 || !sink.ok) ok2 = 0;
                    }
                    if (ok2) ok2 = sl_jpeg_end(enc);
                    if (!ok2) rc = -1;
                    if (rt.fs) {
                        size_t peak = sl_film_stream_peak_memory(rt.fs);
                        fprintf(report, "    spatial_film_peak_bytes=%lu\n", (unsigned long)peak);
                        sl_film_stream_free(rt.fs);
                    }
                    sl_jpeg_free(enc);
                    if (rc != 0) remove(out_sp);
                }
            }
            t1 = now_ms();
            rss1 = peak_rss_kb();
            sz = 0; file_size_bytes(out_sp, &sz);
            printf("  %-14s spatial: rc=%d time_ms=%7.1f peak_rss_kb=%7ld size=%8ld\n", profiles[i].name, rc, t1-t0, rss1, sz);
            fprintf(report, "  %s spatial: rc=%d time_ms=%.1f peak_rss_kb=%ld size=%ld\n", profiles[i].name, rc, t1-t0, rss1, sz);
            if (rc != 0) failures++;
        }
        fprintf(report, "\n");
    }

    fclose(report);
    printf("\nreport: %s\n", report_path);
    if (failures) printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
