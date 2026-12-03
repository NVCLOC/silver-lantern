/* bridge.c - command-line bridge between the desktop darkroom UI and the
 * Silver Lantern photography engine.
 *
 * The bridge owns no image-processing algorithms. It composes the engine's
 * existing CR2 decoder, streaming RAW developer, linear-light exposure
 * compositor, film renderer, preview downscaler and JPEG encoder, the
 * experimental host modules (SLN container, registration, multi-frame denoise,
 * super-resolution, storage-backed tiles; composed in sequence.c), and adds
 * only the desktop output container (uncompressed TIFF) in tiff_writer.c.
 *
 * Commands:
 *   probe <cr2>
 *   profile <file.film>
 *   thumb <in.ppm> <out.ppm> <max_w> <max_h>
 *   policy <n>
 *   gpu-probe                      Vulkan backend/devices as JSON (no device is created)
 *   sln-info <file.sln>
 *   sln-export --out <file.sln> -- <cr2...>
 *   sln-recover <in.sln> <out.sln>
 *   cache --out <ppm> --max-w <w> --max-h <h> [--sln <file> --entry <i>] -- [<cr2>]
 *   preview --out <ppm> --max-w <w> --max-h <h> --profile <file|none>
 *           --blend <mode> --weight <0..1> --seed <n> [--fusion blend|denoise|superres|hdr]
 *           [--exposures <e0,e1,...>] [--hdr-tonemap reinhard|filmic|linear]
 *           [--hdr-exposure <ev>] [--hdr-white <w>] [--hdr-deghost 0|1]
 *           [--film-engine advanced|legacy] [--look <preset>] [overrides] -- <ppm...>
 *   develop --out <jpeg|tiff> --format <jpeg|tiff> --quality <1..100>
 *           --profile <file|none> --blend <mode> --weight <0..1> --seed <n>
 *           --preview <ppm|none> --preview-max-w <w> --preview-max-h <h>
 *           [--fusion blend|denoise|superres|hdr] [--sr-scale native|1.5x|2x|3x]
 *           [--sr-backend auto|cpu|vulkan] [--sr-gpu <i>] [--vram-budget-mb <n>]
 *           [--allow-3x 1] [--reference <i>] [--ram-budget-mb <n>]
 *           [--work-root <dir>] [--reg-downsample 1|2|4] [--hot-repair 0|1]
 *           [--keep-work 1] [--sln <file>] [--exposures <e0,e1,...>]
 *           [--hdr-tonemap reinhard|filmic|linear] [--hdr-exposure <ev>]
 *           [--hdr-white <w>] [--hdr-deghost 0|1]
 *           [--film-engine advanced|legacy] [--look <preset>] [overrides] -- <cr2...|entry...>
 *   develop16 --out <tiff16|dng> --format <tiff16|dng> --blend <mode>
 *           --weight <0..1> --push <ev> [--fusion blend|hdr] [--profile <file|none>]
 *           [--film-engine advanced|legacy] [--look <preset>] [--seed <n>]
 *           [--preview <ppm|none>] [--preview-max-w <w>] [--preview-max-h <h>]
 *           [--work-root <dir>] [--sln <file>] [--reference <i>] [--ram-budget-mb <n>]
 *           [--exposures <e0,e1,...>] [--hdr-tonemap reinhard|filmic|linear]
 *           [--hdr-exposure <ev>] [--hdr-white <w>] [--hdr-deghost 0|1]
 *           [--exposure-time <s>] [--fnumber <n>] [--iso <n>]
 *           [--captured-at <YYYY:MM:DD HH:MM:SS>] [--source-name <name>]
 *           [overrides] -- <cr2...|entry...>
 *
 * develop16 is the high-precision 16-bit output path: it reconstructs 16-bit
 * linear samples directly from the RAW rows (never from an 8-bit developed
 * image), blends or HDR-reconstructs 1..64 CR2/SLN exposures in linear light,
 * and writes either a 16-bit sRGB TIFF with an embedded ICC profile (optionally
 * graded by a float 3D LUT and/or the native 16-bit streaming advanced film
 * engine sl_fx16) or a 16-bit scene-linear DNG (which strictly refuses LUT and
 * film processing to preserve the C1 scene-linear contract).
 *
 * Options for every command that reads a CR2 or renders a look:
 *   --lut <file.cube|file.sl3d>   3D LUT on display sRGB, before the film stage
 *   --cal-black <dn> --cal-defects "x,y;x,y" --cal-crop x,y,w,h --full-frame 1
 *                                 sensor calibration (cr2_frame.h)
 * Every CR2 is reconstructed in sensor order by cr2_frame.c (slice table and
 * SensorInfo active-area crop); see docs/DESKTOP_PIPELINE.md.
 *
 * Exposure policy: desktop development takes 1..64 CR2 exposures (the module
 * limit). The camera policy (sl_seq_policy: at most 8, SLN export above that)
 * applies when a job passes --camera-policy 1. SLN export stays 2..64.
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
#include <signal.h>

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
#include "hidpi_dev.h"
#include "hidpi_writer.h"
#include "bridge_util.h"
#include "preview_reg.h"
#include "sequence.h"
#include "hdr_seq.h"
#include "cr2_exif.h"
#include "sr_gpu.h"
#include "sl_scratch.h"
#include "sl_seq_policy.h"
#include "sln_format.h"
#include "cr2_frame.h"
#include "sl_fx.h"
#include "sl_fx16.h"
#include "sl_hdr.h"
#include "sl_lutf.h"

/* The policy limits must be the module limits (also checked by
 * engine/experimental/sequence/test_seq_policy). */
typedef char seq_camera_limit_is_mf_camera_limit
    [(SL_SEQ_CAMERA_MAX_EXPOSURES == SL_MF_CAMERA_MAX_FRAMES &&
      SL_SEQ_CAMERA_MAX_EXPOSURES == SL_HDR_CAMERA_MAX_FRAMES) ? 1 : -1];
typedef char seq_sln_limits_are_module_limits
    [(SL_SEQ_SLN_MIN_EXPOSURES == SLN_MIN_EXPOSURES &&
      SL_SEQ_SLN_MAX_EXPOSURES == SLN_MAX_EXPOSURES &&
      SL_SEQ_SLN_MAX_EXPOSURES == SL_MF_MAX_FRAMES &&
      SL_SEQ_SLN_MAX_EXPOSURES == SL_SR_MAX_FRAMES &&
      SL_SEQ_SLN_MAX_EXPOSURES == SL_HDR_MAX_FRAMES &&
      SL_SEQ_SLN_MAX_EXPOSURES < SL_SCRATCH_MAX_LAYERS) ? 1 : -1];

/* Desktop CR2 development: 1..64 exposures (the SLN/multi-frame module
 * limit). The camera policy (sl_seq_policy, at most 8) applies only when a job
 * asks for it with --camera-policy 1. */
#define SL_DESKTOP_MAX_EXPOSURES SL_SEQ_SLN_MAX_EXPOSURES

static int policy_check(int n, int camera, char *err, size_t cap) {
    if (camera) {
        int st = sl_seq_check(n, SL_SEQ_OUT_CAMERA_DEVELOP);
        if (st != SL_SEQ_OK) { snprintf(err, cap, "%s", sl_seq_error_text(st)); return -1; }
        return 0;
    }
    if (n < 1 || n > SL_DESKTOP_MAX_EXPOSURES) {
        snprintf(err, cap, "desktop development takes 1..%d exposures", SL_DESKTOP_MAX_EXPOSURES);
        return -1;
    }
    return 0;
}

static void progress(double p, const char *stage) {
    if (p < 0.0) p = 0.0;
    if (p > 1.0) p = 1.0;
    printf("PROGRESS %.4f %s\n", p, stage ? stage : "");
    fflush(stdout);
}

/* Cooperative cancellation: the sequence adapter checks this between bands
 * and between super-resolution tiles, so finished bands stay journaled.
 * Process termination remains a valid (harsher) cancel path; a killed run
 * resumes from the same journal. */
static volatile int g_cancel;

static void cancel_signal_handler(int sig) {
    (void)sig;
    g_cancel = 1;
}
static void install_cancel_handlers(void) {
    /* SIGINT is Ctrl+C on Windows and POSIX. SIGTERM is a normal termination
     * request on POSIX; Windows callers that must stop a job terminate the
     * process, and the journal resumes the run. */
    signal(SIGINT, cancel_signal_handler);
#ifdef SIGTERM
    signal(SIGTERM, cancel_signal_handler);
#endif
}

static int fail(const char *message) {
    fprintf(stderr, "ERR %s\n", message ? message : "failure");
    fflush(stderr);
    return 1;
}

/* Peak resident set of this process. Linux exposes VmHWM, which (unlike
 * getrusage's ru_maxrss on this host) is not inherited from the launching
 * process; elsewhere seq_peak_rss() already reads the platform counter. */
static size_t bridge_peak_rss(void) {
#if defined(__linux__)
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "VmHWM:", 6) == 0) {
                unsigned long kb = strtoul(line + 6, NULL, 10);
                fclose(f);
                return (size_t)kb * 1024u;
            }
        }
        fclose(f);
    }
#endif
    return seq_peak_rss();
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
        if (strcmp(argv[i], "--") == 0) break;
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

static int parse_rgb_triple(const char *s, double out[3]) {
    if (!s) return -1;
    if (sscanf(s, "%lf,%lf,%lf", &out[0], &out[1], &out[2]) != 3) return -1;
    if (!isfinite(out[0]) || !isfinite(out[1]) || !isfinite(out[2])) return -1;
    return 0;
}

static int parse_fx_look(const char *s, sl_fx_look_t *out) {
    if (!s || !*s || strcmp(s, "neutral") == 0) { *out = SL_FX_LOOK_NEUTRAL; return 0; }
    if (strcmp(s, "warm") == 0 || strcmp(s, "warm_print") == 0) { *out = SL_FX_LOOK_WARM_PRINT; return 0; }
    if (strcmp(s, "tungsten") == 0 || strcmp(s, "tungsten_night") == 0) { *out = SL_FX_LOOK_TUNGSTEN_NIGHT; return 0; }
    if (strcmp(s, "slide") == 0) { *out = SL_FX_LOOK_SLIDE; return 0; }
    if (strcmp(s, "mono") == 0 || strcmp(s, "press_mono") == 0) { *out = SL_FX_LOOK_PRESS_MONO; return 0; }
    return -1;
}

static int parse_hdr_tonemap(const char *s, sl_hdr_tonemap_t *out) {
    if (!s || !*s || strcmp(s, "reinhard") == 0) { *out = SL_HDR_TONEMAP_REINHARD; return 0; }
    if (strcmp(s, "filmic") == 0) { *out = SL_HDR_TONEMAP_FILMIC; return 0; }
    if (strcmp(s, "linear") == 0) { *out = SL_HDR_TONEMAP_LINEAR; return 0; }
    return -1;
}

static const char *hdr_tonemap_name(sl_hdr_tonemap_t tm) {
    switch (tm) {
    case SL_HDR_TONEMAP_LINEAR:   return "linear";
    case SL_HDR_TONEMAP_FILMIC:   return "filmic";
    case SL_HDR_TONEMAP_REINHARD:
    default:                      return "reinhard";
    }
}

/* Parse comma-separated positive linear exposures (exactly n values). */
static int parse_exposures_csv(const char *csv, int n, double *out, char *err, size_t cap) {
    const char *p = csv;
    int i;
    if (!csv || !out || n < 1) return -1;
    for (i = 0; i < n; i++) {
        char *end = NULL;
        double v;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) {
            snprintf(err, cap, "--exposures has %d value(s); expected %d", i, n);
            return -1;
        }
        v = strtod(p, &end);
        if (end == p || !(v > 0.0) || !isfinite(v)) {
            snprintf(err, cap, "invalid --exposures value at #%d", i + 1);
            return -1;
        }
        out[i] = v;
        p = end;
        while (*p == ' ' || *p == '\t') p++;
        if (i + 1 < n) {
            if (*p != ',') {
                snprintf(err, cap, "--exposures expects %d comma-separated values", n);
                return -1;
            }
            p++;
        }
    }
    while (*p == ' ' || *p == '\t') p++;
    if (*p) {
        snprintf(err, cap, "--exposures has extra trailing values (expected %d)", n);
        return -1;
    }
    return 0;
}

