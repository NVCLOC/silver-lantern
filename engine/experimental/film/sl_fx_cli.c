/* sl_fx_cli.c — host CLI for the experimental film look engine. GPLv2.
 *
 *   slfx render <in.ppm|in.CR2> <out.ppm> [options]
 *       --profile <p.film>    seed the look from an existing profile
 *       --look <neutral|warm|tungsten|slide|mono>
 *       --set "key value"     any sl_fx parameter line (repeatable)
 *       --seed <n>            grain seed (default 0x5177A1)
 *       --tile <n>            render in n x n tiles (proves tile independence)
 *       --cube <l.cube>       apply an imported 3D LUT after the film stage
 *       --max-width <n>       box-downsample the decoded source (linear light)
 *       --stats               print mean/sigma per channel
 *
 *   slfx cube <in.cube> <out.sl3d>   convert a .cube to the engine's SL3D file
 *
 * The render path is host-only; the core sl_fx.c does not use stdio.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>

#include "sl_fx.h"
#include "sl_cube.h"
#include "../../src/color.h"
#include "../../src/image.h"
#include "../../src/film.h"
#include "../../src/profile_io.h"
#include "../../src/raw_dev.h"
#include "../../src/lut3d.h"

static int has_ext(const char *path, const char *ext) {
    size_t n = strlen(path), m = strlen(ext);
    return n >= m && strcasecmp(path + n - m, ext) == 0;
}

/* Integer box downsample in linear light (the engine's resampling invariant). */
static int downsample_linear(sl_image *img, int max_w) {
    int f, nw, nh, x, y, dx, dy;
    sl_image *out;
    if (max_w <= 0 || img->w <= max_w) return 0;
    f = (img->w + max_w - 1) / max_w;
    nw = img->w / f;
    nh = img->h / f;
    if (nw < 1 || nh < 1) return -1;
    out = sl_image_new(nw, nh);
    if (!out) return -1;
    for (y = 0; y < nh; y++) {
        for (x = 0; x < nw; x++) {
            int64_t ar = 0, ag = 0, ab = 0;
            for (dy = 0; dy < f; dy++)
                for (dx = 0; dx < f; dx++) {
                    const unsigned char *p = img->data +
                        (((size_t)y * f + dy) * img->w + (size_t)x * f + dx) * 3u;
                    ar += sl_srgb8_to_linear(p[0]);
                    ag += sl_srgb8_to_linear(p[1]);
                    ab += sl_srgb8_to_linear(p[2]);
                }
            {
                size_t di = ((size_t)y * nw + x) * 3u;
                out->data[di+0] = sl_linear_to_srgb8((fx_t)(ar / (f * f)));
                out->data[di+1] = sl_linear_to_srgb8((fx_t)(ag / (f * f)));
                out->data[di+2] = sl_linear_to_srgb8((fx_t)(ab / (f * f)));
            }
        }
    }
    memcpy(img->data, out->data, (size_t)nw * nh * 3u);
    img->w = nw;
    img->h = nh;
    sl_image_free(out);
    return 0;
}

static sl_image *load_source(const char *path, int max_w) {
    sl_image *img = NULL;
    if (has_ext(path, ".cr2")) {
        if (sl_raw_develop_file(path, &img) != 0) return NULL;
    } else {
        img = sl_image_read_ppm(path);
        if (!img) return NULL;
    }
    if (downsample_linear(img, max_w) != 0) { sl_image_free(img); return NULL; }
    return img;
}

static int look_from_name(const char *name, sl_fx_look_t *out) {
    if (!strcmp(name, "neutral")) { *out = SL_FX_LOOK_NEUTRAL; return 0; }
    if (!strcmp(name, "warm")) { *out = SL_FX_LOOK_WARM_PRINT; return 0; }
    if (!strcmp(name, "tungsten")) { *out = SL_FX_LOOK_TUNGSTEN_NIGHT; return 0; }
    if (!strcmp(name, "slide")) { *out = SL_FX_LOOK_SLIDE; return 0; }
    if (!strcmp(name, "mono")) { *out = SL_FX_LOOK_PRESS_MONO; return 0; }
    return -1;
}

static void print_stats(const sl_image *img) {
    double sum[3] = {0,0,0}, sq[3] = {0,0,0};
    size_t i, n = (size_t)img->w * img->h;
    for (i = 0; i < n; i++) {
        int c;
        for (c = 0; c < 3; c++) {
            double v = img->data[i*3u + c];
            sum[c] += v; sq[c] += v * v;
        }
    }
    if (n == 0) return;
    printf("  stats: mean %.1f %.1f %.1f  sigma %.1f %.1f %.1f\n",
           sum[0]/n, sum[1]/n, sum[2]/n,
           sqrt(sq[0]/n - (sum[0]/n)*(sum[0]/n)),
           sqrt(sq[1]/n - (sum[1]/n)*(sum[1]/n)),
           sqrt(sq[2]/n - (sum[2]/n)*(sum[2]/n)));
}

