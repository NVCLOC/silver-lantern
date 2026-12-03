/* Three co-sited 12-bit Bayer exposures. The caller keeps all three inputs
 * read-only. No registration or motion compensation. GPLv2. */
#ifndef SL_Q7_BRACKET_H
#define SL_Q7_BRACKET_H
#include "develop.h"
#include "sl_cr2src.h"
typedef struct {
    uint16_t weight[3][4096], level[3][4096];
    uint8_t tone[256];
    uint16_t *raw[3], *ring[3];
    unsigned middle, shortest;
    int decoded;
} q7_bracket;
int q7_bracket_init(q7_bracket *, const q7_request *, sl_cr2src_t *, SlArena *);
int q7_bracket_row(q7_bracket *, const q7_request *, sl_cr2src_t *, int y, uint8_t *);
#endif
