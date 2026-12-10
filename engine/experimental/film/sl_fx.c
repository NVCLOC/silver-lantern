/* sl_fx.c — see sl_fx.h. Experimental film look engine. GPLv2. Part of Silver Lantern.
 *
 * Per-pixel work is integer Q16.16 + LUT. Floating point appears only in
 * sl_fx_compile (tone-curve bake) and sl_fx_parse (parameter text), i.e. setup.
 */
#include "sl_fx.h"
#include "../../src/color.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ defaults */

void sl_fx_defaults(sl_fx_params_t *p) {
    memset(p, 0, sizeof *p);
    p->exposure = 0;
    p->contrast = FX_ONE;
    p->pivot = (fx_t)(0.18 * (double)FX_ONE + 0.5);
    p->toe = 0;
    p->shoulder = (fx_t)(0.70 * (double)FX_ONE + 0.5);
    p->saturation = FX_ONE;
    p->hue_shift = 0;
    p->shadow_tint[0] = p->shadow_tint[1] = p->shadow_tint[2] = FX_ONE;
    p->shadow_strength = 0;
    p->highlight_tint[0] = p->highlight_tint[1] = p->highlight_tint[2] = FX_ONE;
    p->highlight_strength = 0;
    p->wb[0] = p->wb[1] = p->wb[2] = FX_ONE;
    p->ccm.m[0] = FX_ONE; p->ccm.m[1] = 0;        p->ccm.m[2] = 0;
    p->ccm.m[3] = 0;      p->ccm.m[4] = FX_ONE;   p->ccm.m[5] = 0;
    p->ccm.m[6] = 0;      p->ccm.m[7] = 0;        p->ccm.m[8] = FX_ONE;
    p->is_bw = 0;
    p->halation_intensity = 0;
    p->halation_radius = fx_from_int(3);
    p->halation_threshold = (fx_t)(0.80 * (double)FX_ONE + 0.5);
    p->halation_red_shift = (fx_t)(0.25 * (double)FX_ONE + 0.5);
    p->bloom_intensity = 0;
    p->bloom_radius = fx_from_int(4);
    p->bloom_threshold = (fx_t)(0.65 * (double)FX_ONE + 0.5);
    p->bloom_veil = 0;
    p->bloom_veil_radius = fx_from_int(12);
    p->bloom_veil_threshold = (fx_t)(0.55 * (double)FX_ONE + 0.5);
    p->grain_intensity = 0;
    p->grain_size = FX_ONE;
    p->grain_shadow_boost = 0;
    p->grain_highlight_falloff = 0;
}

int sl_fx_from_profile(sl_fx_params_t *p, const sl_profile_t *prof) {
    if (!p || !prof) return -1;
    sl_fx_defaults(p);
    p->exposure = prof->push_pull;
    p->contrast = prof->contrast;
    p->toe = prof->shadow_lift;
    p->shoulder = prof->highlight_soft;
    p->saturation = prof->saturation;
    p->hue_shift = prof->hue_shift;
    p->wb[0] = prof->wb_r;
    p->wb[1] = prof->wb_g;
    p->wb[2] = prof->wb_b;
    p->ccm = prof->ccm;
    p->is_bw = prof->is_bw;
    p->halation_intensity = prof->halation_intensity;
    p->halation_radius = prof->halation_radius;
    p->bloom_intensity = prof->bloom;
    p->grain_intensity = prof->grain_intensity;
    p->grain_size = prof->grain_size;
    /* The experimental model always expresses the shadow response; these two keep
     * the profile's grain amount but add the exposure-dependent shape that the
     * frozen grain stage does not have. */
    p->grain_shadow_boost = (fx_t)(0.60 * (double)FX_ONE + 0.5);
    p->grain_highlight_falloff = (fx_t)(0.70 * (double)FX_ONE + 0.5);
    sl_fx_sanitize(p);
    return 0;
}

