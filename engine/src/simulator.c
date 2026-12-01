/* simulator.c — see simulator.h. GPLv2. Part of Silver Lantern. */
#include "simulator.h"
#include "preview.h"
#include <stdio.h>
#include <string.h>

static int clamp_int(int v, int lo, int hi) { if (v < lo) return lo; if (v > hi) return hi; return v; }

void sl_sim_init(sl_simulator_t *s, int profile_count) {
    if (!s) return;
    memset(s, 0, sizeof *s);
    if (profile_count < 1) profile_count = 1;
    if (profile_count > 64) profile_count = 64;
    s->profile_count = profile_count;
    s->me_frames = 2;
    s->extended_iso_stops = 0;
    s->nr_strength = FX_HALF;
    s->raw_preserve = 1;
    s->output_quality = 2;
    s->show_histogram = 1;
    s->menu_open = 0;
    s->menu_cursor = 0;
}

static void adjust(sl_simulator_t *s, int delta) {
    switch (s->menu_cursor) {
    case 0: s->profile_index = (s->profile_index + delta + s->profile_count) % s->profile_count; break;
    case 1: {
        int m = (int)s->me_mode + delta;
        while (m < 0) m += 5;
        m %= 5;
        s->me_mode = (sl_blend_t)m;
        break;
    }
    case 2: s->me_frames = clamp_int(s->me_frames + delta, 1, 9); break;
    case 3: s->extended_iso_stops = clamp_int(s->extended_iso_stops + delta, 0, 3); break;
    case 4: s->nr_strength = fx_clamp01(s->nr_strength + fx_mul(fx_from_int(delta), fx_from_num_den(1,8))); break;
    case 5: s->raw_preserve = delta > 0 ? 1 : (delta < 0 ? 0 : s->raw_preserve); break;
    case 6: s->output_quality = clamp_int(s->output_quality + delta, 0, 2); break;
    case 7: s->show_histogram = delta >= 0 ? 1 : 0; break;
    default: break;
    }
}

void sl_sim_handle_input(sl_simulator_t *s, InputEvent ev) {
    if (!s) return;
    if (!s->menu_open) {
        switch (ev) {
        case INPUT_MENU: s->menu_open = 1; break;
        case INPUT_UP: s->profile_index = (s->profile_index + 1) % s->profile_count; break;
        case INPUT_DOWN: s->profile_index = (s->profile_index + s->profile_count - 1) % s->profile_count; break;
        case INPUT_LEFT: s->me_mode = (sl_blend_t)(((int)s->me_mode + 4) % 5); break;
        case INPUT_RIGHT: s->me_mode = (sl_blend_t)(((int)s->me_mode + 1) % 5); break;
        case INPUT_INFO: s->show_histogram = !s->show_histogram; break;
        default: break;
        }
        return;
    }
    switch (ev) {
    case INPUT_MENU: case INPUT_SET: s->menu_open = 0; break;
    case INPUT_UP: s->menu_cursor = (s->menu_cursor + SL_SIM_ITEM_COUNT - 1) % SL_SIM_ITEM_COUNT; break;
    case INPUT_DOWN: s->menu_cursor = (s->menu_cursor + 1) % SL_SIM_ITEM_COUNT; break;
    case INPUT_LEFT: adjust(s, -1); break;
    case INPUT_RIGHT: adjust(s, +1); break;
    case INPUT_INFO: s->show_histogram = !s->show_histogram; break;
    default: break;
    }
}

int sl_sim_profile_index(const sl_simulator_t *s) { return s ? s->profile_index : 0; }
sl_blend_t sl_sim_blend_mode(const sl_simulator_t *s) { return s ? s->me_mode : SL_BLEND_AVG; }
int sl_sim_me_frames(const sl_simulator_t *s) { return s ? s->me_frames : 0; }
int sl_sim_extended_iso_stops(const sl_simulator_t *s) { return s ? s->extended_iso_stops : 0; }
fx_t sl_sim_nr_strength(const sl_simulator_t *s) { return s ? s->nr_strength : 0; }
int sl_sim_raw_preserve(const sl_simulator_t *s) { return s ? s->raw_preserve : 0; }
int sl_sim_output_quality(const sl_simulator_t *s) { return s ? s->output_quality : 0; }
int sl_sim_menu_open(const sl_simulator_t *s) { return s ? s->menu_open : 0; }
int sl_sim_show_histogram(const sl_simulator_t *s) { return s ? s->show_histogram : 0; }

void sl_sim_set_profile_index(sl_simulator_t *s, int idx) {
    if (!s || s->profile_count <= 0) return;
    if (idx < 0) idx = 0;
    if (idx >= s->profile_count) idx = s->profile_count - 1;
    s->profile_index = idx;
}
void sl_sim_set_blend_mode(sl_simulator_t *s, sl_blend_t m) {
    if (!s) return;
    if ((int)m < 0 || (int)m > 4) m = SL_BLEND_AVG;
    s->me_mode = m;
}
void sl_sim_set_me_frames(sl_simulator_t *s, int n) {
    if (!s) return;
    if (n < 1) n = 1;
    if (n > 9) n = 9;
    s->me_frames = n;
}
void sl_sim_set_extended_iso(sl_simulator_t *s, int stops) {
    if (!s) return;
    if (stops < 0) stops = 0;
    if (stops > 3) stops = 3;
    s->extended_iso_stops = stops;
}
void sl_sim_set_nr_strength(sl_simulator_t *s, fx_t v) {
    if (!s) return;
    s->nr_strength = fx_clamp01(v);
}
void sl_sim_set_raw_preserve(sl_simulator_t *s, int v) { if (s) s->raw_preserve = v ? 1 : 0; }
void sl_sim_set_output_quality(sl_simulator_t *s, int v) {
    if (!s) return;
    if (v < 0) v = 0;
    if (v > 2) v = 2;
    s->output_quality = v;
}
void sl_sim_set_show_histogram(sl_simulator_t *s, int v) { if (s) s->show_histogram = v ? 1 : 0; }

void sl_sim_render_status(sl_image *dst, const sl_simulator_t *s) {
    char buf[128];
    if (!dst || !s) return;
    sl_preview_draw_text(dst, 4, 4, "SILVER LANTERN SIM");
    snprintf(buf, sizeof(buf), "PROFILE %d/%d", s->profile_index + 1, s->profile_count);
    sl_preview_draw_text(dst, 4, 14, buf);
    snprintf(buf, sizeof(buf), "ME MODE %d  FRAMES %d", (int)s->me_mode, s->me_frames);
    sl_preview_draw_text(dst, 4, 24, buf);
    snprintf(buf, sizeof(buf), "EXT ISO +%d STOPS", s->extended_iso_stops);
    sl_preview_draw_text(dst, 4, 34, buf);
    snprintf(buf, sizeof(buf), "NR %d%%", (int)(s->nr_strength * 100 / FX_ONE));
    sl_preview_draw_text(dst, 4, 44, buf);
    snprintf(buf, sizeof(buf), "RAW PRESERVE %s", s->raw_preserve ? "ON" : "OFF");
    sl_preview_draw_text(dst, 4, 54, buf);
    snprintf(buf, sizeof(buf), "OUTPUT Q %d", s->output_quality);
    sl_preview_draw_text(dst, 4, 64, buf);
    snprintf(buf, sizeof(buf), "HISTOGRAM %s", s->show_histogram ? "ON" : "OFF");
    sl_preview_draw_text(dst, 4, 74, buf);
    snprintf(buf, sizeof(buf), "MENU %s", s->menu_open ? "OPEN" : "CLOSED");
    sl_preview_draw_text(dst, 4, 84, buf);
}