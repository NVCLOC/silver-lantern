/* sl_cr2src.h -- genuine Canon CR2 RAW as a resumable row source over Platform Contract v0.2.
 *
 * Each sl_cr2src_row call returns the next developed sRGB row (width * 3 bytes) of a CR2
 * (lossless JPEG, predictor 1). It reuses the engine's TIFF/maker-note parser (cr2_meta),
 * LJ92 header/Huffman decoder (lj92) and demosaic/WB (raw_dev), so its rows equal
 * sl_raw_develop_stream's. Unlike that stdio path it:
 *   - reads the file only through the contract's file_read_at, the compressed data in
 *     SL_CR2SRC_WINDOW-byte windows;
 *   - keeps all state in caller memory (sl_cr2src_footprint bytes from an arena);
 *   - stops after any row, so the runtime can interleave rows with input and display.
 * Restart intervals and multi-slice CR2 are refused (SL_ERR_UNSUPPORTED), as in the engine.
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

typedef struct {
    const sl_platform_t *pf;
    sl_file_t fd;
    sl_status_t io;              /* first file_read_at error seen while parsing */
    sl_cr2_meta_t meta;
    int width, height;           /* width in samples: LJ92 width * components */
    int black, white;
    sl_raw_dev_opts_t opts;      /* WB from the maker note, identity CCM */
    sl_lj92_decoder_t *dec;
    sl_lj92_bitstream_t bs;      /* memory mode over win */
    uint8_t *win;
    uint64_t next_off, end_off;  /* compressed bytes not yet read into win */
    uint16_t *ring[3];           /* raw rows y-1, y, y+1 for the demosaic */
    int vpred[4];
    int decoded, y;              /* raw rows decoded; next output row */
} sl_cr2src_t;

/* Parse the metadata and LJ92 header of an open CR2 (needs file_read_at). The start of the
 * raw segment is read into hdr (cap >= 64); keep it unchanged until sl_cr2src_start. Sets
 * width and height. Returns SL_OK, SL_ERR_CORRUPT, SL_ERR_UNSUPPORTED or the read error. */
sl_status_t sl_cr2src_probe(sl_cr2src_t *s, const sl_platform_t *pf, sl_file_t fd,
                            uint8_t *hdr, size_t cap, size_t *hdr_len);

/* Arena bytes sl_cr2src_start takes for a raw width (excluding alignment slack). */
size_t sl_cr2src_footprint(int width);

/* Carve decoder memory from mem and prepare to decode. SL_ERR_NOMEM if mem is too small. */
sl_status_t sl_cr2src_start(sl_cr2src_t *s, SlArena *mem, const uint8_t *hdr, size_t hdr_len);

/* Develop the next row into rgb. SL_ERR_CORRUPT for bad or truncated data. */
sl_status_t sl_cr2src_row(sl_cr2src_t *s, uint8_t *rgb);

#endif /* SL_CR2SRC_H */
