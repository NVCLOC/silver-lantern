/* sl_runtime.h -- the Silver Lantern portable runtime over Platform Contract v0.2.
 *
 * One session (init -> step* -> shutdown) connects
 *   logical input   platform poll_input_event -> GUI model (gui/sl_gui.h)
 *   display         GUI render callbacks -> platform display_present_rect, one row at a time
 *   configuration   engine/src/config.h v2 records in two contract-file slots (v0.2 S7.3
 *                   step 5); every GUI item with a config field is persisted (SETTINGS table)
 *   photography     genuine CR2 RAW (sl_cr2src.h) or a developed RGB PPM -> film profile with
 *                   the configured develop settings (sl_config_build_effective_profile) ->
 *                   NR/hot-pixel -> grain -> streaming JPEG (engine film.h, jpeg.h)
 * Every byte of runtime memory comes from platform arenas, so the platform's RAM budget
 * bounds the runtime; every file access goes through the contract. No libc allocator or
 * file I/O is used here.
 *
 * Cooperative scheduling: each step handles at most SL_RT_EVENTS_PER_STEP input events and
 * SL_RT_ROWS_PER_STEP job rows, so neither a stuck control nor a long job starves the other.
 * Other bounds: SL_RT_QUEUE queued jobs, SL_RT_PROFILE_MAX profile bytes, SL_CONFIG_MAX_BYTES
 * config bytes per file, SL_RT_MAX_DIM pixels per side.
 *
 * Status: [SRC][HOST][EMU]. Only the simulated platform (sl_simpf.h) exists; nothing here is
 * evidence of camera behaviour. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_RUNTIME_H
#define SL_RUNTIME_H

#include "sl_contract.h"
#include "sl_cr2src.h"
#include "sl_denoise_stream.h"
#include "sl_gui.h"
#include "config.h"
#include "film.h"
#include "jpeg.h"

#define SL_RT_EVENTS_PER_STEP 8
#define SL_RT_ROWS_PER_STEP   16
#define SL_RT_QUEUE           4
#define SL_RT_NAME_MAX        32
#define SL_RT_PROFILE_MAX     512
#define SL_RT_MAX_DIM         8192
#define SL_RT_JPEG_QUALITY    90
#define SL_RT_GRAIN_SEED      0x5177A1u   /* fixed: the same file and settings give the same JPEG */

typedef struct {
    int  id;
    char in[SL_RT_NAME_MAX];
    char out[SL_RT_NAME_MAX];
} sl_rt_req_t;

typedef struct {
    sl_rt_req_t req;
    int active, out_opened, is_cr2, y, w, h;
    int cleanup;                 /* teardown started; handles and output retained until confirmed */
    sl_status_t result;          /* outcome being reported when teardown completes */
    sl_file_t in, out;
    sl_status_t io_err;          /* first output write error, reported by the JPEG sink */
    sl_jpeg_encoder_t *enc;
    sl_profile_t *profile;       /* effective profile: base + configured develop settings */
    sl_film_t *film;
    sl_film_stream_t *stream;    /* arena-backed per-pixel + halation/bloom/grain pipeline */
    uint8_t *row;
    sl_denoise_stream_t *dn;     /* bounded streaming NR; NULL when all three filters are off */
    int dn_flushed;
    sl_cr2src_t cr2;
} sl_rt_job_t;

/* Caller-owned; fields are read-only outside sl_runtime.c. */
typedef struct {
    const sl_platform_t *pf;
    SlCapabilitySet caps;
    int running;
    SlArena session;             /* GUI, display row, scratch: whole session */
    SlArena job_mem;             /* encoder, film, rows, RAW decoder: one job, sized to its image */
    SlArena job_aux;             /* streaming halation/bloom/grain buffers: O(width * radius) */
    sl_gui_app_t *gui;
    uint8_t *disp_row;
    uint8_t *scratch;            /* SL_CONFIG_MAX_BYTES: config records, then CR2 headers */
    sl_status_t disp_err;
    sl_config_t cfg;
    int cfg_dirty, cfg_slot;     /* slot holding cfg on storage, -1 = none */
    int cfg_pending;             /* a save has been started (its record is not committed) */
    int cfg_pending_slot;
    uint32_t cfg_pending_seq;
    sl_file_t cfg_fd;            /* a slot handle a failed close retained, -1 = none */
    int redraw;
    sl_rt_req_t queue[SL_RT_QUEUE];
    int q_head, q_count, next_id;
    sl_rt_job_t job;
    int last_job_id;
    sl_status_t last_job_status;
    unsigned long steps, events, frames;
    size_t session_bytes, job_bytes_peak;
} sl_runtime_t;