/* Apply desktop overrides onto sl_fx_params_t (after profile mapping + look preset). */
static int apply_fx_overrides(sl_fx_params_t *p, int argc, char **argv, char *err, size_t cap) {
    const char *s;
    double rgb[3];
    if (!p) return -1;
    s = opt(argc, argv, "--look");
    if (s) {
        sl_fx_look_t lk;
        if (parse_fx_look(s, &lk) != 0) {
            snprintf(err, cap, "unknown --look preset: %s", s);
            return -1;
        }
        sl_fx_apply_look(p, lk);
    }
    s = opt(argc, argv, "--push");                   if (s) p->exposure = fx_from_double(clampd(atof(s), -6.0, 6.0));
    s = opt(argc, argv, "--contrast");               if (s) p->contrast = fx_from_double(clampd(atof(s), 0.1, 3.0));
    s = opt(argc, argv, "--pivot");                  if (s) p->pivot = fx_from_double(clampd(atof(s), 0.02, 0.50));
    s = opt(argc, argv, "--toe");                    if (s) p->toe = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--shoulder");               if (s) p->shoulder = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--saturation");             if (s) p->saturation = fx_from_double(clampd(atof(s), 0.0, 3.0));
    s = opt(argc, argv, "--hue");                    if (s) p->hue_shift = fx_from_double(clampd(atof(s), -1.0, 1.0));
    s = opt(argc, argv, "--grain");                  if (s) p->grain_intensity = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--grain-size");             if (s) p->grain_size = fx_from_double(clampd(atof(s), 1.0, 8.0));
    s = opt(argc, argv, "--grain-shadow-boost");     if (s) p->grain_shadow_boost = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--grain-highlight-falloff");if (s) p->grain_highlight_falloff = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--halation");               if (s) p->halation_intensity = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--halation-radius");        if (s) p->halation_radius = fx_from_double(clampd(atof(s), 0.0, (double)SL_FX_MAX_BLUR));
    s = opt(argc, argv, "--halation-threshold");     if (s) p->halation_threshold = fx_from_double(clampd(atof(s), 0.0, 0.999));
    s = opt(argc, argv, "--halation-red-shift");     if (s) p->halation_red_shift = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--bloom");                  if (s) p->bloom_intensity = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--bloom-radius");           if (s) p->bloom_radius = fx_from_double(clampd(atof(s), 0.0, (double)SL_FX_MAX_BLUR));
    s = opt(argc, argv, "--bloom-threshold");        if (s) p->bloom_threshold = fx_from_double(clampd(atof(s), 0.0, 0.999));
    s = opt(argc, argv, "--bloom-veil");             if (s) p->bloom_veil = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--bloom-veil-radius");      if (s) p->bloom_veil_radius = fx_from_double(clampd(atof(s), 0.0, (double)SL_FX_MAX_BLUR));
    s = opt(argc, argv, "--bloom-veil-threshold");   if (s) p->bloom_veil_threshold = fx_from_double(clampd(atof(s), 0.0, 0.999));
    s = opt(argc, argv, "--shadow-strength");        if (s) p->shadow_strength = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--highlight-strength");     if (s) p->highlight_strength = fx_from_double(clampd(atof(s), 0.0, 1.0));
    s = opt(argc, argv, "--shadow-tint");
    if (s) {
        if (parse_rgb_triple(s, rgb) != 0) { snprintf(err, cap, "--shadow-tint needs r,g,b"); return -1; }
        p->shadow_tint[0] = fx_from_double(clampd(rgb[0], 0.5, 1.5));
        p->shadow_tint[1] = fx_from_double(clampd(rgb[1], 0.5, 1.5));
        p->shadow_tint[2] = fx_from_double(clampd(rgb[2], 0.5, 1.5));
    }
    s = opt(argc, argv, "--highlight-tint");
    if (s) {
        if (parse_rgb_triple(s, rgb) != 0) { snprintf(err, cap, "--highlight-tint needs r,g,b"); return -1; }
        p->highlight_tint[0] = fx_from_double(clampd(rgb[0], 0.5, 1.5));
        p->highlight_tint[1] = fx_from_double(clampd(rgb[1], 0.5, 1.5));
        p->highlight_tint[2] = fx_from_double(clampd(rgb[2], 0.5, 1.5));
    }
    sl_fx_sanitize(p);
    return 0;
}

typedef struct {
    int active;
    int is_advanced;          /* 1 = sl_fx / sl_fx16; 0 = legacy frozen engine film */
    sl_profile_t prof;
    sl_film_t legacy;
    sl_fx_params_t fxp;
    sl_fx_t fx;
} bridge_film_t;

static int load_bridge_film(int argc, char **argv, const char *profile,
                            bridge_film_t *out, char *err, size_t cap) {
    const char *eng = opt(argc, argv, "--film-engine");
    const char *lk_s = opt(argc, argv, "--look");
    memset(out, 0, sizeof *out);
    if (eng && strcmp(eng, "advanced") != 0 && strcmp(eng, "legacy") != 0) {
        snprintf(err, cap, "--film-engine must be advanced or legacy");
        return -1;
    }
    if (profile_is_none(profile)) {
        if (lk_s && *lk_s && strcmp(lk_s, "neutral") != 0) {
            if (eng && strcmp(eng, "legacy") == 0) {
                snprintf(err, cap, "--look requires the advanced film engine");
                return -1;
            }
            sl_fx_defaults(&out->fxp);
            if (apply_fx_overrides(&out->fxp, argc, argv, err, cap) != 0) return -1;
            sl_fx_compile(&out->fx, &out->fxp);
            out->active = 1;
            out->is_advanced = 1;
        }
        return 0;
    }
    if (load_profile(profile, &out->prof) != 0) {
        snprintf(err, cap, "cannot load film profile");
        return -1;
    }
    out->active = 1;
    out->is_advanced = (!eng || strcmp(eng, "advanced") == 0) ? 1 : 0;
    if (out->is_advanced) {
        sl_fx_from_profile(&out->fxp, &out->prof);
        if (apply_fx_overrides(&out->fxp, argc, argv, err, cap) != 0) return -1;
        sl_fx_compile(&out->fx, &out->fxp);
    } else {
        apply_overrides(&out->prof, argc, argv);
        sl_film_compile(&out->legacy, &out->prof);
    }
    return 0;
}

/* Sensor calibration for every CR2 this process develops (--cal-black,
 * --cal-defects "x,y;x,y", --cal-crop x,y,w,h, --full-frame 1). */
static sl_cr2f_calib_t g_cal;
static int g_cal_defects[2 * 4096];

static int parse_calibration(int argc, char **argv, char *err, size_t cap) {
    const char *d = opt(argc, argv, "--cal-defects");
    const char *c = opt(argc, argv, "--cal-crop");
    memset(&g_cal, 0, sizeof g_cal);
    g_cal.black = opt_int(argc, argv, "--cal-black", 0);
    g_cal.full_frame = opt_int(argc, argv, "--full-frame", 0) == 1;
    if (g_cal.black < 0 || g_cal.black > 65535) { snprintf(err, cap, "invalid --cal-black"); return -1; }
    if (c && sscanf(c, "%d,%d,%d,%d", &g_cal.crop_x, &g_cal.crop_y, &g_cal.crop_w,
                    &g_cal.crop_h) != 4) {
        snprintf(err, cap, "--cal-crop needs x,y,w,h");
        return -1;
    }
    while (d && *d) {
        int x, y, used = 0;
        if (sscanf(d, "%d,%d%n", &x, &y, &used) != 2 || x < 0 || y < 0 ||
            g_cal.ndefects >= (int)(sizeof g_cal_defects / sizeof g_cal_defects[0]) / 2) {
            snprintf(err, cap, "--cal-defects needs x,y;x,y... (at most 4096)");
            return -1;
        }
        g_cal_defects[2 * g_cal.ndefects] = x;
        g_cal_defects[2 * g_cal.ndefects + 1] = y;
        g_cal.ndefects++;
        d += used;
        if (*d == ';') d++;
        else if (*d) { snprintf(err, cap, "--cal-defects needs x,y;x,y..."); return -1; }
    }
    g_cal.defects = g_cal.ndefects ? g_cal_defects : NULL;
    return 0;
}

/* Custom 3D LUT (--lut file.cube|file.sl3d), applied to display sRGB (C2)
 * after development/fusion and before the film stage, in every output. */
static sl_lutf_t g_lut;
static int g_have_lut;

static void lut_image(sl_image *img) {
    if (g_have_lut && img) sl_lutf_apply_u8(&g_lut, img->data, img->w * img->h);
}

static int cr2_dims(const char *path, int *w, int *h) {
    return sl_cr2f_dims(path, &g_cal, w, h);
}

/* Strict decimal SLN entry number. */
static int parse_entry(const char *s, uint32_t *out) {
    char *end = NULL;
    unsigned long v;
    if (!s || !*s || *s == '-' || *s == '+') return -1;
    v = strtoul(s, &end, 10);
    if (!end || *end || v >= SLN_MAX_EXPOSURES) return -1;
    *out = (uint32_t)v;
    return 0;
}

/* Refuse both the final path and the staging path when either aliases an input. */
static int output_aliases_source(const char *out, const char *source) {
    char *part = bu_part_path(out);
    int aliases = !part || sln_same_file(out, source) || sln_same_file(part, source);
    free(part);
    return aliases;
}

/* Checksum-verified extraction of one SLN entry to a temporary CR2 that the
 * engine developer can open. The container itself is only read. */
static int extract_entry(const char *sln, uint32_t entry, const char *tmp) {
    remove(tmp);
    return sln_extract(sln, entry, tmp, NULL) == SLN_OK ? 0 : -1;
}

