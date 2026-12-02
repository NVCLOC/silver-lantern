/* bridge.c - command-line bridge between the desktop darkroom UI and the
 * Silver Lantern photography engine.
 *
 * The bridge owns no image-processing algorithms. It composes the engine's
 * existing CR2 decoder, streaming RAW developer, linear-light exposure
 * compositor, film renderer, preview downscaler and JPEG encoder, and adds
 * only the desktop output container (uncompressed TIFF) in tiff_writer.c.
 *
 * Commands:
 *   probe <cr2>
 *   profile <file.film>
 *   thumb <in.ppm> <out.ppm> <max_w> <max_h>
 *   cache --out <ppm> --max-w <w> --max-h <h> -- <cr2>
 *   preview --out <ppm> --max-w <w> --max-h <h> --profile <file|none>
 *           --blend <mode> --weight <0..1> --seed <n> [overrides] -- <ppm...>
 *   develop --out <jpeg|tiff> --format <jpeg|tiff> --quality <1..100>
 *           --profile <file|none> --blend <mode> --weight <0..1> --seed <n>
 *           --preview <ppm|none> --preview-max-w <w> --preview-max-h <h>
 *           [overrides] -- <cr2...>
 *
 * Progress is one line per update on stdout:  PROGRESS <0..1> <stage>
 * Success is one line:                         OK <json>
 * Failure is one line on stderr:               ERR <message>
 *
 * Cancellation is process termination. Outputs are written to "<out>.part"
 * and renamed only after a complete, validated encode.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#include "image.h"
#include "color.h"
#include "film.h"
#include "profile_io.h"
#include "expo.h"
#include "preview.h"
#include "raw_dev.h"
#include "cr2_meta.h"
#include "jpeg.h"
#include "tiff_writer.h"

static void progress(double p, const char *stage) {
    if (p < 0.0) p = 0.0;
    if (p > 1.0) p = 1.0;
    printf("PROGRESS %.4f %s\n", p, stage ? stage : "");
    fflush(stdout);
}

static int fail(const char *message) {
    fprintf(stderr, "ERR %s\n", message ? message : "failure");
    fflush(stderr);
    return 1;
}

static void json_string(const char *s) {
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    putchar('"');
    while (*p) {
        switch (*p) {
        case '"': fputs("\\\"", stdout); break;
        case '\\': fputs("\\\\", stdout); break;
        case '\b': fputs("\\b", stdout); break;
        case '\f': fputs("\\f", stdout); break;
        case '\n': fputs("\\n", stdout); break;
        case '\r': fputs("\\r", stdout); break;
        case '\t': fputs("\\t", stdout); break;
        default:
            if (*p < 0x20) printf("\\u%04x", (unsigned)*p);
            else putchar((int)*p);
            break;
        }
        p++;
    }
    putchar('"');
}

static const char *opt(int argc, char **argv, const char *name) {
    int i;
    for (i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], name) == 0) return argv[i + 1];
    }
    return NULL;
}

static int opt_int(int argc, char **argv, const char *name, int fallback) {
    const char *s = opt(argc, argv, name);
    if (!s || !*s) return fallback;
    return atoi(s);
}

static double opt_double(int argc, char **argv, const char *name, double fallback) {
    const char *s = opt(argc, argv, name);
    if (!s || !*s) return fallback;
    return atof(s);
}

static int positional_start(int argc, char **argv) {
    int i;
    for (i = 1; i < argc; i++) if (strcmp(argv[i], "--") == 0) return i + 1;
    return argc;
}

static double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static fx_t fx_from_double(double v) {
    return (fx_t)llround(v * 65536.0);
}

static sl_blend_t parse_blend(const char *s) {
    if (!s) return SL_BLEND_AVG;
    if (strcmp(s, "add") == 0) return SL_BLEND_ADD;
    if (strcmp(s, "avg") == 0 || strcmp(s, "average") == 0 || strcmp(s, "single") == 0)
        return SL_BLEND_AVG;
    if (strcmp(s, "lighten") == 0) return SL_BLEND_LIGHTEN;
    if (strcmp(s, "darken") == 0) return SL_BLEND_DARKEN;
    if (strcmp(s, "weighted") == 0) return SL_BLEND_WEIGHTED;
    return SL_BLEND_AVG;
}

static int profile_is_none(const char *path) {
    return !path || !*path || strcmp(path, "none") == 0 || strcmp(path, "-") == 0;
}

/* Apply desktop-side exposure/grain overrides to a loaded profile. Values are
 * validated here as a second line of defence; the UI validates them too. */
