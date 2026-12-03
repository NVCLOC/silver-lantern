/* sl_cr2src.h -- genuine Canon CR2 RAW as a resumable row source over Platform Contract v0.2.
 *
 * Each sl_cr2src_row call returns the next developed sRGB row (width * 3 bytes) of a CR2
 * (lossless JPEG, predictor 1), or advances by one span of preparation. For a
 * two-slice EOS 30D the rows cover the CFA-aligned SensorInfo active area. The
 * stored sensor samples are also available in raster order via sl_cr2src_raw_row.
 * Input is read through file_read_at using one bounded window per entropy cursor.
 * Restart intervals and other multi-slice layouts are unsupported.
 * Status: [SRC][HOST]. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CR2SRC_H
#define SL_CR2SRC_H

#include "sl_contract.h"
#include "cr2_meta.h"
#include "lj92.h"
#include "raw_dev.h"

#define SL_CR2SRC_WINDOW 1024u   /* compressed-input window, bytes (>= REFILL_AT + 64) */
#define SL_CR2SRC_HEADER 2048u   /* bytes of the raw segment read to find the LJ92 header */

struct sl_cr2_cursor;

typedef struct {
    const sl_platform_t *pf;
    sl_file_t fd;
    sl_status_t io;              /* first file_read_at error seen while parsing */
    sl_cr2_meta_t meta;
    int width, height;           /* developed output */
    int stored_width;            /* full sensor row in samples */
    int crop_x, crop_y;           /* even sensor coordinates of the output origin */
    int slice_width;             /* one of two equal sensor slices, or zero for raster */
    int black, white;
    sl_raw_dev_opts_t opts;      /* WB from the maker note, identity CCM */
    sl_lj92_decoder_t *dec;
    struct sl_cr2_cursor *cursor;
    uint64_t end_off;            /* exclusive end of the compressed RAW strip */
    uint16_t *ring[3];           /* stored rows y-1, y, y+1 for the demosaic */
    int primed, decoded, y;      /* spans skipped by right cursor, stored rows, output rows */
} sl_cr2src_t;

/* Parse the metadata and LJ92 header of an open CR2 (needs file_read_at). The start of the
 * raw segment is read into hdr (cap >= 64); keep it unchanged until sl_cr2src_start. Sets
 * width and height. Returns SL_OK, SL_ERR_CORRUPT, SL_ERR_UNSUPPORTED or the read error. */
sl_status_t sl_cr2src_probe(sl_cr2src_t *s, const sl_platform_t *pf, sl_file_t fd,
                            uint8_t *hdr, size_t cap, size_t *hdr_len);

/* Arena bytes sl_cr2src_start takes after probe (assuming an 8-aligned start). */
size_t sl_cr2src_footprint(const sl_cr2src_t *s);

/* Carve decoder memory from mem and prepare to decode. SL_ERR_NOMEM if mem is too small. */
sl_status_t sl_cr2src_start(sl_cr2src_t *s, SlArena *mem, const uint8_t *hdr, size_t hdr_len);

/* After start, select one row consumer until the next start. A successful call
 * either emits the next row (produced=1), or advances without output (produced=0).
 * Stop on error. The RAW consumer exposes the full sensor raster, including borders.
 * Its caller provides stored_width samples, or NULL to skip a row. */
sl_status_t sl_cr2src_raw_row(sl_cr2src_t *s, uint16_t *row, int *produced);
sl_status_t sl_cr2src_row(sl_cr2src_t *s, uint8_t *rgb, int *produced);

#endif /* SL_CR2SRC_H */
