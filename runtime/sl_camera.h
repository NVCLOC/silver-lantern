/* sl_camera.h -- one simulated EOS 30D camera platform.
 *
 * Composes the three real host components into a single body:
 *
 *   Canon services   sl_simpf_t          SIMULATED LCD, storage and physical controls
 *   stock side       sl_gui_platform_t   SIMULATED Canon menu and shutter state
 *   arbitration      sl_gui_coexist_t    the stock/Silver Lantern ownership model
 *   Silver Lantern   sl_runtime_t        the unified portable runtime (real)
 *
 * The runtime and the coexistence model share one GUI application: the runtime applies the
 * persisted configuration to it, the coexistence model decides when it may own the LCD and
 * receive navigation, and sl_rt_sync_gui copies changed settings back into the configuration.
 * Events are arbitrated here, never by the runtime, so a stock control can never reach the
 * guest even though the contract table is the simulated platform's.
 *
 * Ownership rules (the runtime is only stepped while Silver Lantern owns the LCD):
 *   - stock owns: MENU/UP/DOWN/SET/half/full go to the stock handler; the runtime is idle.
 *   - Silver Lantern owns: UP/DOWN/SET navigate the shared GUI; MENU or either shutter
 *     control reclaims the LCD for stock (and may start an exposure); a logical BACK is
 *     supplied by sl_camera_guest_back.
 *   - a physical control with no role in the current owner is ignored.
 *
 * Everything Canon-side is labelled SIMULATED. This is host-only: no camera, firmware or
 * flash access, and no evidence of EOS 30D behaviour. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CAMERA_H
#define SL_CAMERA_H

#include "sl_gui_coexist.h"
#include "sl_runtime.h"
#include "sl_simpf.h"

/* Simulated Canon timing: steps (not milliseconds) an exposure and a card write take. */
#define SL_CAM_EXPOSE_STEPS 2
#define SL_CAM_WRITE_STEPS  2
/* Physical controls drained per camera step, so a stuck dial cannot starve rendering. */
#define SL_CAM_INPUTS_PER_STEP 8
#define SL_CAM_LOG_LEN 160

typedef struct {
    sl_simpf_t *sim;            /* caller-owned, configured before sl_camera_start */
    sl_platform_t base;         /* the simulated platform's own contract table */
    sl_platform_t pf;           /* what the runtime sees: input gated, display clamped */
    sl_gui_platform_t stock;    /* SIMULATED Canon menu/shutter state */
    sl_gui_coexist_t coexist;   /* ownership model + the shared GUI application */
    sl_runtime_t rt;            /* the unified runtime */
    int running;
    int redraw_stock;           /* the SIMULATED Canon screen must be redrawn */
    int phase_left;             /* steps remaining in the current shutter phase */
    unsigned long inputs;       /* physical controls arbitrated */
    unsigned long stock_frames; /* SIMULATED Canon screens drawn */
    unsigned long refused_presents; /* runtime presents refused while stock owned the LCD */
    unsigned long captures;     /* completed SIMULATED Canon captures */
} sl_camera_t;

/* Start the camera over an already initialised sl_simpf_t (storage_dir, ram_budget, script
 * and verbose are the caller's). Initialises the SIMULATED stock menu, the coexistence model
 * and the runtime with the model's GUI application. On failure nothing stays running. */
sl_status_t sl_camera_start(sl_camera_t *cam, sl_simpf_t *sim);

/* One physical control event, already decoded by the simulated platform. */
sl_status_t sl_camera_input(sl_camera_t *cam, SlInputEvent ev);

/* The logical BACK event (no physical control is assigned to it yet, docs/SL_INPUT.md).
 * At Home it exits Silver Lantern and leaves the stock menu open at its old cursor. */
sl_status_t sl_camera_guest_back(sl_camera_t *cam);

/* Drain scripted controls, advance the SIMULATED shutter, then either run one runtime step
 * (Silver Lantern owns the LCD) or redraw the SIMULATED Canon screen. */
sl_status_t sl_camera_step(sl_camera_t *cam);

/* Orderly power-off: leave the guest if active, stop the runtime (saving configuration),
 * and stop the camera. Idempotent. */
sl_status_t sl_camera_shutdown(sl_camera_t *cam);

#endif /* SL_CAMERA_H */