/* Start a session. On failure everything acquired is released, running stays 0 and the
 * error is returned: SL_ERR_INVALID_ARG (NULL or incomplete platform), SL_ERR_UNSUPPORTED
 * (contract version, display/input capability or display format), SL_ERR_NOMEM (budget
 * unknown or too small). Missing, unreadable or corrupt configuration is not a failure:
 * defaults are used. */
sl_status_t sl_rt_init(sl_runtime_t *rt, const sl_platform_t *pf);

/* Start the same runtime without an input or display service. The sole caller owns
 * the UI and uses the public job fields for progress and results. Configuration and
 * job I/O still use the platform contract. */
sl_status_t sl_rt_init_headless(sl_runtime_t *rt, const sl_platform_t *pf);
/* Apply a confirmed recipe while idle. The runtime owns its save sequence. */
sl_status_t sl_rt_set_headless_recipe(sl_runtime_t *rt, const sl_config_t *recipe);
/* Drop queued work and abort the current headless job. If teardown retains a handle,
 * the caller keeps the runtime and retries when its platform can service it. */
sl_status_t sl_rt_cancel_headless(sl_runtime_t *rt);

/* One cooperative iteration: input, at most SL_RT_ROWS_PER_STEP job rows, redraw.
 * Returns SL_OK, the input error, or the display error. */
sl_status_t sl_rt_step(sl_runtime_t *rt);

/* Queue a develop job (SL-owned storage names). The input is a CR2 (needs SL_CAP_FILE_READ_AT)
 * or a P6 PPM, told apart by its first bytes. Returns the job id (> 0), SL_ERR_UNSUPPORTED
 * without read+write storage and atomic create-if-absent (SL_CAP_FILE_CREATE_EXCL),
 * SL_ERR_INVALID_ARG, SL_ERR_BUSY. The job's outcome is last_job_id / last_job_status once it
 * finishes. An output is created exclusively: an existing file is never replaced. */
int sl_rt_submit_develop(sl_runtime_t *rt, const char *in_name, const char *out_name);

/* 1 when no job is running, queued or still being torn down. A job whose handles or partial
 * output could not be released (Canon owns the card) keeps this 0 until the cleanup succeeds. */
int sl_rt_idle(const sl_runtime_t *rt);

/* End the session: abort the running job and finish its teardown (closing every retained
 * handle and removing a partial output), drop the queue, save configuration if it changed,
 * release all memory. Returns SL_OK, the save status, or SL_ERR_BUSY when teardown cannot
 * complete yet: in that case nothing is dropped, the runtime keeps running, and the caller
 * must retry after the card is available. Safe when not running. */
sl_status_t sl_rt_shutdown(sl_runtime_t *rt);

/* Portable arena bookkeeping over platform-granted memory. */
void *sl_arena_alloc(SlArena *a, size_t bytes, size_t align);
void  sl_arena_reset(SlArena *a);

/* Film profile file for a GUI profile index (gui OPT_PROFILES order); NULL if out of range. */
const char *sl_rt_profile_file(int index);

/* Persisted GUI settings: the config field behind GUI item tile/key, as option index ->
 * value. Exposed for tests; the runtime uses it to load, show and save every setting. */
typedef struct {
    const char *tile, *key;
    size_t offset;               /* int32_t / fx_t field in sl_config_t */
    int bias;                    /* value = index + bias, when lut is NULL */
    const int32_t *lut;          /* else value = lut[index] */
    int lut_n;
} sl_rt_setting_t;
extern const sl_rt_setting_t sl_rt_settings[];
extern const int sl_rt_setting_count;

#endif /* SL_RUNTIME_H */
