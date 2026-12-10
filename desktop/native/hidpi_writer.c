/* hidpi_writer.c - see hidpi_writer.h. GPLv2. Part of Silver Lantern. */
#include "hidpi_writer.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG_IMAGE_WIDTH        256
#define TAG_IMAGE_LENGTH       257
#define TAG_BITS_PER_SAMPLE    258
#define TAG_COMPRESSION        259
#define TAG_PHOTOMETRIC        262
#define TAG_IMAGE_DESCRIPTION  270
#define TAG_MAKE               271
#define TAG_MODEL              272
#define TAG_STRIP_OFFSETS      273
#define TAG_ORIENTATION        274
#define TAG_SAMPLES_PER_PIXEL  277
#define TAG_ROWS_PER_STRIP     278
#define TAG_STRIP_BYTE_COUNTS  279
#define TAG_X_RESOLUTION       282
#define TAG_Y_RESOLUTION       283
#define TAG_PLANAR_CONFIG      284
#define TAG_RESOLUTION_UNIT    296
#define TAG_SOFTWARE           305
#define TAG_DATETIME           306
#define TAG_SAMPLE_FORMAT      339
#define TAG_EXIF_IFD           34665
#define TAG_ICC_PROFILE        34675
#define TAG_XMP                700

#define TAG_EXPOSURE_TIME      33434
#define TAG_FNUMBER            33437
#define TAG_ISO                34855
#define TAG_DATETIME_ORIGINAL  36867
#define TAG_EXPOSURE_BIAS      37380
#define TAG_PIXEL_X            40962
#define TAG_PIXEL_Y            40963

#define TAG_DNG_VERSION        50706
#define TAG_DNG_BACK_VERSION   50707
#define TAG_UNIQUE_MODEL       50708
#define TAG_BLACK_LEVEL        50714
#define TAG_WHITE_LEVEL        50717
#define TAG_DEFAULT_SCALE      50718
#define TAG_DEFAULT_CROP_ORIGIN 50719
#define TAG_DEFAULT_CROP_SIZE  50720
#define TAG_COLOR_MATRIX1      50721
#define TAG_AS_SHOT_NEUTRAL    50728
#define TAG_BASELINE_EXPOSURE  50730
#define TAG_CALIB_ILLUMINANT1  50778
#define TAG_ACTIVE_AREA        50829

#define TYPE_BYTE      1
#define TYPE_ASCII     2
#define TYPE_SHORT     3
#define TYPE_LONG      4
#define TYPE_RATIONAL  5
#define TYPE_UNDEFINED 7
#define TYPE_SRATIONAL 10

#define PHOTOMETRIC_RGB       2
#define PHOTOMETRIC_LINEARRAW 34892
#define CALIBRATION_D65       21

typedef struct {
    uint16_t tag;
    uint16_t type;
    uint32_t count;
    uint32_t value;
    int out_of_line;   /* value is an offset into the extra-data blob */
} ifd_entry_t;

typedef struct {
    unsigned char *data;
    size_t len, cap;
    int failed;
} blob_t;

struct sl_hidpi_writer {
    FILE *f;
    int width, height;
    int rows;
    int failed;
    sl_hidpi_format format;
    uint32_t data_offset;
    uint32_t data_bytes;
    unsigned char *row;
};

/* -------------------------------------------------------------- primitives */

static void put16le(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)(v & 0xffu);
    p[1] = (unsigned char)((v >> 8) & 0xffu);
}

static void put32le(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xffu);
    p[1] = (unsigned char)((v >> 8) & 0xffu);
    p[2] = (unsigned char)((v >> 16) & 0xffu);
    p[3] = (unsigned char)((v >> 24) & 0xffu);
}

static int fput16le(FILE *f, unsigned v) {
    unsigned char b[2];
    put16le(b, v);
    return fwrite(b, 1, 2, f) == 2;
}

static int fput32le(FILE *f, uint32_t v) {
    unsigned char b[4];
    put32le(b, v);
    return fwrite(b, 1, 4, f) == 4;
}

static void put16be(unsigned char *p, unsigned v) {
    p[0] = (unsigned char)((v >> 8) & 0xffu);
    p[1] = (unsigned char)(v & 0xffu);
}

static void put32be(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)((v >> 24) & 0xffu);
    p[1] = (unsigned char)((v >> 16) & 0xffu);
    p[2] = (unsigned char)((v >> 8) & 0xffu);
    p[3] = (unsigned char)(v & 0xffu);
}

