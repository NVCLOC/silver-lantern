/* config.c — see config.h. GPLv2. Part of Silver Lantern. */
#include "config.h"

#include <stddef.h>
#include <string.h>

/* ---- CRC32 (standard Ethernet polynomial 0xEDB88320) ---- */

uint32_t sl_config_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    for (i = 0; i < len; i++) {
        uint32_t c = crc ^ data[i];
        int j;
        for (j = 0; j < 8; j++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
        crc = c;
    }
    return ~crc;
}

/* ---- little-endian helpers ---- */

static void wr_u16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)(v & 0xFFu); b[1] = (uint8_t)((v >> 8) & 0xFFu); }
static void wr_u32(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)(v & 0xFFu); b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu); b[3] = (uint8_t)((v >> 24) & 0xFFu);
}
static void wr_i32(uint8_t *b, int32_t v) { wr_u32(b, (uint32_t)v); }
static uint16_t rd_u16(const uint8_t *b) { return (uint16_t)b[0] | ((uint16_t)b[1] << 8); }
static uint32_t rd_u32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static int32_t rd_i32(const uint8_t *b) { return (int32_t)rd_u32(b); }

static void wr_fx(uint8_t *b, fx_t v) { wr_i32(b, (int32_t)v); }
static fx_t rd_fx(const uint8_t *b) { return (fx_t)rd_i32(b); }

/* ---- bounds / defaults ---- */

static int clampi(int v, int lo, int hi) { if (v < lo) return lo; if (v > hi) return hi; return v; }

void sl_config_defaults(sl_config_t *c) {
    if (!c) return;
    memset(c, 0, sizeof *c);
    c->version = SL_CONFIG_VERSION;
    c->profile_name[0] = 0;
    c->profile_index = 0;
    c->use_custom_recipe = 0;
    sl_profile_defaults(&c->custom_recipe);
    c->me_mode = (int32_t)SL_BLEND_AVG;
    c->me_frames = 2;
    c->blend_intensity = FX_ONE;
    c->extended_iso_stops = 0;
    c->nr_strength = FX_HALF;
    c->raw_preserve = 1;
    c->output_quality = 2;
    c->show_histogram = 1;
    c->show_exposure = 1;
    c->show_profile = 1;
    c->downscale_mode = 2;
}

static void sanitize_name(char *name, size_t n) {
    size_t i;
    int saw_nul = 0;
    if (!name || n == 0) return;
    for (i = 0; i < n; i++) {
        if (saw_nul) { name[i] = 0; continue; }
        if (name[i] == 0) { saw_nul = 1; continue; }
        /* keep printable ASCII + basic space; replace others */
        if ((unsigned char)name[i] < 32u || (unsigned char)name[i] > 126u) name[i] = '_';
    }
    name[n - 1] = 0;
}

/* Validate recipe fields; returns count of clamped/fixed fields. */
static int validate_recipe(sl_profile_t *p) {
    int c = 0;
    int i;
    fx_t v;
    if (!p) return 0;
    sanitize_name(p->name, SL_PROFILE_NAME_MAX);

    /* Gains: allow reasonable positive range. */
#define CLAMP_FX(field, lo, hi) do { v = (field); if (v < (lo)) { (field) = (lo); c++; } else if (v > (hi)) { (field) = (hi); c++; } } while(0)
    CLAMP_FX(p->wb_r, 0, fx_from_int(4));
    CLAMP_FX(p->wb_g, 0, fx_from_int(4));
    CLAMP_FX(p->wb_b, 0, fx_from_int(4));
    CLAMP_FX(p->contrast, 0, fx_from_int(4));
    CLAMP_FX(p->shadow_lift, 0, FX_ONE);
    CLAMP_FX(p->highlight_soft, 0, FX_ONE);
    CLAMP_FX(p->push_pull, fx_from_int(-4), fx_from_int(4));
    CLAMP_FX(p->saturation, 0, fx_from_int(4));
    CLAMP_FX(p->hue_shift, fx_from_int(-1), fx_from_int(1));
    CLAMP_FX(p->grain_intensity, 0, FX_ONE);
    CLAMP_FX(p->grain_size, fx_from_num_den(1, 4), fx_from_int(8));
    CLAMP_FX(p->halation_intensity, 0, FX_ONE);
    CLAMP_FX(p->halation_radius, 0, fx_from_int(64));
    CLAMP_FX(p->bloom, 0, FX_ONE);
    CLAMP_FX(p->chroma_nr, 0, FX_ONE);
    CLAMP_FX(p->luma_nr, 0, FX_ONE);
#undef CLAMP_FX
    if (p->is_bw != 0 && p->is_bw != 1) { p->is_bw = p->is_bw ? 1 : 0; c++; }
    /* black_level is uint16_t; full range 0..65535 is valid */
    for (i = 0; i < 9; i++) {
        if (p->ccm.m[i] < fx_from_int(-4) || p->ccm.m[i] > fx_from_int(4)) {
            p->ccm.m[i] = (p->ccm.m[i] < 0) ? fx_from_int(-4) : fx_from_int(4);
            c++;
        }
    }
    return c;
}

