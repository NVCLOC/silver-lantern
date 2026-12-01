/* config.h — portable, versioned Silver Lantern configuration and recipe backend.
 *
 * Owns persistent user settings: film profile selection, custom recipe settings,
 * and simulator/preview options. Serialization is a versioned binary format with
 * explicit little-endian encoding and CRC32 integrity checking. Parsing is
 * tolerant: unknown trailing fields are ignored (forward compatible), missing or
 * malformed data falls back to validated defaults, and unsupported major versions
 * are rejected cleanly.
 *
 * Host-side persistence uses temp-file + flush + rename with a backup file for
 * interrupted-save recovery. The core serialize/parse/validate API is portable and
 * does not assume camera filesystem capabilities.
 *
 * Reuses sl_profile_t (film.h/profile_io.h) for recipe representation; this module
 * does not create a competing film engine.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CONFIG_H
#define SL_CONFIG_H

#include <stddef.h>
#include <stdint.h>
#include "fixed.h"
#include "film.h"
#include "expo.h"
#include "simulator.h"
#include "preview.h"

#define SL_CONFIG_MAGIC        0x534C4346u /* 'SLCF' */
#define SL_CONFIG_VERSION      2u
#define SL_CONFIG_VERSION_MIN  1u
/* Maximum serialized size accepted by parser (bounds memory/IO). */
#define SL_CONFIG_MAX_BYTES    4096u
/* CRC32 of serialized bytes with the checksum field zeroed. */
#define SL_CONFIG_HEADER_BYTES 16u

/* Status codes for config operations. Negative = error. */
enum {
    SL_CFG_OK                = 0,
    SL_CFG_ERR_INVALID_ARG   = -1,
    SL_CFG_ERR_BAD_MAGIC     = -2,
    SL_CFG_ERR_UNSUPPORTED   = -3, /* unsupported major version / feature */
    SL_CFG_ERR_TOO_SMALL     = -4,
    SL_CFG_ERR_TOO_LARGE     = -5,
    SL_CFG_ERR_CHECKSUM      = -6,
    SL_CFG_ERR_MALFORMED     = -7,
    SL_CFG_ERR_IO            = -8,
    SL_CFG_ERR_NOT_FOUND     = -9,
    SL_CFG_ERR_STORAGE       = -10
};

/* Persistent configuration. Transient UI state (menu cursor/open) is excluded. */
typedef struct {
    uint32_t version;                 /* config schema version */
    uint32_t sequence;                /* monotonic save sequence for dual-slot recovery */

    /* Film profile selection. profile_name is preferred when non-empty and found;
     * profile_index is a fallback. Both are stored for robustness. */
    char     profile_name[SL_PROFILE_NAME_MAX];
    int32_t  profile_index;

    /* Custom recipe. When use_custom_recipe is non-zero, this recipe is applied
     * instead of the selected built-in profile. The recipe uses sl_profile_t so
     * it stays compatible with the existing film engine. */
    int32_t  use_custom_recipe;
    sl_profile_t custom_recipe;

    /* Multiple exposure / compositing. */
    int32_t  me_mode;                 /* sl_blend_t */
    int32_t  me_frames;               /* 1..9 */
    fx_t     blend_intensity;         /* Q16, 0..1 */

    /* Exposure / noise / output. */
    int32_t  extended_iso_stops;      /* 0..3 */
    fx_t     nr_strength;             /* Q16, 0..1 */
    int32_t  raw_preserve;            /* 0/1 */
    int32_t  output_quality;          /* 0=jpeg,1=raw,2=raw+jpeg */

    /* Preview/UI options. */
    int32_t  show_histogram;          /* 0/1 */
    int32_t  show_exposure;           /* 0/1 */
    int32_t  show_profile;            /* 0/1 */
    int32_t  downscale_mode;          /* 0=nearest,1=bilinear,2=area */

    /* v2 develop/processing settings. Persisted and applied to RAW/JPEG output. */
    int32_t  ev_comp_milli;           /* EV compensation * 1000, e.g. -500 = -0.5 EV */
    int32_t  grain_level;             /* 0=Off,1=Low,2=Medium,3=High */
    int32_t  halation;                /* 0/1 */
    int32_t  bloom;                   /* 0/1 */
    int32_t  push_pull_ev;            /* -2..+2 stops */
    int32_t  wb_preset;               /* 0=Daylight,1=Cloudy,2=Shade,3=Tungsten,4=Fluorescent,5=Custom */
    int32_t  contrast_step;           /* -2..+2 */
    int32_t  saturation_step;         /* -2..+2 */
    int32_t  tone_curve;              /* 0=Standard,1=Soft,2=Hard,3=Filmic */
    int32_t  highlight_tone;          /* 0/1 */
    int32_t  zebra;                   /* 0/1 */
    int32_t  chroma_nr;               /* 0/1 */
    int32_t  hot_pixel;               /* 0/1 */
} sl_config_t;

/* Validation report for diagnostics/testing. */
typedef struct {
    int invalid_magic;
    int unsupported_version;
    int bad_checksum;
    int bad_size;
    int truncated;
    int unknown_fields;      /* forward-compatible trailing/unknown data seen */
    int clamped_fields;      /* values adjusted into valid range */
    int defaults_used;       /* whole-config defaults were applied */
} sl_config_report_t;