static const char *sln_status_text(int st) {
    switch (st) {
    case SLN_OK: return "complete";
    case SLN_INCOMPLETE: return "incomplete";
    case SLN_INVALID: return "invalid";
    case SLN_IO: return "unreadable";
    case SLN_RANGE: return "out of range";
    default: return "unknown";
    }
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
    if (sl_cr2_parse_metadata(path, &m) != 0 || cr2_dims(path, &w, &h) != 0) return -1;
    img = sl_image_new(w, h);
    if (!img) return -1;
    ctx.img = img;
    ctx.height = h;
    ctx.last_pct = -1;
    ctx.lo = lo;
    ctx.hi = hi;
    if (sl_cr2f_develop_stream(path, &g_cal, cr2_copy_row, &ctx) != 0) {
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
    if (cr2_dims(argv[2], &w, &h) != 0) return fail("CR2 dimensions unavailable");
    printf("OK {\"valid\":1,\"model\":");
    json_string(m.model);
    printf(",\"raw_width\":%d,\"raw_height\":%d,\"output_width\":%d,\"output_height\":%d,"
           "\"bits\":%d,\"components\":%d,\"raw_length\":%u,\"slices\":[%d,%d,%d],"
           "\"active_area\":[%d,%d,%d,%d]}",
           m.width, m.height, w, h, m.bits_per_sample,
           m.ljpeg.components > 0 ? m.ljpeg.components : 1,
           m.raw_length, m.slices[0], m.slices[1], m.slices[2],
           m.crop_l, m.crop_t, m.crop_w, m.crop_h);
    printf("\n");
    return 0;
}

/* ---------- profile ---------- */
static int cmd_profile(int argc, char **argv) {
    sl_profile_t p;
    sl_fx_params_t fx;
    if (argc < 3) return fail("profile needs a .film path");
    if (load_profile(argv[2], &p) != 0) return fail("cannot load film profile");
    sl_fx_from_profile(&fx, &p);
    printf("OK {\"name\":");
    json_string(p.name);
    printf(",\"push_pull\":%.6f,\"grain_intensity\":%.6f,\"grain_size\":%.6f,"
           "\"halation_intensity\":%.6f,\"halation_radius\":%.6f,\"bloom\":%.6f,"
           "\"saturation\":%.6f,\"contrast\":%.6f,\"shadow_lift\":%.6f,"
           "\"highlight_soft\":%.6f,\"chroma_nr\":%.6f,\"luma_nr\":%.6f,\"is_bw\":%d,"
           "\"toe\":%.6f,\"shoulder\":%.6f,\"pivot\":%.6f,\"hue_shift\":%.6f,"
           "\"grain_shadow_boost\":%.6f,\"grain_highlight_falloff\":%.6f,"
           "\"halation_threshold\":%.6f,\"halation_red_shift\":%.6f,"
           "\"bloom_radius\":%.6f,\"bloom_threshold\":%.6f,"
           "\"bloom_veil\":%.6f,\"bloom_veil_radius\":%.6f,\"bloom_veil_threshold\":%.6f,"
           "\"shadow_strength\":%.6f,\"highlight_strength\":%.6f,"
           "\"shadow_tint\":[%.6f,%.6f,%.6f],\"highlight_tint\":[%.6f,%.6f,%.6f]}",
           p.push_pull / 65536.0, p.grain_intensity / 65536.0, p.grain_size / 65536.0,
           p.halation_intensity / 65536.0, p.halation_radius / 65536.0, p.bloom / 65536.0,
           p.saturation / 65536.0, p.contrast / 65536.0, p.shadow_lift / 65536.0,
           p.highlight_soft / 65536.0, p.chroma_nr / 65536.0, p.luma_nr / 65536.0,
           p.is_bw,
           fx.toe / 65536.0, fx.shoulder / 65536.0, fx.pivot / 65536.0, fx.hue_shift / 65536.0,
           fx.grain_shadow_boost / 65536.0, fx.grain_highlight_falloff / 65536.0,
           fx.halation_threshold / 65536.0, fx.halation_red_shift / 65536.0,
           fx.bloom_radius / 65536.0, fx.bloom_threshold / 65536.0,
           fx.bloom_veil / 65536.0, fx.bloom_veil_radius / 65536.0, fx.bloom_veil_threshold / 65536.0,
           fx.shadow_strength / 65536.0, fx.highlight_strength / 65536.0,
           fx.shadow_tint[0] / 65536.0, fx.shadow_tint[1] / 65536.0, fx.shadow_tint[2] / 65536.0,
           fx.highlight_tint[0] / 65536.0, fx.highlight_tint[1] / 65536.0, fx.highlight_tint[2] / 65536.0);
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
    bu_fit_dims(src->w, src->h, atoi(argv[4]), atoi(argv[5]), &dw, &dh);
    dst = sl_image_new(dw, dh);
    if (!dst) { sl_image_free(src); return fail("out of memory"); }
    sl_preview_downscale_area(src, dst);
    if (bu_write_ppm_atomic(dst, argv[3]) != 0) {
        sl_image_free(src); sl_image_free(dst); return fail("cannot write thumbnail");
    }
    sl_image_free(src);
    sl_image_free(dst);
    printf("OK {\"path\":");
    json_string(argv[3]);
    printf(",\"width\":%d,\"height\":%d}\n", dw, dh);
    return 0;
}

/* ---------- policy ---------- */
static int cmd_policy(int argc, char **argv) {
    int n;
    unsigned allowed, required;
    if (argc < 3) return fail("policy needs an exposure count");
    n = atoi(argv[2]);
    allowed = sl_seq_allowed(n);
    required = sl_seq_required(n);
    printf("OK {\"n\":%d,\"camera_max\":%d,\"sln_min\":%d,\"sln_max\":%d,"
           "\"desktop_max\":%d,\"desktop\":%d,\"camera\":%d,\"sln\":%d,\"required\":%s}\n",
           n, SL_SEQ_CAMERA_MAX_EXPOSURES, SL_SEQ_SLN_MIN_EXPOSURES, SL_SEQ_SLN_MAX_EXPOSURES,
           SL_DESKTOP_MAX_EXPOSURES, (n >= 1 && n <= SL_DESKTOP_MAX_EXPOSURES) ? 1 : 0,
           (allowed & SL_SEQ_OUT_CAMERA_DEVELOP) ? 1 : 0, (allowed & SL_SEQ_OUT_SLN_EXPORT) ? 1 : 0,
           required == SL_SEQ_OUT_SLN_EXPORT ? "\"sln\"" : "null");
    return 0;
}

/* ---------- gpu-probe: Vulkan capability detection ---------- */
static int cmd_gpu_probe(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("OK ");
    if (sr_gpu_probe_json(stdout) != 0) return fail("cannot render the GPU probe");
    printf("\n");
    return 0;
}

/* ---------- sln-info ---------- */
static void meta_field(const char *meta, const char *key, char *out, size_t cap) {
    size_t klen = strlen(key);
    const char *p = meta;
    out[0] = 0;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t i = 0;
            p += klen + 1;
            while (p[i] && p[i] != '\n' && i + 1 < cap) { out[i] = p[i]; i++; }
            out[i] = 0;
            return;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
}

static int cmd_sln_info(int argc, char **argv) {
    static sln_index_t idx;
    char meta[SLN_MAX_META_BYTES + 1], name[512], model[128];
    uint32_t i;
    int st, k;
    if (argc < 3) return fail("sln-info needs an .sln path");
    progress(0.05, "verify");
    memset(&idx, 0, sizeof idx);
    st = sln_validate(argv[2], &idx);
    if (st == SLN_IO) return fail("cannot read the SLN container");
    printf("OK {\"path\":");
    json_string(argv[2]);
    printf(",\"status\":\"%s\",\"count\":%u,\"recoverable\":%u,\"corrupt\":%u,\"entries\":[",
           sln_status_text(st), st == SLN_OK ? idx.count : 0u, idx.recoverable, idx.corrupt);
    if (st == SLN_OK) {
        for (i = 0; i < idx.count; i++) {
            const sln_entry_t *e = &idx.entries[i];
            name[0] = model[0] = 0;
            if (sln_read_metadata(argv[2], e->index, meta, sizeof meta) == SLN_OK) {
                meta_field(meta, "original_name", name, sizeof name);
                meta_field(meta, "model", model, sizeof model);
            }
            printf("%s{\"index\":%u,\"size\":%llu,\"offset\":%llu,\"sha256\":\"", i ? "," : "",
                   e->index, (unsigned long long)e->data_len,
                   (unsigned long long)(e->record_offset + SLN_RECORD_HEADER + e->meta_len));
            for (k = 0; k < 32; k++) printf("%02x", e->sha_data[k]);
            printf("\",\"name\":");
            json_string(name);
            printf(",\"model\":");
            json_string(model);
            printf("}");
        }
    }
    printf("]}\n");
    return 0;
}

/* ---------- sln-export ---------- */
static int cmd_sln_export(int argc, char **argv) {
    const char *out = opt(argc, argv, "--out");
    int start = positional_start(argc, argv);
    int n = argc - start, i, st;
    static sln_writer_t w;
    static sln_index_t idx;
    char *part;
    char msg[1400];

    if (!out) return fail("sln-export needs --out and the CR2 exposures");
    st = sl_seq_check(n, SL_SEQ_OUT_SLN_EXPORT);
    if (st != SL_SEQ_OK) return fail(sl_seq_error_text(st));
    for (i = 0; i < n; i++) {
        if (output_aliases_source(out, argv[start + i]))
            return fail("the SLN container would replace one of its own exposures");
        if (!sln_is_cr2_file(argv[start + i])) {
            snprintf(msg, sizeof msg, "not a CR2 file: %s", argv[start + i]);
            return fail(msg);
        }
    }
    part = bu_part_path(out);
    if (!part) return fail("out of memory");
    if (sln_write_begin(&w, part) != SLN_OK) { free(part); return fail("cannot create the SLN container"); }
    for (i = 0; i < n; i++) {
        st = sln_write_add(&w, argv[start + i]);
        if (st != SLN_OK) {
            sln_write_abort(&w);
            free(part);
            snprintf(msg, sizeof msg, "cannot add %s to the container (%s)", argv[start + i],
                     sln_status_text(st));
            return fail(msg);
        }
        progress(0.02 + 0.80 * (double)(i + 1) / (double)n, "export");
    }
    if (sln_write_finalize(&w) != SLN_OK) { remove(part); free(part); return fail("cannot finalize the SLN container"); }
    progress(0.84, "verify");
    /* Re-read what reached the disk: every record and payload checksum. */
    if (sln_validate(part, &idx) != SLN_OK || idx.count != (uint32_t)n) {
        remove(part); free(part); return fail("the written container failed verification");
    }
    if (!bu_commit_file(part, out)) { remove(part); free(part); return fail("cannot replace output file"); }
    free(part);
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"count\":%d,\"verified\":1}\n", n);
    return 0;
}

/* ---------- sln-recover ---------- */
static int cmd_sln_recover(int argc, char **argv) {
    static sln_index_t idx;
    char *part;
    int st;
    if (argc < 4) return fail("sln-recover needs <in.sln> <out.sln>");
    if (output_aliases_source(argv[3], argv[2])) return fail("recover into a new file; the damaged container is kept");
    part = bu_part_path(argv[3]);
    if (!part) return fail("out of memory");
    progress(0.05, "recover");
    st = sln_recover(argv[2], part);
    if (st != SLN_OK) {
        remove(part); free(part);
        return fail("nothing recoverable: fewer than two intact exposures, or the container is already complete");
    }
    progress(0.70, "verify");
    if (sln_validate(part, &idx) != SLN_OK) { remove(part); free(part); return fail("the recovered container failed verification"); }
    if (!bu_commit_file(part, argv[3])) { remove(part); free(part); return fail("cannot replace output file"); }
    free(part);
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(argv[3]);
    printf(",\"count\":%u}\n", idx.count);
    return 0;
}

/* ---------- cache ---------- */
static int cmd_cache(int argc, char **argv) {
    const char *out = opt(argc, argv, "--out");
    const char *sln = opt(argc, argv, "--sln");
    const char *path;
    int maxw = opt_int(argc, argv, "--max-w", 0);
    int maxh = opt_int(argc, argv, "--max-h", 0);
    int start = positional_start(argc, argv);
    sl_image *full = NULL, *small = NULL;
    char *tmp = NULL;
    uint32_t entry;
    int dw, dh, rc;
    if (!out) return fail("cache needs --out");
    progress(0.01, "open");
    if (sln) {
        if (parse_entry(opt(argc, argv, "--entry"), &entry) != 0) return fail("cache --sln needs --entry <n>");
        tmp = (char *)malloc(strlen(out) + 10);
        if (!tmp) return fail("out of memory");
        sprintf(tmp, "%s.part.cr2", out);
        if (extract_entry(sln, entry, tmp) != 0) { free(tmp); return fail("SLN entry failed its checksum or could not be extracted"); }
        path = tmp;
    } else {
        if (start >= argc) return fail("cache needs --out and a CR2 path");
        path = argv[start];
    }
    rc = develop_cr2_progress(path, &full, 0.02, 0.90);
    if (tmp) { remove(tmp); free(tmp); }
    if (rc != 0) return fail("CR2 development failed");
    bu_fit_dims(full->w, full->h, maxw, maxh, &dw, &dh);
    small = sl_image_new(dw, dh);
    if (!small) { sl_image_free(full); return fail("out of memory"); }
    progress(0.93, "downscale");
    sl_preview_downscale_area(full, small);
    sl_image_free(full);
    progress(0.97, "write");
    if (bu_write_ppm_atomic(small, out) != 0) { sl_image_free(small); return fail("cannot write cache"); }
    sl_image_free(small);
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d}\n", dw, dh);
    return 0;
}

/* ---------- preview ---------- */
static const char *preview_reg_reason(const sl_preview_frame_reg_t *r) {
    if (!r || r->used) return NULL;
    if (r->confidence < 450) return "low registration confidence";
    if (r->motion_milli > 250) return "too much local motion";
    return "too little texture to register";
}

static int write_preview_optional(const sl_image *img, const char *path,
                                  const char *what) {
    if (!path) return 0;
    if (bu_write_ppm_atomic(img, path) != 0) return -1;
    (void)what;
    return 0;
}