int sl_config_validate(sl_config_t *c) {
    int clamped = 0;
    int v;
    if (!c) return 0;
    if (c->version < SL_CONFIG_VERSION_MIN) { c->version = SL_CONFIG_VERSION; clamped++; }
    if (c->version > SL_CONFIG_VERSION) { c->version = SL_CONFIG_VERSION; clamped++; }

    sanitize_name(c->profile_name, SL_PROFILE_NAME_MAX);
    if (c->profile_index < -1) { c->profile_index = 0; clamped++; }
    if (c->profile_index > 1024) { c->profile_index = 1024; clamped++; }
    if (c->use_custom_recipe != 0 && c->use_custom_recipe != 1) { c->use_custom_recipe = c->use_custom_recipe ? 1 : 0; clamped++; }

    clamped += validate_recipe(&c->custom_recipe);

    v = clampi((int)c->me_mode, 0, 4); if (v != c->me_mode) { c->me_mode = v; clamped++; }
    v = clampi((int)c->me_frames, 1, 9); if (v != c->me_frames) { c->me_frames = v; clamped++; }
    if (c->blend_intensity < 0) { c->blend_intensity = 0; clamped++; }
    else if (c->blend_intensity > FX_ONE) { c->blend_intensity = FX_ONE; clamped++; }

    v = clampi((int)c->extended_iso_stops, 0, 3); if (v != c->extended_iso_stops) { c->extended_iso_stops = v; clamped++; }
    if (c->nr_strength < 0) { c->nr_strength = 0; clamped++; }
    else if (c->nr_strength > FX_ONE) { c->nr_strength = FX_ONE; clamped++; }
    v = c->raw_preserve ? 1 : 0; if (v != c->raw_preserve) { c->raw_preserve = v; clamped++; }
    v = clampi((int)c->output_quality, 0, 2); if (v != c->output_quality) { c->output_quality = v; clamped++; }

    v = c->show_histogram ? 1 : 0; if (v != c->show_histogram) { c->show_histogram = v; clamped++; }
    v = c->show_exposure ? 1 : 0; if (v != c->show_exposure) { c->show_exposure = v; clamped++; }
    v = c->show_profile ? 1 : 0; if (v != c->show_profile) { c->show_profile = v; clamped++; }
    v = clampi((int)c->downscale_mode, 0, 2); if (v != c->downscale_mode) { c->downscale_mode = v; clamped++; }
    return clamped;
}