static void put_s15f16(unsigned char *p, double v) {
    long n = (long)(v * 65536.0 + (v < 0 ? -0.5 : 0.5));
    put32be(p, (uint32_t)(int32_t)n);
}

static size_t align4(size_t n) { return (n + 3u) & ~(size_t)3u; }

static unsigned gcd_u(unsigned a, unsigned b) {
    while (b) { unsigned t = a % b; a = b; b = t; }
    return a ? a : 1u;
}

/* --------------------------------------------------------------- blob/IFD */

static uint32_t blob_add(blob_t *b, const void *data, size_t n) {
    uint32_t at;
    size_t need;
    if (b->failed) return 0;
    at = (uint32_t)align4(b->len);
    need = (size_t)at + n;
    if (need > b->cap) {
        size_t cap = b->cap ? b->cap : 4096u;
        unsigned char *p;
        while (cap < need) cap *= 2u;
        p = (unsigned char *)realloc(b->data, cap);
        if (!p) { b->failed = 1; return 0; }
        memset(p + b->cap, 0, cap - b->cap);
        b->data = p;
        b->cap = cap;
    }
    if (n) memcpy(b->data + at, data, n);
    b->len = need;
    return at;
}

static uint32_t inline_value(const void *data, size_t n) {
    unsigned char b[4] = {0, 0, 0, 0};
    if (n > 4) n = 4;
    memcpy(b, data, n);
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
           ((uint32_t)b[3] << 24);
}

static void entry_add(ifd_entry_t *e, int *n, blob_t *extra,
                      uint16_t tag, uint16_t type, uint32_t count,
                      const void *data, size_t data_len) {
    if (e == NULL || n == NULL || extra == NULL) return;
    e[*n].tag = tag;
    e[*n].type = type;
    e[*n].count = count;
    if (data_len <= 4) {
        e[*n].value = inline_value(data, data_len);
        e[*n].out_of_line = 0;
    } else {
        e[*n].value = blob_add(extra, data, data_len);
        e[*n].out_of_line = 1;
    }
    (*n)++;
}

static void entry_ascii(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag, const char *s) {
    size_t len;
    if (!s || !*s) return;
    len = strlen(s) + 1;
    entry_add(e, n, extra, tag, TYPE_ASCII, (uint32_t)len, s, len);
}

static void entry_short(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag, unsigned v) {
    unsigned char b[2];
    put16le(b, v);
    entry_add(e, n, extra, tag, TYPE_SHORT, 1, b, 2);
}

static void entry_long(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag, uint32_t v) {
    unsigned char b[4];
    put32le(b, v);
    entry_add(e, n, extra, tag, TYPE_LONG, 1, b, 4);
}

static void entry_shorts(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag,
                         const unsigned *v, int count) {
    unsigned char b[32];
    int i;
    if (count > 16) count = 16;
    for (i = 0; i < count; i++) put16le(b + 2 * i, v[i]);
    entry_add(e, n, extra, tag, TYPE_SHORT, (uint32_t)count, b, (size_t)count * 2u);
}

static void entry_longs(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag,
                        const uint32_t *v, int count) {
    unsigned char b[32];
    int i;
    if (count > 8) count = 8;
    for (i = 0; i < count; i++) put32le(b + 4 * i, v[i]);
    entry_add(e, n, extra, tag, TYPE_LONG, (uint32_t)count, b, (size_t)count * 4u);
}

static void make_urational(double v, uint32_t scale, uint32_t *num, uint32_t *den) {
    double scaled;
    unsigned n, d, g;
    if (!(v > 0.0) || v != v) { *num = 0; *den = 1; return; }
    scaled = v * (double)scale;
    if (scaled > 4294967295.0) scaled = 4294967295.0;
    n = (unsigned)(scaled + 0.5);
    d = scale;
    if (n == 0) { *num = 0; *den = 1; return; }
    g = gcd_u(n, d);
    *num = n / g;
    *den = d / g;
}

static void make_srational(double v, uint32_t scale, int32_t *num, int32_t *den) {
    double scaled;
    unsigned n, d, g;
    int neg = v < 0.0;
    if (v != v) { *num = 0; *den = 1; return; }
    scaled = (neg ? -v : v) * (double)scale;
    if (scaled > 2147483647.0) scaled = 2147483647.0;
    n = (unsigned)(scaled + 0.5);
    d = scale;
    if (n == 0) { *num = 0; *den = 1; return; }
    g = gcd_u(n, d);
    *num = (int32_t)(neg ? -(int32_t)(n / g) : (int32_t)(n / g));
    *den = (int32_t)(d / g);
}

