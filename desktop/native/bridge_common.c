/* bridge_common.c - shared CLI parsing, film/calibration/LUT state, SLN/CR2
 * helpers, source validation, and streaming preview accumulator for bridge.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <signal.h>

#include "bridge_internal.h"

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

volatile int g_cancel;
sl_cr2f_calib_t g_cal;
static int g_cal_defects[2 * 4096];
sl_lutf_t g_lut;
int g_have_lut;

static void cancel_signal_handler(int sig) {
    (void)sig;
    g_cancel = 1;
}

void bridge_install_cancel_handlers(void) {
    signal(SIGINT, cancel_signal_handler);
#ifdef SIGTERM
    signal(SIGTERM, cancel_signal_handler);
#endif
}

int bridge_policy_check(int n, int camera, char *err, size_t cap) {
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

void bridge_progress(double p, const char *stage) {
    if (p < 0.0) p = 0.0;
    if (p > 1.0) p = 1.0;
    printf("PROGRESS %.4f %s\n", p, stage ? stage : "");
    fflush(stdout);
}

int bridge_fail(const char *message) {
    fprintf(stderr, "ERR %s\n", message ? message : "failure");
    fflush(stderr);
    return 1;
}

size_t bridge_peak_rss(void) {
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

void bridge_json_string(const char *s) {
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

const char *bridge_opt(int argc, char **argv, const char *name) {
    int i;
    for (i = 1; i + 1 < argc; i++) {
        if (strcmp(argv[i], "--") == 0) break;
        if (strcmp(argv[i], name) == 0) return argv[i + 1];
    }
    return NULL;
}

int bridge_opt_int(int argc, char **argv, const char *name, int fallback) {
    const char *s = bridge_opt(argc, argv, name);
    if (!s || !*s) return fallback;
    return atoi(s);
}

double bridge_opt_double(int argc, char **argv, const char *name, double fallback) {
    const char *s = bridge_opt(argc, argv, name);
    if (!s || !*s) return fallback;
    return atof(s);
}

int bridge_positional_start(int argc, char **argv) {
    int i;
    for (i = 1; i < argc; i++) if (strcmp(argv[i], "--") == 0) return i + 1;
    return argc;
}

double bridge_clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

fx_t bridge_fx_from_double(double v) {
    return (fx_t)llround(v * 65536.0);
}

sl_blend_t bridge_parse_blend(const char *s) {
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

static void apply_overrides(sl_profile_t *p, int argc, char **argv) {
    const char *s;
    if (!p) return;
    s = bridge_opt(argc, argv, "--push");       if (s) p->push_pull = bridge_fx_from_double(bridge_clampd(atof(s), -4.0, 4.0));
    s = bridge_opt(argc, argv, "--grain");      if (s) p->grain_intensity = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 2.0));
    s = bridge_opt(argc, argv, "--grain-size"); if (s) p->grain_size = bridge_fx_from_double(bridge_clampd(atof(s), 0.25, 4.0));
    s = bridge_opt(argc, argv, "--halation");   if (s) p->halation_intensity = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 2.0));
    s = bridge_opt(argc, argv, "--saturation"); if (s) p->saturation = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 2.0));
    s = bridge_opt(argc, argv, "--contrast");   if (s) p->contrast = bridge_fx_from_double(bridge_clampd(atof(s), 0.05, 4.0));
    s = bridge_opt(argc, argv, "--bloom");      if (s) p->bloom = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
}

int bridge_load_profile(const char *path, sl_profile_t *out) {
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

int bridge_parse_hdr_tonemap(const char *s, sl_hdr_tonemap_t *out) {
    if (!s || !*s || strcmp(s, "reinhard") == 0) { *out = SL_HDR_TONEMAP_REINHARD; return 0; }
    if (strcmp(s, "filmic") == 0) { *out = SL_HDR_TONEMAP_FILMIC; return 0; }
    if (strcmp(s, "linear") == 0) { *out = SL_HDR_TONEMAP_LINEAR; return 0; }
    return -1;
}

const char *bridge_hdr_tonemap_name(sl_hdr_tonemap_t tm) {
    switch (tm) {
    case SL_HDR_TONEMAP_LINEAR:   return "linear";
    case SL_HDR_TONEMAP_FILMIC:   return "filmic";
    case SL_HDR_TONEMAP_REINHARD:
    default:                      return "reinhard";
    }
}

int bridge_parse_exposures_csv(const char *csv, int n, double *out, char *err, size_t cap) {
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

static int apply_fx_overrides(sl_fx_params_t *p, int argc, char **argv, char *err, size_t cap) {
    const char *s;
    double rgb[3];
    if (!p) return -1;
    s = bridge_opt(argc, argv, "--look");
    if (s) {
        sl_fx_look_t lk;
        if (parse_fx_look(s, &lk) != 0) {
            snprintf(err, cap, "unknown --look preset: %s", s);
            return -1;
        }
        sl_fx_apply_look(p, lk);
    }
    s = bridge_opt(argc, argv, "--push");                   if (s) p->exposure = bridge_fx_from_double(bridge_clampd(atof(s), -6.0, 6.0));
    s = bridge_opt(argc, argv, "--contrast");               if (s) p->contrast = bridge_fx_from_double(bridge_clampd(atof(s), 0.1, 3.0));
    s = bridge_opt(argc, argv, "--pivot");                  if (s) p->pivot = bridge_fx_from_double(bridge_clampd(atof(s), 0.02, 0.50));
    s = bridge_opt(argc, argv, "--toe");                    if (s) p->toe = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--shoulder");               if (s) p->shoulder = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--saturation");             if (s) p->saturation = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 3.0));
    s = bridge_opt(argc, argv, "--hue");                    if (s) p->hue_shift = bridge_fx_from_double(bridge_clampd(atof(s), -1.0, 1.0));
    s = bridge_opt(argc, argv, "--grain");                  if (s) p->grain_intensity = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--grain-size");             if (s) p->grain_size = bridge_fx_from_double(bridge_clampd(atof(s), 1.0, 8.0));
    s = bridge_opt(argc, argv, "--grain-shadow-boost");     if (s) p->grain_shadow_boost = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--grain-highlight-falloff");if (s) p->grain_highlight_falloff = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--halation");               if (s) p->halation_intensity = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--halation-radius");        if (s) p->halation_radius = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, (double)SL_FX_MAX_BLUR));
    s = bridge_opt(argc, argv, "--halation-threshold");     if (s) p->halation_threshold = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 0.999));
    s = bridge_opt(argc, argv, "--halation-red-shift");     if (s) p->halation_red_shift = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--bloom");                  if (s) p->bloom_intensity = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--bloom-radius");           if (s) p->bloom_radius = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, (double)SL_FX_MAX_BLUR));
    s = bridge_opt(argc, argv, "--bloom-threshold");        if (s) p->bloom_threshold = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 0.999));
    s = bridge_opt(argc, argv, "--bloom-veil");             if (s) p->bloom_veil = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--bloom-veil-radius");      if (s) p->bloom_veil_radius = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, (double)SL_FX_MAX_BLUR));
    s = bridge_opt(argc, argv, "--bloom-veil-threshold");   if (s) p->bloom_veil_threshold = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 0.999));
    s = bridge_opt(argc, argv, "--shadow-strength");        if (s) p->shadow_strength = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--highlight-strength");     if (s) p->highlight_strength = bridge_fx_from_double(bridge_clampd(atof(s), 0.0, 1.0));
    s = bridge_opt(argc, argv, "--shadow-tint");
    if (s) {
        if (parse_rgb_triple(s, rgb) != 0) { snprintf(err, cap, "--shadow-tint needs r,g,b"); return -1; }
        p->shadow_tint[0] = bridge_fx_from_double(bridge_clampd(rgb[0], 0.5, 1.5));
        p->shadow_tint[1] = bridge_fx_from_double(bridge_clampd(rgb[1], 0.5, 1.5));
        p->shadow_tint[2] = bridge_fx_from_double(bridge_clampd(rgb[2], 0.5, 1.5));
    }
    s = bridge_opt(argc, argv, "--highlight-tint");
    if (s) {
        if (parse_rgb_triple(s, rgb) != 0) { snprintf(err, cap, "--highlight-tint needs r,g,b"); return -1; }
        p->highlight_tint[0] = bridge_fx_from_double(bridge_clampd(rgb[0], 0.5, 1.5));
        p->highlight_tint[1] = bridge_fx_from_double(bridge_clampd(rgb[1], 0.5, 1.5));
        p->highlight_tint[2] = bridge_fx_from_double(bridge_clampd(rgb[2], 0.5, 1.5));
    }
    sl_fx_sanitize(p);
    return 0;
}

int bridge_load_film(int argc, char **argv, const char *profile,
                     bridge_film_t *out, char *err, size_t cap) {
    const char *eng = bridge_opt(argc, argv, "--film-engine");
    const char *lk_s = bridge_opt(argc, argv, "--look");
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
    if (bridge_load_profile(profile, &out->prof) != 0) {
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

int bridge_parse_calibration(int argc, char **argv, char *err, size_t cap) {
    const char *d = bridge_opt(argc, argv, "--cal-defects");
    const char *c = bridge_opt(argc, argv, "--cal-crop");
    memset(&g_cal, 0, sizeof g_cal);
    g_cal.black = bridge_opt_int(argc, argv, "--cal-black", 0);
    g_cal.full_frame = bridge_opt_int(argc, argv, "--full-frame", 0) == 1;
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

void bridge_lut_image(sl_image *img) {
    if (g_have_lut && img) sl_lutf_apply_u8(&g_lut, img->data, img->w * img->h);
}

int bridge_cr2_dims(const char *path, int *w, int *h) {
    return sl_cr2f_dims(path, &g_cal, w, h);
}

int bridge_parse_entry(const char *s, uint32_t *out) {
    char *end = NULL;
    unsigned long v;
    if (!s || !*s || *s == '-' || *s == '+') return -1;
    v = strtoul(s, &end, 10);
    if (!end || *end || v >= SLN_MAX_EXPOSURES) return -1;
    *out = (uint32_t)v;
    return 0;
}

int bridge_output_aliases_source(const char *out, const char *source) {
    char *part = bu_part_path(out);
    int aliases = !part || sln_same_file(out, source) || sln_same_file(part, source);
    free(part);
    return aliases;
}

int bridge_extract_entry(const char *sln, uint32_t entry, const char *tmp) {
    remove(tmp);
    return sln_extract(sln, entry, tmp, NULL) == SLN_OK ? 0 : -1;
}

const char *bridge_sln_status_text(int st) {
    switch (st) {
    case SLN_OK: return "complete";
    case SLN_INCOMPLETE: return "incomplete";
    case SLN_INVALID: return "invalid";
    case SLN_IO: return "unreadable";
    case SLN_RANGE: return "out of range";
    default: return "unknown";
    }
}

int bridge_validate_develop_sources(int argc, char **argv, const char *sln,
                                    const char *out, const char *preview,
                                    int start, int nraw) {
    int i;
    if (!sln) {
        char perr[160];
        if (bridge_policy_check(nraw, bridge_opt_int(argc, argv, "--camera-policy", 0) == 1,
                                perr, sizeof perr) != 0)
            return bridge_fail(perr);
    } else if (nraw > SLN_MAX_EXPOSURES) {
        return bridge_fail("too many SLN entries");
    }

    for (i = 0; i < (sln ? 1 : nraw); i++) {
        const char *src = sln ? sln : argv[start + i];
        if (bridge_output_aliases_source(out, src) ||
            (preview && strcmp(preview, "none") != 0 && bridge_output_aliases_source(preview, src)))
            return bridge_fail("an output would replace one of its own sources");
    }
    return 0;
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
            bridge_progress(c->lo + (c->hi - c->lo) * ((double)(row + 1) / (double)c->height), "develop");
        }
    }
    return 0;
}

int bridge_develop_cr2_progress(const char *path, sl_image **out, double lo, double hi) {
    sl_cr2_meta_t m;
    sl_image *img;
    cr2_copy_ctx ctx;
    int w = 0, h = 0;
    if (!path || !out) return -1;
    if (sl_cr2_parse_metadata(path, &m) != 0 || bridge_cr2_dims(path, &w, &h) != 0) return -1;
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

sl_image **bridge_read_ppms(int argc, char **argv, int *count) {
    int start = bridge_positional_start(argc, argv);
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
        bridge_progress(0.04 + 0.12 * ((double)(i + 1) / (double)n), "read");
    }
    *count = n;
    return frames;
}

void bridge_free_ppms(sl_image **frames, int n) {
    int i;
    if (!frames) return;
    for (i = 0; i < n; i++) sl_image_free(frames[i]);
    free(frames);
}

/* ---------- streaming preview accumulator (8-bit and 16-bit) ---------- */

int bridge_pv_init(bridge_pv_t *pv, const char *path, int w, int h,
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

void bridge_pv_accum8(bridge_pv_t *pv, int y, const uint8_t *rgb, int w) {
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

void bridge_pv_accum16(bridge_pv_t *pv, int y, const uint16_t *rgb16, int w) {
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

int bridge_pv_commit(bridge_pv_t *pv, const char *path) {
    if (!pv || !pv->img || !path || strcmp(path, "none") == 0) return 0;
    bridge_pv_flush(pv);
    return bu_write_ppm_atomic(pv->img, path);
}

void bridge_pv_free(bridge_pv_t *pv) {
    if (!pv) return;
    sl_image_free(pv->img);
    free(pv->rsum);
    free(pv->rcnt);
    memset(pv, 0, sizeof *pv);
}
