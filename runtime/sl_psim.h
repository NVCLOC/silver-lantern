/* sl_psim.h -- simulated platform services for the Silver Lantern runtime (host only).
 *
 * Implements sl_platform_adapter_t with host resources, fault injection and resource
 * accounting, so tests can prove that the runtime releases everything it acquired.
 * Display: a 320x240 RGB888 buffer. Input: a queue of logical events, or 30D MPU key
 * messages decoded by the hardware-tested payload/text/sl_input.c. Storage: a host directory.
 * Everything it produces is SIMULATED; it is not a model of camera timing or memory.
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_PSIM_H
#define SL_PSIM_H

#include "sl_runtime.h"

#define SL_PSIM_QUEUE 64

typedef struct {
    /* Faults, set before the call they affect. Version and caps are set on the adapter. */
    const char *root;           /* storage directory; NULL = no storage service */
    int fail_alloc;             /* nonzero: the next allocation fails          */
    int fail_display_open;      /* nonzero: display_open returns this status   */
    int fail_input_open;        /* nonzero: input_open returns this status     */
    int fail_present_at;        /* fail the n-th present (1-based); 0 = never  */

    /* Observed. */
    int allocs_live, display_opened, input_opened, presents, logs;
    int misuse;                 /* double open, close without open, use while closed */
    char last_log[SL_GUI_STATUS_LEN];
    uint8_t fb[SL_GUI_FB_SIZE];
    InputEvent queue[SL_PSIM_QUEUE];
    int q_head, q_count;
} sl_psim_t;

/* Reset *s (contract 0.2, caps DISPLAY|INPUT, no storage, no faults) and fill *pf. */
void sl_psim_init(sl_psim_t *s, sl_platform_adapter_t *pf);

/* Queue one logical event; -1 when the queue is full. */
int sl_psim_push(sl_psim_t *s, InputEvent ev);

/* Queue the logical events of one 30D MPU key message (sl_input_key mapping). */
void sl_psim_key(sl_psim_t *s, int code, int param);

#endif