static void entry_rational(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag, double v,
                           uint32_t scale) {
    uint32_t num, den;
    unsigned char b[8];
    make_urational(v, scale, &num, &den);
    put32le(b, num);
    put32le(b + 4, den);
    entry_add(e, n, extra, tag, TYPE_RATIONAL, 1, b, 8);
}

static void entry_srational_scaled(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag,
                                   double v, uint32_t scale) {
    int32_t num, den;
    unsigned char b[8];
    make_srational(v, scale, &num, &den);
    put32le(b, (uint32_t)num);
    put32le(b + 4, (uint32_t)den);
    entry_add(e, n, extra, tag, TYPE_SRATIONAL, 1, b, 8);
}

static void entry_rationals(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag,
                            const double *vals, int count, uint32_t scale) {
    uint32_t num, den;
    unsigned char out[24];
    int i;
    if (count > 3) count = 3;
    for (i = 0; i < count; i++) {
        make_urational(vals[i], scale, &num, &den);
        put32le(out + i * 8, num);
        put32le(out + i * 8 + 4, den);
    }
    entry_add(e, n, extra, tag, TYPE_RATIONAL, (uint32_t)count, out, (size_t)count * 8u);
}

static void entry_srationals9(ifd_entry_t *e, int *n, blob_t *extra, uint16_t tag,
                              const double *m) {
    unsigned char out[72];
    int i;
    for (i = 0; i < 9; i++) {
        int32_t num, den;
        make_srational(m[i], 1000000u, &num, &den);
        put32le(out + i * 8, (uint32_t)num);
        put32le(out + i * 8 + 4, (uint32_t)den);
    }
    entry_add(e, n, extra, tag, TYPE_SRATIONAL, 9, out, sizeof out);
}

static int entry_cmp(const void *a, const void *b) {
    const ifd_entry_t *ea = (const ifd_entry_t *)a;
    const ifd_entry_t *eb = (const ifd_entry_t *)b;
    return (int)ea->tag - (int)eb->tag;
}

static int write_ifd(FILE *f, ifd_entry_t *e, int n, uint32_t next) {
    int i;
    qsort(e, (size_t)n, sizeof *e, entry_cmp);
    if (!fput16le(f, (unsigned)n)) return 0;
    for (i = 0; i < n; i++) {
        if (!fput16le(f, e[i].tag) || !fput16le(f, e[i].type) ||
            !fput32le(f, e[i].count) || !fput32le(f, e[i].value)) return 0;
    }
    return fput32le(f, next);
}

/* ------------------------------------------------------------- ICC profile */

/* ICC v2 textDescriptionType: ASCII string, then the (empty) Unicode and ScriptCode
 * tails. The tag size includes both, so readers see a complete 'desc' element. */
static void icc_text_desc(unsigned char *p, const char *s) {
    size_t len = strlen(s) + 1;
    memset(p, 0, 4);
    memcpy(p, "desc", 4);
    put32be(p + 8, (uint32_t)len);
    memcpy(p + 12, s, len);
}

static void icc_text(unsigned char *p, const char *s) {
    size_t len = strlen(s);
    memcpy(p, "text", 4);
    memset(p + 4, 0, 4);
    memcpy(p + 8, s, len);
    p[8 + len] = 0;
}

static void icc_xyz(unsigned char *p, double x, double y, double z) {
    memcpy(p, "XYZ ", 4);
    memset(p + 4, 0, 4);
    put_s15f16(p + 8, x);
    put_s15f16(p + 12, y);
    put_s15f16(p + 16, z);
}

static void icc_trc(unsigned char *p) {
    int i;
    memcpy(p, "curv", 4);
    memset(p + 4, 0, 4);
    put32be(p + 8, 1024u);
    for (i = 0; i < 1024; i++) {
        /* TRC maps a device code to linear light, so it is the sRGB decode curve. */
        double enc = (double)i / 1023.0;
        double lin = (enc <= 0.04045) ? enc / 12.92
                                      : pow((enc + 0.055) / 1.055, 2.4);
        long v = (long)(lin * 65535.0 + 0.5);
        if (v < 0) v = 0;
        if (v > 65535) v = 65535;
        put16be(p + 12 + 2 * i, (unsigned)v);
    }
}

/* A self-authored ICC v2 monitor profile for IEC 61966-2-1 sRGB, D50-adapted
 * matrix, sampled sRGB tone curve. Returns malloc'd bytes; caller frees. */