/* ---- serialization layout (v1) ----
 * Header (16 bytes):
 *   0  u32 magic
 *   4  u16 version
 *   6  u16 flags/reserved
 *   8  u32 total_size (includes header)
 *  12  u32 crc32 of bytes [16..total_size)
 *
 * Payload v1 (fixed order, little-endian):
 *   profile_name[32]
 *   i32 profile_index
 *   i32 use_custom_recipe
 *   custom_recipe: name[32], wb_r/g/b, ccm[9], contrast, shadow_lift,
 *                  highlight_soft, push_pull, saturation, hue_shift,
 *                  grain_intensity, grain_size, halation_intensity,
 *                  halation_radius, bloom, chroma_nr, luma_nr, i32 is_bw, u32 black_level
 *   i32 me_mode, i32 me_frames, fx blend_intensity
 *   i32 extended_iso_stops, fx nr_strength, i32 raw_preserve, i32 output_quality
 *   i32 show_histogram, i32 show_exposure, i32 show_profile, i32 downscale_mode
 *   u32 reserved[8]
 */

static size_t recipe_payload_size(void) {
    /* name[32] + 3 wb + 9 ccm + 14 fx + is_bw + black_level = 32 + 12 + 36 + 56 + 4 + 4 = 144 */
    return 32u + (3u + 9u + 14u + 1u + 1u) * 4u;
}

static size_t v1_payload_size(void) {
    return 32u /*profile_name*/ + 4u + 4u + recipe_payload_size() + (4u * 11u) + (4u * 8u);
}

size_t sl_config_serialized_size(const sl_config_t *c) {
    (void)c;
    return SL_CONFIG_HEADER_BYTES + v1_payload_size();
}

static uint8_t *wr_bytes(uint8_t *p, const void *src, size_t n) { memcpy(p, src, n); return p + n; }
static const uint8_t *rd_bytes(const uint8_t *p, void *dst, size_t n) { memcpy(dst, p, n); return p + n; }

static uint8_t *wr_recipe(uint8_t *p, const sl_profile_t *r) {
    char name[SL_PROFILE_NAME_MAX];
    int i;
    memset(name, 0, sizeof name);
    if (r) {
        memcpy(name, r->name, SL_PROFILE_NAME_MAX - 1);
        name[SL_PROFILE_NAME_MAX - 1] = 0;
    }
    p = wr_bytes(p, name, SL_PROFILE_NAME_MAX);
    wr_fx(p, r ? r->wb_r : FX_ONE); p += 4;
    wr_fx(p, r ? r->wb_g : FX_ONE); p += 4;
    wr_fx(p, r ? r->wb_b : FX_ONE); p += 4;
    for (i = 0; i < 9; i++) { wr_fx(p, r ? r->ccm.m[i] : (i%4==0?FX_ONE:0)); p += 4; }
    wr_fx(p, r ? r->contrast : FX_ONE); p += 4;
    wr_fx(p, r ? r->shadow_lift : 0); p += 4;
    wr_fx(p, r ? r->highlight_soft : FX_HALF); p += 4;
    wr_fx(p, r ? r->push_pull : 0); p += 4;
    wr_fx(p, r ? r->saturation : FX_ONE); p += 4;
    wr_fx(p, r ? r->hue_shift : 0); p += 4;
    wr_fx(p, r ? r->grain_intensity : 0); p += 4;
    wr_fx(p, r ? r->grain_size : FX_ONE); p += 4;
    wr_fx(p, r ? r->halation_intensity : 0); p += 4;
    wr_fx(p, r ? r->halation_radius : fx_from_int(3)); p += 4;
    wr_fx(p, r ? r->bloom : 0); p += 4;
    wr_fx(p, r ? r->chroma_nr : 0); p += 4;
    wr_fx(p, r ? r->luma_nr : 0); p += 4;
    wr_i32(p, r ? (int32_t)r->is_bw : 0); p += 4;
    wr_u32(p, r ? (uint32_t)r->black_level : 0u); p += 4;
    return p;
}

