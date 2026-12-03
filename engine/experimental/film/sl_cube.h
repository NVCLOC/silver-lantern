/* sl_cube.h — host-side Adobe/Resolve ".cube" 3D LUT importer.
 *
 * Produces the engine's existing sl_lut3d_t (engine/src/lut3d.h), so an imported
 * cube LUT is applied by the same portable tetrahedral interpolator and can be
 * saved as the engine's SL3D container for the camera path.
 *
 * Supported subset (the whole 1D-LUT feature is out of scope):
 *   TITLE "..."
 *   LUT_3D_SIZE n            n in [2,65]
 *   DOMAIN_MIN 0 0 0        (only the engine's normalised domain)
 *   DOMAIN_MAX 1 1 1
 *   <r> <g> <b>              exactly n^3 lines, 0.0..1.0, red changing fastest
 * '#' comments, blank lines and CRLF are accepted. Unknown directives are
 * rejected rather than ignored, so a file is never silently misapplied.
 * A comment declaring "Input Color Space:" or "Output Color Space:" must name
 * sRGB: LUTs are applied to IEC 61966-2-1 encoded values (C2 in
 * docs/DESKTOP_PIPELINE.md). An undeclared cube is taken as sRGB.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_CUBE_H
#define SL_CUBE_H

#include <stddef.h>
#include "../../src/lut3d.h"

/* Parse cube text (NUL-terminated, `len` bytes inspected) into a new LUT.
 * On success stores it in *out and returns 0; on any error returns -1 and
 * leaves *out untouched. */
int sl_cube_parse(sl_lut3d_t **out, const char *text, size_t len);

/* Load a .cube file. Returns 0 on success, -1 on I/O or format error. */
int sl_cube_load_file(sl_lut3d_t **out, const char *path);

/* Full-precision variants for the 16-bit path: *table receives a malloc'd
 * n*n*n*3 float table in the engine's order ((r*n*n + g*n + b)*3, blue
 * fastest), values in [0,1]. sl_cube_parse quantises exactly this table. */
int sl_cube_parse_float(int *n, float **table, const char *text, size_t len);
int sl_cube_load_file_float(int *n, float **table, const char *path);

#endif /* SL_CUBE_H */