static unsigned char *build_icc(size_t *out_len) {
    static const char desc[] = "Silver Lantern sRGB (IEC 61966-2.1, 16-bit)";
    static const char cprt[] = "No copyright, use freely";
    /* Bradford-adapted sRGB primaries in ICC PCS (XYZ, D50). */
    static const double rxyz[3] = {0.4360747, 0.2225045, 0.0139322};
    static const double gxyz[3] = {0.3850649, 0.7168786, 0.0971045};
    static const double bxyz[3] = {0.1430804, 0.0606169, 0.7141733};
    const size_t desc_size = align4(12 + sizeof(desc) + 78);  /* ASCII + Unicode/ScriptCode tail */
    const size_t cprt_size = align4(8 + sizeof(cprt));
    const size_t xyz_size = 20;
    const size_t trc_size = 12 + 2048;
    const size_t table_size = 4 + 9 * 12;
    const size_t off_desc = 128 + table_size;
    const size_t off_cprt = off_desc + desc_size;
    const size_t off_wtpt = off_cprt + cprt_size;
    const size_t off_rxyz = off_wtpt + xyz_size;
    const size_t off_gxyz = off_rxyz + xyz_size;
    const size_t off_bxyz = off_gxyz + xyz_size;
    const size_t off_rtrc = off_bxyz + xyz_size;
    const size_t off_gtrc = off_rtrc + trc_size;
    const size_t off_btrc = off_gtrc + trc_size;
    const size_t total = off_btrc + trc_size;
    unsigned char *p = (unsigned char *)calloc(1, total);
    unsigned char *q;
    if (!p) return NULL;
    put32be(p, (uint32_t)total);
    p[8] = 0x02; p[9] = 0x10;                 /* ICC 2.1.0 */
    memcpy(p + 12, "mntr", 4);
    memcpy(p + 16, "RGB ", 4);
    memcpy(p + 20, "XYZ ", 4);
    put16be(p + 24, 2025u); put16be(p + 26, 1u); put16be(p + 28, 1u);  /* fixed date */
    memcpy(p + 36, "acsp", 4);
    put_s15f16(p + 68, 0.9642);                /* D50 PCS illuminant */
    put_s15f16(p + 72, 1.0);
    put_s15f16(p + 76, 0.8249);

    put32be(p + 128, 9u);
    q = p + 132;
#define ICC_TAG(sig, off, size) do { \
        memcpy(q, sig, 4); put32be(q + 4, (uint32_t)(off)); \
        put32be(q + 8, (uint32_t)(size)); q += 12; } while (0)
    ICC_TAG("desc", off_desc, desc_size);
    ICC_TAG("cprt", off_cprt, cprt_size);
    ICC_TAG("wtpt", off_wtpt, xyz_size);
    ICC_TAG("rXYZ", off_rxyz, xyz_size);
    ICC_TAG("gXYZ", off_gxyz, xyz_size);
    ICC_TAG("bXYZ", off_bxyz, xyz_size);
    ICC_TAG("rTRC", off_rtrc, trc_size);
    ICC_TAG("gTRC", off_gtrc, trc_size);
    ICC_TAG("bTRC", off_btrc, trc_size);
#undef ICC_TAG

    icc_text_desc(p + off_desc, desc);
    icc_text(p + off_cprt, cprt);
    icc_xyz(p + off_wtpt, 0.9642, 1.0, 0.8249);
    icc_xyz(p + off_rxyz, rxyz[0], rxyz[1], rxyz[2]);
    icc_xyz(p + off_gxyz, gxyz[0], gxyz[1], gxyz[2]);
    icc_xyz(p + off_bxyz, bxyz[0], bxyz[1], bxyz[2]);
    icc_trc(p + off_rtrc);
    icc_trc(p + off_gtrc);
    icc_trc(p + off_btrc);

    *out_len = total;
    return p;
}

/* ------------------------------------------------------------------- XMP */

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} strbuf_t;

static void sb_printf(strbuf_t *s, const char *fmt, ...) {
    va_list ap;
    int n;
    if (s->len >= s->cap) return;
    va_start(ap, fmt);
    n = vsnprintf(s->buf + s->len, s->cap - s->len, fmt, ap);
    va_end(ap);
    if (n > 0) s->len += (size_t)n;
    if (s->len >= s->cap) s->len = s->cap ? s->cap - 1 : 0;
}

