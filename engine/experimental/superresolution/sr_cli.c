/* sr_cli.c — reconstruct an externally supplied multi-frame sequence.
 *
 * The caller supplies the transforms and optional confidence masks; this tool
 * does not guess registration.  Frames may be PPM (P6) or EOS 30D CR2 files
 * developed through the existing bounded-memory RAW primitive.
 *
 *   sr_cli recon --scale 2 --transforms t.txt --out out.ppm f0.ppm f1.ppm ...
 *   sr_cli recon --scale 2 --transforms t.txt --out out.ppm --raw f0.cr2 f1.cr2 ...
 *
 * Transform file, one line per frame (blank/# lines ignored):
 *   a b tx c d ty [confidence.pgm|-] [gain] [noise_sigma]
 * mapping frame coordinates to the reference grid:
 *   ref_x = a*frame_x + b*frame_y + tx
 *   ref_y = c*frame_x + d*frame_y + ty
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sr.h"
#include "image.h"
#include "raw_dev.h"
#include "color.h"

typedef struct {
    sl_sr_transform t;
    char conf_path[512];
    float gain;
    float sigma;
} cli_frame_line;

static int skip_ws_comments(FILE *f) {
    int c;
    for (;;) {
        c = fgetc(f);
        if (c == '#') { while (c != '\n' && c != EOF) c = fgetc(f); }
        else if (c == ' ' || c == '\t' || c == '\n' || c == '\r') continue;
        else { ungetc(c, f); return 0; }
        if (c == EOF) return -1;
    }
}

static uint8_t *read_pgm_mask(const char *path, int w, int h) {
    FILE *f = fopen(path, "rb");
    uint8_t *mask;
    char magic[3] = {0};
    int mw, mh, maxv;
    if (!f) return NULL;
    if (fscanf(f, "%2s", magic) != 1 || strcmp(magic, "P5") != 0) { fclose(f); return NULL; }
    if (skip_ws_comments(f) || fscanf(f, "%d", &mw) != 1) { fclose(f); return NULL; }
    if (skip_ws_comments(f) || fscanf(f, "%d", &mh) != 1) { fclose(f); return NULL; }
    if (skip_ws_comments(f) || fscanf(f, "%d", &maxv) != 1 || maxv != 255) { fclose(f); return NULL; }
    fgetc(f);
    if (mw != w || mh != h) { fclose(f); return NULL; }
    mask = (uint8_t *)malloc((size_t)w * (size_t)h);
    if (!mask) { fclose(f); return NULL; }
    if (fread(mask, 1, (size_t)w * (size_t)h, f) != (size_t)w * (size_t)h) {
        free(mask); fclose(f); return NULL;
    }
    fclose(f);
    return mask;
}

static int read_transform_lines(const char *path, cli_frame_line *lines, int n) {
    FILE *f = fopen(path, "r");
    char buf[1024];
    int got = 0;
    if (!f) return -1;
    while (fgets(buf, sizeof(buf), f)) {
        char *p = buf;
        int nread;
        char conf[512];
        double a, b, tx, c, d, ty, gain = 1.0, sigma = 0.0;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == 0) continue;
        conf[0] = 0;
        nread = sscanf(p, "%lf %lf %lf %lf %lf %lf %511s %lf %lf",
                       &a, &b, &tx, &c, &d, &ty, conf, &gain, &sigma);
        if (nread < 6) { fclose(f); return -1; }
        if (got >= n) { fclose(f); return -1; }
        lines[got].t.a = a; lines[got].t.b = b; lines[got].t.tx = tx;
        lines[got].t.c = c; lines[got].t.d = d; lines[got].t.ty = ty;
        if (nread >= 7 && strcmp(conf, "-") != 0) {
            strncpy(lines[got].conf_path, conf, sizeof(lines[got].conf_path) - 1);
            lines[got].conf_path[sizeof(lines[got].conf_path) - 1] = 0;
        } else {
            lines[got].conf_path[0] = 0;
        }
        lines[got].gain = (nread >= 8) ? (float)gain : 1.0f;
        lines[got].sigma = (nread >= 9) ? (float)sigma : 0.0f;
        got++;
    }
    fclose(f);
    return got == n ? 0 : -1;
}

static void usage(const char *a0) {
    fprintf(stderr,
        "usage: %s recon --scale 1|1.5|2|3 --transforms FILE --out FILE\n"
        "          [--iterations N] [--tile WxH] [--lambda V] [--psf V]\n"
        "          [--ram BYTES] [--raw] frame0 frame1 ...\n", a0);
}

int main(int argc, char **argv) {
    const char *out_path = NULL, *tr_path = NULL;
    const char *inputs[SL_SR_MAX_FRAMES];
    cli_frame_line lines[SL_SR_MAX_FRAMES];
    sl_sr_frame frames[SL_SR_MAX_FRAMES];
    sl_image *images[SL_SR_MAX_FRAMES];
    uint8_t *masks[SL_SR_MAX_FRAMES];
    int nframes = 0, is_raw = 0, i;
    double scale_arg = 2.0;
    sl_sr_scale scale;
    sl_sr_opts o;
    sl_sr_stats st;
    sl_image *out;
    int rc = 0;

    if (argc < 2 || strcmp(argv[1], "recon") != 0) { usage(argv[0]); return 2; }
    memset(images, 0, sizeof(images));
    memset(masks, 0, sizeof(masks));
    sl_sr_defaults(&o);
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) scale_arg = atof(argv[++i]);
        else if (strcmp(argv[i], "--transforms") == 0 && i + 1 < argc) tr_path = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
        else if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc)
            o.iterations = atoi(argv[++i]);
        else if (strcmp(argv[i], "--tile") == 0 && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &o.tile_w, &o.tile_h) != 2) return 2;
        } else if (strcmp(argv[i], "--lambda") == 0 && i + 1 < argc)
            o.lambda = (float)atof(argv[++i]);
        else if (strcmp(argv[i], "--psf") == 0 && i + 1 < argc)
            o.psf_sigma = (float)atof(argv[++i]);
        else if (strcmp(argv[i], "--ram") == 0 && i + 1 < argc)
            o.ram_budget = (size_t)strtoull(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--raw") == 0) is_raw = 1;
        else if (strncmp(argv[i], "--", 2) == 0) { usage(argv[0]); return 2; }
        else {
            if (nframes >= SL_SR_MAX_FRAMES) { fprintf(stderr, "too many frames\n"); return 2; }
            inputs[nframes++] = argv[i];
        }
    }
    if (!out_path || !tr_path || nframes < 1) { usage(argv[0]); return 2; }
    if (scale_arg == 1.0) scale = SL_SR_NATIVE;
    else if (scale_arg == 1.5) scale = SL_SR_1_5X;
    else if (scale_arg == 2.0) scale = SL_SR_2X;
    else if (scale_arg == 3.0) scale = SL_SR_3X_EXPERIMENTAL;
    else { fprintf(stderr, "bad scale\n"); return 2; }
    if (read_transform_lines(tr_path, lines, nframes) != 0) {
        fprintf(stderr, "transform file needs exactly %d valid lines\n", nframes);
        return 2;
    }
    /* Defaults already initialised above. */
    o.allow_3x = (scale == SL_SR_3X_EXPERIMENTAL);
    sl_color_init();

    for (i = 0; i < nframes; i++) {
        images[i] = NULL;
        masks[i] = NULL;
        if (is_raw) {
            if (sl_raw_develop_file(inputs[i], &images[i]) != 0) {
                fprintf(stderr, "RAW develop failed: %s\n", inputs[i]);
                rc = 1; goto done;
            }
        } else {
            images[i] = sl_image_read_ppm(inputs[i]);
            if (!images[i]) {
                fprintf(stderr, "PPM read failed: %s\n", inputs[i]);
                rc = 1; goto done;
            }
        }
        if (i > 0 && (images[i]->w != images[0]->w || images[i]->h != images[0]->h)) {
            fprintf(stderr, "frame %d has different dimensions\n", i);
            rc = 1; goto done;
        }
        if (lines[i].conf_path[0]) {
            masks[i] = read_pgm_mask(lines[i].conf_path, images[i]->w, images[i]->h);
            if (!masks[i]) {
                fprintf(stderr, "confidence mask read failed: %s\n", lines[i].conf_path);
                rc = 1; goto done;
            }
        }
        frames[i].image = images[i];
        frames[i].to_ref = lines[i].t;
        frames[i].confidence = masks[i];
        frames[i].gain = lines[i].gain;
        frames[i].noise_sigma = lines[i].sigma;
    }

    out = sl_sr_reconstruct_image(frames, nframes, scale, &o, &st);
    if (!out) {
        int dbg;
        fprintf(stderr, "reconstruction failed: scale=%s n=%d opt it=%d tile=%dx%d lam=%.3f psf=%.3f k=%.3f relax=%.2f allow3=%d\n",
                sl_sr_scale_name(scale), nframes, o.iterations, o.tile_w, o.tile_h,
                o.lambda, o.psf_sigma, o.kernel_sigma, o.relaxation, o.allow_3x);
        for (dbg = 0; dbg < nframes; dbg++) {
            fprintf(stderr, "  f%d %dx%d t=[%.3f %.3f %.3f; %.3f %.3f %.3f] conf=%p gain=%.3f sig=%.3f\n",
                    dbg, images[dbg]->w, images[dbg]->h,
                    frames[dbg].to_ref.a, frames[dbg].to_ref.b, frames[dbg].to_ref.tx,
                    frames[dbg].to_ref.c, frames[dbg].to_ref.d, frames[dbg].to_ref.ty,
                    (void*)frames[dbg].confidence, frames[dbg].gain, frames[dbg].noise_sigma);
        }
        rc = 1; goto done;
    }
    if (sl_image_write_ppm(out, out_path) != 0) {
        fprintf(stderr, "write failed: %s\n", out_path);
        rc = 1;
    }
    fprintf(stderr, "sr: %s %dx%d -> %dx%d, %d frames used, %d iterations, "
                    "%.2f s CPU, peak working %lu B\n",
            sl_sr_scale_name(scale), images[0]->w, images[0]->h,
            st.out_w, st.out_h, st.frames_used, st.iterations, st.seconds,
            (unsigned long)st.peak_working_bytes);
    sl_image_free(out);

done:
    for (i = 0; i < nframes; i++) {
        sl_image_free(images[i]);
        free(masks[i]);
    }
    return rc;
}
