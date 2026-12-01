/* simulator.h — host-side simulator of the EOS 30D photographic interface.
 *
 * Portable state machine: film selection, recipe editing, multiple-exposure
 * config, extended ISO, NR, live composition, RAW preservation, output quality.
 * No Canon addresses; depends only on platform abstractions (input events).
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_SIMULATOR_H
#define SL_SIMULATOR_H

#include <stdint.h>
#include "fixed.h"
#include "image.h"
#include "expo.h"
#include "platform.h"

#define SL_SIM_ITEM_COUNT 8

typedef struct {
    int screen;          /* 0 = live view, 1 = menu */
    int profile_index;
    int profile_count;
    sl_blend_t me_mode;
    int me_frames;
    int extended_iso_stops;   /* 0..3 push */
    fx_t nr_strength;         /* 0..1 Q16 */
    int raw_preserve;         /* 0/1 */
    int output_quality;       /* 0=jpeg,1=raw,2=raw+jpeg */
    int show_histogram;
    int menu_cursor;
    int menu_open;
} sl_simulator_t;

void sl_sim_init(sl_simulator_t *s, int profile_count);
void sl_sim_handle_input(sl_simulator_t *s, InputEvent ev);

int  sl_sim_profile_index(const sl_simulator_t *s);
sl_blend_t sl_sim_blend_mode(const sl_simulator_t *s);
int  sl_sim_me_frames(const sl_simulator_t *s);
int  sl_sim_extended_iso_stops(const sl_simulator_t *s);
fx_t sl_sim_nr_strength(const sl_simulator_t *s);
int  sl_sim_raw_preserve(const sl_simulator_t *s);
int  sl_sim_output_quality(const sl_simulator_t *s);
int  sl_sim_menu_open(const sl_simulator_t *s);
int  sl_sim_show_histogram(const sl_simulator_t *s);

/* Direct setters (host simulator convenience). */
void sl_sim_set_profile_index(sl_simulator_t *s, int idx);
void sl_sim_set_blend_mode(sl_simulator_t *s, sl_blend_t m);
void sl_sim_set_me_frames(sl_simulator_t *s, int n);
void sl_sim_set_extended_iso(sl_simulator_t *s, int stops);
void sl_sim_set_nr_strength(sl_simulator_t *s, fx_t v);
void sl_sim_set_raw_preserve(sl_simulator_t *s, int v);
void sl_sim_set_output_quality(sl_simulator_t *s, int v);
void sl_sim_set_show_histogram(sl_simulator_t *s, int v);

/* Render a status overlay onto an encoded image buffer. */
void sl_sim_render_status(sl_image *dst, const sl_simulator_t *s);

#endif /* SL_SIMULATOR_H */