static void xml_escape(strbuf_t *s, const char *text) {
    const char *p;
    for (p = text ? text : ""; *p; p++) {
        switch (*p) {
        case '&': sb_printf(s, "&amp;"); break;
        case '<': sb_printf(s, "&lt;"); break;
        case '>': sb_printf(s, "&gt;"); break;
        case '"': sb_printf(s, "&quot;"); break;
        default: sb_printf(s, "%c", *p); break;
        }
    }
}

static size_t build_xmp(char *buf, size_t cap, const sl_hidpi_meta_t *m,
                        sl_hidpi_format fmt) {
    strbuf_t s;
    s.buf = buf; s.cap = cap; s.len = 0;
    sb_printf(&s, "<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n");
    sb_printf(&s, "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">\n"
                  "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">\n"
                  "<rdf:Description rdf:about=\"\"\n"
                  "  xmlns:tiff=\"http://ns.adobe.com/tiff/1.0/\"\n"
                  "  xmlns:exif=\"http://ns.adobe.com/exif/1.0/\"\n"
                  "  xmlns:sl=\"https://silver-lantern.invalid/ns/hidpi/1.0/\"\n");
    sb_printf(&s, "  tiff:Software=\"Silver Lantern Desktop 16-bit export\"\n");
    if (m->model[0]) { sb_printf(&s, "  tiff:Model=\""); xml_escape(&s, m->model); sb_printf(&s, "\"\n"); }
    if (m->make[0]) { sb_printf(&s, "  tiff:Make=\""); xml_escape(&s, m->make); sb_printf(&s, "\"\n"); }
    if (m->captured_at[0]) {
        sb_printf(&s, "  exif:DateTimeOriginal=\"");
        xml_escape(&s, m->captured_at);
        sb_printf(&s, "\"\n");
    }
    if (m->exposure_seconds > 0.0) sb_printf(&s, "  exif:ExposureTime=\"%.9f\"\n", m->exposure_seconds);
    if (m->fnumber > 0.0) sb_printf(&s, "  exif:FNumber=\"%.6f\"\n", m->fnumber);
    if (m->iso > 0) sb_printf(&s, "  exif:PhotographicSensitivity=\"%d\"\n", m->iso);
    sb_printf(&s, "  exif:ExposureBiasValue=\"%.6f\"\n", m->exposure_bias_ev);
    if (m->source_name[0]) {
        sb_printf(&s, "  sl:SourceFile=\"");
        xml_escape(&s, m->source_name);
        sb_printf(&s, "\"\n");
    }
    sb_printf(&s, "  sl:Encoding=\"%s\"\n", fmt == SL_HIDPI_DNG ? "linear" : "sRGB");
    sb_printf(&s, "  sl:BitDepth=\"16\"\n");
    sb_printf(&s, "  sl:SourceBits=\"%d\"\n", m->source_bits);
    sb_printf(&s, "  sl:Frames=\"%d\"\n", m->frames);
    sb_printf(&s, "  sl:WhiteBalanceRed=\"%.6f\"\n", (double)m->wb_r_q16 / 65536.0);
    sb_printf(&s, "  sl:WhiteBalanceGreen=\"%.6f\"\n", (double)m->wb_g_q16 / 65536.0);
    sb_printf(&s, "  sl:WhiteBalanceBlue=\"%.6f\"\n", (double)m->wb_b_q16 / 65536.0);
    sb_printf(&s, "  sl:WhiteBalanceApplied=\"%s\"\n", fmt == SL_HIDPI_DNG ? "false" : "true");
    sb_printf(&s, "  sl:BlackLevel=\"%d\"\n", m->black_level);
    sb_printf(&s, "  sl:WhiteLevel=\"%d\" />\n", m->white_level);
    sb_printf(&s, "</rdf:RDF>\n</x:xmpmeta>\n<?xpacket end=\"w\"?>");
    return s.len;
}

/* --------------------------------------------------------------- metadata */

static void format_description(char *out, size_t cap, const sl_hidpi_meta_t *m,
                               sl_hidpi_format fmt) {
    if (fmt == SL_HIDPI_DNG) {
        snprintf(out, cap,
                 "Silver Lantern linear DNG | encoding=linear camera RGB | bits=16 | "
                 "source_bits=%d | frames=%d | as-shot WB R=%.6f G=%.6f B=%.6f "
                 "(AsShotNeutral; not applied) | black=%d white=%d",
                 m->source_bits, m->frames,
                 (double)m->wb_r_q16 / 65536.0, (double)m->wb_g_q16 / 65536.0,
                 (double)m->wb_b_q16 / 65536.0, m->black_level, m->white_level);
    } else {
        snprintf(out, cap,
                 "Silver Lantern 16-bit TIFF | encoding=sRGB IEC61966-2.1 (ICC) | bits=16 | "
                 "source_bits=%d | frames=%d | as-shot WB applied R=%.6f G=%.6f B=%.6f | "
                 "black=%d white=%d",
                 m->source_bits, m->frames,
                 (double)m->wb_r_q16 / 65536.0, (double)m->wb_g_q16 / 65536.0,
                 (double)m->wb_b_q16 / 65536.0, m->black_level, m->white_level);
    }
}

