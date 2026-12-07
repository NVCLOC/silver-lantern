/* Independent, offline CF policy. GPLv2. Part of Silver Lantern. */
#ifndef SL_CF_POLICY_H
#define SL_CF_POLICY_H

#include "sl_fio.h"
#include "config.h"

#define SL_CF_SETTINGS_WORKSPACE (SL_CONFIG_MAX_BYTES + 1u)

typedef struct {
    void *ctx;

    /* Try to obtain a real card grant for this mount generation. SL_OK certifies
     * that the card is mounted and that stock recording and shutdown are excluded
     * through leave(), including any I/O inside close(). An observation, timeout,
     * card change or unknown state cannot yield SL_OK. A generation is not reused.
     * Each grant covers at most one backend operation. No polling or sleeps here. */
    sl_status_t (*enter)(void *, uint64_t generation);
    void (*leave)(void *);

    /* Original opens are read-only and limited to a validated DCF CR2 path.
     * The backend must establish that the selected original is complete and
     * stable for the lifetime of the handle (including across card grants). */
    sl_file_t (*open_original)(void *, const char *path);
    sl_status_t (*read_at)(void *, sl_file_t, uint32_t, void *, size_t, size_t *);

    /* All private callbacks use A:/SL/. The backend must establish directory
     * isolation, including aliases, and give this policy sole private namespace
     * ownership across grants. Other instances cannot modify it concurrently.
     * open_settings only sees the fixed A/B slots. create_stage is exclusive. */
    sl_file_t (*open_settings)(void *, const char *path, SlFileMode);
    sl_file_t (*create_stage)(void *, const char *path);
    sl_status_t (*write)(void *, sl_file_t, const void *, size_t, size_t *);
    /* Flush file data and length, plus the entry for a newly created settings
     * slot. A failed settings sync or close can leave a complete record. */
    sl_status_t (*sync)(void *, sl_file_t);
    /* Conservative capacity check. Subsequent writes still enforce backend
     * capacity because stock work can consume space between grants. */
    sl_status_t (*space)(void *, uint32_t bytes);
    /* Atomic, same-directory, no replacement. Return UNTRUSTED if the result
     * is ambiguous. SL_OK must include durable directory publication. */
    sl_status_t (*publish)(void *, const char *stage, const char *final);
    sl_status_t (*discard_stage)(void *, const char *path);

    /* Report definite release independently of the status. A retained handle
     * must remain exclusively ours and safe to retry on the same generation.
     * No old handle may be submitted on a different generation. */
    sl_status_t (*close)(void *, sl_file_t, int *released);
} sl_cf_policy_io_t;

/* Caller-owned, zero initialized before init, one serialized task owner.
 * Workspace is dedicated through stop/deallocation, suitably aligned by the
 * caller, and may be used by its encoder only during development. Fields are
 * private to the implementation. No allocation or queued writes. */
typedef struct {
    sl_cf_policy_io_t io;
    void *workspace;
    size_t workspace_bytes;
    uint64_t generation;
    sl_file_t original, output, settings;
    uint32_t id, limit, written;
    unsigned phase;
    int in_service, cancelled, stopped;
} sl_cf_policy_t;

sl_status_t sl_cf_policy_init(sl_cf_policy_t *, const sl_cf_policy_io_t *, uint64_t generation,
                              void *workspace, size_t workspace_bytes);

/* A:/DCIM/###CCCCC/CCCC####.CR2, uppercase, directory numbers 100..999.
 * I/O uses at most SL_FIO_MAX_IO bytes and signed 32-bit offsets. */
sl_status_t sl_cf_original_open(sl_cf_policy_t *, const char *);
sl_status_t sl_cf_original_read(sl_cf_policy_t *, uint32_t offset, void *, size_t, size_t *);
sl_status_t sl_cf_original_close(sl_cf_policy_t *);

/* Begin with an original open, a proven output size ceiling and the workspace
 * requirement of the encoder. Each write reports bytes actually written. Call
 * finish only after successful encoding. When a grant is temporarily denied,
 * finish can be retried without repeating a successful sync/close. */
sl_status_t sl_cf_develop_begin(sl_cf_policy_t *, uint32_t id, uint32_t max_bytes,
                               size_t required_workspace);
sl_status_t sl_cf_develop_write(sl_cf_policy_t *, const void *, size_t, size_t *);
sl_status_t sl_cf_develop_finish(sl_cf_policy_t *);

/* Cancel and stop latch entirely in RAM. Reap closes retained handles under
 * the same grant rules. It never writes payload bytes, publishes or removes
 * a path. Stop is permanent. A successful reap after stop releases ownership
 * of workspace and handles. A retained close error keeps ownership visible. */
sl_status_t sl_cf_policy_cancel(sl_cf_policy_t *);
sl_status_t sl_cf_policy_stop(sl_cf_policy_t *);
sl_status_t sl_cf_policy_reap(sl_cf_policy_t *);

/* Interrupted stages are quarantined by extension and never resumed or
 * published after restart. Explicitly discard a known ID only while idle. */
sl_status_t sl_cf_develop_discard(sl_cf_policy_t *, uint32_t id);

/* Reuses SLCFG.A/B and the existing config codec. Load returns defaults with
 * NOT_FOUND or CORRUPT if neither slot is usable. On other errors its output is
 * untouched. Save rescans before choosing the non-current slot. A sync/close
 * error may leave a valid newer record. A fresh load resolves that outcome. */
sl_status_t sl_cf_settings_load(sl_cf_policy_t *, sl_config_t *);
sl_status_t sl_cf_settings_save(sl_cf_policy_t *, const sl_config_t *);

#endif