int sl_fx_apply_look(sl_fx_params_t *p, sl_fx_look_t look) {
    if (!p) return -1;
    switch (look) {
    case SL_FX_LOOK_NEUTRAL:
        return 0;
    case SL_FX_LOOK_WARM_PRINT:
        p->shadow_tint[0] = (fx_t)(1.025 * (double)FX_ONE + 0.5);
        p->shadow_tint[1] = FX_ONE;
        p->shadow_tint[2] = (fx_t)(0.975 * (double)FX_ONE + 0.5);
        p->shadow_strength = (fx_t)(0.30 * (double)FX_ONE + 0.5);
        p->highlight_tint[0] = (fx_t)(1.035 * (double)FX_ONE + 0.5);
        p->highlight_tint[1] = (fx_t)(1.005 * (double)FX_ONE + 0.5);
        p->highlight_tint[2] = (fx_t)(0.950 * (double)FX_ONE + 0.5);
        p->highlight_strength = (fx_t)(0.45 * (double)FX_ONE + 0.5);
        if (p->shoulder < (fx_t)(0.75 * (double)FX_ONE + 0.5))
            p->shoulder = (fx_t)(0.75 * (double)FX_ONE + 0.5);
        return 0;
    case SL_FX_LOOK_TUNGSTEN_NIGHT:
        p->shadow_tint[0] = (fx_t)(0.960 * (double)FX_ONE + 0.5);
        p->shadow_tint[1] = FX_ONE;
        p->shadow_tint[2] = (fx_t)(1.090 * (double)FX_ONE + 0.5);
        p->shadow_strength = (fx_t)(0.50 * (double)FX_ONE + 0.5);
        p->highlight_tint[0] = (fx_t)(1.030 * (double)FX_ONE + 0.5);
        p->highlight_tint[1] = FX_ONE;
        p->highlight_tint[2] = (fx_t)(0.970 * (double)FX_ONE + 0.5);
        p->highlight_strength = (fx_t)(0.25 * (double)FX_ONE + 0.5);
        if (p->halation_intensity < (fx_t)(0.30 * (double)FX_ONE + 0.5))
            p->halation_intensity = (fx_t)(0.30 * (double)FX_ONE + 0.5);
        if (p->bloom_intensity < (fx_t)(0.25 * (double)FX_ONE + 0.5))
            p->bloom_intensity = (fx_t)(0.25 * (double)FX_ONE + 0.5);
        p->grain_shadow_boost = (fx_t)(0.70 * (double)FX_ONE + 0.5);
        return 0;
    case SL_FX_LOOK_SLIDE:
        if (p->contrast < (fx_t)(1.18 * (double)FX_ONE + 0.5))
            p->contrast = (fx_t)(1.18 * (double)FX_ONE + 0.5);
        if (p->saturation < (fx_t)(1.12 * (double)FX_ONE + 0.5))
            p->saturation = (fx_t)(1.12 * (double)FX_ONE + 0.5);
        p->shoulder = (fx_t)(0.30 * (double)FX_ONE + 0.5);
        p->highlight_strength = (fx_t)(0.15 * (double)FX_ONE + 0.5);
        return 0;
    case SL_FX_LOOK_PRESS_MONO:
        p->is_bw = 1;
        if (p->contrast < (fx_t)(1.10 * (double)FX_ONE + 0.5))
            p->contrast = (fx_t)(1.10 * (double)FX_ONE + 0.5);
        if (p->grain_size < (fx_t)(1.60 * (double)FX_ONE + 0.5))
            p->grain_size = (fx_t)(1.60 * (double)FX_ONE + 0.5);
        if (p->grain_intensity < (fx_t)(0.45 * (double)FX_ONE + 0.5))
            p->grain_intensity = (fx_t)(0.45 * (double)FX_ONE + 0.5);
        p->grain_shadow_boost = (fx_t)(0.80 * (double)FX_ONE + 0.5);
        return 0;
    }
    return -1;
}

/* ------------------------------------------------------------------ parameters */

static fx_t fx_clamp_range(fx_t v, double lo, double hi) {
    fx_t a = (fx_t)(lo * (double)FX_ONE + (lo < 0 ? -0.5 : 0.5));
    fx_t b = (fx_t)(hi * (double)FX_ONE + (hi < 0 ? -0.5 : 0.5));
    if (v < a) return a;
    if (v > b) return b;
    return v;
}