static const uint8_t *rd_recipe(const uint8_t *p, const uint8_t *end, sl_profile_t *r) {
    int i;
    if ((size_t)(end - p) < recipe_payload_size()) return NULL;
    sl_profile_defaults(r);
    rd_bytes(p, r->name, SL_PROFILE_NAME_MAX); p += SL_PROFILE_NAME_MAX;
    r->name[SL_PROFILE_NAME_MAX - 1] = 0;
    r->wb_r = rd_fx(p); p += 4;
    r->wb_g = rd_fx(p); p += 4;
    r->wb_b = rd_fx(p); p += 4;
    for (i = 0; i < 9; i++) { r->ccm.m[i] = rd_fx(p); p += 4; }
    r->contrast = rd_fx(p); p += 4;
    r->shadow_lift = rd_fx(p); p += 4;
    r->highlight_soft = rd_fx(p); p += 4;
    r->push_pull = rd_fx(p); p += 4;
    r->saturation = rd_fx(p); p += 4;
    r->hue_shift = rd_fx(p); p += 4;
    r->grain_intensity = rd_fx(p); p += 4;
    r->grain_size = rd_fx(p); p += 4;
    r->halation_intensity = rd_fx(p); p += 4;
    r->halation_radius = rd_fx(p); p += 4;
    r->bloom = rd_fx(p); p += 4;
    r->chroma_nr = rd_fx(p); p += 4;
    r->luma_nr = rd_fx(p); p += 4;
    r->is_bw = (int)rd_i32(p); p += 4;
    r->black_level = (uint16_t)(rd_u32(p) & 0xFFFFu); p += 4;
    sanitize_name(r->name, SL_PROFILE_NAME_MAX);
    return p;
}

int sl_config_serialize(const sl_config_t *c, uint8_t *buf, size_t cap) {
    size_t need;
    uint8_t *p;
    uint32_t crc;
    sl_config_t tmp;
    int i;
    if (!c || !buf) return SL_CFG_ERR_INVALID_ARG;
    tmp = *c;
    sl_config_validate(&tmp);
    need = sl_config_serialized_size(&tmp);
    if (cap < need) return SL_CFG_ERR_TOO_LARGE;

    memset(buf, 0, need);
    wr_u32(buf + 0, SL_CONFIG_MAGIC);
    wr_u16(buf + 4, (uint16_t)SL_CONFIG_VERSION);
    wr_u16(buf + 6, 0u);
    wr_u32(buf + 8, (uint32_t)need);
    wr_u32(buf + 12, 0u);

    p = buf + SL_CONFIG_HEADER_BYTES;
    p = wr_bytes(p, tmp.profile_name, SL_PROFILE_NAME_MAX);
    wr_i32(p, tmp.profile_index); p += 4;
    wr_i32(p, tmp.use_custom_recipe); p += 4;
    p = wr_recipe(p, &tmp.custom_recipe);
    wr_i32(p, tmp.me_mode); p += 4;
    wr_i32(p, tmp.me_frames); p += 4;
    wr_fx(p, tmp.blend_intensity); p += 4;
    wr_i32(p, tmp.extended_iso_stops); p += 4;
    wr_fx(p, tmp.nr_strength); p += 4;
    wr_i32(p, tmp.raw_preserve); p += 4;
    wr_i32(p, tmp.output_quality); p += 4;
    wr_i32(p, tmp.show_histogram); p += 4;
    wr_i32(p, tmp.show_exposure); p += 4;
    wr_i32(p, tmp.show_profile); p += 4;
    wr_i32(p, tmp.downscale_mode); p += 4;
    for (i = 0; i < 8; i++) { wr_u32(p, 0u); p += 4; }

    crc = sl_config_crc32(buf + SL_CONFIG_HEADER_BYTES, need - SL_CONFIG_HEADER_BYTES);
    wr_u32(buf + 12, crc);
    return (int)need;
}

