/* config_apply.c — config apply/capture for simulator and preview.
 * Separate from config.c so the portable core (serialize/parse/validate/file I/O)
 * can be compiled and tested without simulator/preview dependencies.
 * GPLv2. Part of Silver Lantern.
 */
#include "config.h"
#include "simulator.h"
#include "preview.h"

static int cfg_clampi(int v, int lo, int hi) { if (v < lo) return lo; if (v > hi) return hi; return v; }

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
    o->downscale_mode = cfg_clampi((int)c->downscale_mode, 0, 2);
}

void sl_config_from_preview_opts(sl_config_t *c, const sl_preview_opts_t *o) {
    if (!c || !o) return;
    c->show_histogram = o->show_histogram ? 1 : 0;
    c->show_exposure = o->show_exposure ? 1 : 0;
    c->show_profile = o->show_profile ? 1 : 0;
    c->blend_intensity = o->blend_intensity;
    c->downscale_mode = cfg_clampi(o->downscale_mode, 0, 2);
}