static void sanitize_datetime(const char *in, char *out, size_t cap) {
    size_t i, n;
    if (!in || strlen(in) < 19) {
        snprintf(out, cap, "1970:01:01 00:00:00");
        return;
    }
    n = strlen(in);
    if (n >= cap) n = cap - 1;
    memcpy(out, in, n);
    out[n] = 0;
    for (i = 0; i < 10 && i < n; i++)
        if (out[i] == '-') out[i] = ':';
}

/* --------------------------------------------------------------- the file */

sl_hidpi_writer_t *sl_hidpi_begin(const char *path, int width, int height,
                                  sl_hidpi_format format, const sl_hidpi_meta_t *meta) {
    static const double color_matrix1[9] = {
        0.4124564, 0.3575761, 0.1804375,
        0.2126729, 0.7151522, 0.0721750,
        0.0193339, 0.1191920, 0.9503041
    };
    ifd_entry_t ifd0[64], exif[16];
    int n0 = 0, n1 = 0;
    blob_t extra;
    sl_hidpi_writer_t *w = NULL;
    sl_hidpi_meta_t m;
    unsigned char *icc = NULL;
    size_t icc_len = 0;
    char description[512];
    char datetime[32];
    char xmp[4096];
    size_t xmp_len;
    uint32_t ifd0_off, exif_off, extra_off, pixel_off;
    uint64_t data_bytes;
    unsigned bits[3] = {16u, 16u, 16u};
    unsigned sample_format[3] = {1u, 1u, 1u};
    unsigned black3[3] = {0u, 0u, 0u};
    unsigned white3[3] = {65535u, 65535u, 65535u};
    uint32_t crop_origin[2] = {0u, 0u};
    uint32_t crop_size[2];
    uint32_t active_area[4];
    unsigned char backward_version[4] = {1u, 1u, 0u, 0u};
    unsigned char dng_version[4] = {1u, 4u, 0u, 0u};
    int exif_ptr_index = -1, strip_index = -1;
    int i;

    if (!path || width <= 0 || height <= 0 || !meta) return NULL;
    data_bytes = (uint64_t)(unsigned)width * (uint64_t)(unsigned)height * 3u * 2u;
    if (data_bytes > 0xffffffffu) return NULL;

    memset(&extra, 0, sizeof extra);
    memset(&m, 0, sizeof m);
    memcpy(&m, meta, sizeof m);
    sanitize_datetime(meta->captured_at, datetime, sizeof datetime);
    format_description(description, sizeof description, &m, format);

    crop_size[0] = (uint32_t)width;
    crop_size[1] = (uint32_t)height;
    active_area[0] = 0u;
    active_area[1] = 0u;
    active_area[2] = (uint32_t)height;
    active_area[3] = (uint32_t)width;

    /* Header IFD (sorted later). */
    entry_long(ifd0, &n0, &extra, TAG_IMAGE_WIDTH, (uint32_t)width);
    entry_long(ifd0, &n0, &extra, TAG_IMAGE_LENGTH, (uint32_t)height);
    entry_shorts(ifd0, &n0, &extra, TAG_BITS_PER_SAMPLE, bits, 3);
    entry_short(ifd0, &n0, &extra, TAG_COMPRESSION, 1u);
    entry_short(ifd0, &n0, &extra, TAG_PHOTOMETRIC,
                format == SL_HIDPI_DNG ? PHOTOMETRIC_LINEARRAW : PHOTOMETRIC_RGB);
    entry_ascii(ifd0, &n0, &extra, TAG_IMAGE_DESCRIPTION, description);
    if (m.make[0]) entry_ascii(ifd0, &n0, &extra, TAG_MAKE, m.make);
    if (m.model[0]) entry_ascii(ifd0, &n0, &extra, TAG_MODEL, m.model);
    strip_index = n0;
    entry_long(ifd0, &n0, &extra, TAG_STRIP_OFFSETS, 0u);
    entry_short(ifd0, &n0, &extra, TAG_ORIENTATION, 1u);
    entry_short(ifd0, &n0, &extra, TAG_SAMPLES_PER_PIXEL, 3u);
    entry_long(ifd0, &n0, &extra, TAG_ROWS_PER_STRIP, (uint32_t)height);
    entry_long(ifd0, &n0, &extra, TAG_STRIP_BYTE_COUNTS, (uint32_t)data_bytes);
    entry_rational(ifd0, &n0, &extra, TAG_X_RESOLUTION, 72.0, 1u);
    entry_rational(ifd0, &n0, &extra, TAG_Y_RESOLUTION, 72.0, 1u);
    entry_short(ifd0, &n0, &extra, TAG_PLANAR_CONFIG, 1u);
    entry_short(ifd0, &n0, &extra, TAG_RESOLUTION_UNIT, 2u);
    entry_ascii(ifd0, &n0, &extra, TAG_SOFTWARE, "Silver Lantern Desktop 16-bit export");
    entry_ascii(ifd0, &n0, &extra, TAG_DATETIME, datetime);
    entry_shorts(ifd0, &n0, &extra, TAG_SAMPLE_FORMAT, sample_format, 3);
    exif_ptr_index = n0;
    entry_long(ifd0, &n0, &extra, TAG_EXIF_IFD, 0u);

    if (format == SL_HIDPI_TIFF16) {
        icc = build_icc(&icc_len);
        if (!icc) goto fail;
        entry_add(ifd0, &n0, &extra, TAG_ICC_PROFILE, TYPE_UNDEFINED,
                  (uint32_t)icc_len, icc, icc_len);
    }

    xmp_len = build_xmp(xmp, sizeof xmp, &m, format);
    entry_add(ifd0, &n0, &extra, TAG_XMP, TYPE_BYTE, (uint32_t)xmp_len, xmp, xmp_len);

    if (format == SL_HIDPI_DNG) {
        entry_add(ifd0, &n0, &extra, TAG_DNG_VERSION, TYPE_BYTE, 4, dng_version, 4);
        entry_add(ifd0, &n0, &extra, TAG_DNG_BACK_VERSION, TYPE_BYTE, 4, backward_version, 4);
        entry_ascii(ifd0, &n0, &extra, TAG_UNIQUE_MODEL,
                    m.model[0] ? m.model : "Silver Lantern Camera");
        const double default_scale[2] = {1.0, 1.0};
        double neutral[3];
        entry_shorts(ifd0, &n0, &extra, TAG_BLACK_LEVEL, black3, 3);
        entry_shorts(ifd0, &n0, &extra, TAG_WHITE_LEVEL, white3, 3);
        entry_rationals(ifd0, &n0, &extra, TAG_DEFAULT_SCALE, default_scale, 2, 1u);
        entry_longs(ifd0, &n0, &extra, TAG_DEFAULT_CROP_ORIGIN, crop_origin, 2);
        entry_longs(ifd0, &n0, &extra, TAG_DEFAULT_CROP_SIZE, crop_size, 2);
        entry_srationals9(ifd0, &n0, &extra, TAG_COLOR_MATRIX1, color_matrix1);
        neutral[0] = m.wb_r_q16 ? 65536.0 / (double)m.wb_r_q16 : 1.0;
        neutral[1] = m.wb_g_q16 ? 65536.0 / (double)m.wb_g_q16 : 1.0;
        neutral[2] = m.wb_b_q16 ? 65536.0 / (double)m.wb_b_q16 : 1.0;
        entry_rationals(ifd0, &n0, &extra, TAG_AS_SHOT_NEUTRAL, neutral, 3, 1000000u);
        entry_srational_scaled(ifd0, &n0, &extra, TAG_BASELINE_EXPOSURE,
                               m.exposure_bias_ev, 1000u);
        entry_short(ifd0, &n0, &extra, TAG_CALIB_ILLUMINANT1, CALIBRATION_D65);
        entry_longs(ifd0, &n0, &extra, TAG_ACTIVE_AREA, active_area, 4);
    }

    /* EXIF IFD. */
    if (m.exposure_seconds > 0.0)
        entry_rational(exif, &n1, &extra, TAG_EXPOSURE_TIME, m.exposure_seconds, 1000000u);
    if (m.fnumber > 0.0)
        entry_rational(exif, &n1, &extra, TAG_FNUMBER, m.fnumber, 1000u);
    if (m.iso > 0)
        entry_short(exif, &n1, &extra, TAG_ISO, (unsigned)m.iso);
    entry_ascii(exif, &n1, &extra, TAG_DATETIME_ORIGINAL, datetime);
    entry_srational_scaled(exif, &n1, &extra, TAG_EXPOSURE_BIAS, m.exposure_bias_ev, 1000u);
    entry_long(exif, &n1, &extra, TAG_PIXEL_X, (uint32_t)width);
    entry_long(exif, &n1, &extra, TAG_PIXEL_Y, (uint32_t)height);

    if (extra.failed || n0 <= 0 || n1 <= 0) goto fail;

    /* Word-align the extra-data block and the pixel data. */
    {
        size_t padded = align4(extra.len);
        if (padded > extra.cap) {
            unsigned char *p = (unsigned char *)realloc(extra.data, padded);
            if (!p) goto fail;
            extra.data = p;
            extra.cap = padded;
        }
        memset(extra.data + extra.len, 0, padded - extra.len);
        extra.len = padded;
    }

    ifd0_off = 8u;
    exif_off = ifd0_off + 2u + 12u * (uint32_t)n0 + 4u;
    extra_off = (uint32_t)align4((size_t)exif_off + 2u + 12u * (uint32_t)n1 + 4u);
    pixel_off = extra_off + (uint32_t)extra.len;

    for (i = 0; i < n0; i++)
        if (ifd0[i].out_of_line) ifd0[i].value += extra_off;
    for (i = 0; i < n1; i++)
        if (exif[i].out_of_line) exif[i].value += extra_off;
    ifd0[exif_ptr_index].value = exif_off;
    ifd0[strip_index].value = pixel_off;

    w = (sl_hidpi_writer_t *)calloc(1, sizeof *w);
    if (!w) goto fail;
    w->f = fopen(path, "wb");
    if (!w->f) { free(w); w = NULL; goto fail; }
    w->width = width;
    w->height = height;
    w->format = format;
    w->data_offset = pixel_off;
    w->data_bytes = (uint32_t)data_bytes;
    w->row = (unsigned char *)malloc((size_t)width * 3u * 2u);
    if (!w->row) { sl_hidpi_abort(w); w = NULL; goto fail; }

    if (!fput16le(w->f, 0x4949u) || !fput16le(w->f, 42u) || !fput32le(w->f, ifd0_off) ||
        !write_ifd(w->f, ifd0, n0, 0u) || !write_ifd(w->f, exif, n1, 0u)) goto fail_writer;
    /* Pad from the end of the EXIF IFD to the aligned extra block, then the
     * extra block itself; pixel data starts immediately after it. */
    {
        long pos = ftell(w->f);
        if (pos < 0) goto fail_writer;
        while ((uint32_t)pos < extra_off) {
            if (fputc(0, w->f) == EOF) goto fail_writer;
            pos++;
        }
    }
    if (extra.len && fwrite(extra.data, 1, extra.len, w->f) != extra.len) goto fail_writer;
    if ((uint32_t)ftell(w->f) != pixel_off) goto fail_writer;

    free(extra.data);
    free(icc);
    return w;

fail_writer:
    sl_hidpi_abort(w);
    w = NULL;
fail:
    free(extra.data);
    free(icc);
    return w;
}