void sl_fx_sanitize(sl_fx_params_t *p) {
    int i;
    if (!p) return;
    p->exposure = fx_clamp_range(p->exposure, -6.0, 6.0);
    p->contrast = fx_clamp_range(p->contrast, 0.10, 3.0);
    p->pivot = fx_clamp_range(p->pivot, 0.02, 0.50);
    p->toe = fx_clamp_range(p->toe, 0.0, 1.0);
    p->shoulder = fx_clamp_range(p->shoulder, 0.0, 1.0);
    p->saturation = fx_clamp_range(p->saturation, 0.0, 3.0);
    p->hue_shift = fx_clamp_range(p->hue_shift, -1.0, 1.0);
    for (i = 0; i < 3; i++) {
        p->shadow_tint[i] = fx_clamp_range(p->shadow_tint[i], 0.5, 1.5);
        p->highlight_tint[i] = fx_clamp_range(p->highlight_tint[i], 0.5, 1.5);
        p->wb[i] = fx_clamp_range(p->wb[i], 0.25, 4.0);
    }
    p->shadow_strength = fx_clamp_range(p->shadow_strength, 0.0, 1.0);
    p->highlight_strength = fx_clamp_range(p->highlight_strength, 0.0, 1.0);
    p->halation_intensity = fx_clamp_range(p->halation_intensity, 0.0, 1.0);
    p->halation_radius = fx_clamp_range(p->halation_radius, 0.0, (double)SL_FX_MAX_BLUR);
    p->halation_threshold = fx_clamp_range(p->halation_threshold, 0.0, 0.999);
    p->halation_red_shift = fx_clamp_range(p->halation_red_shift, 0.0, 1.0);
    p->bloom_intensity = fx_clamp_range(p->bloom_intensity, 0.0, 1.0);
    p->bloom_radius = fx_clamp_range(p->bloom_radius, 0.0, (double)SL_FX_MAX_BLUR);
    p->bloom_threshold = fx_clamp_range(p->bloom_threshold, 0.0, 0.999);
    p->bloom_veil = fx_clamp_range(p->bloom_veil, 0.0, 1.0);
    p->bloom_veil_radius = fx_clamp_range(p->bloom_veil_radius, 0.0, (double)SL_FX_MAX_BLUR);
    p->bloom_veil_threshold = fx_clamp_range(p->bloom_veil_threshold, 0.0, 0.999);
    p->grain_intensity = fx_clamp_range(p->grain_intensity, 0.0, 1.0);
    p->grain_size = fx_clamp_range(p->grain_size, 1.0, 8.0);
    p->grain_shadow_boost = fx_clamp_range(p->grain_shadow_boost, 0.0, 1.0);
    p->grain_highlight_falloff = fx_clamp_range(p->grain_highlight_falloff, 0.0, 1.0);
}

