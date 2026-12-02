/* sl_journal.h — resumable computational-photography jobs over the tile cache.
 *
 * EXPERIMENTAL, host-only, portable C99.
 *
 * A job renders the image's tiles in order. Each finished tile is written to a
 * bounded, stable output file and then recorded in an append-only journal. On
 * the next open the journal is validated record by record and against the
 * output file, a torn tail is truncated, and the run resumes at the first
 * unfinished tile. Cancellation and storage exhaustion stop between tiles and
 * leave exactly that state; nothing already journaled is recomputed.
 *
 * The cache is transient; the output file and journal are the durable state.
 * Original source images are never written: the job only appends its own
 * "slj<instance>_" files through the supplied store.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_JOURNAL_H
#define SL_JOURNAL_H

#include "sl_scratch.h"

typedef struct sl_job sl_job;

typedef struct {
    void *ctx;
    /* Render output tile `tile` into cache layer 0. The callback must fill the
     * tile with sl_scratch_tile(cache, tile, SL_TILE_WRITE, ...) and release it.
     * Return SL_SCR_OK to commit, SL_SCR_ECANCEL when `*cancel` is set or the caller
     * cancels, or another negative status. A failed tile is not journaled. */
    int (*render)(void *ctx, sl_job *job, sl_scratch *cache, int tile,
                  int *cancel);
} sl_job_ops;

/* Open or resume a job. `signature` fingerprints the job's inputs and settings;
 * a mismatch is reported as SL_SCR_ECORRUPT so a different job can never silently
 * consume this one's output. `resumed` receives the number of finished tiles.
 */
int  sl_job_open(sl_store *store, sl_scratch *cache, int job_id,
                 uint64_t signature, const sl_job_ops *ops,
                 sl_job **out, int *resumed);

/* Render all remaining tiles. Returns SL_SCR_OK when the job is complete,
 * SL_SCR_ECANCEL/another status on a stop. Safe to call again after a stop. */
int  sl_job_run(sl_job *job, int *cancel);

/* Read one finished output tile. `cap` must be >= sl_job_tile_bytes(). When
 * `crc` is non-NULL it receives the tile's CRC-32. */
int  sl_job_read_output(sl_job *job, int tile, void *buf, size_t cap,
                        uint32_t *crc);

int  sl_job_done(const sl_job *job);
int  sl_job_total(const sl_job *job);
size_t sl_job_tile_bytes(const sl_job *job);

/* Free the job; durable files stay for a later resume. */
void sl_job_close(sl_job *job);

/* Free the job and remove its output and journal files. */
int  sl_job_discard(sl_job *job);

#endif /* SL_JOURNAL_H */
