/* sln_format.h — Silver Lantern Negative (.SLN), lossless multi-exposure container.
 *
 * The container stores complete original CR2 files plus a capture-metadata block
 * per exposure. It never decodes, merges, tone-maps or recompresses the RAW data:
 * the stored bytes are the camera's bytes. Each exposure carries a SHA-256 of its
 * payload and of its metadata; a trailing index allows direct, ordered extraction.
 *
 * Layout (all integers little-endian):
 *
 *   64-byte file header ("SLNEGv1\n", version, flags, index location, count, CRC-32)
 *   record 0: 128-byte record header + metadata block + CR2 bytes
 *   record 1: ...
 *   index: header + 96-byte entries + SHA-256 of the index
 *   trailer: 64 bytes ("SLNEND1\n", index location, count, CRC-32)
 *
 * The header's COMPLETE flag and index fields are written last, after the records,
 * index and trailer are on disk. A file interrupted before that point is an
 * incomplete container: `sln_recover` scans complete records from the front and
 * rebuilds a committed container from the exposures whose checksums pass.
 *
 * Writes are streamed through a fixed 64 KiB buffer, so resident memory is bounded
 * by the buffer plus the 64-entry index, independent of the CR2 sizes.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SLN_FORMAT_H
#define SLN_FORMAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define SLN_MIN_EXPOSURES     2
#define SLN_MAX_EXPOSURES     64
#define SLN_MAX_META_BYTES    65536u
#define SLN_IO_BUFFER         65536u

#define SLN_HEADER_SIZE       64u
#define SLN_RECORD_HEADER     128u
#define SLN_INDEX_ENTRY_SIZE  96u
#define SLN_TRAILER_SIZE      64u
#define SLN_INDEX_HEADER_SIZE 24u

enum {
    SLN_OK         = 0,   /* complete container, all checksums verified */
    SLN_INCOMPLETE = 1,   /* header readable but index/tail missing or uncommitted */
    SLN_INVALID    = -1,  /* structurally present but inconsistent or corrupted */
    SLN_IO         = -2,  /* file could not be opened/read/written */
    SLN_RANGE      = -3   /* exposure count or size outside the format limits */
};

typedef struct {
    uint32_t index;          /* stored exposure number, 0-based */
    uint64_t record_offset;  /* offset of the 128-byte record header */
    uint64_t data_len;       /* CR2 payload length */
    uint32_t meta_len;       /* metadata block length */
    uint8_t  sha_data[32];
    uint8_t  sha_meta[32];
} sln_entry_t;

typedef struct {
    int        complete;     /* 1: committed index validated; 0: scanned prefix */
    uint32_t   count;        /* exposures described */
    uint32_t   recoverable;  /* complete records found while scanning */
    uint32_t   corrupt;      /* records whose checksums failed while scanning */
    sln_entry_t entries[SLN_MAX_EXPOSURES];
} sln_index_t;

typedef struct {
    FILE    *fp;
    char     path[1024];
    uint32_t count;
    sln_entry_t entries[SLN_MAX_EXPOSURES];
} sln_writer_t;

/* A file is accepted as CR2 when it carries the Canon TIFF header "II*\0" and
 * the CR2 signature "CR" at offset 8. The metadata parser is best-effort. */
int sln_is_cr2_file(const char *path);

int  sln_write_begin(sln_writer_t *w, const char *path);
int  sln_write_add(sln_writer_t *w, const char *cr2_path);
int  sln_write_finalize(sln_writer_t *w);
void sln_write_abort(sln_writer_t *w);

/* Structural + checksum validation. Fills `out` (may be NULL) and returns
 * SLN_OK, SLN_INCOMPLETE, SLN_INVALID or SLN_IO. Incomplete files report the
 * recoverable prefix; complete files verify every entry and payload checksum. */
int sln_validate(const char *path, sln_index_t *out);

/* Direct indexed extraction. Requires a committed container. Writes the CR2
 * bytes byte-for-byte to out_cr2 (may be NULL) and, when out_meta is non-NULL,
 * the metadata text to out_meta. Partial outputs are removed on failure. */
int sln_extract(const char *path, uint32_t index, const char *out_cr2, const char *out_meta);

/* Rebuild a committed container from the verified prefix of an incomplete file.
 * Corrupt middle records are skipped; their payloads are never rewritten. */
int sln_recover(const char *path, const char *out_path);

/* 1 when a and b name the same file (same path, or the same volume/inode).
 * Callers that write through a temporary name use it to refuse an output that
 * would replace one of their inputs. */
int sln_same_file(const char *a, const char *b);

/* Copy one exposure's metadata block into buf as NUL-terminated text. */
int sln_read_metadata(const char *path, uint32_t index, char *buf, size_t cap);

#endif /* SLN_FORMAT_H */