static int cmd_preview(int argc, char **argv) {
    const char *out = opt(argc, argv, "--out");
    const char *before = opt(argc, argv, "--before");
    const char *mask_path = opt(argc, argv, "--mask");
    const char *profile = opt(argc, argv, "--profile");
    const char *blend = opt(argc, argv, "--blend");
    const char *fusion = opt(argc, argv, "--fusion");
    const char *reg_cache = opt(argc, argv, "--reg-cache");
    const char *exp_csv = opt(argc, argv, "--exposures");
    int maxw = opt_int(argc, argv, "--max-w", 0);
    int maxh = opt_int(argc, argv, "--max-h", 0);
    int seed = opt_int(argc, argv, "--seed", 1);
    int reference = opt_int(argc, argv, "--reference", 0);
    int reg_max = opt_int(argc, argv, "--reg-max-dim", 640);
    double weight = opt_double(argc, argv, "--weight", 1.0);
    sl_hdr_tonemap_t hdr_tm = SL_HDR_TONEMAP_REINHARD;
    double hdr_ev = clampd(opt_double(argc, argv, "--hdr-exposure", 0.0), -6.0, 6.0);
    double hdr_white = clampd(opt_double(argc, argv, "--hdr-white", 4.0), 0.25, 64.0);
    int hdr_deghost = opt_int(argc, argv, "--hdr-deghost", 1) != 0;
    sl_image **frames = NULL, **scaled = NULL;
    sl_image *work = NULL, *before_work = NULL, *dst = NULL;
    sl_image *before_img = NULL, *mask_img = NULL;
    double *exposures = NULL;
    sl_preview_regs_t regs;
    sl_hdr_stats_t hstats;
    int n = 0, ww = 0, wh = 0, dw = 0, dh = 0, i, rc = 0;
    int is_hdr = fusion != NULL && strcmp(fusion, "hdr") == 0;
    int registered = fusion != NULL &&
                     (strcmp(fusion, "denoise") == 0 || strcmp(fusion, "superres") == 0 || is_hdr);
    int frames_used = 0, cached = 0;
    bridge_film_t bfilm;
    char ferr[256];
    const char *errmsg = NULL;

    sl_preview_regs_init(&regs);
    memset(&hstats, 0, sizeof hstats);
    memset(&bfilm, 0, sizeof bfilm);
    if (!out) return fail("preview needs --out");
    if (fusion && strcmp(fusion, "blend") != 0 && strcmp(fusion, "denoise") != 0 &&
        strcmp(fusion, "superres") != 0 && strcmp(fusion, "hdr") != 0)
        return fail("preview --fusion must be blend, denoise, superres or hdr");
    if (parse_hdr_tonemap(opt(argc, argv, "--hdr-tonemap"), &hdr_tm) != 0)
        return fail("--hdr-tonemap must be reinhard, filmic or linear");
    frames = read_ppms(argc, argv, &n);
    if (!frames || n <= 0) {
        free_ppms(frames, n);
        return fail("preview needs one or more cached PPM exposures");
    }
    ww = frames[0]->w;
    wh = frames[0]->h;
    bu_fit_dims(ww, wh, maxw, maxh, &dw, &dh);
    work = sl_image_new(ww, wh);
    if (!work) { free_ppms(frames, n); return fail("out of memory"); }

    scaled = (sl_image **)calloc((size_t)n, sizeof(*scaled));
    if (!scaled) { free_ppms(frames, n); sl_image_free(work); return fail("out of memory"); }
    for (i = 0; i < n; i++) {
        if (frames[i]->w == ww && frames[i]->h == wh) {
            scaled[i] = frames[i];
        } else {
            scaled[i] = sl_image_new(ww, wh);
            if (!scaled[i]) { errmsg = "out of memory for preview proxies"; goto done; }
            sl_preview_downscale_area(frames[i], scaled[i]);
        }
    }

    if (load_bridge_film(argc, argv, profile, &bfilm, ferr, sizeof ferr) != 0) {
        errmsg = ferr;
        goto done;
    }

    if (is_hdr) {
        if (n < SL_HDR_MIN_FRAMES) { errmsg = "HDR preview needs at least two exposures"; goto done; }
        exposures = (double *)calloc((size_t)n, sizeof(double));
        if (!exposures) { errmsg = "out of memory"; goto done; }
        if (exp_csv) {
            int ref_i = reference < 0 ? 0 : (reference >= n ? n - 1 : reference);
            double ref_v;
            if (parse_exposures_csv(exp_csv, n, exposures, ferr, sizeof ferr) != 0) {
                errmsg = ferr;
                goto done;
            }
            ref_v = exposures[ref_i];
            for (i = 0; i < n; i++) exposures[i] = (i == ref_i) ? 1.0 : (exposures[i] / ref_v);
        } else {
            for (i = 0; i < n; i++) exposures[i] = 1.0;
        }
    }

    if (registered) {
        if (n < 2) { errmsg = "registered preview needs at least two exposures"; goto done; }
        progress(0.35, "register");
        if (sl_preview_register_ex(scaled, n, reference, reg_max, is_hdr ? exposures : NULL,
                                   reg_cache, &regs, NULL, 0) != 0) {
            errmsg = "preview registration failed";
            goto done;
        }
        frames_used = regs.frames_used;
        cached = regs.cached;
        if (frames_used < 2) {
            static char reg_err[512];
            int j, at = 0;
            at += snprintf(reg_err + at, sizeof(reg_err) - (size_t)at,
                           "registration accepted %d of %d exposures; at least two are needed",
                           frames_used, n);
            for (j = 0; j < n && at < (int)sizeof(reg_err); j++) {
                const char *why = preview_reg_reason(&regs.frames[j]);
                if (!why) continue;
                at += snprintf(reg_err + at, sizeof(reg_err) - (size_t)at,
                               " (#%d: %s, confidence %d, motion %d)",
                               j + 1, why, regs.frames[j].confidence,
                               regs.frames[j].motion_milli);
            }
            errmsg = reg_err;
            goto done;
        }
        if (mask_path) {
            mask_img = sl_image_new(ww, wh);
            if (!mask_img) { errmsg = "out of memory for the motion mask"; goto done; }
        }
        progress(0.68, is_hdr ? "hdr" : "composite");
        if (is_hdr) {
            rc = sl_preview_composite_hdr(work, scaled, &regs, exposures,
                                          hdr_tm, hdr_ev, hdr_white, hdr_deghost,
                                          mask_img, &hstats);
        } else {
            rc = sl_preview_composite_registered(work, scaled, &regs, mask_img);
        }
    } else {
        progress(0.68, "composite");
        rc = sl_preview_composite(work, scaled, n, parse_blend(blend),
                                  fx_from_double(clampd(weight, 0.0, 1.0)));
        frames_used = n;
    }
    if (rc != 0) { errmsg = "preview render failed"; goto done; }

    if (before) {
        before_work = sl_image_clone(work);
        if (!before_work) { errmsg = "out of memory for the before image"; goto done; }
    }
    lut_image(work);
    if (bfilm.active) {
        progress(0.80, "film");
        if (bfilm.is_advanced) {
            if (sl_fx_render_inplace(work, &bfilm.fxp, (uint32_t)seed) != 0) {
                errmsg = "advanced film render failed";
                goto done;
            }
        } else {
            sl_preview_apply_film(work, &bfilm.legacy, (uint32_t)seed);
        }
    }

    /* Film is rendered at proxy resolution, then reduced for display, which is
     * the same order as the final export (render, then output preview). */
    if (dw == ww && dh == wh) {
        dst = work;
        work = NULL;
    } else {
        dst = sl_image_new(dw, dh);
        if (!dst) { errmsg = "out of memory for the preview image"; goto done; }
        sl_preview_downscale_area(work, dst);
    }
    if (before_work) {
        if (dw == ww && dh == wh) {
            before_img = before_work;
            before_work = NULL;
        } else {
            before_img = sl_image_new(dw, dh);
            if (!before_img) { errmsg = "out of memory for the before preview"; goto done; }
            sl_preview_downscale_area(before_work, before_img);
        }
    }

    progress(0.92, "write");
    if (before && write_preview_optional(before_img, before, "before") != 0) {
        errmsg = "cannot write before preview";
        goto done;
    }
    if (mask_path && mask_img && write_preview_optional(mask_img, mask_path, "mask") != 0) {
        errmsg = "cannot write motion mask";
        goto done;
    }
    if (bu_write_ppm_atomic(dst, out) != 0) {
        errmsg = "cannot write preview";
        goto done;
    }

done:
    if (errmsg) {
        if (scaled) {
            for (i = 0; i < n; i++) if (scaled[i] && scaled[i] != frames[i]) sl_image_free(scaled[i]);
        }
        free(scaled);
        free(exposures);
        sl_image_free(work);
        sl_image_free(before_work);
        sl_image_free(before_img);
        sl_image_free(mask_img);
        sl_image_free(dst);
        sl_preview_regs_free(&regs);
        free_ppms(frames, n);
        return fail(errmsg);
    }

    if (scaled) {
        for (i = 0; i < n; i++) if (scaled[i] != frames[i]) sl_image_free(scaled[i]);
    }
    free(scaled);
    free(exposures);
    free_ppms(frames, n);
    sl_image_free(work);
    sl_image_free(before_work);
    sl_image_free(before_img);
    sl_image_free(mask_img);
    sl_image_free(dst);
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"work_width\":%d,\"work_height\":%d,"
           "\"frames\":%d,\"frames_used\":%d,\"fusion\":\"%s\","
           "\"film_engine\":\"%s\",\"registered\":%d,\"cached\":%d,\"before\":",
           dw, dh, ww, wh, n, frames_used, fusion ? fusion : "blend",
           bfilm.active ? (bfilm.is_advanced ? "advanced" : "legacy") : "none",
           registered, cached);
    if (before) json_string(before); else printf("null");
    printf(",\"mask\":");
    if (mask_path) json_string(mask_path); else printf("null");
    if (is_hdr) {
        printf(",\"hdr\":{\"tonemap\":\"%s\",\"exposure_ev\":%.6f,\"white\":%.6f,"
               "\"deghost\":%d,\"samples\":%llu,\"saturated\":%llu,\"rejected\":%llu}",
               hdr_tonemap_name(hdr_tm), hdr_ev, hdr_white, hdr_deghost,
               hstats.samples, hstats.saturated, hstats.rejected);
    }
    printf(",\"registration\":[");
    for (i = 0; i < (registered ? regs.n : 0); i++) {
        const sl_preview_frame_reg_t *r = &regs.frames[i];
        const char *reason = preview_reg_reason(r);
        printf("%s{\"source\":%d,\"used\":%d,\"reference\":%d,\"dx\":%.4f,\"dy\":%.4f,"
               "\"rotation_deg\":%.5f,\"confidence\":%d,\"motion\":%d,"
               "\"moving_tiles\":%d,\"reason\":",
               i ? "," : "", i, r->used, r->is_reference, r->tx, r->ty,
               r->theta * 180.0 / 3.14159265358979323846, r->confidence,
               r->motion_milli, r->ntiles);
        if (reason) json_string(reason); else printf("null");
        printf("}");
    }
    printf("]}\n");
    sl_preview_regs_free(&regs);
    return 0;
}

/* ---------- develop: registered sequence (denoise / super-resolution) ---------- */
static int parse_scale(const char *s, sl_sr_scale *out) {
    if (!s || strcmp(s, "native") == 0 || strcmp(s, "1x") == 0) { *out = SL_SR_NATIVE; return 0; }
    if (strcmp(s, "1.5x") == 0) { *out = SL_SR_1_5X; return 0; }
    if (strcmp(s, "2x") == 0) { *out = SL_SR_2X; return 0; }
    if (strcmp(s, "3x") == 0) { *out = SL_SR_3X_EXPERIMENTAL; return 0; }
    return -1;
}

