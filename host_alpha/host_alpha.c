/* host_alpha.c - Silver Lantern host alpha integration application.
 *
 * Integrates native GUI (sl_gui), configuration backend (sl_config), and
 * photography engine into a single functional host application.
 *
 * Settings are connected to actual processing behavior. Capability gating
 * (Live View, Fusion) is preserved and reported as unavailable.
 *
 * Host-only application: no camera execution, no Canon firmware addresses.
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <errno.h>

#ifdef _WIN32
#include <direct.h>
#endif

#include "sl_gui.h"

#include "fixed.h"
#include "color.h"
#include "image.h"
#include "film.h"
#include "grain.h"
#include "expo.h"
#include "denoise.h"
#include "profile_io.h"
#include "platform.h"
#include "platform_host.h"
#include "preview.h"
#include "simulator.h"
#include "raw_dev.h"
#include "cr2_decode.h"
#include "cr2_meta.h"
#include "jpeg.h"
#include "jpeg_encode.h"
#include "config.h"

/* ---- host fs helpers ---- */
static int ha_mkdir(const char *path) {
    if (!path || !*path) return -1;
#ifdef _WIN32
    if (_mkdir(path) == 0) return 0;
#else
    if (mkdir(path, 0755) == 0) return 0;
#endif
    return (errno == EEXIST) ? 0 : -1;
}

static int ha_mkdir_p(const char *path) {
    char tmp[512];
    size_t i, n;
    if (!path) return -1;
    n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    for (i = 1; i < n; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            char c = tmp[i]; tmp[i] = 0; ha_mkdir(tmp); tmp[i] = c;
        }
    }
    return ha_mkdir(tmp);
}

static int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) { fclose(f); return 1; } return 0; }

/* ---- profile catalog ---- */
#define HA_MAX_PROFILES 32
typedef struct {
    sl_profile_t profiles[HA_MAX_PROFILES];
    sl_film_t films[HA_MAX_PROFILES];
    int count;
} ha_catalog_t;

static const char *DEFAULT_PROFILE_FILES[] = {
    "profiles/portra160.film","profiles/portra400.film","profiles/ektar100.film",
    "profiles/velvia50.film","profiles/provia100f.film","profiles/superia400.film",
    "profiles/gold200.film","profiles/ultramax400.film","profiles/cinestill800t.film",
    "profiles/trix400.film","profiles/hp5plus.film","profiles/tmax3200.film",
    "profiles/delta3200.film", NULL
};

static char norm_char(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
    return c;
}

