/* cr2_exif.h — read-only TIFF/EXIF exposure metadata parser for the desktop
 * darkroom HDR pipeline.
 *
 * Outside the frozen photography surface (docs/PHOTOGRAPHY_FREEZE.sha256).
 * Reads standard EXIF exposure tags (ExposureTime 33434, FNumber 33437,
 * ISOSpeedRatings 34855, APEX fallbacks 37377/37378, ExposureBiasValue 37380,
 * DateTimeOriginal 36867) without modifying CR2 files or frozen cr2_meta.c.
 *
 * GPLv2. Part of Silver Lantern. Host-only.
 */
#ifndef SL_DESKTOP_CR2_EXIF_H
#define SL_DESKTOP_CR2_EXIF_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int valid;
    int has_shutter;
    int has_fnumber;
    int has_iso;
    int has_bias;
    double exposure_seconds;
    double fnumber;
    int iso;
    double exposure_bias_ev;
    char captured_at[24];      /* "YYYY:MM:DD HH:MM:SS" or "" */
} sl_cr2_exif_t;

/* Parse exposure metadata from a CR2/TIFF file (opened read-only).
 * Returns 0 if a valid TIFF header was parsed (inspect has_* fields),
 * or -1 on unreadable/non-TIFF input. */
int sl_cr2_exif_read(const char *path, sl_cr2_exif_t *out);

/* Compute relative linear exposures E_i / E_ref where E_i = t_i * ISO_i / N_i^2.
 * Output `exposures[ref]` is exactly 1.0.
 *
 * If FNumber is absent on every frame (e.g. manual lens), treats N_i = 1.0 and
 * sets *aperture_assumed = 1. Refuses explicitly (returns -1 with message in err)
 * if any frame lacks shutter or ISO, if aperture is present on only a subset of
 * frames, or if any computed exposure is non-positive or non-finite. */
int sl_cr2_exif_relative_exposures(const sl_cr2_exif_t *exifs, int n, int ref,
                                   double *exposures, int *aperture_assumed,
                                   char *err, size_t errcap);

#ifdef __cplusplus
}
#endif

#endif /* SL_DESKTOP_CR2_EXIF_H */
