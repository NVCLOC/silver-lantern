/* sl_cf_emu.h -- emulated CompactFlash volume behind the Canon FIO service table.
 *
 * This is the offline body the SL file adapter (sl_fio.h) is tested against: a card with
 * 512-byte blocks, a FAT-style block chain per file, files named by absolute card paths
 * ("A:/..."), open handles with a position, and fault injection.  It models the service
 * behaviour the evidence gives (docs/CF_READONLY_ACCESS.md S2.1): a name-based file API
 * with fd, byte counts, short reads/writes, size and remove.  It is not a FAT12/16/32
 * implementation and it does not model on-card structures, directory entries, the ATA
 * driver or Canon's FSU/catFs layers; no result from it is camera evidence.
 *
 * Host only (malloc + stdio for loading a fixture), like sl_30d_emu.c.  GPLv2. Part of
 * Silver Lantern.
 */
#ifndef SL_CF_EMU_H
#define SL_CF_EMU_H

#include <stddef.h>
#include <stdint.h>

#include "sl_fio.h"

#define SL_CF_BLOCK_BYTES 512u
#define SL_CF_MAX_BLOCKS  40960u        /* 20 MB ceiling; the largest fixture is ~12 MB */
#define SL_CF_MAX_FILES   32
#define SL_CF_MAX_OPEN    6
#define SL_CF_PATH_MAX    64
#define SL_CF_IO_MAX      4096u         /* default per-call cap, as the adapter's */

typedef struct {
    char path[SL_CF_PATH_MAX];
    uint32_t size;
    int32_t first, last;                /* block chain: -1 = empty */
    int used;
} sl_cf_file_t;

typedef struct {
    int live, file, wronly;
    uint32_t pos;
} sl_cf_handle_t;

typedef struct {
    /* configuration: set after sl_cf_emu_init, before use */
    int card;                           /* 1 = card present and mounted */
    int capture;                        /* 1 = Canon's SRec_Cf owns the card: refuse every call */
    int verbose;
    uint32_t max_io;                    /* per read/write call; default SL_CF_IO_MAX */
    int32_t fail_read_block;            /* < 0 off; reads touching this block fail with IO */
    long fail_write_after;              /* < 0 off; writes fail with IO past this many bytes */
    uint32_t blocks;

    /* state */
    uint8_t *data;                      /* blocks * SL_CF_BLOCK_BYTES */
    int32_t *next;                      /* per block: -1 free, -2 end of chain, else next */
    sl_cf_file_t files[SL_CF_MAX_FILES];
    sl_cf_handle_t handles[SL_CF_MAX_OPEN];
    char root[SL_FIO_ROOT_MAX];         /* "A:/SL/": where SL names are mapped */

    /* counters, so tests can show which calls reached the card */
    unsigned long opens, creates, reads, writes, seeks, closes, sizes, removes, rejects;
    unsigned long blocked;              /* calls refused because Canon owned the card */
    unsigned long bytes_read, bytes_written, max_chunk, short_reads, short_writes;
    long written;
} sl_cf_emu_t;

/* Format a volume of `blocks` 512-byte blocks. Everything is free; no file exists. */
sl_status_t sl_cf_emu_init(sl_cf_emu_t *e, uint32_t blocks);
void sl_cf_emu_free(sl_cf_emu_t *e);

/* The service table, rooted at "A:/SL/". The returned table points into *e. */
sl_fio_services_t sl_cf_emu_services(sl_cf_emu_t *e);

/* Provisioning helpers (test setup; they do not touch the call counters). */
sl_status_t sl_cf_emu_put(sl_cf_emu_t *e, const char *path, const void *data, size_t len);
sl_status_t sl_cf_emu_load(sl_cf_emu_t *e, const char *path, const char *host_path);
/* Copy a card file out. A short buffer returns SL_ERR_NO_SPACE with *out_len = size. */
sl_status_t sl_cf_emu_get(sl_cf_emu_t *e, const char *path, void *buf, size_t cap, size_t *out_len);
int64_t sl_cf_emu_size(const sl_cf_emu_t *e, const char *path);   /* -1 when absent */
int sl_cf_emu_exists(const sl_cf_emu_t *e, const char *path);
int sl_cf_emu_open_handles(const sl_cf_emu_t *e);
int sl_cf_emu_files(const sl_cf_emu_t *e);

#endif /* SL_CF_EMU_H */
