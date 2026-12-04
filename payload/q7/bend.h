/* Develop Lab virtual circuit bending, GPLv2. */
#ifndef SL_Q8_BEND_H
#define SL_Q8_BEND_H
#include <stdint.h>

/* Read one sRGB scanline, write to a separate row of the same size.
 * bend bits 0–1 select a chroma fault, bits 2–3 set sync tear strength. */
void q8_bend_row(uint8_t *dst, const uint8_t *src, unsigned width, unsigned height,
                 unsigned y, unsigned bend);
#endif