static void apply_overrides(sl_profile_t *p, int argc, char **argv) {
    const char *s;
    if (!p) return;
    s = opt(argc, argv, "--push");      if (s) p->push_pull = fx_from_double(clampd(atof(s), -4.0, 4.0));
    s = opt(argc, argv, "--grain");     if (s) p->grain_intensity = fx_from_double(clampd(atof(s), 0.0, 2.0));
    s = opt(argc, argv, "--grain-size");if (s) p->grain_size = fx_from_double(clampd(atof(s), 0.25, 4.0));
    s = opt(argc, argv, "--halation");  if (s) p->halation_intensity = fx_from_double(clampd(atof(s), 0.0, 2.0));
    s = opt(argc, argv, "--saturation");if (s) p->saturation = fx_from_double(clampd(atof(s), 0.0, 2.0));
    s = opt(argc, argv, "--contrast");  if (s) p->contrast = fx_from_double(clampd(atof(s), 0.05, 4.0));
    s = opt(argc, argv, "--bloom");     if (s) p->bloom = fx_from_double(clampd(atof(s), 0.0, 1.0));
}

static int load_profile(const char *path, sl_profile_t *out) {
    if (!path || !out) return -1;
    return sl_profile_load_file(out, path);
}

static void fit_dims(int sw, int sh, int maxw, int maxh, int *dw, int *dh) {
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

static char *part_path(const char *out) {
    size_t n = strlen(out);
    char *p = (char *)malloc(n + 6);
    if (!p) return NULL;
    memcpy(p, out, n);
    memcpy(p + n, ".part", 6);
    return p;
}

static int commit_file(const char *part, const char *out) {
#ifdef _WIN32
    /* Windows rename does not replace an existing file. Move the old output
     * aside, replace it, and restore it if the replacement fails. */
    char *bak;
    size_t n = strlen(out);
    int ok;
    if (rename(part, out) == 0) return 1;
    bak = (char *)malloc(n + 5);
    if (!bak) return 0;
    memcpy(bak, out, n);
    memcpy(bak + n, ".bak", 5);
    remove(bak);
    if (rename(out, bak) != 0) { free(bak); return 0; }
    ok = rename(part, out) == 0;
    if (ok) remove(bak);
    else rename(bak, out);
    free(bak);
    return ok;
#else
    return rename(part, out) == 0;
#endif
}

static int write_ppm_atomic(const sl_image *img, const char *out) {
    char *part = part_path(out);
    int ok;
    if (!part) return -1;
    if (sl_image_write_ppm(img, part) != 0) { remove(part); free(part); return -1; }
    ok = commit_file(part, out);
    if (!ok) remove(part);
    free(part);
    return ok ? 0 : -1;
}

static int cr2_dims(const sl_cr2_meta_t *m, int *w, int *h) {
    int components;
    if (!m || !m->valid || m->width <= 0 || m->height <= 0) return -1;
    components = m->ljpeg.components > 0 ? m->ljpeg.components : 1;
    *w = m->width * components;
    *h = m->height;
    return (*w > 0 && *h > 0) ? 0 : -1;
}

typedef struct {
    sl_image *img;
    int height;
    int last_pct;
    double lo, hi;
} cr2_copy_ctx;

static int cr2_copy_row(int row, const unsigned char *rgb, int width, void *user) {
    cr2_copy_ctx *c = (cr2_copy_ctx *)user;
    int pct;
    if (!c || !c->img || !rgb || width != c->img->w) return -1;
    if (row < 0 || row >= c->img->h) return -1;
    memcpy(c->img->data + (size_t)row * (size_t)width * 3u, rgb, (size_t)width * 3u);
    if (c->height > 0) {
        pct = (int)((double)(row + 1) * 100.0 / (double)c->height);
        if (pct >= c->last_pct + 2 || row + 1 == c->height) {
            c->last_pct = pct;
            progress(c->lo + (c->hi - c->lo) * ((double)(row + 1) / (double)c->height), "develop");
        }
    }
    return 0;
}

/* Develop a CR2 with the engine's streaming developer into an RGB image. */
static int develop_cr2_progress(const char *path, sl_image **out, double lo, double hi) {
    sl_cr2_meta_t m;
    sl_image *img;
    cr2_copy_ctx ctx;
    int w = 0, h = 0;
    if (!path || !out) return -1;
    if (sl_cr2_parse_metadata(path, &m) != 0 || cr2_dims(&m, &w, &h) != 0) return -1;
    img = sl_image_new(w, h);
    if (!img) return -1;
    ctx.img = img;
    ctx.height = h;
    ctx.last_pct = -1;
    ctx.lo = lo;
    ctx.hi = hi;
    if (sl_raw_develop_stream(path, cr2_copy_row, &ctx) != 0) {
        sl_image_free(img);
        return -1;
    }
    *out = img;
    return 0;
}

static sl_image **read_ppms(int argc, char **argv, int *count) {
    int start = positional_start(argc, argv);
    int n = argc - start;
    int i;
    sl_image **frames;
    if (n <= 0) return NULL;
    frames = (sl_image **)calloc((size_t)n, sizeof(*frames));
    if (!frames) return NULL;
    for (i = 0; i < n; i++) {
        frames[i] = sl_image_read_ppm(argv[start + i]);
        if (!frames[i]) {
            int j;
            for (j = 0; j < i; j++) sl_image_free(frames[j]);
            free(frames);
            return NULL;
        }
        progress(0.04 + 0.12 * ((double)(i + 1) / (double)n), "read");
    }
    *count = n;
    return frames;
}

static void free_ppms(sl_image **frames, int n) {
    int i;
    if (!frames) return;
    for (i = 0; i < n; i++) sl_image_free(frames[i]);
    free(frames);
}

/* ---------- probe ---------- */
static int cmd_probe(int argc, char **argv) {
    sl_cr2_meta_t m;
    int w, h;
    if (argc < 3) return fail("probe needs a CR2 path");
    if (sl_cr2_parse_metadata(argv[2], &m) != 0 || !m.valid) return fail("not a readable CR2 file");
    if (cr2_dims(&m, &w, &h) != 0) return fail("CR2 dimensions unavailable");
    printf("OK {\"valid\":1,\"model\":");
    json_string(m.model);
    printf(",\"raw_width\":%d,\"raw_height\":%d,\"output_width\":%d,\"output_height\":%d,"
           "\"bits\":%d,\"components\":%d,\"raw_length\":%u,\"slices\":[%d,%d,%d]}",
           m.width, m.height, w, h, m.bits_per_sample,
           m.ljpeg.components > 0 ? m.ljpeg.components : 1,
           m.raw_length, m.slices[0], m.slices[1], m.slices[2]);
    printf("\n");
    return 0;
}

/* ---------- profile ---------- */
static int cmd_profile(int argc, char **argv) {
    sl_profile_t p;
    if (argc < 3) return fail("profile needs a .film path");
    if (load_profile(argv[2], &p) != 0) return fail("cannot load film profile");
    printf("OK {\"name\":");
    json_string(p.name);
    printf(",\"push_pull\":%.6f,\"grain_intensity\":%.6f,\"grain_size\":%.6f,"
           "\"halation_intensity\":%.6f,\"halation_radius\":%.6f,\"bloom\":%.6f,"
           "\"saturation\":%.6f,\"contrast\":%.6f,\"shadow_lift\":%.6f,"
           "\"highlight_soft\":%.6f,\"chroma_nr\":%.6f,\"luma_nr\":%.6f,\"is_bw\":%d}",
           p.push_pull / 65536.0, p.grain_intensity / 65536.0, p.grain_size / 65536.0,
           p.halation_intensity / 65536.0, p.halation_radius / 65536.0, p.bloom / 65536.0,
           p.saturation / 65536.0, p.contrast / 65536.0, p.shadow_lift / 65536.0,
           p.highlight_soft / 65536.0, p.chroma_nr / 65536.0, p.luma_nr / 65536.0,
           p.is_bw);
    printf("\n");
    return 0;
}

/* ---------- thumb ---------- */
static int cmd_thumb(int argc, char **argv) {
    sl_image *src, *dst;
    int dw, dh;
    if (argc < 6) return fail("thumb needs <in.ppm> <out.ppm> <max_w> <max_h>");
    src = sl_image_read_ppm(argv[2]);
    if (!src) return fail("cannot read source PPM");
    fit_dims(src->w, src->h, atoi(argv[4]), atoi(argv[5]), &dw, &dh);
    dst = sl_image_new(dw, dh);
    if (!dst) { sl_image_free(src); return fail("out of memory"); }
    sl_preview_downscale_area(src, dst);
    if (write_ppm_atomic(dst, argv[3]) != 0) {
        sl_image_free(src); sl_image_free(dst); return fail("cannot write thumbnail");
    }
    sl_image_free(src);
    sl_image_free(dst);
    printf("OK {\"path\":");
    json_string(argv[3]);
    printf(",\"width\":%d,\"height\":%d}\n", dw, dh);
    return 0;
}

/* ---------- cache ---------- */
static int cmd_cache(int argc, char **argv) {
    const char *out = opt(argc, argv, "--out");
    const char *path;
    int maxw = opt_int(argc, argv, "--max-w", 0);
    int maxh = opt_int(argc, argv, "--max-h", 0);
    int start = positional_start(argc, argv);
    sl_image *full = NULL, *small = NULL;
    int dw, dh;
    if (!out || start >= argc) return fail("cache needs --out and a CR2 path");
    path = argv[start];
    progress(0.01, "open");
    if (develop_cr2_progress(path, &full, 0.02, 0.90) != 0) return fail("CR2 development failed");
    fit_dims(full->w, full->h, maxw, maxh, &dw, &dh);
    small = sl_image_new(dw, dh);
    if (!small) { sl_image_free(full); return fail("out of memory"); }
    progress(0.93, "downscale");
    sl_preview_downscale_area(full, small);
    sl_image_free(full);
    progress(0.97, "write");
    if (write_ppm_atomic(small, out) != 0) { sl_image_free(small); return fail("cannot write cache"); }
    sl_image_free(small);
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d}\n", dw, dh);
    return 0;
}