static int ieq(const char *a, const char *b) {
    while (*a && *b) {
        char ca = norm_char(*a), cb = norm_char(*b);
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

/* Compare ignoring spaces and case, to map GUI labels like "Provia 100F"
 * to profile names like "Provia100F". */
static int ieq_loose(const char *a, const char *b) {
    while (*a && *b) {
        while (*a == ' ' || *a == '_' || *a == '-') a++;
        while (*b == ' ' || *b == '_' || *b == '-') b++;
        if (!*a || !*b) break;
        if (norm_char(*a) != norm_char(*b)) return 0;
        a++; b++;
    }
    while (*a == ' ' || *a == '_' || *a == '-') a++;
    while (*b == ' ' || *b == '_' || *b == '-') b++;
    return *a == 0 && *b == 0;
}

static int catalog_find_by_name(const ha_catalog_t *cat, const char *name) {
    int i;
    if (!cat || !name) return -1;
    for (i = 0; i < cat->count; i++) {
        if (ieq(cat->profiles[i].name, name)) return i;
    }
    for (i = 0; i < cat->count; i++) {
        if (ieq_loose(cat->profiles[i].name, name)) return i;
    }
    return -1;
}

static int catalog_load(ha_catalog_t *cat, const char *base_dir) {
    int i;
    char path[512];
    cat->count = 0;
    for (i = 0; DEFAULT_PROFILE_FILES[i] && cat->count < HA_MAX_PROFILES; i++) {
        const char *pf = DEFAULT_PROFILE_FILES[i];
        if (base_dir && *base_dir) snprintf(path, sizeof(path), "%s/%s", base_dir, pf);
        else snprintf(path, sizeof(path), "%s", pf);
        if (!file_exists(path)) {
            /* try next to executable-ish common locations */
            snprintf(path, sizeof(path), "../engine/%s", pf);
            if (!file_exists(path)) snprintf(path, sizeof(path), "engine/%s", pf);
        }
        if (sl_profile_load_file(&cat->profiles[cat->count], path) == 0) {
            sl_film_compile(&cat->films[cat->count], &cat->profiles[cat->count]);
            cat->count++;
        }
    }
    return cat->count;
}

/* ---- GUI setting extraction ---- */
static const sl_gui_item_t *gui_item(const sl_gui_app_t *app, const char *tile, const char *key) {
    return sl_gui_find_item(app, tile, key);
}

static int gui_choice_idx(const sl_gui_app_t *app, const char *tile, const char *key, int def) {
    const sl_gui_item_t *it = gui_item(app, tile, key);
    if (!it || it->kind != SL_GUI_ITEM_CHOICE) return def;
    if (it->value_index < 0) return 0;
    if (it->value_index >= it->option_count) return it->option_count > 0 ? it->option_count - 1 : def;
    return it->value_index;
}

static int gui_toggle(const sl_gui_app_t *app, const char *tile, const char *key, int def) {
    const sl_gui_item_t *it = gui_item(app, tile, key);
    if (!it || it->kind != SL_GUI_ITEM_TOGGLE) return def;
    return it->value_index ? 1 : 0;
}

static const char *gui_choice_str(const sl_gui_app_t *app, const char *tile, const char *key) {
    const sl_gui_item_t *it = gui_item(app, tile, key);
    int idx;
    if (!it || it->kind != SL_GUI_ITEM_CHOICE || it->option_count <= 0) return "";
    idx = it->value_index;
    if (idx < 0) idx = 0;
    if (idx >= it->option_count) idx = it->option_count - 1;
    return it->options[idx] ? it->options[idx] : "";
}

/* ---- mapping GUI -> effective profile / processing params ---- */
typedef struct {
    int profile_idx;            /* index into catalog, -1 if none */
    sl_profile_t profile;       /* effective profile (copy, modified by settings) */
    sl_film_t film;             /* compiled */
    int ev_comp_milli;          /* EV*1000 */
    int nr_strength_pct;        /* 0..100 */
    int chroma_nr;              /* 0/1 */
    int hot_pixel;              /* 0/1 */
    int multi_frame;            /* 0=off,2,4,8,16 */
    int show_zebras;            /* 0/1 */
    int highlight_tone;         /* 0/1 */
    const char *wb_name;
    const char *tone_curve;
    int contrast_steps;         /* -2..+2 */
    int saturation_steps;       /* -2..+2 */
    int push_pull_ev;           /* -2..+2 */
    int grain_level;            /* 0..3 */
    int halation;               /* 0/1 */
    int bloom;                  /* 0/1 */
} ha_effective_t;

/* fx_clamp01 provided by fixed.h */

static void apply_wb_preset(sl_profile_t *p, const char *wb) {
    /* Approximate WB presets as linear gains. Daylight is neutral. */
    if (ieq(wb, "Daylight")) { p->wb_r = FX_ONE; p->wb_g = FX_ONE; p->wb_b = FX_ONE; }
    else if (ieq(wb, "Cloudy")) { p->wb_r = fx_from_num_den(110,100); p->wb_g = FX_ONE; p->wb_b = fx_from_num_den(92,100); }
    else if (ieq(wb, "Shade")) { p->wb_r = fx_from_num_den(120,100); p->wb_g = FX_ONE; p->wb_b = fx_from_num_den(85,100); }
    else if (ieq(wb, "Tungsten")) { p->wb_r = fx_from_num_den(85,100); p->wb_g = FX_ONE; p->wb_b = fx_from_num_den(130,100); }
    else if (ieq(wb, "Fluorescent")) { p->wb_r = fx_from_num_den(95,100); p->wb_g = FX_ONE; p->wb_b = fx_from_num_den(115,100); }
    else if (ieq(wb, "Custom")) { /* keep profile WB */ }
}

static void apply_tone_curve(sl_profile_t *p, const char *tc) {
    if (ieq(tc, "Standard")) { /* keep */ }
    else if (ieq(tc, "Soft")) {
        p->contrast = fx_mul(p->contrast, fx_from_num_den(85,100));
        p->highlight_soft = fx_clamp01(p->highlight_soft + fx_from_num_den(20,100));
        p->shadow_lift = fx_clamp01(p->shadow_lift + fx_from_num_den(8,100));
    } else if (ieq(tc, "Hard")) {
        p->contrast = fx_mul(p->contrast, fx_from_num_den(120,100));
        if (p->highlight_soft > fx_from_num_den(10,100)) p->highlight_soft -= fx_from_num_den(10,100);
    } else if (ieq(tc, "Filmic")) {
        p->contrast = fx_mul(p->contrast, fx_from_num_den(92,100));
        p->highlight_soft = fx_clamp01(p->highlight_soft + fx_from_num_den(35,100));
        p->shadow_lift = fx_clamp01(p->shadow_lift + fx_from_num_den(12,100));
    }
}

static int parse_ev_milli(const char *s) {
    /* "-2.0","-1.0","-0.5","0.0","+0.5","+1.0","+2.0" */
    int sign = 1, whole = 0, frac = 0, seen_dot = 0, frac_div = 1;
    if (!s) return 0;
    if (*s == '+') { sign = 1; s++; }
    else if (*s == '-') { sign = -1; s++; }
    while (*s) {
        if (*s >= '0' && *s <= '9') {
            if (!seen_dot) whole = whole * 10 + (*s - '0');
            else if (frac_div < 1000) { frac = frac * 10 + (*s - '0'); frac_div *= 10; }
        } else if (*s == '.') seen_dot = 1;
        s++;
    }
    while (frac_div < 1000) { frac *= 10; frac_div *= 10; }
    return sign * (whole * 1000 + frac);
}

static void ha_build_effective(ha_effective_t *eff, const sl_gui_app_t *gui, const ha_catalog_t *cat) {
    const char *profile_name;
    const char *grain_s, *pp_s, *ev_s, *nr_s, *merge_s, *wb_s, *con_s, *sat_s, *tc_s;
    int pidx;

    memset(eff, 0, sizeof(*eff));
    profile_name = gui_choice_str(gui, "emulsion", "profile");
    grain_s = gui_choice_str(gui, "emulsion", "grain");
    pp_s = gui_choice_str(gui, "emulsion", "push_pull");
    ev_s = gui_choice_str(gui, "exposure", "ev_comp");
    nr_s = gui_choice_str(gui, "low_light", "nr_strength");
    merge_s = gui_choice_str(gui, "low_light", "multi_frame");
    wb_s = gui_choice_str(gui, "develop", "white_balance");
    con_s = gui_choice_str(gui, "develop", "contrast");
    sat_s = gui_choice_str(gui, "develop", "saturation");
    tc_s = gui_choice_str(gui, "develop", "tone_curve");

    eff->halation = gui_toggle(gui, "emulsion", "halation", 0);
    eff->bloom = gui_toggle(gui, "emulsion", "bloom", 0);
    eff->highlight_tone = gui_toggle(gui, "exposure", "highlight_tone", 0);
    eff->show_zebras = gui_toggle(gui, "exposure", "zebra", 0);
    eff->chroma_nr = gui_toggle(gui, "low_light", "chroma_nr", 1);
    eff->hot_pixel = gui_toggle(gui, "low_light", "hot_pixel", 1);
    eff->wb_name = wb_s;
    eff->tone_curve = tc_s;

    if (ieq(grain_s, "Off")) eff->grain_level = 0;
    else if (ieq(grain_s, "Low")) eff->grain_level = 1;
    else if (ieq(grain_s, "Medium")) eff->grain_level = 2;
    else if (ieq(grain_s, "High")) eff->grain_level = 3;
    else eff->grain_level = 2;

    eff->push_pull_ev = 0;
    if (pp_s && *pp_s) { /* -2 EV .. +2 EV */
        int sign = 1, val = 0; const char *q = pp_s;
        if (*q == '-') { sign = -1; q++; } else if (*q == '+') { q++; }
        while (*q >= '0' && *q <= '9') { val = val * 10 + (*q - '0'); q++; }
        eff->push_pull_ev = sign * val;
    }

    eff->ev_comp_milli = parse_ev_milli(ev_s);
    eff->contrast_steps = atoi(con_s);
    eff->saturation_steps = atoi(sat_s);

    if (ieq(nr_s, "Off")) eff->nr_strength_pct = 0;
    else if (ieq(nr_s, "Low")) eff->nr_strength_pct = 25;
    else if (ieq(nr_s, "Medium")) eff->nr_strength_pct = 50;
    else if (ieq(nr_s, "High")) eff->nr_strength_pct = 80;
    else eff->nr_strength_pct = 50;

    if (ieq(merge_s, "Off")) eff->multi_frame = 0;
    else eff->multi_frame = atoi(merge_s);

    pidx = catalog_find_by_name(cat, profile_name);
    if (pidx < 0 && cat->count > 0) pidx = 0;
    eff->profile_idx = pidx;
    if (pidx >= 0) eff->profile = cat->profiles[pidx];
    else sl_profile_defaults(&eff->profile);

    /* Connect settings to processing behavior: modify effective profile. */
    {
        static const fx_t grain_vals[4] = { 0, 6554, 16384, 32768 }; /* 0,0.1,0.25,0.5 */
        eff->profile.grain_intensity = grain_vals[eff->grain_level < 0 ? 0 : eff->grain_level > 3 ? 3 : eff->grain_level];
    }
    eff->profile.halation_intensity = eff->halation ? fx_from_num_den(35,100) : 0;
    eff->profile.bloom = eff->bloom ? fx_from_num_den(25,100) : 0;
    eff->profile.push_pull = fx_from_int(eff->push_pull_ev);

    /* Contrast/saturation steps: -2..+2 => scale */
    {
        fx_t cscale = fx_from_num_den(100 + eff->contrast_steps * 12, 100);
        fx_t sscale = fx_from_num_den(100 + eff->saturation_steps * 15, 100);
        eff->profile.contrast = fx_mul(eff->profile.contrast, cscale);
        eff->profile.saturation = fx_mul(eff->profile.saturation, sscale);
    }

    if (eff->highlight_tone) {
        eff->profile.highlight_soft = fx_clamp01(eff->profile.highlight_soft + fx_from_num_den(20,100));
    }
    /* EV comp as exposure gain in push_pull (additive stops in linear light) */
    if (eff->ev_comp_milli != 0) {
        /* convert milli-EV to Q16 stops approx */
        eff->profile.push_pull += fx_from_num_den(eff->ev_comp_milli, 1000);
    }

    /* Chroma NR / luma NR from low light settings */
    eff->profile.chroma_nr = eff->chroma_nr ? fx_from_num_den(eff->nr_strength_pct, 100) : 0;
    eff->profile.luma_nr = fx_from_num_den(eff->nr_strength_pct, 120); /* milder */

    apply_wb_preset(&eff->profile, eff->wb_name);
    apply_tone_curve(&eff->profile, eff->tone_curve);

    sl_film_compile(&eff->film, &eff->profile);
}
/* ---- image processing ---- */

static int apply_denoise(sl_image *img, const ha_effective_t *eff) {
    sl_profile_t tmp = eff->profile;
    /* Map NR strength to denoise parameters. The engine's sl_denoise_apply
     * reads profile NR fields; we set them from effective settings. */
    tmp.luma_nr = fx_from_num_den(eff->nr_strength_pct, 100);
    tmp.chroma_nr = eff->chroma_nr ? fx_from_num_den(eff->nr_strength_pct, 100) : 0;
    if (eff->nr_strength_pct <= 0 && !eff->hot_pixel) return 0;
    sl_denoise_apply(img, &tmp);
    return 0;
}

static void apply_zebras_overlay(sl_image *img) {
    /* Simple zebra indicator: mark near-clipped highlights with magenta stripes. */
    int x, y;
    if (!img) return;
    for (y = 0; y < img->h; y++) {
        for (x = 0; x < img->w; x++) {
            unsigned char *px = img->data + (y * img->w + x) * 3;
            int r = px[0], g = px[1], b = px[2];
            if (r >= 250 && g >= 250 && b >= 250 && ((x + y) % 4 < 2)) {
                px[0] = 255; px[1] = 0; px[2] = 255;
            }
        }
    }
}

static int process_image_inplace(sl_image *img, const ha_effective_t *eff, uint32_t seed) {
    if (!img || !eff) return -1;
    apply_denoise(img, eff);
    sl_film_render_image(&eff->film, img, seed);
    if (eff->show_zebras) apply_zebras_overlay(img);
    return 0;
}

static int develop_cr2(const char *cr2_path, sl_image **out_img) {
    int rc;
    if (!cr2_path || !out_img) return -1;
    *out_img = NULL;
    rc = sl_raw_develop_file(cr2_path, out_img);
    return rc;
}

static int write_ppm(const char *path, sl_image *img) {
    return sl_image_write_ppm(img, path);
}

static int write_jpeg_file(const char *path, sl_image *img, int quality) {
    int ok;
    if (!path || !img) return -1;
    ok = sl_jpeg_write(path, img->data, img->w * 3, img->w, img->h, quality, NULL);
    return ok ? 0 : -1;
}

/* ---- GUI rendering ---- */
static int save_gui_screen(const sl_gui_app_t *app, const char *path) {
    return sl_gui_render_ppm(app, path);
}

/* ---- report ---- */
static void print_effective(const ha_effective_t *eff) {
    printf("effective:\n");
    printf("  profile: %s\n", eff->profile.name[0] ? eff->profile.name : "(default)");
    printf("  push_pull_ev: %d\n", eff->push_pull_ev);
    printf("  ev_comp_milli: %d\n", eff->ev_comp_milli);
    printf("  grain_level: %d  halation: %d  bloom: %d\n", eff->grain_level, eff->halation, eff->bloom);
    printf("  nr_strength_pct: %d  chroma_nr: %d  hot_pixel: %d\n", eff->nr_strength_pct, eff->chroma_nr, eff->hot_pixel);
    printf("  wb: %s  tone_curve: %s\n", eff->wb_name ? eff->wb_name : "", eff->tone_curve ? eff->tone_curve : "");
    printf("  contrast_steps: %d  saturation_steps: %d\n", eff->contrast_steps, eff->saturation_steps);
    printf("  highlight_tone: %d  zebras: %d\n", eff->highlight_tone, eff->show_zebras);
}

static void print_capabilities(const sl_gui_app_t *app) {
    printf("capabilities:\n");
    printf("  live_view_supported: %d\n", app->live_view.supported);
    printf("  live_view_reason: %s\n", app->live_view.reason ? app->live_view.reason : "");
    printf("  fusion_capability: %d\n", app->capabilities[SL_GUI_CAP_FUSION]);
    printf("  fusion_gated: %s\n", app->capabilities[SL_GUI_CAP_FUSION] ? "no" : "yes");
}

/* ---- config sync from GUI ---- */
static void sync_config_from_gui(sl_config_t *cfg, const sl_gui_app_t *gui, const ha_catalog_t *cat) {
    const char *pname;
    int pidx;
    if (!cfg || !gui) return;
    sl_config_defaults(cfg);
    pname = gui_choice_str(gui, "emulsion", "profile");
    pidx = catalog_find_by_name(cat, pname);
    if (pidx >= 0) {
        cfg->profile_index = pidx;
        snprintf(cfg->profile_name, sizeof(cfg->profile_name), "%s", cat->profiles[pidx].name);
    }
    cfg->me_mode = 1; /* avg default */
    cfg->me_frames = 1;
    cfg->nr_strength = fx_from_num_den(
        ieq(gui_choice_str(gui,"low_light","nr_strength"),"Off")?0:
        ieq(gui_choice_str(gui,"low_light","nr_strength"),"Low")?25:
        ieq(gui_choice_str(gui,"low_light","nr_strength"),"High")?80:50, 100);
    cfg->raw_preserve = 1;
    cfg->output_quality = 2;
    cfg->show_histogram = 1;
    cfg->show_exposure = 1;
    cfg->show_profile = 1;
    cfg->downscale_mode = 2;
    cfg->blend_intensity = FX_ONE;
}
/* ---- demo / commands ---- */

static int cmd_gui_dump(const char *out_dir) {
    sl_gui_app_t app;
    char path[512];
    int n = 0;
    if (!out_dir) return 2;
    ha_mkdir_p(out_dir);
    sl_gui_init(&app);
    snprintf(path, sizeof(path), "%s/home.ppm", out_dir);
    if (save_gui_screen(&app, path) == 0) n++;
    /* open emulsion */
    sl_gui_init(&app);
    app.home_focus = 0; app.home_index = 0; sl_gui_handle_event(&app, SL_GUI_SET);
    snprintf(path, sizeof(path), "%s/emulsion.ppm", out_dir);
    if (save_gui_screen(&app, path) == 0) n++;
    /* fusion gated */
    sl_gui_init(&app);
    app.home_focus = 1; app.home_index = 1; sl_gui_handle_event(&app, SL_GUI_SET);
    snprintf(path, sizeof(path), "%s/fusion_gated.ppm", out_dir);
    if (save_gui_screen(&app, path) == 0) n++;
    /* live view unavailable */
    sl_gui_init(&app);
    { int i; for (i = 0; i < app.tile_count; i++) sl_gui_handle_event(&app, SL_GUI_DOWN); }
    sl_gui_handle_event(&app, SL_GUI_SET);
    snprintf(path, sizeof(path), "%s/live_view_unavailable.ppm", out_dir);
    if (save_gui_screen(&app, path) == 0) n++;
    printf("gui_dump: %d screens -> %s\n", n, out_dir);
    return n >= 4 ? 0 : 1;
}

static uint32_t fnv1a_file(const char *path) {
    FILE *f = fopen(path, "rb");
    unsigned char buf[4096];
    size_t n;
    uint32_t h = 2166136261u;
    if (!f) return 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        size_t i; for (i = 0; i < n; i++) { h ^= buf[i]; h *= 16777619u; }
    }
    fclose(f);
    return h;
}

static int cmd_selftest(const char *out_dir) {
    sl_gui_app_t app;
    ha_catalog_t cat;
    ha_effective_t eff;
    sl_config_t cfg, cfg2;
    sl_config_report_t rep;
    char path[512];
    int ok = 1;

    if (out_dir) ha_mkdir_p(out_dir);
    memset(&cat, 0, sizeof(cat));
    /* catalog may be empty in selftest if profiles not found; still test GUI+config */
    sl_gui_init(&app);

    /* Capability gating preserved */
    if (app.live_view.supported != 0) { printf("FAIL: live_view supported\n"); ok = 0; }
    if (app.capabilities[SL_GUI_CAP_FUSION] != 0) { printf("FAIL: fusion capability enabled\n"); ok = 0; }
    {
        const char *msg = sl_gui_activate_live_view(&app);
        if (!msg || strstr(msg, "Unavailable") == NULL) { printf("FAIL: live view not gated\n"); ok = 0; }
    }
    {
        /* Fusion items must be unavailable */
        const sl_gui_item_t *it = sl_gui_find_item(&app, "fusion", "fusion_mode");
        if (!it || sl_gui_item_is_available(&app, it)) { printf("FAIL: fusion item available\n"); ok = 0; }
    }
    print_capabilities(&app);

    /* Config defaults + round-trip */
    sl_config_defaults(&cfg);
    cfg.profile_index = 3;
    snprintf(cfg.profile_name, sizeof(cfg.profile_name), "Portra 400");
    cfg.nr_strength = fx_from_num_den(25, 100);
    cfg.show_histogram = 1;
    if (out_dir) {
        snprintf(path, sizeof(path), "%s/selftest.cfg", out_dir);
        if (sl_config_save_file(&cfg, path, NULL) != SL_CFG_OK) { printf("FAIL: config save\n"); ok = 0; }
        memset(&rep, 0, sizeof(rep));
        if (sl_config_load_file(&cfg2, path, NULL, &rep) != SL_CFG_OK) { printf("FAIL: config load\n"); ok = 0; }
        if (cfg2.profile_index != 3) { printf("FAIL: config round-trip profile_index\n"); ok = 0; }
        if (strcmp(cfg2.profile_name, "Portra 400") != 0) { printf("FAIL: config round-trip name\n"); ok = 0; }
    }

    /* GUI settings map to effective processing params */
    sl_gui_init(&app);
    /* set grain to High (index 3), halation on, bloom on, push/pull +2 EV (index 4) */
    {
        sl_gui_item_t *it;
        it = sl_gui_find_item_mut(&app, "emulsion", "grain"); if (it) it->value_index = 3;
        it = sl_gui_find_item_mut(&app, "emulsion", "halation"); if (it) it->value_index = 1;
        it = sl_gui_find_item_mut(&app, "emulsion", "bloom"); if (it) it->value_index = 1;
        it = sl_gui_find_item_mut(&app, "emulsion", "push_pull"); if (it) it->value_index = 4;
        it = sl_gui_find_item_mut(&app, "develop", "contrast"); if (it) it->value_index = 4; /* +2 */
        it = sl_gui_find_item_mut(&app, "low_light", "nr_strength"); if (it) it->value_index = 3; /* High */
    }
    ha_build_effective(&eff, &app, &cat);
    if (eff.grain_level != 3) { printf("FAIL: grain mapping\n"); ok = 0; }
    if (eff.halation != 1) { printf("FAIL: halation mapping\n"); ok = 0; }
    if (eff.bloom != 1) { printf("FAIL: bloom mapping\n"); ok = 0; }
    if (eff.push_pull_ev != 2) { printf("FAIL: push_pull mapping\n"); ok = 0; }
    if (eff.contrast_steps != 2) { printf("FAIL: contrast mapping\n"); ok = 0; }
    if (eff.nr_strength_pct != 80) { printf("FAIL: nr mapping\n"); ok = 0; }
    print_effective(&eff);

    /* GUI dump */
    if (out_dir) {
        snprintf(path, sizeof(path), "%s/gui", out_dir);
        if (cmd_gui_dump(path) != 0) { printf("FAIL: gui dump\n"); ok = 0; }
    }

    printf("selftest: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

static int process_cr2_with_settings(const char *cr2, const char *out_dir, const char *label,
                                     const sl_gui_app_t *gui, const ha_catalog_t *cat) {
    ha_effective_t eff;
    sl_image *img = NULL;
    char path[512];
    int rc;
    uint32_t h;

    ha_build_effective(&eff, gui, cat);
    printf("\n[%s]\n", label);
    print_effective(&eff);
    rc = develop_cr2(cr2, &img);
    if (rc != 0 || !img) {
        printf("  develop: FAILED rc=%d\n", rc);
        if (img) sl_image_free(img);
        return 1;
    }
    printf("  developed: %dx%d\n", img->w, img->h);
    process_image_inplace(img, &eff, 0x534C414Cu); /* 'SLAL' */
    snprintf(path, sizeof(path), "%s/%s.ppm", out_dir, label);
    if (write_ppm(path, img) != 0) { printf("  write ppm failed\n"); sl_image_free(img); return 1; }
    h = fnv1a_file(path);
    printf("  ppm: %s fnv1a=%08x\n", path, h);
    snprintf(path, sizeof(path), "%s/%s.jpg", out_dir, label);
    if (write_jpeg_file(path, img, 90) != 0) { printf("  write jpg failed\n"); sl_image_free(img); return 1; }
    printf("  jpg: %s fnv1a=%08x\n", path, fnv1a_file(path));
    sl_image_free(img);
    return 0;
}

static int cmd_demo(const char *cr2, const char *out_dir, const char *profiles_dir) {
    sl_gui_app_t gui;
    ha_catalog_t cat;
    sl_config_t cfg;
    char path[512];
    uint32_t h_a, h_b, h_c;
    int ok = 1;

    if (!cr2 || !out_dir) return 2;
    ha_mkdir_p(out_dir);
    memset(&cat, 0, sizeof(cat));
    catalog_load(&cat, profiles_dir);
    printf("catalog: %d profiles\n", cat.count);

    sl_gui_init(&gui);
    print_capabilities(&gui);
    if (gui.live_view.supported != 0 || gui.capabilities[SL_GUI_CAP_FUSION] != 0) {
        printf("FAIL: capability gating violated\n"); ok = 0;
    }

    /* Baseline render */
    if (process_cr2_with_settings(cr2, out_dir, "01_baseline", &gui, &cat) != 0) ok = 0;
    snprintf(path, sizeof(path), "%s/01_baseline.ppm", out_dir); h_a = fnv1a_file(path);

    /* Change settings: different profile, high grain, halation, bloom, push+2, contrast+2 */
    sl_gui_init(&gui);
    {
        sl_gui_item_t *it;
        it = sl_gui_find_item_mut(&gui, "emulsion", "profile");
        if (it) { /* pick a different profile if available */ it->value_index = (it->option_count > 1) ? 1 : 0; }
        it = sl_gui_find_item_mut(&gui, "emulsion", "grain"); if (it) it->value_index = 3;
        it = sl_gui_find_item_mut(&gui, "emulsion", "halation"); if (it) it->value_index = 1;
        it = sl_gui_find_item_mut(&gui, "emulsion", "bloom"); if (it) it->value_index = 1;
        it = sl_gui_find_item_mut(&gui, "emulsion", "push_pull"); if (it) it->value_index = 4; /* +2 */
        it = sl_gui_find_item_mut(&gui, "develop", "contrast"); if (it) it->value_index = 4;
        it = sl_gui_find_item_mut(&gui, "develop", "saturation"); if (it) it->value_index = 4;
        it = sl_gui_find_item_mut(&gui, "develop", "tone_curve"); if (it) it->value_index = 3; /* Filmic */
    }
    if (process_cr2_with_settings(cr2, out_dir, "02_filmic_strong", &gui, &cat) != 0) ok = 0;
    snprintf(path, sizeof(path), "%s/02_filmic_strong.ppm", out_dir); h_b = fnv1a_file(path);

    /* Third setting: B&W-ish via low saturation, NR high, cool WB */
    sl_gui_init(&gui);
    {
        sl_gui_item_t *it;
        it = sl_gui_find_item_mut(&gui, "develop", "saturation"); if (it) it->value_index = 0; /* -2 */
        it = sl_gui_find_item_mut(&gui, "develop", "white_balance"); if (it) it->value_index = 3; /* Tungsten */
        it = sl_gui_find_item_mut(&gui, "develop", "tone_curve"); if (it) it->value_index = 2; /* Hard */
        it = sl_gui_find_item_mut(&gui, "low_light", "nr_strength"); if (it) it->value_index = 3; /* High */
        it = sl_gui_find_item_mut(&gui, "low_light", "chroma_nr"); if (it) it->value_index = 1;
    }
    if (process_cr2_with_settings(cr2, out_dir, "03_hard_tungsten_nr", &gui, &cat) != 0) ok = 0;
    snprintf(path, sizeof(path), "%s/03_hard_tungsten_nr.ppm", out_dir); h_c = fnv1a_file(path);

    printf("\noutput hashes:\n  01=%08x\n  02=%08x\n  03=%08x\n", h_a, h_b, h_c);
    if (h_a == 0 || h_b == 0 || h_c == 0) { printf("FAIL: missing outputs\n"); ok = 0; }
    if (h_a == h_b) { printf("FAIL: settings change (01 vs 02) did not affect output\n"); ok = 0; }
    if (h_a == h_c) { printf("FAIL: settings change (01 vs 03) did not affect output\n"); ok = 0; }
    if (h_b == h_c) { printf("FAIL: settings change (02 vs 03) did not affect output\n"); ok = 0; }

    /* Config persistence */
    sync_config_from_gui(&cfg, &gui, &cat);
    snprintf(path, sizeof(path), "%s/host_alpha.cfg", out_dir);
    if (sl_config_save_file(&cfg, path, NULL) != SL_CFG_OK) { printf("FAIL: config save\n"); ok = 0; }
    else {
        sl_config_t loaded; sl_config_report_t rep;
        memset(&rep, 0, sizeof(rep));
        if (sl_config_load_file(&loaded, path, NULL, &rep) == SL_CFG_OK) {
            printf("config: saved+loaded ok profile_index=%d name=%s\n", loaded.profile_index, loaded.profile_name);
        } else { printf("FAIL: config load\n"); ok = 0; }
    }

    /* GUI screenshots */
    snprintf(path, sizeof(path), "%s/gui", out_dir);
    if (cmd_gui_dump(path) != 0) ok = 0;

    printf("\ndemo: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
/* ---- CLI ---- */

static void usage(void) {
    printf("sl_host_alpha - Silver Lantern host alpha integration\n\n");
    printf("Commands:\n");
    printf("  selftest [--out <dir>]\n");
    printf("  gui-dump --out <dir>\n");
    printf("  demo --cr2 <file.CR2> --out <dir> [--profiles <dir>]\n");
    printf("  render --cr2 <file.CR2> --out <dir> [--profiles <dir>] [--config <file>]\n");
    printf("\nDemonstrates: native GUI + config backend + photography engine integration.\n");
}

static const char *arg_get(int argc, char **argv, const char *key) {
    int i;
    for (i = 1; i + 1 < argc; i++) if (strcmp(argv[i], key) == 0) return argv[i + 1];
    return NULL;
}

static int cmd_render(const char *cr2, const char *out_dir, const char *profiles_dir, const char *config_path) {
    sl_gui_app_t gui;
    ha_catalog_t cat;
    sl_config_t cfg;
    char path[512];
    int ok = 1;

    if (!cr2 || !out_dir) return 2;
    ha_mkdir_p(out_dir);
    memset(&cat, 0, sizeof(cat));
    catalog_load(&cat, profiles_dir);
    sl_gui_init(&gui);
    sl_config_defaults(&cfg);

    if (config_path) {
        sl_config_report_t rep; memset(&rep, 0, sizeof(rep));
        int rc = sl_config_load_file(&cfg, config_path, NULL, &rep);
        if (rc == SL_CFG_OK) printf("config loaded: %s\n", config_path);
        else printf("config load: %s (using defaults)\n", sl_config_strerror(rc));
        /* apply config profile to GUI if possible */
        if (cfg.profile_name[0]) {
            sl_gui_item_t *it = sl_gui_find_item_mut(&gui, "emulsion", "profile");
            if (it && it->kind == SL_GUI_ITEM_CHOICE) {
                int i; for (i = 0; i < it->option_count; i++) {
                    if (it->options[i] && ieq(it->options[i], cfg.profile_name)) { it->value_index = i; break; }
                }
            }
        }
    }

    /* apply NR from config to GUI */
    {
        sl_gui_item_t *it = sl_gui_find_item_mut(&gui, "low_light", "nr_strength");
        int pct = (int)(cfg.nr_strength * 100 / FX_ONE);
        if (it) { if (pct <= 0) it->value_index = 0; else if (pct <= 25) it->value_index = 1; else if (pct <= 60) it->value_index = 2; else it->value_index = 3; }
    }

    print_capabilities(&gui);
    if (process_cr2_with_settings(cr2, out_dir, "render", &gui, &cat) != 0) ok = 0;

    sync_config_from_gui(&cfg, &gui, &cat);
    snprintf(path, sizeof(path), "%s/render.cfg", out_dir);
    sl_config_save_file(&cfg, path, NULL);

    snprintf(path, sizeof(path), "%s/gui", out_dir);
    if (cmd_gui_dump(path) != 0) ok = 0;

    printf("render: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    const char *cmd;
    const char *cr2, *out, *profiles, *config;
    int rc;

    sl_color_init();
    platform_host_reset();

    if (argc < 2) { usage(); return 2; }
    cmd = argv[1];
    cr2 = arg_get(argc, argv, "--cr2");
    out = arg_get(argc, argv, "--out");
    profiles = arg_get(argc, argv, "--profiles");
    config = arg_get(argc, argv, "--config");

    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        usage(); return 0;
    } else if (strcmp(cmd, "selftest") == 0) {
        rc = cmd_selftest(out ? out : "host_alpha_out/selftest");
    } else if (strcmp(cmd, "gui-dump") == 0) {
        if (!out) { fprintf(stderr, "--out required\n"); return 2; }
        rc = cmd_gui_dump(out);
    } else if (strcmp(cmd, "demo") == 0) {
        if (!cr2 || !out) { fprintf(stderr, "demo requires --cr2 and --out\n"); return 2; }
        rc = cmd_demo(cr2, out, profiles);
    } else if (strcmp(cmd, "render") == 0) {
        if (!cr2 || !out) { fprintf(stderr, "render requires --cr2 and --out\n"); return 2; }
        rc = cmd_render(cr2, out, profiles, config);
    } else {
        fprintf(stderr, "unknown command: %s\n", cmd);
        usage(); return 2;
    }

    return rc;
}
