/* profile_io.h — load a film profile from a text ".film" file on the CF card.
 * Format: one "key value" per line, '#' comments. Floats are parsed to Q16 so
 * the camera needs no FPU at runtime beyond this one-time load. GPLv2. */
#ifndef SL_PROFILE_IO_H
#define SL_PROFILE_IO_H
#include "film.h"

/* Parse text into *p (starts from defaults). Returns 0 on success, <0 on error.
 * Unknown keys are ignored (forward compatible). `text` is NUL-terminated. */
int sl_profile_parse(sl_profile_t *p, const char *text);

/* Load from a file path (host/CF). Returns 0 on success. */
int sl_profile_load_file(sl_profile_t *p, const char *path);

#endif