static int develop_sequence(int argc, char **argv, const char *sln, char **sources, int n,
                            seq_fusion_t fusion, const bridge_film_t *bfilm, int seed) {
    const char *out = opt(argc, argv, "--out");
    const char *format = opt(argc, argv, "--format");
    const char *preview = opt(argc, argv, "--preview");
    const char *work_root = opt(argc, argv, "--work-root");
    seq_job_t job;
    seq_report_t rep;
    uint32_t entries[SLN_MAX_EXPOSURES];
    char err[512];
    int i, rc;

    memset(&job, 0, sizeof job);
    if (!work_root) return fail("sequence development needs --work-root");
    if (parse_scale(opt(argc, argv, "--sr-scale"), &job.scale) != 0) return fail("unknown --sr-scale");
    if (sln) {
        for (i = 0; i < n; i++)
            if (parse_entry(sources[i], &entries[i]) != 0) return fail("SLN sources are entry numbers");
        job.sln_path = sln;
        job.sln_entries = entries;
    } else {
        job.cr2_paths = (const char *const *)sources;
        job.camera = opt_int(argc, argv, "--camera-policy", 0) == 1;
    }
    job.cal = &g_cal;
    job.n = n;
    job.reference = opt_int(argc, argv, "--reference", 0);
    job.fusion = fusion;
    job.allow_3x = opt_int(argc, argv, "--allow-3x", 0) == 1;
    job.mf_hot_repair = opt_int(argc, argv, "--hot-repair", 1) != 0;
    job.ram_budget = (size_t)clampd(opt_double(argc, argv, "--ram-budget-mb", 512.0), 16.0, 65536.0) * 1024u * 1024u;
    job.sr_backend = SL_SR_BACKEND_AUTO;
    {
        int backend = SL_SR_BACKEND_AUTO;
        const char *name = opt(argc, argv, "--sr-backend");
        if (sr_gpu_parse_backend(name, &backend) != 0)
            return fail("--sr-backend must be auto, cpu or vulkan");
        job.sr_backend = (sl_sr_backend)backend;
    }
    job.sr_gpu_index = opt_int(argc, argv, "--sr-gpu", -1);
    if (job.sr_gpu_index < -1) return fail("--sr-gpu must be -1 (auto) or a device index");
    job.vram_budget = (size_t)clampd(opt_double(argc, argv, "--vram-budget-mb", 256.0),
                                     1.0, 65536.0) * 1024u * 1024u;
    job.cancel = &g_cancel;
    job.reg_downsample = opt_int(argc, argv, "--reg-downsample", 2);
    job.work_root = work_root;
    job.keep_work = opt_int(argc, argv, "--keep-work", 0) == 1;
    if (bfilm && bfilm->active) {
        if (bfilm->is_advanced) job.fx = &bfilm->fx;
        else job.film = &bfilm->legacy;
    }
    job.lut = g_have_lut ? &g_lut : NULL;
    job.seed = (uint32_t)seed;
    job.out_path = out;
    job.format = format;
    job.quality = (int)clampd(opt_int(argc, argv, "--quality", 90), 1, 100);
    job.preview_path = (preview && strcmp(preview, "none") != 0) ? preview : NULL;
    job.preview_w = opt_int(argc, argv, "--preview-max-w", 0);
    job.preview_h = opt_int(argc, argv, "--preview-max-h", 0);
    job.progress = progress;

    rc = seq_run(&job, &rep, err, sizeof err);
    if (rc != 0) {
        seq_report_free(&rep);
        return fail(err[0] ? err : "sequence development failed");
    }
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"input_width\":%d,\"input_height\":%d,\"frames\":%d,"
           "\"frames_used\":%d,\"format\":", rep.out_w, rep.out_h, rep.width, rep.height, n,
           rep.frames_used);
    json_string(format);
    printf(",\"fusion\":\"%s\",\"film_engine\":\"%s\",\"bands\":%d,\"bands_resumed\":%d,\"bands_rendered\":%d,"
           "\"signature\":\"%016llx\",\"noise_sigma\":%.6f",
           fusion == SEQ_FUSION_DENOISE ? "denoise" : "superres",
           (bfilm && bfilm->active) ? (bfilm->is_advanced ? "advanced" : "legacy") : "none",
           rep.bands_total,
           rep.bands_resumed, rep.bands_rendered, (unsigned long long)rep.signature,
           rep.mf_noise_sigma);
    if (fusion == SEQ_FUSION_SUPERRES) {
        printf(",\"sr_backend\":{\"requested\":");
        json_string(rep.sr_backend_requested);
        printf(",\"used\":");
        json_string(rep.sr_backend[0] ? rep.sr_backend : "unknown");
        printf(",\"device\":");
        json_string(rep.sr_device);
        printf(",\"device_type\":");
        json_string(rep.sr_device_type);
        printf(",\"device_peak_bytes\":%llu,\"device_heap_bytes\":%llu,"
               "\"budget_bytes\":%llu,\"transfer_bytes\":%llu,"
               "\"transfer_seconds\":%.6f,\"fallback_reason\":",
               (unsigned long long)rep.sr_device_peak,
               (unsigned long long)rep.sr_device_heap,
               (unsigned long long)rep.sr_device_budget,
               (unsigned long long)rep.sr_transfer_bytes,
               rep.sr_transfer_seconds);
        json_string(rep.sr_backend_reason);
        printf("}");
    }
    printf(",\"memory\":{\"budget\":%llu,"
           "\"frame_window\":%llu,\"registration\":%llu,\"fusion\":%llu,\"output_window\":%llu,"
           "\"film\":%llu,\"develop_peak\":%llu,\"peak_rss\":%llu},\"registration\":[",
           (unsigned long long)job.ram_budget,
           (unsigned long long)rep.mem_frame_window, (unsigned long long)rep.mem_registration,
           (unsigned long long)rep.mem_fusion, (unsigned long long)rep.mem_output_window,
           (unsigned long long)rep.mem_film, (unsigned long long)rep.mem_develop_peak,
           (unsigned long long)rep.peak_rss);
    for (i = 0; i < rep.nregs; i++) {
        const seq_frame_reg_t *r = &rep.regs[i];
        printf("%s{\"source\":%d,\"used\":%d,\"reference\":%d,\"dx\":%.4f,\"dy\":%.4f,"
               "\"rotation_deg\":%.5f,\"confidence\":%d,\"motion\":%d,\"warp\":%d,\"reason\":",
               i ? "," : "", i, r->used, r->is_reference, r->tx, r->ty,
               r->theta * 180.0 / 3.14159265358979323846, r->confidence, r->motion_milli, r->warp);
        if (r->reason) json_string(r->reason); else printf("null");
        printf("}");
    }
    printf("]}\n");
    seq_report_free(&rep);
    return 0;
}

/* ---------- develop: exposure-normalised HDR (8-bit or 16-bit) ---------- */
static int develop_hdr(int argc, char **argv, const char *sln, char **sources, int n,
                       const char *format, const bridge_film_t *bfilm, int seed) {
    const char *out = opt(argc, argv, "--out");
    const char *preview = opt(argc, argv, "--preview");
    const char *work_root = opt(argc, argv, "--work-root");
    const char *exp_csv = opt(argc, argv, "--exposures");
    hdr_seq_job_t job;
    hdr_seq_report_t rep;
    uint32_t entries[SLN_MAX_EXPOSURES];
    double explicit_exp[SL_HDR_MAX_FRAMES];
    char err[512];
    int i, rc, is_16, is_dng;

    memset(&job, 0, sizeof job);
    if (!work_root) return fail("HDR development needs --work-root");
    if (n < SL_HDR_MIN_FRAMES || n > SL_HDR_MAX_FRAMES)
        return fail("HDR reconstruction requires 2..64 exposures");
    if (parse_hdr_tonemap(opt(argc, argv, "--hdr-tonemap"), &job.tonemap) != 0)
        return fail("--hdr-tonemap must be reinhard, filmic or linear");
    if (exp_csv) {
        if (parse_exposures_csv(exp_csv, n, explicit_exp, err, sizeof err) != 0)
            return fail(err);
        job.explicit_exposures = explicit_exp;
    }
    if (sln) {
        for (i = 0; i < n; i++)
            if (parse_entry(sources[i], &entries[i]) != 0) return fail("SLN sources are entry numbers");
        job.sln_path = sln;
        job.sln_entries = entries;
    } else {
        job.cr2_paths = (const char *const *)sources;
        job.camera = opt_int(argc, argv, "--camera-policy", 0) == 1;
    }
    job.cal = &g_cal;
    job.n = n;
    job.reference = opt(argc, argv, "--reference") ? opt_int(argc, argv, "--reference", 0) : -1;
    job.tonemap_exposure_ev = clampd(opt_double(argc, argv, "--hdr-exposure", 0.0), -6.0, 6.0);
    job.tonemap_white = clampd(opt_double(argc, argv, "--hdr-white", 4.0), 0.25, 64.0);
    job.enable_deghost = opt_int(argc, argv, "--hdr-deghost", 1) != 0;
    job.enable_motion_tiles = 1;
    job.ram_budget = (size_t)clampd(opt_double(argc, argv, "--ram-budget-mb", 512.0), 16.0, 65536.0) * 1024u * 1024u;
    job.reg_downsample = opt_int(argc, argv, "--reg-downsample", 2);
    job.work_root = work_root;
    job.lut = g_have_lut ? &g_lut : NULL;
    if (bfilm && bfilm->active) {
        if (bfilm->is_advanced) job.fx = &bfilm->fx;
        else job.legacy_film = &bfilm->legacy;
    }
    job.seed = (uint32_t)seed;
    job.push_ev = clampd(opt_double(argc, argv, "--push", 0.0), -4.0, 4.0);
    job.out_path = out;
    job.format = format;
    job.quality = (int)clampd(opt_int(argc, argv, "--quality", 92), 1, 100);
    job.preview_path = (preview && strcmp(preview, "none") != 0) ? preview : NULL;
    job.preview_w = opt_int(argc, argv, "--preview-max-w", 0);
    job.preview_h = opt_int(argc, argv, "--preview-max-h", 0);
    job.progress = progress;

    rc = hdr_seq_run(&job, &rep, err, sizeof err);
    if (rc != 0) {
        hdr_seq_report_free(&rep);
        return fail(err[0] ? err : "HDR development failed");
    }
    is_dng = strcmp(format, "dng") == 0;
    is_16 = is_dng || strcmp(format, "tiff16") == 0;
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"input_width\":%d,\"input_height\":%d,"
           "\"frames\":%d,\"frames_used\":%d,\"reference\":%d,\"format\":",
           rep.width, rep.height, rep.width, rep.height, n, rep.frames_used, rep.reference);
    json_string(format);
    printf(",\"bits\":%d,\"encoding\":\"%s\",\"color_space\":\"%s\","
           "\"fusion\":\"hdr\",\"film_engine\":\"%s\",\"lut_applied\":%d,\"film_applied\":%d,"
           "\"source_bits\":%d,"
           "\"white_balance\":{\"r\":%.6f,\"g\":%.6f,\"b\":%.6f,\"applied\":%d},"
           "\"exposure\":{\"seconds\":%.9f,\"fnumber\":%.6f,\"iso\":%d,\"bias_ev\":%.6f},"
           "\"hdr\":{\"tonemap\":\"%s\",\"exposure_ev\":%.6f,\"white\":%.6f,\"deghost\":%d,"
           "\"aperture_assumed\":%d,\"explicit_exposures\":%d,"
           "\"dng_scale\":%.6f,\"dng_baseline_ev\":%.6f,"
           "\"tiles\":%d,\"samples\":%llu,\"saturated\":%llu,\"rejected\":%llu},"
           "\"memory\":{\"budget\":%llu,\"frame_window\":%llu,\"registration\":%llu,"
           "\"hdr_working\":%llu,\"film\":%llu,\"linear_frame\":0,\"row_buffers\":0,\"peak_rss\":%llu},"
           "\"registration\":[",
           is_16 ? 16 : 8,
           is_dng ? "linear" : "srgb",
           is_dng ? "linear camera RGB (sRGB primaries, D65)" : "sRGB IEC61966-2.1",
           (bfilm && bfilm->active) ? (bfilm->is_advanced ? "advanced" : "legacy") : "none",
           (!is_dng && g_have_lut) ? 1 : 0,
           (!is_dng && bfilm && bfilm->active) ? 1 : 0,
           rep.meta.source_bits,
           (double)rep.meta.wb_r_q16 / 65536.0,
           (double)rep.meta.wb_g_q16 / 65536.0,
           (double)rep.meta.wb_b_q16 / 65536.0,
           is_dng ? 0 : 1,
           rep.meta.exposure_seconds, rep.meta.fnumber, rep.meta.iso, rep.meta.exposure_bias_ev,
           hdr_tonemap_name(job.tonemap), job.tonemap_exposure_ev, job.tonemap_white,
           job.enable_deghost, rep.aperture_assumed, rep.explicit_exposures_used,
           rep.dng_scale, rep.dng_baseline_ev,
           rep.hdr_tiles, rep.hdr_samples, rep.hdr_saturated, rep.hdr_rejected,
           (unsigned long long)job.ram_budget,
           (unsigned long long)rep.mem_frame_window,
           (unsigned long long)rep.mem_registration,
           (unsigned long long)rep.mem_hdr_working,
           (unsigned long long)rep.mem_film,
           (unsigned long long)rep.peak_rss);
    for (i = 0; i < rep.nframes; i++) {
        const hdr_seq_frame_t *f = &rep.frames[i];
        printf("%s{\"source\":%d,\"used\":%d,\"reference\":%d,\"exposure\":%.6f,\"ev\":%.4f,"
               "\"dx\":%.4f,\"dy\":%.4f,\"rotation_deg\":%.5f,\"confidence\":%d,"
               "\"motion\":%d,\"moving_tiles\":%d,\"warp\":%d,\"reason\":",
               i ? "," : "", i, f->used, f->is_reference, f->exposure, f->ev,
               f->tx, f->ty, f->theta * 180.0 / 3.14159265358979323846,
               f->confidence, f->motion_milli, f->moving_tiles, f->warp);
        if (f->reason) json_string(f->reason); else printf("null");
        printf("}");
    }
    printf("]}\n");
    hdr_seq_report_free(&rep);
    return 0;
}

/* ---------- streaming preview accumulator (8-bit and 16-bit) ---------- */

typedef struct {
    sl_image *img;
    uint32_t *rsum;
    uint32_t *rcnt;
    int src_w, src_h;
    int pw, ph, cur_py;
    int is_srgb;
} bridge_pv_t;

static int bridge_pv_init(bridge_pv_t *pv, const char *path, int w, int h,
                          int maxw, int maxh, int is_srgb) {
    memset(pv, 0, sizeof *pv);
    pv->cur_py = -1;
    pv->is_srgb = is_srgb;
    if (!path || strcmp(path, "none") == 0) return 0;
    pv->src_w = w;
    pv->src_h = h;
    bu_fit_dims(w, h, maxw, maxh, &pv->pw, &pv->ph);
    pv->img = sl_image_new(pv->pw, pv->ph);
    pv->rsum = (uint32_t *)calloc(3u * (size_t)pv->pw, sizeof(uint32_t));
    pv->rcnt = (uint32_t *)calloc((size_t)pv->pw, sizeof(uint32_t));
    if (!pv->img || !pv->rsum || !pv->rcnt) {
        sl_image_free(pv->img);
        free(pv->rsum);
        free(pv->rcnt);
        memset(pv, 0, sizeof *pv);
        return -1;
    }
    return 0;
}

