/* sl_store.h -- storage arbitration between Silver Lantern and Canon's capture path.
 *
 * sl_fio.h serves the Platform Contract file calls over the evidenced Canon FIO wrappers, but
 * "no lock" and a capture task that writes the card at priority 25 mean a caller cannot simply
 * issue one FIO call after another (docs/COEXISTENCE_ARCHITECTURE.md, R-29). This layer sits
 * between the contract and sl_fio.h and gives the card one owner at a time:
 *
 *   IDLE     (capture off)  every call goes straight through sl_fio.
 *   CAPTURE  (capture on)   Canon's SRec_Cf owns the card: no service call is made. Writes are
 *                           copied into a bounded pending queue; reads, opens, closes,
 *                           positional reads, existence checks and removes are refused
 *                           (SL_ERR_BUSY) because they need the card now and cannot be deferred
 *                           without changing what the caller observes.
 *   DRAINING (capture off)  the queued writes are applied in the order they were accepted.
 *                           Every entry point drains first, and sl_store_drain() does it
 *                           explicitly; a drain that is preempted by a new shot stops
 *                           between service calls and leaves the rest queued.
 *
 * What the deferred write means: a write accepted while Canon records is *buffered*, and
 * *out_written reports the bytes the arbiter now owns (the same contract as a short write,
 * except the bytes are in RAM, not on the card). While anything is pending, every other entry
 * point is drained first, so the sequential position of each SL handle can never skip over
 * unlanded bytes. A power cut loses buffered bytes - bounded by SL_STORE_PENDING_BYTES and
 * reported through sl_store_pending_bytes() - which is exactly the window the policy's
 * "no card write while recording" rule exists to keep short.
 *
 * Ownership and shutdown:
 *   - Handles belong to the caller. Only the caller's own handle may be written or closed, and
 *     only through a write handle. A write in flight in the queue belongs to the handle that
 *     accepted it; a close is refused until the queue is empty, so queued bytes can never be
 *     attached to a released handle.
 *   - A failed close *retains* the caller's handle unless the adapter reports it spent
 *     (SL_ERR_NOT_FOUND or SL_ERR_INVALID_ARG), so a service whose fd outlives an error can be
 *     retried instead of leaked (SL-031). The handle stays live and shutdown stays refused.
 *   - sl_store_shutdown() refuses while Canon owns the card, while buffered bytes cannot be
 *     written (the caller must retry or call sl_store_abandon() and say so), and while a
 *     handle is live. It is idempotent and makes every later call SL_ERR_UNSUPPORTED.
 *   - The queue is a fixed 4 KB (four 1 KB chunks). That is one full SL_FIO_MAX_IO write and
 *     one full configuration file (SL_CONFIG_MAX_BYTES), so an interruption can never leave a
 *     half-accepted write behind: a write is deferred whole or refused whole.
 *
 * Capture handshake (SL-027): coordination with Canon does not exist. A capture signal that
 * arrives while a card call is in flight cannot recall that call, so sl_store_set_capture()
 * reports it (return 1), counts it (exclusion_lost) and marks the write handle suspect. A
 * suspect handle is still closed, but sl_store_file_close() returns SL_ERR_IO for it: the
 * bytes may have interleaved with Canon's write, so the caller must treat the output as
 * untrustworthy (sl_store_file_close returns SL_ERR_UNTRUSTED after releasing the handle; the
 * runtime fails the job and removes it). A signal between calls is exact: the next entry point
 * refuses before touching the card.
 *
 * What this is not: an interlock with Canon. It is SL quiescing itself on a capture signal.
 * Who calls that signal, and whether Canon can be asked before it writes, is unproven (R-29,
 * R-32), which is why the guest policy of docs/COEXISTENCE_ARCHITECTURE.md still withholds
 * every file capability. Status: [SRC]; tests are [HOST] over the emulated card. GPLv2. Part
 * of Silver Lantern.
 */
#ifndef SL_STORE_H
#define SL_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "sl_contract.h"
#include "sl_fio.h"

#define SL_STORE_CHUNK_BYTES   1024u
#define SL_STORE_CHUNKS        4
#define SL_STORE_PENDING_BYTES (SL_STORE_CHUNK_BYTES * SL_STORE_CHUNKS)

#if SL_STORE_PENDING_BYTES < SL_FIO_MAX_IO
#error "the pending queue must hold one full-size adapter write, or a write is neither wholly deferred nor wholly refused"
#endif

typedef struct {
    int fd;                              /* the SL handle that accepted the bytes */
    size_t len;
    uint8_t data[SL_STORE_CHUNK_BYTES];
} sl_store_chunk_t;