static int next_token(const char **scan, char *out, size_t cap) {
    const char *p = *scan;
    size_t n = 0;
    while (*p == ' ' || *p == '\t' || *p == '\r') p++;
    if (!*p) { out[0] = '\0'; return 0; }
    while (*p && *p != ' ' && *p != '\t' && *p != '\r') {
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    *scan = p;
    return 1;
}

static int read_nums(const char *s, double *v, int n) {
    char *end;
    int i;
    for (i = 0; i < n; i++) {
        v[i] = strtod(s, &end);
        if (end == s) return -1;
        s = end;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    return *s == '\0' ? 0 : -1;
}

int sl_fx_parse(sl_fx_params_t *p, const char *text) {
    const char *line;
    if (!p || !text) return -1;
    line = text;
    while (*line) {
        const char *eol = strchr(line, '\n');
        size_t n = eol ? (size_t)(eol - line) : strlen(line);
        char buf[320];
        char key[32];
        const char *rest;
        double v[9];
        int k;
        if (n >= sizeof buf) return -1;
        memcpy(buf, line, n);
        buf[n] = '\0';
        line = eol ? eol + 1 : line + n;
        if (buf[0] == '#' || buf[0] == '\0') continue;
        {
            const char *scan = buf;
            if (!next_token(&scan, key, sizeof key)) continue;
            rest = scan;
        }
        if (key[0] == '#') continue;

        if (!strcmp(key, "exposure"))      { if (read_nums(rest,v,1)) return -1; p->exposure = (fx_t)(v[0]*(double)FX_ONE + (v[0]<0?-0.5:0.5)); }
        else if (!strcmp(key, "contrast")) { if (read_nums(rest,v,1)) return -1; p->contrast = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "pivot"))    { if (read_nums(rest,v,1)) return -1; p->pivot = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "toe"))      { if (read_nums(rest,v,1)) return -1; p->toe = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "shoulder")) { if (read_nums(rest,v,1)) return -1; p->shoulder = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "saturation")) { if (read_nums(rest,v,1)) return -1; p->saturation = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "hue_shift")) { if (read_nums(rest,v,1)) return -1; p->hue_shift = (fx_t)(v[0]*(double)FX_ONE + (v[0]<0?-0.5:0.5)); }
        else if (!strcmp(key, "shadow_tint")) { if (read_nums(rest,v,3)) return -1; for (k=0;k<3;k++) p->shadow_tint[k] = (fx_t)(v[k]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "shadow_strength")) { if (read_nums(rest,v,1)) return -1; p->shadow_strength = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "highlight_tint")) { if (read_nums(rest,v,3)) return -1; for (k=0;k<3;k++) p->highlight_tint[k] = (fx_t)(v[k]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "highlight_strength")) { if (read_nums(rest,v,1)) return -1; p->highlight_strength = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "wb"))       { if (read_nums(rest,v,3)) return -1; for (k=0;k<3;k++) p->wb[k] = (fx_t)(v[k]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "ccm"))      { if (read_nums(rest,v,9)) return -1; for (k=0;k<9;k++) p->ccm.m[k] = (fx_t)(v[k]*(double)FX_ONE + (v[k]<0?-0.5:0.5)); }
        else if (!strcmp(key, "is_bw"))    { if (read_nums(rest,v,1)) return -1; p->is_bw = v[0] != 0.0; }
        else if (!strcmp(key, "halation_intensity")) { if (read_nums(rest,v,1)) return -1; p->halation_intensity = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "halation_radius")) { if (read_nums(rest,v,1)) return -1; p->halation_radius = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "halation_threshold")) { if (read_nums(rest,v,1)) return -1; p->halation_threshold = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "halation_red_shift")) { if (read_nums(rest,v,1)) return -1; p->halation_red_shift = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "bloom_intensity")) { if (read_nums(rest,v,1)) return -1; p->bloom_intensity = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "bloom_radius")) { if (read_nums(rest,v,1)) return -1; p->bloom_radius = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "bloom_threshold")) { if (read_nums(rest,v,1)) return -1; p->bloom_threshold = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "bloom_veil")) { if (read_nums(rest,v,1)) return -1; p->bloom_veil = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "bloom_veil_radius")) { if (read_nums(rest,v,1)) return -1; p->bloom_veil_radius = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "bloom_veil_threshold")) { if (read_nums(rest,v,1)) return -1; p->bloom_veil_threshold = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "grain_intensity")) { if (read_nums(rest,v,1)) return -1; p->grain_intensity = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "grain_size")) { if (read_nums(rest,v,1)) return -1; p->grain_size = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "grain_shadow_boost")) { if (read_nums(rest,v,1)) return -1; p->grain_shadow_boost = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        else if (!strcmp(key, "grain_highlight_falloff")) { if (read_nums(rest,v,1)) return -1; p->grain_highlight_falloff = (fx_t)(v[0]*(double)FX_ONE+0.5); }
        /* unknown keys are ignored on purpose (forward compatible) */
    }
    sl_fx_sanitize(p);
    return 0;
}

/* ------------------------------------------------------------------ tone curve */

/* Smooth min/max in log-exposure (stops). Both are monotone. */
static double softplus(double z) {
    return z > 30.0 ? z : log1p(exp(z));
}

/* Film-like characteristic curve:
 *   - exposure gain in stops (baked in),
 *   - contrast as the log-log slope around the pivot (toe-to-shoulder gamma),
 *   - smooth shoulder just below display white,
 *   - smooth toe at the black floor (film base + fog when toe > 0).
 * Monotone non-decreasing for contrast > 0 and finite shoulder width. */
