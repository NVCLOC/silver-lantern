/* bridge_util.h - output-file helpers shared by the darkroom bridge commands.
 * Outputs are written to "<out>.part" and renamed only when complete.
 * GPLv2. Part of Silver Lantern. */
#ifndef SL_DESKTOP_BRIDGE_UTIL_H
#define SL_DESKTOP_BRIDGE_UTIL_H

#include "image.h"

/* "<out>.part"; free() the result. NULL when out of memory. */
char *bu_part_path(const char *out);

/* Rename part over out (replacing an existing out). Returns 1 on success. */
int bu_commit_file(const char *part, const char *out);

/* Write a PPM through "<out>.part" + rename. Returns 0 on success. */
int bu_write_ppm_atomic(const sl_image *img, const char *out);

/* Fit sw x sh into maxw x maxh, never enlarging. */
void bu_fit_dims(int sw, int sh, int maxw, int maxh, int *dw, int *dh);

#endif /* SL_DESKTOP_BRIDGE_UTIL_H */