/* Public so tests can read counters, as sl_fio_t and sl_30d_t are. Fields belong to
 * sl_store.c; nothing outside it writes them. */
typedef struct {
    sl_fio_t *fio;
    int running;
    volatile int capture;                /* 1 while Canon owns the card; word-sized (R-16) */

    sl_store_chunk_t chunks[SL_STORE_CHUNKS];
    unsigned head, count;                /* FIFO ring of the chunks in flight */
    size_t pending_bytes;

    uint8_t live[SL_FIO_MAX_FILES];      /* handles this layer opened, and their direction */
    uint8_t wronly[SL_FIO_MAX_FILES];
    int files_live;

    /* capture handshake: a signal delivered while a card call is in flight means exclusion
     * could not be guaranteed for that call (SL-027). */
    int in_call;                         /* >0 while a service call is bracketed */
    int in_call_fd;                      /* handle that call belongs to, -1 for a path call */
    int call_raced;                      /* the signal arrived during the current call */
    uint8_t suspect[SL_FIO_MAX_FILES];   /* a write on this handle may have interleaved */
    unsigned long exclusion_lost;        /* signals delivered inside a card call */

    /* counters */
    unsigned long deferred;              /* writes accepted into the queue */
    unsigned long drains;                /* service write calls made by drain */
    unsigned long drain_errors;
    unsigned long refused;               /* calls refused because Canon owned the card */
    unsigned long abandoned;             /* bytes dropped by sl_store_abandon */
    unsigned long close_retained;        /* failed closes that kept the caller's handle */
} sl_store_t;

/* Prepare the arbiter over a live file adapter. SL_ERR_INVALID_ARG for NULL arguments or a
 * file adapter that is not running (there is no service to arbitrate); SL_ERR_BUSY if already
 * running. No card call is made. */
sl_status_t sl_store_init(sl_store_t *s, sl_fio_t *fio);

/* Flush what can be flushed, then stop. SL_ERR_BUSY, changing nothing, while Canon owns the
 * card, while buffered bytes cannot be written, or while a handle is live. SL_OK otherwise,
 * including on a second call; the file adapter is shut down as part of it. */
sl_status_t sl_store_shutdown(sl_store_t *s);

/* Capture signal (task context, O(1), no platform call). Set from Canon's capture path when a
 * shot starts and cleared when it finishes, exactly like the policy's SHOOT_BEGIN/SHOOT_END
 * (R-32: this is an integration point, not a proven hook). Ignored when not running. Returns 1
 * when a card call was in flight at the moment of the signal: exclusion for that call could
 * not be guaranteed, so the handle it belonged to is now suspect and its close reports
 * SL_ERR_IO. Returns 0 otherwise. */
int sl_store_set_capture(sl_store_t *s, int active);

/* Apply the pending queue in order. SL_OK when nothing remains queued; SL_ERR_BUSY without a
 * service call while Canon owns the card; the adapter's status (bytes that landed are
 * accounted, the rest stays queued) when a write fails. Safe to call at any time. */
sl_status_t sl_store_drain(sl_store_t *s);

/* Drop the pending queue and return the number of bytes discarded. The caller is saying the
 * output is being abandoned; this is the only way out of a queue that can no longer be written
 * (card removed, full). Handles are unaffected. */
size_t sl_store_abandon(sl_store_t *s);

/* Observers for callers and tests. */
int sl_store_capture_active(const sl_store_t *s);
size_t sl_store_pending_bytes(const sl_store_t *s);
int sl_store_files_live(const sl_store_t *s);

/* The contract's file operations, arbitrated. Before init and after shutdown they return
 * SL_ERR_UNSUPPORTED (open returns it as a status; sl_file_t is int32_t). */
sl_file_t   sl_store_file_open(sl_store_t *s, const char *name, SlFileMode mode);
sl_status_t sl_store_file_close(sl_store_t *s, sl_file_t fd);
sl_status_t sl_store_file_read(sl_store_t *s, sl_file_t fd, void *buf, size_t len, size_t *out_read);
sl_status_t sl_store_file_write(sl_store_t *s, sl_file_t fd, const void *buf, size_t len, size_t *out_written);
sl_status_t sl_store_file_read_at(sl_store_t *s, sl_file_t fd, uint64_t offset, void *buf, size_t len,
                                  size_t *out_read);
sl_status_t sl_store_file_sync(sl_store_t *s, sl_file_t fd);
sl_status_t sl_store_file_exists(sl_store_t *s, const char *name);
sl_status_t sl_store_file_remove(sl_store_t *s, const char *name);

#endif /* SL_STORE_H */