static fx_t fx_tone_eval(const sl_fx_params_t *p, double x) {
    double gain = pow(2.0, p->exposure / (double)FX_ONE);
    double pivot = p->pivot / (double)FX_ONE;
    double c = p->contrast / (double)FX_ONE;
    double toe = p->toe / (double)FX_ONE;
    double sh = p->shoulder / (double)FX_ONE;
    double v, vmax, vmin, k, tl, y, e;
    e = x * gain;
    if (e < 1e-6) e = 1e-6;
    v = c * (log(e / pivot) / log(2.0));           /* stops relative to pivot */
    vmax = log(1.0 / pivot) / log(2.0);            /* display white in stops */
    vmin = log((1e-5 + 0.02 * toe) / pivot) / log(2.0);
    /* C1 shoulder: identity below the knee, then an exponential approach to
     * display white. White lands at vmax - 0.368*k, so a soft shoulder keeps
     * highlight separation instead of flatlining at 255. */
    k = 0.05 + 0.9 * sh;
    if (v > vmax - k) {
        double d = v - (vmax - k);
        v = (vmax - k) + k * (1.0 - exp(-d / k));
    }
    tl = 0.10;                                     /* toe softness, stops */
    v = vmin + tl * softplus((v - vmin) / tl);     /* smooth toe */
    y = pivot * pow(2.0, v);
    if (y < 0.0) y = 0.0;
    if (y > 1.0) y = 1.0;
    return (fx_t)(y * (double)FX_ONE + 0.5);
}

void sl_fx_compile(sl_fx_t *f, const sl_fx_params_t *p) {
    int i;
    memset(f, 0, sizeof *f);
    f->p = p;
    for (i = 0; i < SL_FX_TONE_N; i++)
        f->tone[i] = fx_tone_eval(p, (double)i / (double)(SL_FX_TONE_N - 1));
    f->r_hal = iclamp(fx_round(p->halation_radius), 0, SL_FX_MAX_BLUR);
    f->r_bloom = iclamp(fx_round(p->bloom_radius), 0, SL_FX_MAX_BLUR);
    f->r_veil = iclamp(fx_round(p->bloom_veil_radius), 0, SL_FX_MAX_BLUR);
    f->t_hal8 = iclamp(fx_round(fx_mul(p->halation_threshold, fx_from_int(255))), 0, 255);
    f->t_bloom8 = iclamp(fx_round(fx_mul(p->bloom_threshold, fx_from_int(255))), 0, 255);
    f->t_veil8 = iclamp(fx_round(fx_mul(p->bloom_veil_threshold, fx_from_int(255))), 0, 255);
    f->has_hal = p->halation_intensity > 0 && f->t_hal8 < 255;
    f->has_bloom = p->bloom_intensity > 0 && f->t_bloom8 < 255;
    f->has_veil = p->bloom_veil > 0 && f->t_veil8 < 255;
    f->has_grain = p->grain_intensity > 0;
    f->gs = fx_round(p->grain_size);
    if (f->gs < 1) f->gs = 1;
}

/* ------------------------------------------------------------------ pixel stage */

fx_t sl_fx_grain_weight(const sl_fx_params_t *p, fx_t luma) {
    fx_t L = fx_clamp01(luma);
    fx_t d = FX_ONE - L;
    fx_t shadow_term = FX_ONE - fx_mul(fx_from_num_den(65, 100), L);
    fx_t hi_term = FX_ONE - fx_mul(fx_mul(L, L), p->grain_highlight_falloff);
    fx_t boost_term = FX_ONE + fx_mul(fx_mul(fx_from_num_den(1, 2),
                                             fx_mul(d, fx_mul(d, d))),
                                      p->grain_shadow_boost);
    /* 0.5 peak scale leaves headroom for the shadow boost instead of clamping. */
    fx_t w = fx_mul(fx_from_num_den(1, 2), fx_mul(fx_mul(shadow_term, hi_term), boost_term));
    return fx_clamp01(w);
}

