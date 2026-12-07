/* cr2_exif.c — see cr2_exif.h. GPLv2. Part of Silver Lantern. */
#include "cr2_exif.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define EXIF_MAX_ENTRIES 1024

static uint16_t rd16(const uint8_t *p, int le) {
    return le ? (uint16_t)(p[0] | ((uint16_t)p[1] << 8))
              : (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t rd32(const uint8_t *p, int le) {
    return le ? ((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24))
              : (((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                 ((uint32_t)p[2] << 8) | (uint32_t)p[3]);
}

static int read_at(FILE *f, long fsize, uint32_t off, void *buf, size_t len) {
    if ((uint64_t)off + (uint64_t)len > (uint64_t)fsize) return -1;
    if (fseek(f, (long)off, SEEK_SET) != 0) return -1;
    return fread(buf, 1, len, f) == len ? 0 : -1;
}

static int read_rational(FILE *f, long fsize, int le, uint32_t off, int is_signed,
                         double *val) {
    uint8_t b[8];
    if (read_at(f, fsize, off, b, 8) != 0) return -1;
    if (is_signed) {
        int32_t num = (int32_t)rd32(b, le);
        int32_t den = (int32_t)rd32(b + 4, le);
        if (den == 0) return -1;
        *val = (double)num / (double)den;
    } else {
        uint32_t num = rd32(b, le);
        uint32_t den = rd32(b + 4, le);
        if (den == 0) return -1;
        *val = (double)num / (double)den;
    }
    return isfinite(*val) ? 0 : -1;
}

static void read_ascii_tag(FILE *f, long fsize, uint32_t count, const uint8_t val4[4],
                           uint32_t val_off, char *dst, size_t cap) {
    size_t n;
    if (!dst || cap == 0 || count == 0) return;
    n = count < cap - 1 ? (size_t)count : cap - 1;
    if (count <= 4) {
        memcpy(dst, val4, n);
        dst[n] = '\0';
    } else if (read_at(f, fsize, val_off, dst, n) == 0) {
        dst[n] = '\0';
    }
}

static void parse_exif_ifd(FILE *f, long fsize, int le, uint32_t ifd_off,
                           sl_cr2_exif_t *out) {
    uint8_t cnt_b[2];
    uint16_t count, i;
    double apex_tv = 0.0, apex_av = 0.0;
    int has_apex_tv = 0, has_apex_av = 0;

    if (read_at(f, fsize, ifd_off, cnt_b, 2) != 0) return;
    count = rd16(cnt_b, le);
    if (count > EXIF_MAX_ENTRIES) count = EXIF_MAX_ENTRIES;

    for (i = 0; i < count; i++) {
        uint8_t e[12];
        uint16_t tag, typ;
        uint32_t n, voff;
        if (read_at(f, fsize, ifd_off + 2u + (uint32_t)i * 12u, e, 12) != 0) break;
        tag = rd16(e, le);
        typ = rd16(e + 2, le);
        n = rd32(e + 4, le);
        voff = rd32(e + 8, le);

        if (tag == 33434 && typ == 5 && n >= 1) {               /* ExposureTime */
            double v;
            if (read_rational(f, fsize, le, voff, 0, &v) == 0 && v > 0.0) {
                out->exposure_seconds = v;
                out->has_shutter = 1;
            }
        } else if (tag == 33437 && typ == 5 && n >= 1) {        /* FNumber */
            double v;
            if (read_rational(f, fsize, le, voff, 0, &v) == 0 && v > 0.0) {
                out->fnumber = v;
                out->has_fnumber = 1;
            }
        } else if (tag == 34855 && n >= 1) {                    /* ISOSpeedRatings */
            int iso = 0;
            if (typ == 3) {
                if (n <= 2) iso = (int)rd16(e + 8, le);
                else {
                    uint8_t b[2];
                    if (read_at(f, fsize, voff, b, 2) == 0) iso = (int)rd16(b, le);
                }
            } else if (typ == 4 && n == 1) {
                iso = (int)voff;
            }
            if (iso > 0) {
                out->iso = iso;
                out->has_iso = 1;
            }
        } else if (tag == 36867 && typ == 2 && n >= 10) {       /* DateTimeOriginal */
            read_ascii_tag(f, fsize, n, e + 8, voff, out->captured_at, sizeof out->captured_at);
        } else if (tag == 37377 && typ == 10 && n >= 1) {       /* ShutterSpeedValue (APEX Tv) */
            if (read_rational(f, fsize, le, voff, 1, &apex_tv) == 0) has_apex_tv = 1;
        } else if (tag == 37378 && (typ == 5 || typ == 10) && n >= 1) { /* ApertureValue (APEX Av) */
            if (read_rational(f, fsize, le, voff, typ == 10, &apex_av) == 0) has_apex_av = 1;
        } else if (tag == 37380 && typ == 10 && n >= 1) {       /* ExposureBiasValue */
            double v;
            if (read_rational(f, fsize, le, voff, 1, &v) == 0) {
                out->exposure_bias_ev = v;
                out->has_bias = 1;
            }
        }
    }

    if (!out->has_shutter && has_apex_tv) {
        double sec = pow(2.0, -apex_tv);
        if (isfinite(sec) && sec > 0.0) {
            out->exposure_seconds = sec;
            out->has_shutter = 1;
        }
    }
    if (!out->has_fnumber && has_apex_av) {
        double fn = pow(2.0, apex_av * 0.5);
        if (isfinite(fn) && fn > 0.0) {
            out->fnumber = fn;
            out->has_fnumber = 1;
        }
    }
}

int sl_cr2_exif_read(const char *path, sl_cr2_exif_t *out) {
    FILE *f;
    long fsize;
    uint8_t hdr[8], cnt_b[2];
    int le;
    uint16_t magic, count, i;
    uint32_t ifd0_off, exif_off = 0;

    if (!path || !out) return -1;
    memset(out, 0, sizeof *out);
    f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    fsize = ftell(f);
    if (fsize < 16) { fclose(f); return -1; }

    if (read_at(f, fsize, 0, hdr, 8) != 0) { fclose(f); return -1; }
    if (hdr[0] == 'I' && hdr[1] == 'I') le = 1;
    else if (hdr[0] == 'M' && hdr[1] == 'M') le = 0;
    else { fclose(f); return -1; }
    magic = rd16(hdr + 2, le);
    if (magic != 42) { fclose(f); return -1; }
    ifd0_off = rd32(hdr + 4, le);

    if (read_at(f, fsize, ifd0_off, cnt_b, 2) != 0) { fclose(f); return -1; }
    count = rd16(cnt_b, le);
    if (count > EXIF_MAX_ENTRIES) count = EXIF_MAX_ENTRIES;
    for (i = 0; i < count; i++) {
        uint8_t e[12];
        uint16_t tag, typ;
        uint32_t n, voff;
        if (read_at(f, fsize, ifd0_off + 2u + (uint32_t)i * 12u, e, 12) != 0) break;
        tag = rd16(e, le);
        typ = rd16(e + 2, le);
        n = rd32(e + 4, le);
        voff = rd32(e + 8, le);
        if (tag == 34665 && (typ == 4 || typ == 13) && n >= 1) {
            exif_off = voff;
        } else if (tag == 306 && typ == 2 && n >= 10 && !out->captured_at[0]) {
            read_ascii_tag(f, fsize, n, e + 8, voff, out->captured_at, sizeof out->captured_at);
        }
    }
    if (exif_off > 0) parse_exif_ifd(f, fsize, le, exif_off, out);
    fclose(f);
    out->valid = 1;
    return 0;
}

int sl_cr2_exif_relative_exposures(const sl_cr2_exif_t *exifs, int n, int ref,
                                   double *exposures, int *aperture_assumed,
                                   char *err, size_t errcap) {
    int i, any_fn = 0, all_fn = 1;
    double ref_e;
    if (aperture_assumed) *aperture_assumed = 0;
    if (!exifs || !exposures || n < 1 || ref < 0 || ref >= n) {
        if (err && errcap) snprintf(err, errcap, "invalid exposure metadata arguments");
        return -1;
    }
    for (i = 0; i < n; i++) {
        if (!exifs[i].has_shutter || !(exifs[i].exposure_seconds > 0.0) ||
            !isfinite(exifs[i].exposure_seconds)) {
            if (err && errcap)
                snprintf(err, errcap,
                         "exposure #%d is missing EXIF shutter speed; pass --exposures to override",
                         i + 1);
            return -1;
        }
        if (!exifs[i].has_iso || exifs[i].iso <= 0) {
            if (err && errcap)
                snprintf(err, errcap,
                         "exposure #%d is missing EXIF ISO; pass --exposures to override",
                         i + 1);
            return -1;
        }
        if (exifs[i].has_fnumber && exifs[i].fnumber > 0.0 && isfinite(exifs[i].fnumber))
            any_fn = 1;
        else
            all_fn = 0;
    }
    if (any_fn && !all_fn) {
        if (err && errcap)
            snprintf(err, errcap,
                     "EXIF aperture (FNumber) is present on only some exposures; pass --exposures to override");
        return -1;
    }
    if (!any_fn && aperture_assumed) *aperture_assumed = 1;

    {
        double fn_ref = any_fn ? exifs[ref].fnumber : 1.0;
        ref_e = exifs[ref].exposure_seconds * (double)exifs[ref].iso / (fn_ref * fn_ref);
        if (!(ref_e > 0.0) || !isfinite(ref_e)) {
            if (err && errcap) snprintf(err, errcap, "reference exposure value is invalid");
            return -1;
        }
    }
    for (i = 0; i < n; i++) {
        double fn = any_fn ? exifs[i].fnumber : 1.0;
        double e = exifs[i].exposure_seconds * (double)exifs[i].iso / (fn * fn);
        double ratio = (i == ref) ? 1.0 : (e / ref_e);
        if (!(ratio > 0.0) || !isfinite(ratio)) {
            if (err && errcap) snprintf(err, errcap, "computed relative exposure #%d is invalid", i + 1);
            return -1;
        }
        exposures[i] = ratio;
    }
    return 0;
}