static void bridge_pv_flush(bridge_pv_t *pv) {
    int x, ch;
    uint8_t *dst;
    if (!pv || !pv->img || pv->cur_py < 0) return;
    dst = pv->img->data + (size_t)pv->cur_py * (size_t)pv->pw * 3u;
    for (x = 0; x < pv->pw; x++) {
        uint32_t n = pv->rcnt[x] ? pv->rcnt[x] : 1u;
        for (ch = 0; ch < 3; ch++)
            dst[(size_t)x * 3u + (size_t)ch] =
                (uint8_t)((pv->rsum[(size_t)x * 3u + (size_t)ch] + n / 2u) / n);
    }
    memset(pv->rsum, 0, sizeof(uint32_t) * 3u * (size_t)pv->pw);
    memset(pv->rcnt, 0, sizeof(uint32_t) * (size_t)pv->pw);
}

static void bridge_pv_accum8(bridge_pv_t *pv, int y, const uint8_t *rgb, int w) {
    int x, py;
    if (!pv || !pv->img) return;
    py = (int)((long long)y * pv->ph / pv->src_h);
    if (py != pv->cur_py) { bridge_pv_flush(pv); pv->cur_py = py; }
    for (x = 0; x < w; x++) {
        int px = (int)((long long)x * pv->pw / pv->src_w);
        pv->rsum[(size_t)px * 3u + 0] += rgb[(size_t)x * 3u + 0];
        pv->rsum[(size_t)px * 3u + 1] += rgb[(size_t)x * 3u + 1];
        pv->rsum[(size_t)px * 3u + 2] += rgb[(size_t)x * 3u + 2];
        pv->rcnt[px]++;
    }
}

static void bridge_pv_accum16(bridge_pv_t *pv, int y, const uint16_t *rgb16, int w) {
    int x, py;
    if (!pv || !pv->img) return;
    py = (int)((long long)y * pv->ph / pv->src_h);
    if (py != pv->cur_py) { bridge_pv_flush(pv); pv->cur_py = py; }
    if (pv->is_srgb) {
        for (x = 0; x < w; x++) {
            int px = (int)((long long)x * pv->pw / pv->src_w);
            pv->rsum[(size_t)px * 3u + 0] += (uint32_t)((rgb16[(size_t)x * 3u + 0] + 128u) / 257u);
            pv->rsum[(size_t)px * 3u + 1] += (uint32_t)((rgb16[(size_t)x * 3u + 1] + 128u) / 257u);
            pv->rsum[(size_t)px * 3u + 2] += (uint32_t)((rgb16[(size_t)x * 3u + 2] + 128u) / 257u);
            pv->rcnt[px]++;
        }
    } else {
        for (x = 0; x < w; x++) {
            int px = (int)((long long)x * pv->pw / pv->src_w);
            int ch;
            for (ch = 0; ch < 3; ch++) {
                fx_t lin = (fx_t)(((uint32_t)rgb16[(size_t)x * 3u + (size_t)ch] * 65536u + 32767u) / 65535u);
                pv->rsum[(size_t)px * 3u + (size_t)ch] += sl_linear_to_srgb8(lin);
            }
            pv->rcnt[px]++;
        }
    }
}

static int bridge_pv_commit(bridge_pv_t *pv, const char *path) {
    if (!pv || !pv->img || !path || strcmp(path, "none") == 0) return 0;
    bridge_pv_flush(pv);
    return bu_write_ppm_atomic(pv->img, path);
}

static void bridge_pv_free(bridge_pv_t *pv) {
    if (!pv) return;
    sl_image_free(pv->img);
    free(pv->rsum);
    free(pv->rcnt);
    memset(pv, 0, sizeof *pv);
}

/* ---------- develop16: high-precision 16-bit TIFF / linear DNG ---------- */

typedef struct {
    sl_hidpi_writer_t *writer;
    bridge_pv_t *pv;
    int height;
    double progress_lo, progress_hi;
    int failed;
} hidpi_emit_ctx_t;

static int hidpi_emit_u16_cb(int y, const uint16_t *rgb16, int width, void *user) {
    hidpi_emit_ctx_t *ec = (hidpi_emit_ctx_t *)user;
    if (!ec || !ec->writer) return -1;
    if (sl_hidpi_row(ec->writer, rgb16) != 0) { ec->failed = 1; return -1; }
    if (ec->pv) bridge_pv_accum16(ec->pv, y, rgb16, width);
    if ((y & 31) == 0 || y + 1 == ec->height)
        progress(ec->progress_lo + (ec->progress_hi - ec->progress_lo) *
                 ((double)(y + 1) / (double)ec->height), "encode");
    return 0;
}

typedef struct {
    sl_hidpi_dev_t dev;
    int width, height, rows_received;
    uint16_t *rowbuf[3];
    fx_t *linear;                 /* 3*width, Q16 linear scene RGB */
    uint16_t *out_row;            /* 3*width, output encoding */
    int out_srgb;
    sl_fx16_stream_t *fx16s;      /* optional 16-bit streaming advanced film */
    hidpi_emit_ctx_t *emit_ctx;   /* single exposure: direct row output */
    sl_expo_t *expo_rows;         /* multiple exposures: one stage per row */
} hidpi_state_t;

static int hidpi_emit(hidpi_state_t *st, int y,
                      const uint16_t *prev, const uint16_t *curr, const uint16_t *next) {
    if (!st || y < 0 || y >= st->height) return 0;
    sl_hidpi_demosaic_row(prev, curr, next, y, &st->dev, st->linear);
    if (st->expo_rows) {
        sl_expo_add_frame(&st->expo_rows[y], st->linear);
        return 0;
    }
    sl_hidpi_render_row(&st->dev, st->linear, st->width, st->out_row, st->out_srgb);
    if (g_have_lut) sl_lutf_apply_u16(&g_lut, st->out_row, st->width);
    if (st->fx16s) {
        if (sl_fx16_stream_push(st->fx16s, y, st->out_row, st->width) != 0) return -1;
        return 0;
    }
    return hidpi_emit_u16_cb(y, st->out_row, st->width, st->emit_ctx);
}

static int hidpi_row_cb(int row, const uint16_t *row_pixels, int width, void *user) {
    hidpi_state_t *st = (hidpi_state_t *)user;
    int slot = row % 3;
    if (!st || !row_pixels || row < 0 || row >= st->height || width != st->width) return -1;
    memcpy(st->rowbuf[slot], row_pixels, (size_t)st->width * sizeof(uint16_t));
    st->rows_received = row + 1;
    if (row == 0) return 0;
    if (row == 1) {
        if (hidpi_emit(st, 0, st->rowbuf[0], st->rowbuf[0], st->rowbuf[1]) != 0) return -1;
        if (st->height == 2 &&
            hidpi_emit(st, 1, st->rowbuf[0], st->rowbuf[1], st->rowbuf[1]) != 0) return -1;
        return 0;
    }
    if (hidpi_emit(st, row - 1, st->rowbuf[(row - 2) % 3], st->rowbuf[(row - 1) % 3],
                   st->rowbuf[row % 3]) != 0) return -1;
    if (row == st->height - 1)
        if (hidpi_emit(st, row, st->rowbuf[(row - 1) % 3], st->rowbuf[row % 3],
                       st->rowbuf[row % 3]) != 0) return -1;
    return 0;
}

/* Levels and as-shot WB from the CR2; geometry from the developed frame
 * (cr2_frame crop), which is what the row buffers are sized for. */
static int hidpi_dev_load(const char *path, sl_hidpi_dev_t *d, int width, int height) {
    sl_cr2_meta_t m;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    sl_hidpi_dev_init(d, &m);
    d->width = width;
    d->height = height;
    return 0;
}

