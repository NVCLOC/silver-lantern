/* sl_store_sim.h — simulated storage device for tests and benchmarks.
 *
 * EXPERIMENTAL, host-only. Wraps another sl_store and adds a byte capacity, a
 * transfer-rate model (no sleeping: it accumulates simulated seconds), and
 * injectable read/write failures including torn writes. GPLv2.
 */
#ifndef SL_STORE_SIM_H
#define SL_STORE_SIM_H

#include "sl_scratch.h"

#define SL_SIM_MAX_FILES 32

typedef struct {
    char name[SL_SCRATCH_NAME_MAX];
    uint64_t size;
} sl_sim_file;

typedef struct {
    sl_store *base;
    uint64_t capacity;        /* 0 = unlimited */
    uint64_t used;
    double bytes_per_sec;     /* 0 = no timing model */
    double io_seconds;
    uint64_t reads, writes;
    uint64_t bytes_read, bytes_written;
    int pending_write_status; /* 0 = none */
    int pending_write_partial;/* bytes written before the failure, -1 = none */
    char pending_write_suffix[SL_SCRATCH_NAME_MAX];
    int pending_read_status;
    char pending_read_suffix[SL_SCRATCH_NAME_MAX];
    sl_sim_file files[SL_SIM_MAX_FILES];
    int nfiles;
} sl_sim_store;

void     sl_sim_init(sl_sim_store *s, sl_store *base, uint64_t capacity,
                     double bytes_per_sec);
sl_store sl_sim_ops(sl_sim_store *s);

void sl_sim_set_capacity(sl_sim_store *s, uint64_t capacity);
void sl_sim_reset_stats(sl_sim_store *s);

/* Fail the next write (or the next write whose name ends with `suffix`, when
 * non-NULL). With partial >= 0 the first partial bytes reach the base store and
 * the call still returns a failure, modelling a torn write. */
void sl_sim_fail_next_write(sl_sim_store *s, const char *suffix, int status,
                            int partial);
void sl_sim_fail_next_read(sl_sim_store *s, const char *suffix, int status);

#endif /* SL_STORE_SIM_H */
