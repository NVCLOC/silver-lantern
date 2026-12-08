/* bridge_internal.h - internal helpers shared across desktop/native/bridge*.c.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DESKTOP_BRIDGE_INTERNAL_H
#define SL_DESKTOP_BRIDGE_INTERNAL_H

#include <stddef.h>
#include <stdint.h>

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

/* Desktop CR2 development: 1..64 exposures (the SLN/multi-frame module limit).
 * The camera policy (sl_seq_policy, at most 8) applies only when a job asks
 * for it with --camera-policy 1. */
#define SL_DESKTOP_MAX_EXPOSURES SL_SEQ_SLN_MAX_EXPOSURES

typedef struct {
    int active;
    int is_advanced;          /* 1 = sl_fx / sl_fx16; 0 = legacy frozen engine film */
    sl_profile_t prof;
    sl_film_t legacy;
    sl_fx_params_t fxp;
    sl_fx_t fx;
} bridge_film_t;

typedef struct {
    sl_image *img;
    uint32_t *rsum;
    uint32_t *rcnt;
    int src_w, src_h;
    int pw, ph, cur_py;
    int is_srgb;
} bridge_pv_t;

extern volatile int g_cancel;
extern sl_cr2f_calib_t g_cal;
extern sl_lutf_t g_lut;
extern int g_have_lut;

/* Process / protocol / CLI parsing helpers (bridge_common.c) */
void bridge_install_cancel_handlers(void);
int bridge_policy_check(int n, int camera, char *err, size_t cap);
void bridge_progress(double p, const char *stage);
int bridge_fail(const char *message);
size_t bridge_peak_rss(void);
void bridge_json_string(const char *s);

const char *bridge_opt(int argc, char **argv, const char *name);
int bridge_opt_int(int argc, char **argv, const char *name, int fallback);
double bridge_opt_double(int argc, char **argv, const char *name, double fallback);
int bridge_positional_start(int argc, char **argv);
double bridge_clampd(double v, double lo, double hi);
fx_t bridge_fx_from_double(double v);

sl_blend_t bridge_parse_blend(const char *s);
int bridge_load_profile(const char *path, sl_profile_t *out);
int bridge_parse_hdr_tonemap(const char *s, sl_hdr_tonemap_t *out);
const char *bridge_hdr_tonemap_name(sl_hdr_tonemap_t tm);
int bridge_parse_exposures_csv(const char *csv, int n, double *out, char *err, size_t cap);
int bridge_load_film(int argc, char **argv, const char *profile,
                     bridge_film_t *out, char *err, size_t cap);
int bridge_parse_calibration(int argc, char **argv, char *err, size_t cap);
void bridge_lut_image(sl_image *img);
int bridge_cr2_dims(const char *path, int *w, int *h);
int bridge_parse_entry(const char *s, uint32_t *out);
int bridge_output_aliases_source(const char *out, const char *source);
int bridge_extract_entry(const char *sln, uint32_t entry, const char *tmp);
const char *bridge_sln_status_text(int st);
int bridge_develop_cr2_progress(const char *path, sl_image **out, double lo, double hi);
sl_image **bridge_read_ppms(int argc, char **argv, int *count);
void bridge_free_ppms(sl_image **frames, int n);
int bridge_validate_develop_sources(int argc, char **argv, const char *sln,
                                    const char *out, const char *preview,
                                    int start, int nraw);

/* Streaming preview accumulator (bridge_common.c) */
int bridge_pv_init(bridge_pv_t *pv, const char *path, int w, int h,
                   int maxw, int maxh, int is_srgb);
void bridge_pv_accum8(bridge_pv_t *pv, int y, const uint8_t *rgb, int w);
void bridge_pv_accum16(bridge_pv_t *pv, int y, const uint16_t *rgb16, int w);
int bridge_pv_commit(bridge_pv_t *pv, const char *path);
void bridge_pv_free(bridge_pv_t *pv);

/* Preview / sequence / HDR commands (bridge_preview.c) */
int bridge_cmd_preview(int argc, char **argv);
int bridge_develop_sequence(int argc, char **argv, const char *sln, char **sources, int n,
                            seq_fusion_t fusion, const bridge_film_t *bfilm, int seed);
int bridge_develop_hdr(int argc, char **argv, const char *sln, char **sources, int n,
                       const char *format, const bridge_film_t *bfilm, int seed);

/* Develop 8-bit and 16-bit commands (bridge_develop.c) */
int bridge_cmd_develop(int argc, char **argv);
int bridge_cmd_develop16(int argc, char **argv);

#endif