int sl_config_parse(sl_config_t *c, const uint8_t *buf, size_t len, sl_config_report_t *report) {
    sl_config_report_t rep;
    uint32_t magic, total_size, crc_stored, crc_calc;
    uint16_t version;
    const uint8_t *p, *end;
    sl_config_t out;

    memset(&rep, 0, sizeof rep);
    if (report) memset(report, 0, sizeof *report);
    if (c) sl_config_defaults(c);
    if (!buf || !c) {
        rep.defaults_used = 1;
        if (report) *report = rep;
        return SL_CFG_ERR_INVALID_ARG;
    }

    sl_config_defaults(&out);

    if (len < SL_CONFIG_HEADER_BYTES) {
        rep.bad_size = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_TOO_SMALL;
    }
    if (len > SL_CONFIG_MAX_BYTES) {
        rep.bad_size = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_TOO_LARGE;
    }

    magic = rd_u32(buf + 0);
    version = rd_u16(buf + 4);
    total_size = rd_u32(buf + 8);
    crc_stored = rd_u32(buf + 12);

    if (magic != SL_CONFIG_MAGIC) {
        rep.invalid_magic = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_BAD_MAGIC;
    }
    if (version < SL_CONFIG_VERSION_MIN || version > 0x00FFu) {
        rep.unsupported_version = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_UNSUPPORTED;
    }
    if (version > SL_CONFIG_VERSION) {
        /* Future major/minor in same major range - we only know v1; treat as unsupported major
         * if incompatible. Current policy: same major (1.x) would be accepted, but we only have v1.
         * For now, version > SL_CONFIG_VERSION means unsupported. */
        rep.unsupported_version = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_UNSUPPORTED;
    }
    if (total_size < SL_CONFIG_HEADER_BYTES || total_size > SL_CONFIG_MAX_BYTES) {
        rep.bad_size = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_MALFORMED;
    }
    if ((size_t)total_size > len) {
        rep.truncated = 1; rep.bad_size = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_TOO_SMALL;
    }

    crc_calc = sl_config_crc32(buf + SL_CONFIG_HEADER_BYTES, (size_t)total_size - SL_CONFIG_HEADER_BYTES);
    if (crc_calc != crc_stored) {
        rep.bad_checksum = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_CHECKSUM;
    }

    p = buf + SL_CONFIG_HEADER_BYTES;
    end = buf + total_size;
    if ((size_t)(end - p) < v1_payload_size()) {
        /* Checksum passed but payload too small for v1 - malformed. */
        rep.bad_size = 1; rep.defaults_used = 1;
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_MALFORMED;
    }

    out.version = version;
    rd_bytes(p, out.profile_name, SL_PROFILE_NAME_MAX); p += SL_PROFILE_NAME_MAX;
    out.profile_name[SL_PROFILE_NAME_MAX - 1] = 0;
    out.profile_index = rd_i32(p); p += 4;
    out.use_custom_recipe = rd_i32(p); p += 4;
    p = rd_recipe(p, end, &out.custom_recipe);
    if (!p) {
        rep.bad_size = 1; rep.defaults_used = 1;
        sl_config_defaults(&out);
        *c = out; if (report) *report = rep;
        return SL_CFG_ERR_MALFORMED;
    }
    out.me_mode = rd_i32(p); p += 4;
    out.me_frames = rd_i32(p); p += 4;
    out.blend_intensity = rd_fx(p); p += 4;
    out.extended_iso_stops = rd_i32(p); p += 4;
    out.nr_strength = rd_fx(p); p += 4;
    out.raw_preserve = rd_i32(p); p += 4;
    out.output_quality = rd_i32(p); p += 4;
    out.show_histogram = rd_i32(p); p += 4;
    out.show_exposure = rd_i32(p); p += 4;
    out.show_profile = rd_i32(p); p += 4;
    out.downscale_mode = rd_i32(p); p += 4;
    /* reserved[8] - read/ignore for forward compat */
    p += 4 * 8;

    if (p < end) rep.unknown_fields = 1;

    rep.clamped_fields = sl_config_validate(&out);
    *c = out;
    if (report) *report = rep;
    return SL_CFG_OK;
}


/* ---- profile selection / recipe helpers ---- */

