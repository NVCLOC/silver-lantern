/* sl_cf_bridge.h -- the runtime's develop-job storage over the standalone CF policy.
 *
 * The runtime keeps Platform Contract v0.2. The bridge gives it a platform whose job I/O is
 * owned by the CF policy (docs/ALPHA_INTEGRATION_30D.md §4):
 *   file_open(A:/DCIM/###CCCCC/CCCC####.CR2, READ) -> sl_cf_original_open (read-only)
 *   file_read / file_read_at on that handle        -> sl_cf_original_read
 *   file_open(A:/SL/XXXXXXXX.JPG, CREATE_EXCL)     -> sl_cf_develop_begin (stage .TMP)
 *   file_write on the output                       -> sl_cf_develop_write
 *   file_sync on the output (the runtime's commit) -> sl_cf_develop_finish (publish .JPG)
 *   file_close of an uncommitted output            -> cancel + reap (stage quarantined)
 *   file_remove of that output name                -> sl_cf_develop_discard of its stage
 * While the original is open, arenas are lent from the policy's workspace: the encoder's
 * memory is held there before the stage is created, and settings (which the policy refuses
 * while an original is open) never share it. Every other service and every name outside
 * "A:/" goes to the base platform unchanged.
 *
 * Capability gate: init refuses a policy without a complete develop backend, so a build with
 * no camera card service has no bridge and the runtime sees only the base platform's storage.
 * One serialized owner. Stop the policy only after sl_rt_shutdown has returned.
 * Status: [SRC][HOST]. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CF_BRIDGE_H
#define SL_CF_BRIDGE_H

#include "sl_cf_policy.h"

typedef struct {
    sl_platform_t pf;              /* give &pf to sl_rt_init */
    const sl_platform_t *base;
    sl_cf_policy_t *policy;
    uint32_t max_output;           /* proven byte ceiling of one developed output */
    uint32_t pos;                  /* sequential read position in the original */
    uint32_t id;                   /* stage id of the current output, 0 = none */
    size_t lent;                   /* workspace bytes lent to live job arenas */
    int arenas;                    /* live lent arenas */
    int original, output;          /* handles the policy holds for the runtime */
    int quarantined;               /* stage `id` was left unpublished; remove discards it */
} sl_cf_bridge_t;

sl_status_t sl_cf_bridge_init(sl_cf_bridge_t *b, const sl_platform_t *base,
                              sl_cf_policy_t *policy, uint32_t max_output);

#endif /* SL_CF_BRIDGE_H */
