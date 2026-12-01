/* sl_runtime.h -- portable Silver Lantern runtime: lifecycle and platform adapter interface.
 *
 * The runtime owns the session lifecycle (init -> step* -> shutdown) and connects
 *   logical input   (adapter input service, InputEvent from engine/src/platform.h)
 *   GUI rendering   (gui/sl_gui.h model, drawn through the adapter's sl_gui_backend_t)
 *   configuration   (engine/src/config.h, persisted only when the adapter grants storage)
 *   photography     (RAW -> film -> JPEG jobs, engine/src/film_jpeg.h)
 * It never touches Canon addresses or a C library allocator/file API itself: every resource
 * comes from the adapter, and the adapter reports what is unavailable (contract v0.2 §4.1).
 *
 * Status: [SRC][HOST] only. The only adapter is the simulated one (sl_psim.h); no camera
 * adapter exists, and nothing here is evidence of camera behaviour.
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_RUNTIME_H
#define SL_RUNTIME_H

#include <stddef.h>
#include <stdint.h>
#include "platform.h"   /* InputEvent: the logical input events */
#include "sl_gui.h"
#include "config.h"

/* Status codes: the contract v0.2 §6.3 names. */
enum {
    SL_OK = 0,
    SL_ERR_UNSUPPORTED = -1,
    SL_ERR_INVALID_ARG = -2,
    SL_ERR_NOT_FOUND = -3,
    SL_ERR_IO = -4,
    SL_ERR_NOMEM = -5,
    SL_ERR_BUSY = -9
};

/* Contract version this runtime speaks (v0.2 §3). */
#define SL_CONTRACT_MAJOR 0
#define SL_CONTRACT_MINOR 2

/* Capability flags (v0.2 §4.2). Unknown or absent means unavailable. */
#define SL_CAP_DISPLAY    0x0001u
#define SL_CAP_INPUT      0x0002u
#define SL_CAP_FILE_READ  0x0010u
#define SL_CAP_FILE_WRITE 0x0020u

/* Platform adapter: one per platform (camera, simulator). ctx is passed back unchanged.
 * Every function pointer is required; a service the platform lacks is reported through
 * caps, and its functions then return SL_ERR_UNSUPPORTED. */
typedef struct {
    void *ctx;
    uint16_t contract_major, contract_minor;
    uint32_t caps;                                   /* SL_CAP_* available now */

    /* Memory for runtime-owned state; NULL when exhausted. */
    void *(*alloc)(void *ctx, size_t n);
    void  (*release)(void *ctx, void *p);

    /* Display: open fills *out with clipped drawing callbacks; present shows what was drawn. */
    int  (*display_open)(void *ctx, sl_gui_backend_t *out);
    int  (*display_present)(void *ctx);
    void (*display_close)(void *ctx);

    /* Input: non-blocking; INPUT_NONE when no event is pending. */
    int  (*input_open)(void *ctx);
    InputEvent (*input_poll)(void *ctx);
    void (*input_close)(void *ctx);

    /* Storage: map an SL-owned file name to a platform path the engine file code can open. */
    int  (*storage_path)(void *ctx, const char *name, char *out, size_t cap);

    void (*log)(void *ctx, const char *msg);
} sl_platform_adapter_t;

typedef enum { SL_RT_STOPPED = 0, SL_RT_RUNNING = 1 } sl_rt_state_t;

#define SL_RT_MAX_JOBS     4
#define SL_RT_NAME_MAX     64
#define SL_RT_PATH_MAX     256
#define SL_RT_EVENTS_STEP  16    /* input events handled per step, so a stuck key cannot starve jobs */
#define SL_RT_CONFIG_NAME  "SLCONFIG.BIN"
#define SL_RT_JPEG_QUALITY 90

typedef struct {
    int  id;
    char raw[SL_RT_NAME_MAX];    /* SL-owned storage names, resolved by storage_path */
    char jpeg[SL_RT_NAME_MAX];
} sl_rt_job_t;

/* Caller-owned (static on the camera); fields are private to sl_runtime.c. */
typedef struct {
    sl_rt_state_t state;
    const sl_platform_adapter_t *pf;
    unsigned held;               /* resources acquired, for unwinding */
    sl_gui_backend_t display;
    sl_gui_app_t *gui;           /* from pf->alloc */
    sl_config_t config;
    int config_dirty;
    int redraw;
    sl_rt_job_t jobs[SL_RT_MAX_JOBS];
    int job_head, job_count, next_job_id;
    int last_job_id, last_job_status;
} sl_runtime_t;

/* Start a session. On failure every resource acquired so far is released, the runtime stays
 * SL_RT_STOPPED, and the error is returned: SL_ERR_INVALID_ARG (bad adapter),
 * SL_ERR_UNSUPPORTED (contract version or a required display/input capability missing),
 * SL_ERR_NOMEM, or the failing service's own status. Missing or unreadable storage is not a
 * failure: the runtime starts with default configuration. */
int sl_rt_init(sl_runtime_t *rt, const sl_platform_adapter_t *pf);

/* One cooperative iteration: handle up to SL_RT_EVENTS_STEP input events, run at most one
 * queued job, and redraw if anything changed. Returns SL_OK or the present error. */
int sl_rt_step(sl_runtime_t *rt);

/* Queue a RAW -> film -> JPEG job using the configured film profile. Returns the job id
 * (> 0), SL_ERR_UNSUPPORTED without read+write storage, SL_ERR_BUSY when the queue is full. */
int sl_rt_submit_develop(sl_runtime_t *rt, const char *raw_name, const char *jpeg_name);

/* Film profile file for a GUI Emulsion > Profile option index, or NULL out of range. */
const char *sl_rt_profile_file(int index);

/* End the session: drop queued jobs, save configuration if it changed and storage allows,
 * close input and display, release memory. Always releases everything; returns the save
 * status (SL_OK when there was nothing to save). Safe on a stopped runtime. */
int sl_rt_shutdown(sl_runtime_t *rt);

#endif