static int cmd_develop16(int argc, char **argv) {
    const char *out = opt(argc, argv, "--out");
    const char *fmt_name = opt(argc, argv, "--format");
    const char *fusion = opt(argc, argv, "--fusion");
    const char *sln = opt(argc, argv, "--sln");
    const char *work_root = opt(argc, argv, "--work-root");
    const char *profile = opt(argc, argv, "--profile");
    const char *preview = opt(argc, argv, "--preview");
    const char *captured = opt(argc, argv, "--captured-at");
    const char *source_name = opt(argc, argv, "--source-name");
    double exposure_seconds = opt_double(argc, argv, "--exposure-time", 0.0);
    double fnumber = opt_double(argc, argv, "--fnumber", 0.0);
    double bias_ev = clampd(opt_double(argc, argv, "--push", 0.0), -4.0, 4.0);
    int iso = opt_int(argc, argv, "--iso", 0);
    int seed = opt_int(argc, argv, "--seed", 1);
    int preview_w = opt_int(argc, argv, "--preview-max-w", 0);
    int preview_h = opt_int(argc, argv, "--preview-max-h", 0);
    int start = positional_start(argc, argv);
    int nraw = argc - start;
    int i;
    sl_hidpi_format format;
    sl_hidpi_meta_t meta;
    sl_hidpi_dev_t first_dev;
    bridge_film_t bfilm;
    char ferr[256];
    int width = 0, height = 0, npix = 0;
    int srgb;
    hidpi_state_t state;
    hidpi_emit_ctx_t emit_ctx;
    bridge_pv_t pv;
    sl_fx16_stream_t *fx16s = NULL;
    size_t film_stream_mem = 0;
    fx_t *acc = NULL;
    sl_expo_t *expo_rows = NULL;
    fx_t *render_fx = NULL;
    uint16_t *render_u16 = NULL;
    sl_hidpi_writer_t *writer = NULL;
    char *tmp = NULL;
    char src_tmp[1200];
    uint32_t sln_entries[SLN_MAX_EXPOSURES];

    memset(&state, 0, sizeof state);
    memset(&emit_ctx, 0, sizeof emit_ctx);
    memset(&pv, 0, sizeof pv);
    memset(&meta, 0, sizeof meta);
    memset(&first_dev, 0, sizeof first_dev);
    memset(&bfilm, 0, sizeof bfilm);

    if (!out || !fmt_name) return fail("develop16 needs --out and --format");
    if (strcmp(fmt_name, "tiff16") == 0) format = SL_HIDPI_TIFF16;
    else if (strcmp(fmt_name, "dng") == 0) format = SL_HIDPI_DNG;
    else return fail("format must be tiff16 or dng (experimental high-precision export)");
    if (nraw <= 0) return fail("develop16 needs at least one CR2 source");

    if (load_bridge_film(argc, argv, profile, &bfilm, ferr, sizeof ferr) != 0)
        return fail(ferr);

    if (format == SL_HIDPI_DNG) {
        if (g_have_lut)
            return fail("a LUT grades display sRGB; a DNG stores scene-linear camera data");
        if (bfilm.active)
            return fail("film processing grades display sRGB; a DNG stores scene-linear camera data");
    } else if (bfilm.active && !bfilm.is_advanced) {
        return fail("the legacy film renderer is 8-bit; use the advanced film engine for 16-bit TIFF");
    }

    if (!sln) {
        char perr[160];
        if (policy_check(nraw, opt_int(argc, argv, "--camera-policy", 0) == 1, perr, sizeof perr) != 0)
            return fail(perr);
    } else if (nraw > SLN_MAX_EXPOSURES) {
        return fail("too many SLN entries");
    }

    for (i = 0; i < (sln ? 1 : nraw); i++) {
        const char *src = sln ? sln : argv[start + i];
        if (output_aliases_source(out, src) ||
            (preview && strcmp(preview, "none") != 0 && output_aliases_source(preview, src)))
            return fail("an output would replace one of its own sources");
    }

    if (fusion && strcmp(fusion, "hdr") == 0)
        return develop_hdr(argc, argv, sln, argv + start, nraw, fmt_name, &bfilm, seed);
    if (fusion && strcmp(fusion, "blend") != 0)
        return fail("develop16 --fusion must be blend or hdr");
    if (sln && !work_root) return fail("developing SLN entries in 16-bit needs --work-root");

    if (sln) {
        for (i = 0; i < nraw; i++)
            if (parse_entry(argv[start + i], &sln_entries[i]) != 0)
                return fail("SLN sources are entry numbers");
    }

    for (i = 0; i < nraw; i++) {
        sl_cr2_meta_t m;
        sl_cr2_exif_t ex;
        const char *path = argv[start + i];
        int w = 0, h = 0, is_tmp = 0;
        if (sln) {
            snprintf(src_tmp, sizeof src_tmp, "%s/dev16-probe-%u.cr2", work_root, sln_entries[i]);
            if (extract_entry(sln, sln_entries[i], src_tmp) != 0)
                return fail("SLN entry failed its checksum or could not be extracted");
            path = src_tmp;
            is_tmp = 1;
        } else if (!sln_is_cr2_file(path)) {
            return fail("develop16 sources must be CR2 files");
        }
        if (sl_cr2_parse_metadata(path, &m) != 0 || cr2_dims(path, &w, &h) != 0) {
            if (is_tmp) remove(src_tmp);
            return fail("cannot read a CR2 source");
        }
        if (i == 0) {
            width = w;
            height = h;
            npix = w * h;
            meta.source_bits = m.bits_per_sample > 0 ? m.bits_per_sample : 12;
            snprintf(meta.model, sizeof meta.model, "%.*s",
                     (int)sizeof m.model - 1, m.model);
            if (strncmp(m.model, "Canon", 5) == 0)
                snprintf(meta.make, sizeof meta.make, "Canon");
            if (hidpi_dev_load(path, &first_dev, width, height) != 0) {
                if (is_tmp) remove(src_tmp);
                return fail("cannot read the first CR2");
            }
            if (sl_cr2_exif_read(path, &ex) == 0) {
                if (exposure_seconds <= 0.0 && ex.has_shutter) exposure_seconds = ex.exposure_seconds;
                if (fnumber <= 0.0 && ex.has_fnumber) fnumber = ex.fnumber;
                if (iso <= 0 && ex.has_iso) iso = ex.iso;
                if ((!captured || !*captured) && ex.captured_at[0])
                    snprintf(meta.captured_at, sizeof meta.captured_at, "%s", ex.captured_at);
            }
        } else if (w != width || h != height) {
            if (is_tmp) remove(src_tmp);
            return fail("exposures have different dimensions");
        }
        if (is_tmp) remove(src_tmp);
    }

    if (captured && *captured) snprintf(meta.captured_at, sizeof meta.captured_at, "%s", captured);
    if (source_name) snprintf(meta.source_name, sizeof meta.source_name, "%s", source_name);
    meta.exposure_seconds = exposure_seconds;
    meta.fnumber = fnumber;
    meta.iso = iso;
    meta.exposure_bias_ev = bias_ev;
    meta.frames = nraw;

    /* The first exposure supplies the as-shot WB/CCM used for the output, the
     * DNG AsShotNeutral and the metadata record. */
    srgb = format == SL_HIDPI_TIFF16;
    meta.black_level = first_dev.black;
    meta.white_level = first_dev.white;
    meta.wb_r_q16 = (unsigned)first_dev.wb_r;
    meta.wb_g_q16 = (unsigned)first_dev.wb_g;
    meta.wb_b_q16 = (unsigned)first_dev.wb_b;

    if (bridge_pv_init(&pv, preview, width, height, preview_w, preview_h, srgb) != 0)
        goto oom;

    state.width = width;
    state.height = height;
    state.linear = (fx_t *)malloc(sizeof(fx_t) * 3u * (size_t)width);
    state.out_row = (uint16_t *)malloc(sizeof(uint16_t) * 3u * (size_t)width);
    for (i = 0; i < 3; i++)
        state.rowbuf[i] = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)width);
    if (!state.linear || !state.out_row || !state.rowbuf[0] || !state.rowbuf[1] || !state.rowbuf[2])
        goto oom;

    if (nraw > 1) {
        acc = (fx_t *)calloc(3u * (size_t)npix, sizeof(fx_t));
        expo_rows = (sl_expo_t *)calloc((size_t)height, sizeof(sl_expo_t));
        if (!acc || !expo_rows) goto oom;
        for (i = 0; i < height; i++) {
            sl_expo_init(&expo_rows[i], acc + (size_t)i * 3u * (size_t)width, width,
                         parse_blend(opt(argc, argv, "--blend")));
            if (expo_rows[i].mode == SL_BLEND_WEIGHTED)
                sl_expo_set_weight(&expo_rows[i],
                                   fx_from_double(clampd(opt_double(argc, argv, "--weight", 1.0), 0.0, 1.0)));
            if (expo_rows[i].mode == SL_BLEND_ADD)
                sl_expo_set_gain(&expo_rows[i],
                                 fx_from_double(clampd(opt_double(argc, argv, "--weight", 1.0), 0.0, 1.0)));
        }
        state.expo_rows = expo_rows;
    }

    tmp = bu_part_path(out);
    if (!tmp) goto oom;

    if (nraw == 1) {
        const char *path0 = argv[start];
        int is_tmp0 = 0;
        writer = sl_hidpi_begin(tmp, width, height, format, &meta);
        if (!writer) goto open_failed;
        emit_ctx.writer = writer;
        emit_ctx.pv = pv.img ? &pv : NULL;
        emit_ctx.height = height;
        emit_ctx.progress_lo = 0.06;
        emit_ctx.progress_hi = 0.97;
        state.emit_ctx = &emit_ctx;
        state.out_srgb = srgb;
        if (bfilm.active && bfilm.is_advanced && format == SL_HIDPI_TIFF16) {
            fx16s = sl_fx16_stream_new(width, height, &bfilm.fx, (uint32_t)seed,
                                       hidpi_emit_u16_cb, &emit_ctx);
            if (!fx16s) goto oom;
            film_stream_mem = sl_fx16_stream_peak_memory(fx16s);
            state.fx16s = fx16s;
        }
        progress(0.02, "develop");
        if (sln) {
            snprintf(src_tmp, sizeof src_tmp, "%s/dev16-src-%u.cr2", work_root, sln_entries[0]);
            if (extract_entry(sln, sln_entries[0], src_tmp) != 0) goto decode_failed;
            path0 = src_tmp;
            is_tmp0 = 1;
        }
        if (hidpi_dev_load(path0, &state.dev, width, height) != 0) {
            if (is_tmp0) remove(src_tmp);
            goto decode_failed;
        }
        if (sl_cr2f_stream(path0, &g_cal, hidpi_row_cb, &state) != 0) {
            if (is_tmp0) remove(src_tmp);
            goto decode_failed;
        }
        if (is_tmp0) remove(src_tmp);
        if (state.rows_received == 1) {
            if (hidpi_emit(&state, 0, state.rowbuf[0], state.rowbuf[0], state.rowbuf[0]) != 0)
                goto decode_failed;
        }
        if (state.rows_received != height) goto decode_failed;
        if (fx16s) {
            if (sl_fx16_stream_finish(fx16s) != 0 || emit_ctx.failed) goto encode_failed;
            sl_fx16_stream_free(fx16s);
            fx16s = NULL;
            state.fx16s = NULL;
        }
        if (!sl_hidpi_end(writer)) { writer = NULL; goto encode_failed; }
        writer = NULL;
    } else {
        for (i = 0; i < nraw; i++) {
            const char *path = argv[start + i];
            int is_tmp = 0;
            double hi = 0.02 + 0.60 * ((double)(i + 1) / (double)nraw);
            if (sln) {
                snprintf(src_tmp, sizeof src_tmp, "%s/dev16-src-%u.cr2", work_root, sln_entries[i]);
                if (extract_entry(sln, sln_entries[i], src_tmp) != 0) goto decode_failed;
                path = src_tmp;
                is_tmp = 1;
            }
            if (hidpi_dev_load(path, &state.dev, width, height) != 0) {
                if (is_tmp) remove(src_tmp);
                goto decode_failed;
            }
            state.rows_received = 0;
            if (sl_cr2f_stream(path, &g_cal, hidpi_row_cb, &state) != 0) {
                if (is_tmp) remove(src_tmp);
                goto decode_failed;
            }
            if (is_tmp) remove(src_tmp);
            if (state.rows_received == 1) {
                if (hidpi_emit(&state, 0, state.rowbuf[0], state.rowbuf[0], state.rowbuf[0]) != 0)
                    goto decode_failed;
            }
            if (state.rows_received != height) goto decode_failed;
            progress(hi, "develop");
        }
        progress(0.64, "blend");
        writer = sl_hidpi_begin(tmp, width, height, format, &meta);
        if (!writer) goto open_failed;
        emit_ctx.writer = writer;
        emit_ctx.pv = pv.img ? &pv : NULL;
        emit_ctx.height = height;
        emit_ctx.progress_lo = 0.64;
        emit_ctx.progress_hi = 0.97;
        render_fx = (fx_t *)malloc(sizeof(fx_t) * 3u * (size_t)width);
        render_u16 = (uint16_t *)malloc(sizeof(uint16_t) * 3u * (size_t)width);
        if (!render_fx || !render_u16) goto oom;
        if (bfilm.active && bfilm.is_advanced && format == SL_HIDPI_TIFF16) {
            fx16s = sl_fx16_stream_new(width, height, &bfilm.fx, (uint32_t)seed,
                                       hidpi_emit_u16_cb, &emit_ctx);
            if (!fx16s) goto oom;
            film_stream_mem = sl_fx16_stream_peak_memory(fx16s);
        }
        for (i = 0; i < height; i++) {
            sl_expo_finalize(&expo_rows[i]);
            memcpy(render_fx, acc + (size_t)i * 3u * (size_t)width,
                   sizeof(fx_t) * 3u * (size_t)width);
            sl_hidpi_render_row(&first_dev, render_fx, width, render_u16, srgb);
            if (g_have_lut) sl_lutf_apply_u16(&g_lut, render_u16, width);
            if (fx16s) {
                if (sl_fx16_stream_push(fx16s, i, render_u16, width) != 0 || emit_ctx.failed)
                    goto encode_failed;
            } else {
                if (hidpi_emit_u16_cb(i, render_u16, width, &emit_ctx) != 0) goto encode_failed;
            }
        }
        if (fx16s) {
            if (sl_fx16_stream_finish(fx16s) != 0 || emit_ctx.failed) goto encode_failed;
            sl_fx16_stream_free(fx16s);
            fx16s = NULL;
        }
        if (!sl_hidpi_end(writer)) { writer = NULL; goto encode_failed; }
        writer = NULL;
    }

    if (pv.img && bridge_pv_commit(&pv, preview) != 0) goto encode_failed;
    if (!bu_commit_file(tmp, out)) goto encode_failed;
    free(tmp);
    tmp = NULL;
    progress(1.0, "done");

    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"format\":", width, height);
    json_string(fmt_name);
    printf(",\"bits\":16,\"encoding\":\"%s\",\"color_space\":\"%s\","
           "\"fusion\":\"blend\",\"film_engine\":\"%s\",\"lut_applied\":%d,\"film_applied\":%d,"
           "\"frames\":%d,\"source_bits\":%d,\"linear_steps\":%d,"
           "\"white_balance\":{\"r\":%.6f,\"g\":%.6f,\"b\":%.6f,\"applied\":%d},"
           "\"exposure\":{\"seconds\":%.9f,\"fnumber\":%.6f,\"iso\":%d,\"bias_ev\":%.6f},"
           "\"memory\":{\"linear_frame\":%llu,\"row_buffers\":%llu,\"film_stream\":%llu,\"peak_rss\":%llu}}",
           srgb ? "srgb" : "linear",
           srgb ? "sRGB IEC61966-2.1" : "linear camera RGB (sRGB primaries, D65)",
           bfilm.active ? "advanced" : "none",
           (srgb && g_have_lut) ? 1 : 0,
           (srgb && bfilm.active) ? 1 : 0,
           nraw, meta.source_bits, 16,
           (double)meta.wb_r_q16 / 65536.0, (double)meta.wb_g_q16 / 65536.0,
           (double)meta.wb_b_q16 / 65536.0, srgb ? 1 : 0,
           exposure_seconds, fnumber, iso, bias_ev,
           (unsigned long long)(acc ? 3u * (size_t)npix * sizeof(fx_t) : 0u),
           (unsigned long long)((3u * (size_t)width * sizeof(uint16_t) * 3u) +
                                (3u * (size_t)width * sizeof(fx_t)) +
                                (3u * (size_t)width * sizeof(uint16_t))),
           (unsigned long long)film_stream_mem,
           (unsigned long long)bridge_peak_rss());
    printf("\n");
    bridge_pv_free(&pv);
    free(acc); free(expo_rows); free(render_fx); free(render_u16);
    for (i = 0; i < 3; i++) free(state.rowbuf[i]);
    free(state.linear); free(state.out_row);
    return 0;

