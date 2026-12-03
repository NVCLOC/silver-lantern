/* cr2_meta.c — see cr2_meta.h. GPLv2. Part of Silver Lantern. */
#include "cr2_meta.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t u16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t u32le(const uint8_t *p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24)); }

static int file_read_at(void *f, unsigned offset, void *buf, size_t size) {
    if (fseek((FILE *)f, (long)offset, SEEK_SET) != 0) return 0;
    return fread(buf, 1, size, (FILE *)f) == size;
}

static unsigned tiff_tag(sl_cr2_read_fn rd, void *f, unsigned ifd, int tag, unsigned *count) {
    uint8_t n2[2], e[12];
    if (!rd(f, ifd, n2, 2)) return 0;
    int n = u16le(n2);
    if (n > 400) n = 400;
    for (int i = 0; i < n; i++) {
        if (!rd(f, ifd + 2 + 12 * (unsigned)i, e, 12)) return 0;
        if (u16le(e) != (uint16_t)tag) continue;
        int type = u16le(e + 2);
        unsigned cnt = u32le(e + 4);
        if (tag == 0xC640 && (type != 3 || cnt != 3)) return 0;   /* Canon slice SHORTs */
        if (count) *count = cnt;
        if (type == 3 && cnt <= 2) return u16le(e + 8);
        return u32le(e + 8);
    }
    return 0;
}

int sl_cr2_parse_tiff(sl_cr2_read_fn rd, void *f, sl_cr2_meta_t *out) {
    uint8_t h[16];
    memset(out, 0, sizeof *out);
    out->white_level = 16384;
    if (!rd(f, 0, h, 16)) return -1;
    if (h[0] != 'I' || h[1] != 'I' || h[8] != 'C' || h[9] != 'R') return -1;
    unsigned ifd0 = u32le(h + 4);
    unsigned raw_ifd = u32le(h + 12);
    unsigned o = tiff_tag(rd, f, ifd0, 0x0112, 0);
    out->orientation = (o >= 1 && o <= 8) ? (int)o : 1;

    /* model */
    unsigned mc = 0, mo = tiff_tag(rd, f, ifd0, 0x0110, &mc);
    if (mo && mc >= 4 && mc <= 63) {
        if (rd(f, mo, out->model, mc)) {
            if (mc < sizeof(out->model)) out->model[mc] = 0;
        }
    }

    /* exif/maker note */
    unsigned exif = tiff_tag(rd, f, ifd0, 0x8769, 0);
    unsigned mn = exif ? tiff_tag(rd, f, exif, 0x927C, 0) : 0;

    /* crop from canon maker note */
    out->crop_l = -1;
    unsigned cnt = 0;
    unsigned si = mn ? tiff_tag(rd, f, mn, 0x00E0, &cnt) : 0;
    if (si && cnt >= 13) {
        uint8_t s[26];
        if (rd(f, si, s, 26)) {
            out->crop_l = u16le(s + 10); out->crop_t = u16le(s + 12);
            out->crop_w = u16le(s + 14) - out->crop_l + 1; out->crop_h = u16le(s + 16) - out->crop_t + 1;
        }
    }

    /* white balance from canon colour data */
    unsigned cd = mn ? tiff_tag(rd, f, mn, 0x4001, &cnt) : 0;
    if (cd && cnt >= 67) {
        uint8_t w[8];
        if (rd(f, cd + 2 * 63, w, 8)) {
            int r = u16le(w), g = u16le(w + 2), g2 = u16le(w + 4), b = u16le(w + 6);
            if (g == g2 && g >= 512 && g <= 4096 && r >= g / 4 && r <= g * 8 && b >= g / 4 && b <= g * 8) {
                out->wb[0] = r; out->wb[1] = g; out->wb[2] = b;
            }
        }
    }

    /* raw ifd dimensions (usually absent for CR2; parse JPEG SOF below) */
    if (raw_ifd) {
        unsigned bps = tiff_tag(rd, f, raw_ifd, 0x0102, 0);
        unsigned comp = tiff_tag(rd, f, raw_ifd, 0x0103, 0);
        if (bps) out->bits_per_sample = (int)bps;
        if (comp) out->compression = (int)comp;
        unsigned off = tiff_tag(rd, f, raw_ifd, 0x0111, 0);
        unsigned len = tiff_tag(rd, f, raw_ifd, 0x0117, 0);
        out->raw_offset = off;
        out->raw_length = len;
        unsigned sl = tiff_tag(rd, f, raw_ifd, 0xC640, &cnt);
        if (sl && cnt == 3) {
            uint8_t s[6];
            if (rd(f, sl, s, 6)) {
                out->slices[0] = u16le(s);
                out->slices[1] = u16le(s + 2);
                out->slices[2] = u16le(s + 4);
            }
        }
    }
    return 0;
}

int sl_cr2_parse_metadata(const char *path, sl_cr2_meta_t *out) {
    FILE *f = fopen(path, "rb");
    if (!f) { memset(out, 0, sizeof *out); return -1; }
    if (sl_cr2_parse_tiff(file_read_at, f, out) != 0) { fclose(f); return -1; }

    /* Parse lossless JPEG header for sensor dimensions and scan params. */
    if (out->raw_offset && out->raw_length > 0) {
        if (sl_lj92_parse_file(path, out->raw_offset, out->raw_length, &out->ljpeg) == 0) {
            out->bits_per_sample = out->ljpeg.bits;
            out->width = out->ljpeg.width;
            out->height = out->ljpeg.height;
        }
    }

    fclose(f);
    out->valid = 1;
    return 0;
}