static int cmd_render(int argc, char **argv) {
    const char *in, *out, *cube = NULL;
    sl_fx_params_t p;
    sl_fx_t f;
    sl_image *img;
    sl_lut3d_t *lut = NULL;
    uint32_t seed = 0x5177A1u;
    int tile = 0, max_w = 0, stats = 0, develop_only = 0, i, rc = 0;

    if (argc < 2) { fprintf(stderr, "usage: slfx render <in> <out> [options]\n"); return 2; }
    in = argv[0]; out = argv[1];
    sl_fx_defaults(&p);
    for (i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--profile") && i + 1 < argc) {
            sl_profile_t prof;
            if (sl_profile_load_file(&prof, argv[++i]) != 0) {
                fprintf(stderr, "bad profile %s\n", argv[i]);
                return 1;
            }
            sl_fx_from_profile(&p, &prof);
        } else if (!strcmp(argv[i], "--look") && i + 1 < argc) {
            sl_fx_look_t lk;
            if (look_from_name(argv[++i], &lk) != 0) {
                fprintf(stderr, "bad look %s\n", argv[i]); return 1;
            }
            sl_fx_apply_look(&p, lk);
        } else if (!strcmp(argv[i], "--set") && i + 1 < argc) {
            char line[256];
            snprintf(line, sizeof line, "%s\n", argv[++i]);
            if (sl_fx_parse(&p, line) != 0) {
                fprintf(stderr, "bad --set \"%s\"\n", argv[i]); return 1;
            }
        } else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
            seed = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if (!strcmp(argv[i], "--tile") && i + 1 < argc) {
            tile = atoi(argv[++i]);
            if (tile < 1) tile = 0;
        } else if (!strcmp(argv[i], "--cube") && i + 1 < argc) {
            cube = argv[++i];
        } else if (!strcmp(argv[i], "--max-width") && i + 1 < argc) {
            max_w = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--stats")) {
            stats = 1;
        } else if (!strcmp(argv[i], "--develop-only")) {
            develop_only = 1;
        } else {
            fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }

    img = load_source(in, max_w);
    if (!img) { fprintf(stderr, "cannot read %s\n", in); return 1; }
    if (cube && sl_cube_load_file(&lut, cube) != 0) {
        fprintf(stderr, "cannot import cube %s\n", cube);
        sl_image_free(img);
        return 1;
    }

    if (develop_only) {
        if (sl_image_write_ppm(img, out) != 0) {
            fprintf(stderr, "cannot write %s\n", out);
            sl_lut3d_free(lut);
            sl_image_free(img);
            return 1;
        }
        printf("slfx: %s -> %s (developed, %dx%d)\n", in, out, img->w, img->h);
        if (stats) print_stats(img);
        sl_lut3d_free(lut);
        sl_image_free(img);
        return 0;
    }

    sl_fx_compile(&f, &p);
    if (tile > 0) {
        int x, y;
        sl_image *src = sl_image_clone(img);
        if (!src) { sl_lut3d_free(lut); sl_image_free(img); return 1; }
        for (y = 0; y < img->h && !rc; y += tile)
            for (x = 0; x < img->w && !rc; x += tile)
                rc = sl_fx_render_rect(&f, src, img, seed, x, y,
                                       (x + tile > img->w ? img->w - x : tile),
                                       (y + tile > img->h ? img->h - y : tile));
        sl_image_free(src);
        if (rc) fprintf(stderr, "tiled render failed\n");
    } else if (sl_fx_render_inplace(img, &p, seed) != 0) {
        rc = 1;
        fprintf(stderr, "render failed\n");
    }
    if (!rc && lut) {
        sl_lut3d_apply_image(lut, img);
    }
    if (!rc && sl_image_write_ppm(img, out) != 0) {
        fprintf(stderr, "cannot write %s\n", out);
        rc = 1;
    }
    if (!rc) {
        printf("slfx: %s -> %s (%dx%d, seed 0x%08X%s)\n", in, out, img->w, img->h,
               (unsigned)seed, tile ? ", tiled" : "");
        if (stats) print_stats(img);
    }
    sl_lut3d_free(lut);
    sl_image_free(img);
    return rc;
}

static int cmd_cube(int argc, char **argv) {
    sl_lut3d_t *lut = NULL;
    if (argc < 2) { fprintf(stderr, "usage: slfx cube <in.cube> <out.sl3d>\n"); return 2; }
    if (sl_cube_load_file(&lut, argv[0]) != 0) {
        fprintf(stderr, "cannot import %s\n", argv[0]);
        return 1;
    }
    if (sl_lut3d_save_file(lut, argv[1]) != 0) {
        fprintf(stderr, "cannot write %s\n", argv[1]);
        sl_lut3d_free(lut);
        return 1;
    }
    printf("slfx: %s (%d^3) -> %s\n", argv[0], lut->n, argv[1]);
    sl_lut3d_free(lut);
    return 0;
}

int main(int argc, char **argv) {
    sl_color_init();
    if (argc < 2) {
        fprintf(stderr,
            "usage:\n"
            "  slfx render <in.ppm|in.CR2> <out.ppm> [--profile p.film] [--look name]\n"
            "              [--set \"key value\"] [--seed n] [--tile n] [--cube l.cube]\n"
            "              [--max-width n] [--stats] [--develop-only]\n"
            "  slfx cube <in.cube> <out.sl3d>\n");
        return 2;
    }
    if (!strcmp(argv[1], "render")) return cmd_render(argc - 2, argv + 2);
    if (!strcmp(argv[1], "cube")) return cmd_cube(argc - 2, argv + 2);
    fprintf(stderr, "unknown command %s\n", argv[1]);
    return 2;
}