/* ---- Defaults / validation ---- */

/* Fill *c with compiled-in defaults. Always succeeds for a non-NULL c. */
void sl_config_defaults(sl_config_t *c);

/* Validate and clamp all fields in-place. Returns number of fields clamped/fixed.
 * NULL is treated as 0. */
int sl_config_validate(sl_config_t *c);

/* ---- Serialization / parsing ---- */

/* Serialize *c into buf (little-endian, checksummed). Returns bytes written, or
 * negative SL_CFG_ERR_*. If buf is NULL or cap is too small, returns the required
 * size as a positive value when possible? No: returns SL_CFG_ERR_INVALID_ARG/TOO_LARGE.
 * Use sl_config_serialized_size() for sizing. */
int sl_config_serialize(const sl_config_t *c, uint8_t *buf, size_t cap);

/* Return serialized size for current version, or 0 on invalid arg. */
size_t sl_config_serialized_size(const sl_config_t *c);

/* Parse buf[0..len) into *c. On success returns SL_CFG_OK and *c contains validated
 * config. Unknown trailing bytes are ignored (forward compatible). Unsupported major
 * versions return SL_CFG_ERR_UNSUPPORTED. Malformed/checksum/size errors return
 * negative codes; *c is set to validated defaults unless c is NULL. */
int sl_config_parse(sl_config_t *c, const uint8_t *buf, size_t len, sl_config_report_t *report);

/* ---- Profile selection / recipe helpers ---- */

/* Resolve the effective profile. If use_custom_recipe is set, returns &c->custom_recipe.
 * Otherwise selects profiles[index] when index is in range, else profiles[0] when count>0,
 * else NULL. If out_index is non-NULL, writes resolved index or -1 for custom/none. */
const sl_profile_t *sl_config_resolve_profile(const sl_config_t *c,
                                              const sl_profile_t *profiles,
                                              int profile_count,
                                              int *out_index);

/* Set selected built-in profile by index; clamps to [0,profile_count-1] when count>0.
 * Clears use_custom_recipe. */
void sl_config_select_profile(sl_config_t *c, int index, const sl_profile_t *profiles, int profile_count);

/* Set a custom recipe and mark it active. Recipe is validated/clamped. */
void sl_config_set_custom_recipe(sl_config_t *c, const sl_profile_t *recipe);

/* Build an effective profile from a base profile and config develop settings.
 * Applies grain/halation/bloom/push-pull/EV/WB/contrast/saturation/tone curve/
 * highlight tone and NR fields. out must be non-NULL. base may be NULL (defaults). */
void sl_config_build_effective_profile(const sl_config_t *c, const sl_profile_t *base, sl_profile_t *out);

/* Effective noise-reduction strengths derived from the config. The film profile and the
 * streaming runtime both use these, so they cannot disagree. chroma respects the toggle;
 * luma is slightly milder than the requested strength (matches the host pipeline). */
fx_t sl_config_chroma_nr(const sl_config_t *c);
fx_t sl_config_luma_nr(const sl_config_t *c);

/* ---- Apply to simulator / preview ---- */

/* Apply persistent config to simulator state. Does not touch transient menu cursor/open
 * state except through public setters where appropriate. profile_count is used for
 * clamping profile index. */
void sl_config_apply_sim(const sl_config_t *c, sl_simulator_t *s, int profile_count);

/* Capture simulator state into *c (persistent fields only). */
void sl_config_from_sim(sl_config_t *c, const sl_simulator_t *s);

/* Apply persistent config to preview options. */
void sl_config_apply_preview_opts(const sl_config_t *c, sl_preview_opts_t *o);

/* Capture preview options into *c. */
void sl_config_from_preview_opts(sl_config_t *c, const sl_preview_opts_t *o);

/* ---- Host-side persistence (stdio). Portable format, host filesystem implementation. ---- */

/* Save config using dual-slot persistence that does not assume unverified FAT
 * atomic rename. Two slot files (<path>.s0, <path>.s1) are written with an
 * incrementing sequence number stored in the config payload. A save writes the
 * inactive slot, flushes/fsyncs it, then updates a small manifest/legacy backup.
 * An interrupted write leaves the other slot intact. Returns SL_CFG_OK on success. */
int sl_config_save_file(const sl_config_t *c, const char *path, const char *backup_path);

/* Load config from dual-slot storage. Reads both slots, selects the highest-sequence
 * valid config. If no slot is valid, attempts backup_path (or "<path>.bak" when
 * backup_path is NULL) and legacy single-file path for migration/recovery. On missing
 * data returns SL_CFG_ERR_NOT_FOUND and sets *c to defaults. On corrupt/unsupported
 * data, returns a negative error and sets *c to defaults. No partial apply. */
int sl_config_load_file(sl_config_t *c, const char *path, const char *backup_path, sl_config_report_t *report);

/* ---- Utilities ---- */

uint32_t sl_config_crc32(const uint8_t *data, size_t len);
const char *sl_config_strerror(int rc);

#endif /* SL_CONFIG_H */