/* ---------- preview ---------- */
static int cmd_preview(int argc, char **argv) {
    const char *out = opt(argc, argv, "--out");
    const char *profile = opt(argc, argv, "--profile");
    const char *blend = opt(argc, argv, "--blend");
    int maxw = opt_int(argc, argv, "--max-w", 0);
    int maxh = opt_int(argc, argv, "--max-h", 0);
    int seed = opt_int(argc, argv, "--seed", 1);
    double weight = opt_double(argc, argv, "--weight", 1.0);
    sl_image **frames = NULL, *dst = NULL;
    int n = 0, dw, dh;
    sl_profile_t p;
    sl_film_t film;
    int have_film = 0;
    sl_preview_opts_t opts;

    if (!out) return fail("preview needs --out");
    frames = read_ppms(argc, argv, &n);
    if (!frames || n <= 0) return fail("preview needs one or more cached PPM exposures");
    fit_dims(frames[0]->w, frames[0]->h, maxw, maxh, &dw, &dh);
    dst = sl_image_new(dw, dh);
    if (!dst) { free_ppms(frames, n); return fail("out of memory"); }

    if (!profile_is_none(profile)) {
        if (load_profile(profile, &p) != 0) { free_ppms(frames, n); sl_image_free(dst); return fail("cannot load film profile"); }
        apply_overrides(&p, argc, argv);
        sl_film_compile(&film, &p);
        have_film = 1;
    }

    memset(&opts, 0, sizeof opts);
    opts.downscale_mode = 2;
    opts.blend_intensity = fx_from_double(clampd(weight, 0.0, 1.0));
    progress(0.72, "render");
    if (sl_preview_render(dst, frames, n, parse_blend(blend), have_film ? &film : NULL,
                          &opts, 100, 0, 0, 5500, (uint32_t)seed) != 0) {
        free_ppms(frames, n); sl_image_free(dst); return fail("preview render failed");
    }
    progress(0.94, "write");
    if (write_ppm_atomic(dst, out) != 0) {
        free_ppms(frames, n); sl_image_free(dst); return fail("cannot write preview");
    }
    free_ppms(frames, n);
    sl_image_free(dst);
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"frames\":%d}\n", dw, dh, n);
    return 0;
}