void sl_fx_pixel(const sl_fx_t *f, fx_t *r, fx_t *g, fx_t *b) {
    const sl_fx_params_t *p = f->p;
    fx_t y;
    sl_wb_apply(p->wb[0], p->wb[1], p->wb[2], r, g, b);
    sl_ccm_apply(&p->ccm, r, g, b);
    *r = fx_lut_lookup(f->tone, SL_FX_TONE_N, *r);
    *g = fx_lut_lookup(f->tone, SL_FX_TONE_N, *g);
    *b = fx_lut_lookup(f->tone, SL_FX_TONE_N, *b);

    y = sl_luma(*r, *g, *b);
    if (p->is_bw) {
        *r = *g = *b = y;
        return;
    }
    *r = fx_clamp01(y + fx_mul(*r - y, p->saturation));
    *g = fx_clamp01(y + fx_mul(*g - y, p->saturation));
    *b = fx_clamp01(y + fx_mul(*b - y, p->saturation));
    if (p->hue_shift != 0) {
        fx_t h = p->hue_shift, rr = *r, gg = *g, bb = *b;
        *r = fx_clamp01(rr + fx_mul(gg - rr, h));
        *g = fx_clamp01(gg + fx_mul(bb - gg, h));
        *b = fx_clamp01(bb + fx_mul(rr - bb, h));
    }
    y = sl_luma(*r, *g, *b);

    if (p->shadow_strength > 0) {
        fx_t d = FX_ONE - y;
        fx_t w = fx_mul(fx_mul(d, d), p->shadow_strength);
        int c;
        fx_t ch[3];
        ch[0] = *r; ch[1] = *g; ch[2] = *b;
        for (c = 0; c < 3; c++) {
            fx_t gain = FX_ONE + fx_mul(w, p->shadow_tint[c] - FX_ONE);
            ch[c] = fx_clamp01(fx_mul(ch[c], gain));
        }
        *r = ch[0]; *g = ch[1]; *b = ch[2];
    }
    if (p->highlight_strength > 0) {
        fx_t w = fx_mul(fx_mul(y, y), p->highlight_strength);
        int c;
        fx_t ch[3];
        ch[0] = *r; ch[1] = *g; ch[2] = *b;
        for (c = 0; c < 3; c++) {
            fx_t gain = FX_ONE + fx_mul(w, p->highlight_tint[c] - FX_ONE);
            ch[c] = fx_clamp01(fx_mul(ch[c], gain));
        }
        *r = ch[0]; *g = ch[1]; *b = ch[2];
    }
}

/* ------------------------------------------------------------------ blur helpers */

/* Horizontal box blur over a scratch plane. `ox` is the plane's absolute x origin.
 * Taps clamp to the *image* bounds, so a tile and the whole image agree exactly.
 * The index is also clamped to the plane: halo columns beyond the image edge are
 * never read by a rectangle pixel (their influence radius ends at the halo). */
static void blur_h(const unsigned char *src, unsigned char *dst, int sw, int sh,
                   int r, int imgw, int ox) {
    int j, i, k, win = 2 * r + 1;
    for (j = 0; j < sh; j++) {
        const unsigned char *srow = src + (size_t)j * sw;
        unsigned char *drow = dst + (size_t)j * sw;
        for (i = 0; i < sw; i++) {
            int sum = 0, ax0 = ox + i;
            for (k = -r; k <= r; k++) {
                int ax = iclamp(ax0 + k, 0, imgw - 1);
                int idx = ax - ox;
                if (idx < 0) idx = 0;
                else if (idx >= sw) idx = sw - 1;
                sum += srow[idx];
            }
            drow[i] = (unsigned char)(sum / win);
        }
    }
}

/* Vertical counterpart; `oy` is the plane's absolute y origin. */
static void blur_v(const unsigned char *src, unsigned char *dst, int sw, int sh,
                   int r, int imgh, int oy) {
    int j, i, k, win = 2 * r + 1;
    for (j = 0; j < sh; j++) {
        int ay0 = oy + j;
        unsigned char *drow = dst + (size_t)j * sw;
        for (i = 0; i < sw; i++) {
            int sum = 0;
            for (k = -r; k <= r; k++) {
                int ay = iclamp(ay0 + k, 0, imgh - 1);
                int idx = ay - oy;
                if (idx < 0) idx = 0;
                else if (idx >= sh) idx = sh - 1;
                sum += src[(size_t)idx * sw + i];
            }
            drow[i] = (unsigned char)(sum / win);
        }
    }
}