int sl_hidpi_row(sl_hidpi_writer_t *w, const uint16_t *rgb) {
    int i, n;
    if (!w || !w->f || !w->row || !rgb || w->failed) return -1;
    if (w->rows >= w->height) { w->failed = 1; return -1; }
    n = w->width * 3;
    for (i = 0; i < n; i++) put16le(w->row + 2 * i, rgb[i]);
    if (fwrite(w->row, 1, (size_t)n * 2u, w->f) != (size_t)n * 2u) {
        w->failed = 1;
        return -1;
    }
    w->rows++;
    return 0;
}

int sl_hidpi_end(sl_hidpi_writer_t *w) {
    int ok;
    if (!w) return 0;
    ok = w->f && !w->failed && w->rows == w->height;
    if (w->f) {
        if (fclose(w->f) != 0) ok = 0;
        w->f = NULL;
    }
    free(w->row);
    free(w);
    return ok;
}

void sl_hidpi_abort(sl_hidpi_writer_t *w) {
    if (!w) return;
    if (w->f) fclose(w->f);
    free(w->row);
    free(w);
}

uint32_t sl_hidpi_data_offset(const sl_hidpi_writer_t *w) {
    return w ? w->data_offset : 0u;
}

uint32_t sl_hidpi_data_bytes(const sl_hidpi_writer_t *w) {
    return w ? w->data_bytes : 0u;
}
