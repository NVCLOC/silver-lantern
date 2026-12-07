/* Q7 bounded developer. A serialized job borrows already-open originals by index and
 * emits one JPEG through write_stage. It has no camera addresses, paths or opens. GPLv2. */
#ifndef SL_Q7_DEVELOP_H
#define SL_Q7_DEVELOP_H
#include <stddef.h>
#include <stdint.h>
#include "sl_contract.h"
#include "lut3d.h"

typedef struct {
    uint8_t options[9]; /* Q6b FILM then EXP, in physical menu order */
    uint8_t frames;
    uint8_t bend;       /* Lab Glitch settings, 0 for ordinary development */
    uint8_t fast;       /* Bayer 2x2 binning for single-frame develops */
    const sl_lut3d_rows *cube;
    void *ctx;
    sl_status_t (*read_at)(void *, sl_file_t, uint64_t, void *, size_t, size_t *);
    int (*write_stage)(void *, const uint8_t *, size_t);
    int (*cancelled)(void *, unsigned row);
    /* Optional: every final sRGB row exactly as it enters the JPEG encoder (Q7b preview). */
    void (*thumb_row)(void *, int y, const uint8_t *rgb, int width, int height);
    size_t high_water;  /* out: arena bytes the job used */
} q7_request;

/* Validate the 9 menu option indices (KEEP CR2 locked on, HDR/MULTI-EXP exclusive). */
int q7_options_valid(const uint8_t options[9]);
/* Frames a menu selection develops: 3 for an HDR bracket, 2..4 for MULTI-EXP, else 1. */
unsigned q7_frames(const uint8_t options[9]);
/* Exact workspace arena bytes required for a 30D CR2 job with these options (0 if invalid). */
size_t q7_arena_need(const uint8_t options[9], int fast);
int q7_develop(q7_request *, void *workspace, size_t bytes);
#endif