/* Three box passes (a close Gaussian approximation). `mask` ends blurred.
 * `tmp` must be sw*sh bytes. */
static void blur3(unsigned char *mask, unsigned char *tmp, int sw, int sh,
                  int r, int imgw, int imgh, int ox, int oy) {
    if (r < 1) return;
    blur_h(mask, tmp, sw, sh, r, imgw, ox);
    blur_v(tmp, mask, sw, sh, r, imgh, oy);
    blur_h(mask, tmp, sw, sh, r, imgw, ox);
    blur_v(tmp, mask, sw, sh, r, imgh, oy);
    blur_h(mask, tmp, sw, sh, r, imgw, ox);
    blur_v(tmp, mask, sw, sh, r, imgh, oy);
}

static void build_mask(unsigned char *mask, const unsigned char *s, int sw, int sh, int t8) {
    int i, n = sw * sh;
    int span = 255 - t8;
    for (i = 0; i < n; i++) {
        int l = (s[3*i+0]*77 + s[3*i+1]*150 + s[3*i+2]*29) >> 8;
        mask[i] = (unsigned char)(l > t8 ? (l - t8) * 255 / span : 0);
    }
}

static uint32_t fx_hash32(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16; return x;
}

/* ------------------------------------------------------------------ renderer */

int sl_fx_render_rect(const sl_fx_t *f, const sl_image *src, sl_image *dst,
                      uint32_t seed, int x0, int y0, int w, int h) {
    const sl_fx_params_t *p;
    int W, H, halo, sw, sh, i, j, x, y;
    size_t np;
    unsigned char *s_plane = NULL, *w_plane = NULL;
    unsigned char *m_hal = NULL, *m_bloom = NULL, *m_veil = NULL, *tmp = NULL;
    int rmax = 0, i8;
    int rc = -1;

    if (!f || !f->p || !src || !dst || !src->data || !dst->data) return -1;
    if (src->w != dst->w || src->h != dst->h) return -1;
    W = src->w; H = src->h;
    if (w < 0 || h < 0) return -1;
    if (w == 0 || h == 0) return 0;
    if (x0 < 0 || y0 < 0 || x0 + w > W || y0 + h > H) return -1;
    p = f->p;

    if (f->has_hal) rmax = f->r_hal;
    if (f->has_bloom && f->r_bloom > rmax) rmax = f->r_bloom;
    if (f->has_veil && f->r_veil > rmax) rmax = f->r_veil;
    halo = 3 * rmax;
    sw = w + 2 * halo;
    sh = h + 2 * halo;
    np = (size_t)sw * (size_t)sh;

    s_plane = (unsigned char *)malloc(np * 3u);
    w_plane = (unsigned char *)malloc(np);
    if (!s_plane || !w_plane) goto done;
    if (f->has_hal || f->has_bloom || f->has_veil) {
        tmp = (unsigned char *)malloc(np);
        if (!tmp) goto done;
    }
    if (f->has_hal) { m_hal = (unsigned char *)malloc(np); if (!m_hal) goto done; }
    if (f->has_bloom) { m_bloom = (unsigned char *)malloc(np); if (!m_bloom) goto done; }
    if (f->has_veil) { m_veil = (unsigned char *)malloc(np); if (!m_veil) goto done; }

    /* Immutable tone-mapped source plane for this rectangle plus its blur halo. */
    for (j = 0; j < sh; j++) {
        int ay = iclamp(y0 - halo + j, 0, H - 1);
        for (i = 0; i < sw; i++) {
            int ax = iclamp(x0 - halo + i, 0, W - 1);
            const unsigned char *px = src->data + ((size_t)ay * W + ax) * 3u;
            unsigned char *so = s_plane + ((size_t)j * sw + i) * 3u;
            fx_t r = sl_srgb8_to_linear(px[0]);
            fx_t g = sl_srgb8_to_linear(px[1]);
            fx_t b = sl_srgb8_to_linear(px[2]);
            fx_t l;
            sl_fx_pixel(f, &r, &g, &b);
            l = sl_luma(r, g, b);
            so[0] = sl_linear_to_srgb8(r);
            so[1] = sl_linear_to_srgb8(g);
            so[2] = sl_linear_to_srgb8(b);
            w_plane[(size_t)j * sw + i] =
                (unsigned char)(((int64_t)sl_fx_grain_weight(p, l) * 255) >> 16);
        }
    }

    if (f->has_hal) {
        build_mask(m_hal, s_plane, sw, sh, f->t_hal8);
        blur3(m_hal, tmp, sw, sh, f->r_hal, W, H, x0 - halo, y0 - halo);
    }
    if (f->has_bloom) {
        build_mask(m_bloom, s_plane, sw, sh, f->t_bloom8);
        blur3(m_bloom, tmp, sw, sh, f->r_bloom, W, H, x0 - halo, y0 - halo);
    }
    if (f->has_veil) {
        build_mask(m_veil, s_plane, sw, sh, f->t_veil8);
        blur3(m_veil, tmp, sw, sh, f->r_veil, W, H, x0 - halo, y0 - halo);
    }

    i8 = (int)(((int64_t)p->grain_intensity * 255) >> 16);
    i8 = iclamp(i8, 0, 255);

    for (y = 0; y < h; y++) {
        int sy = y + halo;
        long ay = (long)y0 + y;
        for (x = 0; x < w; x++) {
            int sx = x + halo;
            size_t si = (size_t)sy * sw + sx;
            size_t di = ((size_t)ay * W + (x0 + x)) * 3u;
            int c[3], add_r = 0, add_g = 0, add_b = 0;

            c[0] = s_plane[si * 3u + 0];
            c[1] = s_plane[si * 3u + 1];
            c[2] = s_plane[si * 3u + 2];

            if (f->has_hal) {
                int add = (int)(((int64_t)p->halation_intensity * m_hal[si]) >> 16);
                add_r += add;
                add_g += (int)(((int64_t)add * p->halation_red_shift) >> 16);
                add_b += add >> 4;
            }
            if (f->has_bloom) {
                int add = (int)(((int64_t)p->bloom_intensity * m_bloom[si]) >> 16);
                add_r += add; add_g += add; add_b += add;
            }
            if (f->has_veil) {
                int add = (int)(((int64_t)p->bloom_veil * m_veil[si]) >> 16);
                add_r += add; add_g += add; add_b += add;
            }
            c[0] = iclamp(c[0] + add_r, 0, 255);
            c[1] = iclamp(c[1] + add_g, 0, 255);
            c[2] = iclamp(c[2] + add_b, 0, 255);

            if (f->has_grain) {
                uint32_t hh = (uint32_t)((x0 + x) / f->gs) * 73856093u ^
                              (uint32_t)(ay / f->gs) * 19349663u ^ seed;
                int nz = (int)(fx_hash32(hh) & 0xFF) - 128;
                int w8 = w_plane[si];
                int amt = (int)(((int64_t)i8 * w8 * nz) / 65025);
                c[0] = iclamp(c[0] + amt, 0, 255);
                c[1] = iclamp(c[1] + amt, 0, 255);
                c[2] = iclamp(c[2] + amt, 0, 255);
            }
            dst->data[di + 0] = (unsigned char)c[0];
            dst->data[di + 1] = (unsigned char)c[1];
            dst->data[di + 2] = (unsigned char)c[2];
        }
    }
    rc = 0;

done:
    free(s_plane); free(w_plane); free(tmp);
    free(m_hal); free(m_bloom); free(m_veil);
    return rc;
}

int sl_fx_render_image(const sl_fx_t *f, const sl_image *src, sl_image *dst, uint32_t seed) {
    if (!src || !dst) return -1;
    return sl_fx_render_rect(f, src, dst, seed, 0, 0, src->w, src->h);
}

int sl_fx_render_inplace(sl_image *img, const sl_fx_params_t *p, uint32_t seed) {
    sl_image *src;
    sl_fx_t f;
    int rc;
    if (!img || !p) return -1;
    src = sl_image_new(img->w, img->h);
    if (!src) return -1;
    memcpy(src->data, img->data, (size_t)img->w * (size_t)img->h * 3u);
    sl_fx_compile(&f, p);
    rc = sl_fx_render_rect(&f, src, img, seed, 0, 0, img->w, img->h);
    sl_image_free(src);
    return rc;
}
