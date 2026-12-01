/* sl_alpha.h -- Silver Lantern portable alpha runtime over Platform Contract v0.2.
 *
 * One session (init -> step* -> shutdown) connects
 *   logical input   platform poll_input_event -> GUI model (gui/sl_gui.h)
 *   display         GUI render callbacks -> platform display_present_rect, one row at a time
 *   configuration   engine/src/config.h records in two contract-file slots (v0.2 S7.3 step 5)
 *   photography     PPM RGB -> film profile -> streaming JPEG (engine film.h, jpeg.h)
 * Every byte of runtime memory comes from platform arenas, so the platform's RAM budget
 * bounds the runtime; every file access goes through the contract. No libc allocator or
 * stdio is used here.
 *
 * Resource budgets enforced here (in addition to the platform's RAM budget):
 *   SL_ALPHA_EVENTS_PER_STEP input events and SL_ALPHA_ROWS_PER_STEP job rows per step, so
 *   neither a stuck control nor a long job starves the other; SL_ALPHA_QUEUE queued jobs;
 *   SL_ALPHA_PROFILE_MAX profile bytes and SL_CONFIG_MAX_BYTES config bytes per file.
 *
 * Status: [SRC][HOST]. Only the simulated platform (sl_simpf.h) exists; nothing here is
 * evidence of camera behaviour. The RAW decoder still reads through stdio, so jobs take an
 * already-developed RGB PPM; RAW input through the contract is open (v0.2 S13 gate 6).
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_ALPHA_H
#define SL_ALPHA_H

#include "sl_contract.h"
#include "sl_gui.h"
#include "config.h"
#include "film.h"
#include "jpeg.h"

#define SL_ALPHA_EVENTS_PER_STEP 8
#define SL_ALPHA_ROWS_PER_STEP   16
#define SL_ALPHA_QUEUE           4
#define SL_ALPHA_NAME_MAX        32
#define SL_ALPHA_PROFILE_MAX     2048
#define SL_ALPHA_MAX_DIM         8192
#define SL_ALPHA_JPEG_QUALITY    90

typedef struct {
    int  id;
    char in[SL_ALPHA_NAME_MAX];
    char out[SL_ALPHA_NAME_MAX];
} sl_alpha_req_t;

typedef struct {
    sl_alpha_req_t req;
    int active, out_opened, y, w, h;
    sl_file_t in, out;
    sl_status_t io_err;          /* first output write error, reported by the JPEG sink */
    sl_jpeg_encoder_t *enc;
    sl_film_t *film;
    uint8_t *row;
} sl_alpha_job_t;

/* Caller-owned; fields are read-only outside sl_alpha.c. */
typedef struct {
    const sl_platform_t *pf;
    SlCapabilitySet caps;
    int running;
    SlArena session;             /* GUI, display row, config buffer: whole session */
    SlArena job_mem;             /* encoder, film, row: one job, sized to its image */
    sl_gui_app_t *gui;
    uint8_t *disp_row;
    uint8_t *cfg_buf;
    sl_status_t disp_err;
    sl_config_t cfg;
    int cfg_dirty, cfg_slot;     /* slot holding cfg on storage, -1 = none */
    int redraw;
    sl_alpha_req_t queue[SL_ALPHA_QUEUE];
    int q_head, q_count, next_id;
    sl_alpha_job_t job;
    int last_job_id;
    sl_status_t last_job_status;
    unsigned long steps, events, frames;
    size_t session_bytes, job_bytes_peak;
} sl_alpha_t;

/* Start a session. On failure everything acquired is released, running stays 0 and the
 * error is returned: SL_ERR_INVALID_ARG (NULL or incomplete platform), SL_ERR_UNSUPPORTED
 * (contract version, display/input capability or display format), SL_ERR_NOMEM (budget
 * unknown or too small). Missing, unreadable or corrupt configuration is not a failure:
 * defaults are used. */
sl_status_t sl_alpha_init(sl_alpha_t *rt, const sl_platform_t *pf);

/* One cooperative iteration: input, at most SL_ALPHA_ROWS_PER_STEP job rows, redraw.
 * Returns SL_OK, the input error, or the display error. */
sl_status_t sl_alpha_step(sl_alpha_t *rt);

/* Queue a develop job (SL-owned storage names). Returns the job id (> 0),
 * SL_ERR_UNSUPPORTED without read+write storage, SL_ERR_INVALID_ARG, SL_ERR_BUSY. The job's
 * outcome is last_job_id / last_job_status once it finishes. */
int sl_alpha_submit_develop(sl_alpha_t *rt, const char *in_name, const char *out_name);

/* 1 when no job is running or queued. */
int sl_alpha_idle(const sl_alpha_t *rt);

/* End the session: abort the running job (its partial output is removed), drop the queue,
 * save configuration if it changed, release all memory. Returns the save status (SL_OK if
 * nothing to save; SL_ERR_UNSUPPORTED without writable storage). Safe when not running. */
sl_status_t sl_alpha_shutdown(sl_alpha_t *rt);

/* Portable arena bookkeeping over platform-granted memory. */
void *sl_arena_alloc(SlArena *a, size_t bytes, size_t align);
void  sl_arena_reset(SlArena *a);

/* Film profile file for a GUI profile index (gui OPT_PROFILES order); NULL if out of range. */
const char *sl_alpha_profile_file(int index);

#endif /* SL_ALPHA_H */