/* ---------- develop ---------- */
static int cmd_develop(int argc, char **argv) {
    const char *out = opt(argc, argv, "--out");
    const char *format = opt(argc, argv, "--format");
    const char *profile = opt(argc, argv, "--profile");
    const char *blend = opt(argc, argv, "--blend");
    const char *preview = opt(argc, argv, "--preview");
    int quality = opt_int(argc, argv, "--quality", 90);
    int seed = opt_int(argc, argv, "--seed", 1);
    int preview_w = opt_int(argc, argv, "--preview-max-w", 0);
    int preview_h = opt_int(argc, argv, "--preview-max-h", 0);
    double weight = opt_double(argc, argv, "--weight", 1.0);
    int start = positional_start(argc, argv);
    int nraw = argc - start;
    int i;
    sl_image *first = NULL, *result = NULL;
    fx_t *acc = NULL, *buf = NULL;
    sl_expo_t expo;
    int npix = 0;
    sl_profile_t p;
    sl_film_t film;
    int have_film = 0;
    char *tmp = NULL;
    int ok = 0;

    if (!out || !format || nraw <= 0) return fail("develop needs --out, --format and at least one CR2");
    if (strcmp(format, "jpeg") != 0 && strcmp(format, "tiff") != 0)
        return fail("format must be jpeg or tiff");
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;

    progress(0.01, "develop");
    for (i = 0; i < nraw; i++) {
        sl_image *img = NULL;
        double lo = 0.02 + 0.50 * ((double)i / (double)nraw);
        double hi = 0.02 + 0.50 * ((double)(i + 1) / (double)nraw);
        if (develop_cr2_progress(argv[start + i], &img, lo, hi) != 0) {
            if (first) sl_image_free(first);
            if (acc) free(acc);
            if (buf) free(buf);
            if (result) sl_image_free(result);
            return fail("CR2 development failed");
        }
        if (i == 0) {
            first = img;
            npix = first->w * first->h;
            if (nraw > 1) {
                acc = (fx_t *)malloc(sizeof(fx_t) * 3u * (size_t)npix);
                buf = (fx_t *)malloc(sizeof(fx_t) * 3u * (size_t)npix);
                if (!acc || !buf) {
                    sl_image_free(first);
                    free(acc); free(buf);
                    return fail("out of memory for exposure composite");
                }
                sl_expo_init(&expo, acc, npix, parse_blend(blend));
                if (expo.mode == SL_BLEND_WEIGHTED) sl_expo_set_weight(&expo, fx_from_double(clampd(weight, 0.0, 1.0)));
                sl_expo_set_gain(&expo, expo.mode == SL_BLEND_ADD ? fx_from_double(clampd(weight, 0.0, 1.0)) : FX_ONE);
            }
        } else if (img->w != first->w || img->h != first->h) {
            sl_image_free(img);
            sl_image_free(first);
            free(acc); free(buf);
            return fail("exposures have different dimensions");
        }

        if (nraw > 1) {
            int px;
            for (px = 0; px < 3 * npix; px++) buf[px] = sl_srgb8_to_linear(img->data[px]);
            sl_expo_add_frame(&expo, buf);
            if (img != first) sl_image_free(img);
        }
    }

    if (nraw > 1) {
        int px;
        sl_expo_finalize(&expo);
        result = sl_image_new(first->w, first->h);
        if (!result) {
            sl_image_free(first); free(acc); free(buf); return fail("out of memory for composite");
        }
        for (px = 0; px < 3 * npix; px++) result->data[px] = sl_linear_to_srgb8(acc[px]);
        sl_image_free(first);
        free(acc); free(buf);
        acc = NULL; buf = NULL;
    } else {
        result = first;
    }
    progress(0.56, "composite");

    if (!profile_is_none(profile)) {
        if (load_profile(profile, &p) != 0) { sl_image_free(result); return fail("cannot load film profile"); }
        apply_overrides(&p, argc, argv);
        sl_film_compile(&film, &p);
        have_film = 1;
    }

    if (have_film) {
        progress(0.62, "film");
        sl_film_render_image(&film, result, (uint32_t)seed);
        progress(0.80, "film");
    }

    if (preview && strcmp(preview, "none") != 0) {
        int dw, dh;
        fit_dims(result->w, result->h, preview_w, preview_h, &dw, &dh);
        {
            sl_image *small = sl_image_new(dw, dh);
            if (!small) { sl_image_free(result); return fail("out of memory for output preview"); }
            progress(0.82, "preview");
            sl_preview_downscale_area(result, small);
            if (write_ppm_atomic(small, preview) != 0) {
                sl_image_free(small); sl_image_free(result); return fail("cannot write output preview");
            }
            sl_image_free(small);
        }
    }

    tmp = part_path(out);
    if (!tmp) { sl_image_free(result); return fail("out of memory"); }

    if (strcmp(format, "jpeg") == 0) {
        sl_jpeg_encoder_t *enc = sl_jpeg_begin(tmp, result->w, result->h, quality, NULL);
        if (!enc) { free(tmp); sl_image_free(result); return fail("cannot open JPEG output"); }
        progress(0.86, "encode");
        for (i = 0; i < result->h; i++) {
            sl_jpeg_row(enc, result->data + (size_t)i * (size_t)result->w * 3u);
            if ((i & 31) == 0 || i + 1 == result->h)
                progress(0.86 + 0.12 * ((double)(i + 1) / (double)result->h), "encode");
        }
        ok = sl_jpeg_end(enc);
        sl_jpeg_free(enc);
        if (!ok) { remove(tmp); free(tmp); sl_image_free(result); return fail("JPEG encode failed"); }
    } else {
        sl_tiff_writer_t *tw = sl_tiff_begin(tmp, result->w, result->h);
        if (!tw) { free(tmp); sl_image_free(result); return fail("cannot open TIFF output"); }
        progress(0.86, "encode");
        for (i = 0; i < result->h; i++) {
            if (sl_tiff_row(tw, result->data + (size_t)i * (size_t)result->w * 3u) != 0) {
                sl_tiff_abort(tw); remove(tmp); free(tmp); sl_image_free(result);
                return fail("TIFF row write failed");
            }
            if ((i & 31) == 0 || i + 1 == result->h)
                progress(0.86 + 0.12 * ((double)(i + 1) / (double)result->h), "encode");
        }
        ok = sl_tiff_end(tw);
        if (!ok) { remove(tmp); free(tmp); sl_image_free(result); return fail("TIFF encode failed"); }
    }

    if (!commit_file(tmp, out)) {
        remove(tmp); free(tmp); sl_image_free(result); return fail("cannot replace output file");
    }
    free(tmp);
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"frames\":%d,\"format\":", result->w, result->h, nraw);
    json_string(format);
    printf("}\n");
    sl_image_free(result);
    return 0;
}

int main(int argc, char **argv) {
    sl_color_init();
    if (argc < 2) return fail("usage: darkroom_bridge <probe|profile|thumb|cache|preview|develop> ...");
    if (strcmp(argv[1], "probe") == 0) return cmd_probe(argc, argv);
    if (strcmp(argv[1], "profile") == 0) return cmd_profile(argc, argv);
    if (strcmp(argv[1], "thumb") == 0) return cmd_thumb(argc, argv);
    if (strcmp(argv[1], "cache") == 0) return cmd_cache(argc, argv);
    if (strcmp(argv[1], "preview") == 0) return cmd_preview(argc, argv);
    if (strcmp(argv[1], "develop") == 0) return cmd_develop(argc, argv);
    return fail("unknown command");
}