decode_failed:
    if (fx16s) sl_fx16_stream_free(fx16s);
    if (writer) sl_hidpi_abort(writer);
    if (tmp) { remove(tmp); free(tmp); }
    bridge_pv_free(&pv);
    free(acc); free(expo_rows); free(render_fx); free(render_u16);
    for (i = 0; i < 3; i++) free(state.rowbuf[i]);
    free(state.linear); free(state.out_row);
    return fail("16-bit RAW development failed");
encode_failed:
    if (fx16s) sl_fx16_stream_free(fx16s);
    if (writer) sl_hidpi_abort(writer);
    if (tmp) { remove(tmp); free(tmp); }
    bridge_pv_free(&pv);
    free(acc); free(expo_rows); free(render_fx); free(render_u16);
    for (i = 0; i < 3; i++) free(state.rowbuf[i]);
    free(state.linear); free(state.out_row);
    return fail("16-bit output encode failed");
open_failed:
    if (fx16s) sl_fx16_stream_free(fx16s);
    if (writer) sl_hidpi_abort(writer);
    if (tmp) { remove(tmp); free(tmp); }
    bridge_pv_free(&pv);
    free(acc); free(expo_rows); free(render_fx); free(render_u16);
    for (i = 0; i < 3; i++) free(state.rowbuf[i]);
    free(state.linear); free(state.out_row);
    return fail("cannot open 16-bit output");
oom:
    if (fx16s) sl_fx16_stream_free(fx16s);
    if (writer) sl_hidpi_abort(writer);
    if (tmp) { remove(tmp); free(tmp); }
    bridge_pv_free(&pv);
    free(acc); free(expo_rows); free(render_fx); free(render_u16);
    for (i = 0; i < 3; i++) free(state.rowbuf[i]);
    free(state.linear); free(state.out_row);
    return fail("out of memory for 16-bit development");
}

/* ---------- develop ---------- */

typedef struct {
    sl_jpeg_encoder_t *jpeg;
    sl_tiff_writer_t *tiff;
    bridge_pv_t *pv;
    int height;
    int failed;
} dev8_emit_ctx_t;

static int dev8_emit_u8_cb(int y, const uint8_t *rgb, int width, void *user) {
    dev8_emit_ctx_t *ec = (dev8_emit_ctx_t *)user;
    if (!ec) return -1;
    if (ec->jpeg) {
        sl_jpeg_row(ec->jpeg, rgb);
    } else if (ec->tiff) {
        if (sl_tiff_row(ec->tiff, rgb) != 0) { ec->failed = 1; return -1; }
    } else {
        ec->failed = 1;
        return -1;
    }
    if (ec->pv) bridge_pv_accum8(ec->pv, y, rgb, width);
    if ((y & 31) == 0 || y + 1 == ec->height)
        progress(0.62 + 0.36 * ((double)(y + 1) / (double)ec->height), "encode");
    return 0;
}

static int cmd_develop(int argc, char **argv) {
    const char *out = opt(argc, argv, "--out");
    const char *format = opt(argc, argv, "--format");
    const char *profile = opt(argc, argv, "--profile");
    const char *blend = opt(argc, argv, "--blend");
    const char *preview = opt(argc, argv, "--preview");
    const char *fusion = opt(argc, argv, "--fusion");
    const char *sln = opt(argc, argv, "--sln");
    const char *work_root = opt(argc, argv, "--work-root");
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
    bridge_film_t bfilm;
    char ferr[256];
    char *tmp = NULL;
    char src_tmp[1200];
    int ok = 0;

    if (!out || !format || nraw <= 0) return fail("develop needs --out, --format and at least one source");
    if (strcmp(format, "jpeg") != 0 && strcmp(format, "tiff") != 0)
        return fail("format must be jpeg or tiff");
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    if (!sln) {
        char perr[160];
        if (policy_check(nraw, opt_int(argc, argv, "--camera-policy", 0) == 1, perr, sizeof perr) != 0)
            return fail(perr);
    } else if (nraw > SLN_MAX_EXPOSURES) {
        return fail("too many SLN entries");
    }

    for (i = 0; i < (sln ? 1 : nraw); i++) {
        const char *src = sln ? sln : argv[start + i];
        if (output_aliases_source(out, src) ||
            (preview && strcmp(preview, "none") != 0 && output_aliases_source(preview, src)))
            return fail("an output would replace one of its own sources");
    }

    if (load_bridge_film(argc, argv, profile, &bfilm, ferr, sizeof ferr) != 0)
        return fail(ferr);

    if (fusion && strcmp(fusion, "denoise") == 0)
        return develop_sequence(argc, argv, sln, argv + start, nraw, SEQ_FUSION_DENOISE,
                                &bfilm, seed);
    if (fusion && strcmp(fusion, "superres") == 0)
        return develop_sequence(argc, argv, sln, argv + start, nraw, SEQ_FUSION_SUPERRES,
                                &bfilm, seed);
    if (fusion && strcmp(fusion, "hdr") == 0)
        return develop_hdr(argc, argv, sln, argv + start, nraw, format, &bfilm, seed);
    if (fusion && strcmp(fusion, "blend") != 0)
        return fail("fusion must be blend, denoise, superres or hdr");
    if (sln && !work_root) return fail("developing SLN entries needs --work-root");

    progress(0.01, "develop");
    for (i = 0; i < nraw; i++) {
        sl_image *img = NULL;
        const char *src = argv[start + i];
        double lo = 0.02 + 0.50 * ((double)i / (double)nraw);
        double hi = 0.02 + 0.50 * ((double)(i + 1) / (double)nraw);
        int rc;
        if (sln) {
            uint32_t entry;
            if (parse_entry(src, &entry) != 0) rc = -2;
            else {
                snprintf(src_tmp, sizeof src_tmp, "%s/blend-src-%u.cr2", work_root, entry);
                rc = extract_entry(sln, entry, src_tmp) != 0 ? -2 : 0;
                src = src_tmp;
            }
            if (rc == 0) {
                rc = develop_cr2_progress(src, &img, lo, hi);
                remove(src_tmp);
            }
        } else {
            rc = develop_cr2_progress(src, &img, lo, hi);
        }
        if (rc != 0) {
            if (first) sl_image_free(first);
            if (acc) free(acc);
            if (buf) free(buf);
            if (result) sl_image_free(result);
            return fail(rc == -2 ? "SLN entry failed its checksum or could not be extracted"
                                 : "CR2 development failed");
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
    lut_image(result);

    tmp = bu_part_path(out);
    if (!tmp) { sl_image_free(result); return fail("out of memory"); }

    if (bfilm.active && bfilm.is_advanced) {
        bridge_pv_t pv;
        dev8_emit_ctx_t ec;
        sl_fx_stream_t *fxs = NULL;
        int is_jpeg = strcmp(format, "jpeg") == 0;
        memset(&pv, 0, sizeof pv);
        memset(&ec, 0, sizeof ec);
        if (bridge_pv_init(&pv, preview, result->w, result->h, preview_w, preview_h, 1) != 0) {
            free(tmp); sl_image_free(result); return fail("out of memory for output preview");
        }
        ec.pv = pv.img ? &pv : NULL;
        ec.height = result->h;
        if (is_jpeg) {
            ec.jpeg = sl_jpeg_begin(tmp, result->w, result->h, quality, NULL);
            if (!ec.jpeg) { bridge_pv_free(&pv); free(tmp); sl_image_free(result); return fail("cannot open JPEG output"); }
        } else {
            ec.tiff = sl_tiff_begin(tmp, result->w, result->h);
            if (!ec.tiff) { bridge_pv_free(&pv); free(tmp); sl_image_free(result); return fail("cannot open TIFF output"); }
        }
        fxs = sl_fx_stream_new(result->w, result->h, &bfilm.fx, (uint32_t)seed,
                               dev8_emit_u8_cb, &ec);
        if (!fxs) {
            if (ec.jpeg) sl_jpeg_free(ec.jpeg);
            if (ec.tiff) sl_tiff_abort(ec.tiff);
            bridge_pv_free(&pv); remove(tmp); free(tmp); sl_image_free(result);
            return fail("out of memory for advanced film stream");
        }
        progress(0.62, "film");
        ok = 1;
        for (i = 0; i < result->h; i++) {
            if (sl_fx_stream_push(fxs, i, result->data + (size_t)i * (size_t)result->w * 3u,
                                  result->w) != 0 || ec.failed) {
                ok = 0;
                break;
            }
        }
        if (ok && (sl_fx_stream_finish(fxs) != 0 || ec.failed)) ok = 0;
        sl_fx_stream_free(fxs);
        if (is_jpeg) {
            if (ok) ok = sl_jpeg_end(ec.jpeg);
            sl_jpeg_free(ec.jpeg);
        } else {
            if (ok) ok = sl_tiff_end(ec.tiff);
            else sl_tiff_abort(ec.tiff);
        }
        if (!ok) {
            bridge_pv_free(&pv); remove(tmp); free(tmp); sl_image_free(result);
            return fail(is_jpeg ? "JPEG encode failed" : "TIFF encode failed");
        }
        if (pv.img && bridge_pv_commit(&pv, preview) != 0) {
            bridge_pv_free(&pv); remove(tmp); free(tmp); sl_image_free(result);
            return fail("cannot write output preview");
        }
        bridge_pv_free(&pv);
    } else {
        if (bfilm.active) {
            progress(0.62, "film");
            sl_film_render_image(&bfilm.legacy, result, (uint32_t)seed);
            progress(0.80, "film");
        }

        if (preview && strcmp(preview, "none") != 0) {
            int dw, dh;
            bu_fit_dims(result->w, result->h, preview_w, preview_h, &dw, &dh);
            {
                sl_image *small = sl_image_new(dw, dh);
                if (!small) { free(tmp); sl_image_free(result); return fail("out of memory for output preview"); }
                progress(0.82, "preview");
                sl_preview_downscale_area(result, small);
                if (bu_write_ppm_atomic(small, preview) != 0) {
                    sl_image_free(small); free(tmp); sl_image_free(result); return fail("cannot write output preview");
                }
                sl_image_free(small);
            }
        }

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
    }

    if (!bu_commit_file(tmp, out)) {
        remove(tmp); free(tmp); sl_image_free(result); return fail("cannot replace output file");
    }
    free(tmp);
    progress(1.0, "done");
    printf("OK {\"path\":");
    json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"frames\":%d,\"fusion\":\"blend\","
           "\"film_engine\":\"%s\",\"lut_applied\":%d,\"film_applied\":%d,\"format\":",
           result->w, result->h, nraw,
           bfilm.active ? (bfilm.is_advanced ? "advanced" : "legacy") : "none",
           g_have_lut ? 1 : 0, bfilm.active ? 1 : 0);
    json_string(format);
    printf("}\n");
    sl_image_free(result);
    return 0;
}

int main(int argc, char **argv) {
    char cal_err[160];
    g_cancel = 0;
    install_cancel_handlers();
    sl_color_init();
    if (parse_calibration(argc, argv, cal_err, sizeof cal_err) != 0) return fail(cal_err);
    if (opt(argc, argv, "--lut")) {
        if (sl_lutf_load(&g_lut, opt(argc, argv, "--lut")) != 0)
            return fail("cannot load the LUT (.cube or .sl3d; declared colour spaces must be sRGB)");
        g_have_lut = 1;
    }
    if (argc < 2) return fail("usage: darkroom_bridge <probe|profile|thumb|policy|gpu-probe|sln-info|sln-export|"
                              "sln-recover|cache|preview|develop|develop16> ...");
    if (strcmp(argv[1], "probe") == 0) return cmd_probe(argc, argv);
    if (strcmp(argv[1], "profile") == 0) return cmd_profile(argc, argv);
    if (strcmp(argv[1], "thumb") == 0) return cmd_thumb(argc, argv);
    if (strcmp(argv[1], "policy") == 0) return cmd_policy(argc, argv);
    if (strcmp(argv[1], "gpu-probe") == 0) return cmd_gpu_probe(argc, argv);
    if (strcmp(argv[1], "sln-info") == 0) return cmd_sln_info(argc, argv);
    if (strcmp(argv[1], "sln-export") == 0) return cmd_sln_export(argc, argv);
    if (strcmp(argv[1], "sln-recover") == 0) return cmd_sln_recover(argc, argv);
    if (strcmp(argv[1], "cache") == 0) return cmd_cache(argc, argv);
    if (strcmp(argv[1], "preview") == 0) return cmd_preview(argc, argv);
    if (strcmp(argv[1], "develop") == 0) return cmd_develop(argc, argv);
    if (strcmp(argv[1], "develop16") == 0) return cmd_develop16(argc, argv);
    return fail("unknown command");
}