const sl_profile_t *sl_config_resolve_profile(const sl_config_t *c,
                                              const sl_profile_t *profiles,
                                              int profile_count,
                                              int *out_index) {
    int idx = -1;
    const sl_profile_t *r = NULL;
    if (out_index) *out_index = -1;
    if (!c) return NULL;
    if (c->use_custom_recipe) {
        if (out_index) *out_index = -1;
        return &c->custom_recipe;
    }
    if (profiles && profile_count > 0) {
        idx = (int)c->profile_index;
        if (idx < 0 || idx >= profile_count) {
            /* try name match */
            idx = -1;
            if (c->profile_name[0]) {
                int i;
                for (i = 0; i < profile_count; i++) {
                    if (strncmp(c->profile_name, profiles[i].name, SL_PROFILE_NAME_MAX) == 0) { idx = i; break; }
                }
            }
            if (idx < 0) idx = 0;
        }
        r = &profiles[idx];
        if (out_index) *out_index = idx;
        return r;
    }
    return NULL;
}

void sl_config_select_profile(sl_config_t *c, int index, const sl_profile_t *profiles, int profile_count) {
    if (!c) return;
    c->use_custom_recipe = 0;
    if (profile_count > 0) {
        if (index < 0) index = 0;
        if (index >= profile_count) index = profile_count - 1;
        c->profile_index = index;
        if (profiles) {
            strncpy(c->profile_name, profiles[index].name, SL_PROFILE_NAME_MAX - 1);
            c->profile_name[SL_PROFILE_NAME_MAX - 1] = 0;
        }
    } else {
        if (index < 0) index = 0;
        c->profile_index = index;
    }
}

void sl_config_set_custom_recipe(sl_config_t *c, const sl_profile_t *recipe) {
    if (!c) return;
    if (recipe) c->custom_recipe = *recipe;
    else sl_profile_defaults(&c->custom_recipe);
    validate_recipe(&c->custom_recipe);
    c->use_custom_recipe = 1;
}

/* ---- apply / capture ---- */

void sl_config_apply_sim(const sl_config_t *c, sl_simulator_t *s, int profile_count) {
    if (!c || !s) return;
    if (profile_count > 0) sl_sim_set_profile_index(s, (int)c->profile_index);
    sl_sim_set_blend_mode(s, (sl_blend_t)c->me_mode);
    sl_sim_set_me_frames(s, (int)c->me_frames);
    sl_sim_set_extended_iso(s, (int)c->extended_iso_stops);
    sl_sim_set_nr_strength(s, c->nr_strength);
    sl_sim_set_raw_preserve(s, (int)c->raw_preserve);
    sl_sim_set_output_quality(s, (int)c->output_quality);
    sl_sim_set_show_histogram(s, (int)c->show_histogram);
}

void sl_config_from_sim(sl_config_t *c, const sl_simulator_t *s) {
    if (!c || !s) return;
    c->profile_index = sl_sim_profile_index(s);
    c->me_mode = (int32_t)sl_sim_blend_mode(s);
    c->me_frames = sl_sim_me_frames(s);
    c->extended_iso_stops = sl_sim_extended_iso_stops(s);
    c->nr_strength = sl_sim_nr_strength(s);
    c->raw_preserve = sl_sim_raw_preserve(s);
    c->output_quality = sl_sim_output_quality(s);
    c->show_histogram = sl_sim_show_histogram(s);
}

void sl_config_apply_preview_opts(const sl_config_t *c, sl_preview_opts_t *o) {
    if (!c || !o) return;
    o->show_histogram = c->show_histogram ? 1 : 0;
    o->show_exposure = c->show_exposure ? 1 : 0;
    o->show_profile = c->show_profile ? 1 : 0;
    o->blend_intensity = c->blend_intensity;
    o->downscale_mode = clampi((int)c->downscale_mode, 0, 2);
}

void sl_config_from_preview_opts(sl_config_t *c, const sl_preview_opts_t *o) {
    if (!c || !o) return;
    c->show_histogram = o->show_histogram ? 1 : 0;
    c->show_exposure = o->show_exposure ? 1 : 0;
    c->show_profile = o->show_profile ? 1 : 0;
    c->blend_intensity = o->blend_intensity;
    c->downscale_mode = clampi(o->downscale_mode, 0, 2);
}
