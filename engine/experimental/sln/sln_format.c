/* sln_format.c — see sln_format.h. GPLv2. Part of Silver Lantern. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#endif
#include "sln_format.h"
#include "sha256.h"

#include "../src/cr2_meta.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
/* Windows host build (MSVC / MinGW) for the desktop darkroom. */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <io.h>
typedef __int64 sln_off_t;
#define fseeko _fseeki64
#define ftello _ftelli64
#else
#include <unistd.h>
typedef off_t sln_off_t;
#endif

#define SLN_HEADER_MAGIC  "SLNEGv1\n"
#define SLN_RECORD_MAGIC  "SLNEXP1\n"
#define SLN_INDEX_MAGIC   "SLNIDX1\n"
#define SLN_TRAILER_MAGIC "SLNEND1\n"

#define SLN_VERSION 1u
#define SLN_FLAG_COMPLETE 1u

/* Offset fields inside the fixed headers. */
#define H_VERSION      8u
#define H_HEADER_SIZE  10u
#define H_FLAGS        12u
#define H_INDEX_OFF    16u
#define H_INDEX_LEN    24u
#define H_COUNT        32u
#define H_CRC          56u

#define R_VERSION      8u
#define R_HEADER_SIZE  10u
#define R_INDEX        12u
#define R_FLAGS        16u
#define R_META_LEN     20u
#define R_DATA_LEN     24u
#define R_SHA_DATA     40u
#define R_SHA_META     72u
#define R_CRC          104u

#define I_COUNT        8u
#define I_ENTRY_SIZE   12u
#define I_RESERVED     16u

#define E_OFF          0u
#define E_META_LEN     8u
#define E_INDEX        12u
#define E_DATA_LEN     16u
#define E_SHA_DATA     24u
#define E_SHA_META     56u
#define E_RESERVED     88u

#define T_INDEX_OFF    8u
#define T_INDEX_LEN    16u
#define T_COUNT        24u
#define T_CRC          28u

#define SLN_MAX_DATA_LEN ((uint64_t)0xFFFFFFFFu)

typedef struct {
    uint16_t version;
    uint16_t header_size;
    uint32_t flags;
    uint64_t index_offset;
    uint64_t index_length;
    uint32_t count;
} sln_header_t;

typedef struct {
    uint32_t index;
    uint32_t flags;
    uint32_t meta_len;
    uint64_t data_len;
    uint8_t  sha_data[32];
    uint8_t  sha_meta[32];
} sln_record_t;

/* ---------------------------------------------------------------- bytes */

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t get64(const uint8_t *p) {
    return (uint64_t)get32(p) | ((uint64_t)get32(p + 4) << 32);
}
static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put64(uint8_t *p, uint64_t v) {
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t crc32_bytes(uint32_t crc, const uint8_t *p, size_t n) {
    crc = ~crc;
    while (n--) {
        int k;
        crc ^= *p++;
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

static void sha_calc(const void *p, size_t n, uint8_t out[32]) {
    sln_sha256_t c;
    sln_sha256_init(&c);
    sln_sha256_update(&c, p, n);
    sln_sha256_final(&c, out);
}

/* ---------------------------------------------------------------- files */

static int read_at(FILE *f, uint64_t off, void *buf, size_t n) {
    if (fseeko(f, (sln_off_t)off, SEEK_SET) != 0) return -1;
    return fread(buf, 1, n, f) == n ? 0 : -1;
}

static int write_at(FILE *f, uint64_t off, const void *buf, size_t n) {
    if (fseeko(f, (sln_off_t)off, SEEK_SET) != 0) return -1;
    return fwrite(buf, 1, n, f) == n ? 0 : -1;
}

static int stream_size(FILE *f, uint64_t *out) {
    sln_off_t end;
    if (fseeko(f, 0, SEEK_END) != 0) return -1;
    end = ftello(f);
    if (end < 0) return -1;
    *out = (uint64_t)end;
    return 0;
}

/* Hash `len` bytes at `off`; when dst is non-NULL also copy them there. */
static int copy_or_hash(FILE *src, uint64_t off, uint64_t len, FILE *dst, uint8_t out[32]) {
    sln_sha256_t c;
    uint8_t *buf;
    uint64_t left = len;

    if (fseeko(src, (sln_off_t)off, SEEK_SET) != 0) return -1;
    buf = (uint8_t *)malloc(SLN_IO_BUFFER);
    if (!buf) return -1;
    sln_sha256_init(&c);
    while (left > 0) {
        size_t want = left > SLN_IO_BUFFER ? SLN_IO_BUFFER : (size_t)left;
        size_t got = fread(buf, 1, want, src);
        if (got != want) { free(buf); return -1; }
        sln_sha256_update(&c, buf, got);
        if (dst && fwrite(buf, 1, got, dst) != got) { free(buf); return -1; }
        left -= got;
    }
    free(buf);
    sln_sha256_final(&c, out);
    return 0;
}

#ifdef _WIN32
/* The CRT reports st_ino = 0 on Windows, so identity comes from the volume
 * serial number and file index instead. */
static int file_identity(const char *p, BY_HANDLE_FILE_INFORMATION *info) {
    HANDLE h = CreateFileA(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    BOOL ok;
    if (h == INVALID_HANDLE_VALUE) return -1;
    ok = GetFileInformationByHandle(h, info);
    CloseHandle(h);
    return ok ? 0 : -1;
}

static int same_file(const char *a, const char *b) {
    BY_HANDLE_FILE_INFORMATION ia, ib;
    if (strcmp(a, b) == 0) return 1;
    if (file_identity(a, &ia) != 0 || file_identity(b, &ib) != 0) return 0;
    return ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber &&
           ia.nFileIndexHigh == ib.nFileIndexHigh &&
           ia.nFileIndexLow == ib.nFileIndexLow;
}
#else
static int same_file(const char *a, const char *b) {
    struct stat sa, sb;
    if (strcmp(a, b) == 0) return 1;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0) return 0;
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}
#endif

int sln_same_file(const char *a, const char *b) { return same_file(a, b); }

/* ---------------------------------------------------------------- header */

static void encode_header(uint8_t b[SLN_HEADER_SIZE], int complete,
                          uint64_t index_offset, uint64_t index_length,
                          uint32_t count) {
    memset(b, 0, SLN_HEADER_SIZE);
    memcpy(b, SLN_HEADER_MAGIC, 8);
    put16(b + H_VERSION, (uint16_t)SLN_VERSION);
    put16(b + H_HEADER_SIZE, (uint16_t)SLN_HEADER_SIZE);
    put32(b + H_FLAGS, complete ? SLN_FLAG_COMPLETE : 0u);
    put64(b + H_INDEX_OFF, index_offset);
    put64(b + H_INDEX_LEN, index_length);
    put32(b + H_COUNT, count);
    put32(b + H_CRC, crc32_bytes(0, b, H_CRC));
}

static int decode_header(const uint8_t b[SLN_HEADER_SIZE], sln_header_t *h) {
    unsigned i;
    if (memcmp(b, SLN_HEADER_MAGIC, 8) != 0) return -1;
    if (get16(b + H_VERSION) != SLN_VERSION) return -1;
    if (get16(b + H_HEADER_SIZE) != SLN_HEADER_SIZE) return -1;
    if (get32(b + H_CRC) != crc32_bytes(0, b, H_CRC)) return -1;
    for (i = 36; i < H_CRC; i++) if (b[i]) return -1;
    for (i = H_CRC + 4; i < SLN_HEADER_SIZE; i++) if (b[i]) return -1;

    h->version = get16(b + H_VERSION);
    h->header_size = get16(b + H_HEADER_SIZE);
    h->flags = get32(b + H_FLAGS);
    h->index_offset = get64(b + H_INDEX_OFF);
    h->index_length = get64(b + H_INDEX_LEN);
    h->count = get32(b + H_COUNT);
    if (h->flags & ~SLN_FLAG_COMPLETE) return -1;
    return 0;
}

static int read_header(FILE *f, sln_header_t *h) {
    uint8_t b[SLN_HEADER_SIZE];
    if (read_at(f, 0, b, sizeof b) != 0) return -1;
    return decode_header(b, h);
}

static int write_header(FILE *f, int complete, uint64_t index_offset,
                        uint64_t index_length, uint32_t count) {
    uint8_t b[SLN_HEADER_SIZE];
    uint64_t pos;
    if (stream_size(f, &pos) != 0) return -1;
    encode_header(b, complete, index_offset, index_length, count);
    if (write_at(f, 0, b, sizeof b) != 0) return -1;
    return fseeko(f, (sln_off_t)pos, SEEK_SET) == 0 ? 0 : -1;
}

/* ---------------------------------------------------------------- records */

static void encode_record(uint8_t b[SLN_RECORD_HEADER], const sln_record_t *r) {
    memset(b, 0, SLN_RECORD_HEADER);
    memcpy(b, SLN_RECORD_MAGIC, 8);
    put16(b + R_VERSION, (uint16_t)SLN_VERSION);
    put16(b + R_HEADER_SIZE, (uint16_t)SLN_RECORD_HEADER);
    put32(b + R_INDEX, r->index);
    put32(b + R_FLAGS, r->flags);
    put32(b + R_META_LEN, r->meta_len);
    put64(b + R_DATA_LEN, r->data_len);
    memcpy(b + R_SHA_DATA, r->sha_data, 32);
    memcpy(b + R_SHA_META, r->sha_meta, 32);
    put32(b + R_CRC, crc32_bytes(0, b, R_CRC));
}

static int decode_record(const uint8_t b[SLN_RECORD_HEADER], sln_record_t *r) {
    unsigned i;
    if (memcmp(b, SLN_RECORD_MAGIC, 8) != 0) return -1;
    if (get16(b + R_VERSION) != SLN_VERSION) return -1;
    if (get16(b + R_HEADER_SIZE) != SLN_RECORD_HEADER) return -1;
    if (get32(b + R_CRC) != crc32_bytes(0, b, R_CRC)) return -1;
    for (i = 32; i < R_SHA_DATA; i++) if (b[i]) return -1;
    for (i = R_CRC + 4; i < SLN_RECORD_HEADER; i++) if (b[i]) return -1;

    r->index = get32(b + R_INDEX);
    r->flags = get32(b + R_FLAGS);
    r->meta_len = get32(b + R_META_LEN);
    r->data_len = get64(b + R_DATA_LEN);
    memcpy(r->sha_data, b + R_SHA_DATA, 32);
    memcpy(r->sha_meta, b + R_SHA_META, 32);
    if (r->flags != 0) return -1;
    if (r->meta_len == 0 || r->meta_len > SLN_MAX_META_BYTES) return -1;
    if (r->data_len == 0 || r->data_len > SLN_MAX_DATA_LEN) return -1;
    return 0;
}

static int verify_record(FILE *f, const sln_entry_t *e) {
    sln_record_t r;
    uint8_t hb[SLN_RECORD_HEADER];
    uint8_t sha[32];

    if (e->meta_len == 0 || e->meta_len > SLN_MAX_META_BYTES) return -1;
    if (e->data_len == 0 || e->data_len > SLN_MAX_DATA_LEN) return -1;
    if (read_at(f, e->record_offset, hb, sizeof hb) != 0) return -1;
    if (decode_record(hb, &r) != 0) return -1;
    if (r.index != e->index || r.meta_len != e->meta_len || r.data_len != e->data_len) return -1;
    if (memcmp(r.sha_data, e->sha_data, 32) != 0) return -1;
    if (memcmp(r.sha_meta, e->sha_meta, 32) != 0) return -1;

    if (copy_or_hash(f, e->record_offset + SLN_RECORD_HEADER, r.meta_len, NULL, sha) != 0) return -1;
    if (memcmp(sha, r.sha_meta, 32) != 0) return -1;
    if (copy_or_hash(f, e->record_offset + SLN_RECORD_HEADER + r.meta_len,
                     r.data_len, NULL, sha) != 0) return -1;
    if (memcmp(sha, r.sha_data, 32) != 0) return -1;
    return 0;
}

/* ---------------------------------------------------------------- index */

static int load_committed(FILE *f, const sln_header_t *h, uint64_t fsize,
                          sln_index_t *idx) {
    uint8_t ih[SLN_INDEX_HEADER_SIZE];
    uint8_t th[SLN_TRAILER_SIZE];
    uint8_t *ibuf = NULL;
    uint8_t sha[32];
    uint64_t expected_len, i;
    uint32_t n;
    int rc = -1;

    if (!(h->flags & SLN_FLAG_COMPLETE)) return -1;
    if (h->count < SLN_MIN_EXPOSURES || h->count > SLN_MAX_EXPOSURES) return -1;
    if (h->index_offset < SLN_HEADER_SIZE) return -1;
    n = h->count;
    expected_len = (uint64_t)SLN_INDEX_HEADER_SIZE +
                   (uint64_t)SLN_INDEX_ENTRY_SIZE * n + 32u;
    if (h->index_length != expected_len) return -1;
    if (h->index_offset > fsize || h->index_length > fsize) return -1;
    if (h->index_offset + h->index_length + SLN_TRAILER_SIZE != fsize) return -1;

    if (read_at(f, h->index_offset, ih, sizeof ih) != 0) return -1;
    if (memcmp(ih, SLN_INDEX_MAGIC, 8) != 0) return -1;
    if (get32(ih + I_COUNT) != n) return -1;
    if (get32(ih + I_ENTRY_SIZE) != SLN_INDEX_ENTRY_SIZE) return -1;
    for (i = I_RESERVED; i < SLN_INDEX_HEADER_SIZE; i++) if (ih[i]) return -1;

    ibuf = (uint8_t *)malloc((size_t)expected_len);
    if (!ibuf) return -1;
    if (read_at(f, h->index_offset, ibuf, (size_t)expected_len) != 0) goto done;
    sha_calc(ibuf, (size_t)(expected_len - 32u), sha);
    if (memcmp(sha, ibuf + expected_len - 32u, 32) != 0) goto done;

    if (read_at(f, h->index_offset + h->index_length, th, sizeof th) != 0) goto done;
    if (memcmp(th, SLN_TRAILER_MAGIC, 8) != 0) goto done;
    if (get64(th + T_INDEX_OFF) != h->index_offset) goto done;
    if (get64(th + T_INDEX_LEN) != h->index_length) goto done;
    if (get32(th + T_COUNT) != n) goto done;
    if (get32(th + T_CRC) != crc32_bytes(0, th, T_CRC)) goto done;
    for (i = T_CRC + 4; i < SLN_TRAILER_SIZE; i++) if (th[i]) goto done;

    memset(idx, 0, sizeof *idx);
    idx->complete = 1;
    idx->count = n;
    idx->recoverable = n;

    {
        uint64_t expected_off = SLN_HEADER_SIZE;
        for (i = 0; i < n; i++) {
            const uint8_t *e = ibuf + SLN_INDEX_HEADER_SIZE + i * SLN_INDEX_ENTRY_SIZE;
            sln_entry_t *d = &idx->entries[i];
            unsigned k;
            d->record_offset = get64(e + E_OFF);
            d->meta_len = get32(e + E_META_LEN);
            d->index = get32(e + E_INDEX);
            d->data_len = get64(e + E_DATA_LEN);
            memcpy(d->sha_data, e + E_SHA_DATA, 32);
            memcpy(d->sha_meta, e + E_SHA_META, 32);
            for (k = E_RESERVED; k < SLN_INDEX_ENTRY_SIZE; k++) if (e[k]) goto done;
            if (d->index != (uint32_t)i) goto done;
            if (d->record_offset != expected_off) goto done;
            if (d->meta_len == 0 || d->meta_len > SLN_MAX_META_BYTES) goto done;
            if (d->data_len == 0 || d->data_len > SLN_MAX_DATA_LEN) goto done;
            expected_off += SLN_RECORD_HEADER + d->meta_len + d->data_len;
            if (expected_off > h->index_offset) goto done;
        }
        if (expected_off != h->index_offset) goto done;
    }
    rc = 0;
done:
    free(ibuf);
    return rc;
}

/* Scan sequential records from the front. Returns SLN_INCOMPLETE with the
 * verified prefix, or SLN_INVALID when the first record header is already
 * structurally wrong (a present-but-corrupt container, not a torn write). */
static int scan_records(FILE *f, uint64_t fsize, sln_index_t *idx) {
    uint64_t pos = SLN_HEADER_SIZE;
    int first = 1;

    memset(idx, 0, sizeof *idx);

    while (pos + SLN_RECORD_HEADER <= fsize) {
        uint8_t hb[SLN_RECORD_HEADER];
        sln_record_t r;
        sln_entry_t e;
        uint8_t sha[32];
        uint64_t total = 0;
        int structural_ok = 0;

        if (read_at(f, pos, hb, sizeof hb) == 0 && decode_record(hb, &r) == 0) {
            total = SLN_RECORD_HEADER + (uint64_t)r.meta_len + r.data_len;
            if (total <= fsize - pos) structural_ok = 1;
        }
        if (!structural_ok) {
            if (first) return SLN_INVALID;
            break;
        }

        memset(&e, 0, sizeof e);
        e.index = r.index;
        e.record_offset = pos;
        e.meta_len = r.meta_len;
        e.data_len = r.data_len;
        memcpy(e.sha_data, r.sha_data, 32);
        memcpy(e.sha_meta, r.sha_meta, 32);

        if (copy_or_hash(f, pos + SLN_RECORD_HEADER, r.meta_len, NULL, sha) != 0 ||
            memcmp(sha, r.sha_meta, 32) != 0) {
            idx->corrupt++;
        } else if (copy_or_hash(f, pos + SLN_RECORD_HEADER + r.meta_len,
                                r.data_len, NULL, sha) != 0 ||
                   memcmp(sha, r.sha_data, 32) != 0) {
            idx->corrupt++;
        } else {
            if (idx->count < SLN_MAX_EXPOSURES)
                idx->entries[idx->count++] = e;
            else
                idx->corrupt++;
        }
        first = 0;
        pos += total;
    }

    idx->complete = 0;
    idx->recoverable = idx->count;
    return SLN_INCOMPLETE;
}

/* ---------------------------------------------------------------- metadata */

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
    int    ok;
} meta_out_t;

static void meta_add(meta_out_t *m, const char *fmt, ...) {
    va_list ap;
    int n;
    if (!m->ok) return;
    va_start(ap, fmt);
    n = vsnprintf(m->buf + m->len, m->cap - m->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= m->cap - m->len) { m->ok = 0; return; }
    m->len += (size_t)n;
}

static void sanitize_value(char *s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c == 0x7f || c == '\n' || c == '\r') *s = '_';
    }
}

static void sanitize_name(char *s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c > 0x7e || c == '/' || c == '\\') *s = '_';
    }
}

static const char *base_name(const char *path) {
    const char *p = path;
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    if (slash && slash + 1 > p) p = slash + 1;
    if (bslash && bslash + 1 > p) p = bslash + 1;
    return p;
}

static int build_metadata(const char *cr2_path, uint64_t size, uint64_t mtime,
                          char *buf, size_t cap, uint32_t *len_out) {
    sl_cr2_meta_t info;
    meta_out_t m;
    char name[64];
    const char *base;
    int parsed;

    memset(buf, 0, cap);
    m.buf = buf; m.cap = cap; m.len = 0; m.ok = 1;

    base = base_name(cr2_path);
    snprintf(name, sizeof name, "%s", base);
    sanitize_name(name);
    if (!name[0]) snprintf(name, sizeof name, "exposure.CR2");

    parsed = sl_cr2_parse_metadata(cr2_path, &info) == 0;

    meta_add(&m, "format=sln-capture-metadata-1\n");
    meta_add(&m, "original_name=%s\n", name);
    meta_add(&m, "original_size=%llu\n", (unsigned long long)size);
    meta_add(&m, "mtime=%llu\n", (unsigned long long)mtime);
    meta_add(&m, "parsed=%d\n", parsed ? 1 : 0);
    if (parsed) {
        char model[64];
        snprintf(model, sizeof model, "%s", info.model);
        sanitize_value(model);
        meta_add(&m, "model=%s\n", model);
        meta_add(&m, "width=%d\n", info.width);
        meta_add(&m, "height=%d\n", info.height);
        meta_add(&m, "orientation=%d\n", info.orientation);
        meta_add(&m, "bits_per_sample=%d\n", info.bits_per_sample);
        meta_add(&m, "compression=%d\n", info.compression);
        meta_add(&m, "raw_offset=%u\n", info.raw_offset);
        meta_add(&m, "raw_length=%u\n", info.raw_length);
        meta_add(&m, "white_level=%d\n", info.white_level);
        if (info.wb[1] > 0) {
            meta_add(&m, "wb_r=%d\n", info.wb[0]);
            meta_add(&m, "wb_g=%d\n", info.wb[1]);
            meta_add(&m, "wb_b=%d\n", info.wb[2]);
        }
        if (info.crop_l >= 0) {
            meta_add(&m, "crop_l=%d\n", info.crop_l);
            meta_add(&m, "crop_t=%d\n", info.crop_t);
            meta_add(&m, "crop_w=%d\n", info.crop_w);
            meta_add(&m, "crop_h=%d\n", info.crop_h);
        }
    }
    if (!m.ok) return -1;
    *len_out = (uint32_t)m.len;
    return 0;
}

/* ---------------------------------------------------------------- writer */

static int write_record_stream(sln_writer_t *w, uint32_t index,
                               const uint8_t *meta, uint32_t meta_len,
                               const uint8_t *sha_meta,
                               FILE *src, uint64_t data_off, uint64_t data_len,
                               const uint8_t *sha_data) {
    sln_record_t r;
    uint8_t hb[SLN_RECORD_HEADER];
    uint8_t sha[32];
    uint64_t pos;

    if (w->count >= SLN_MAX_EXPOSURES) return SLN_RANGE;
    if (stream_size(w->fp, &pos) != 0) return SLN_IO;
    memset(&r, 0, sizeof r);
    r.index = index;
    r.meta_len = meta_len;
    r.data_len = data_len;
    memcpy(r.sha_data, sha_data, 32);
    memcpy(r.sha_meta, sha_meta, 32);
    encode_record(hb, &r);

    if (write_at(w->fp, pos, hb, sizeof hb) != 0) return SLN_IO;
    if (write_at(w->fp, pos + SLN_RECORD_HEADER, meta, meta_len) != 0) return SLN_IO;
    if (copy_or_hash(src, data_off, data_len, w->fp, sha) != 0) return SLN_IO;
    if (memcmp(sha, sha_data, 32) != 0) return SLN_IO;
    if (fseeko(w->fp, (sln_off_t)(pos + SLN_RECORD_HEADER + meta_len + data_len), SEEK_SET) != 0)
        return SLN_IO;

    memset(&w->entries[w->count], 0, sizeof w->entries[w->count]);
    w->entries[w->count].index = index;
    w->entries[w->count].record_offset = pos;
    w->entries[w->count].meta_len = meta_len;
    w->entries[w->count].data_len = data_len;
    memcpy(w->entries[w->count].sha_data, sha_data, 32);
    memcpy(w->entries[w->count].sha_meta, sha_meta, 32);
    w->count++;
    return SLN_OK;
}

int sln_is_cr2_file(const char *path) {
    uint8_t h[10];
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fread(h, 1, sizeof h, f) != sizeof h) { fclose(f); return 0; }
    fclose(f);
    return h[0] == 'I' && h[1] == 'I' && h[2] == 0x2a && h[3] == 0x00 &&
           h[8] == 'C' && h[9] == 'R';
}

int sln_write_begin(sln_writer_t *w, const char *path) {
    memset(w, 0, sizeof *w);
    if (strlen(path) >= sizeof w->path) return SLN_IO;
    snprintf(w->path, sizeof w->path, "%s", path);
    w->fp = fopen(path, "wb");
    if (!w->fp) return SLN_IO;
    if (write_header(w->fp, 0, 0, 0, 0) != 0) {
        fclose(w->fp);
        w->fp = NULL;
        remove(path);
        return SLN_IO;
    }
    return SLN_OK;
}

int sln_write_add(sln_writer_t *w, const char *cr2_path) {
    FILE *src;
    struct stat st;
    uint64_t size = 0;
    uint8_t sha_data[32];
    char meta[8192];
    uint32_t meta_len = 0;
    uint8_t sha_meta[32];
    int rc;

    if (!w || !w->fp) return SLN_IO;
    if (w->count >= SLN_MAX_EXPOSURES) return SLN_RANGE;
    if (!sln_is_cr2_file(cr2_path)) return SLN_INVALID;
    if (stat(cr2_path, &st) != 0) return SLN_IO;

    if (sln_sha256_file(cr2_path, sha_data, &size) != 0 || size == 0) return SLN_IO;
    if (build_metadata(cr2_path, size, (uint64_t)st.st_mtime,
                       meta, sizeof meta, &meta_len) != 0) return SLN_IO;
    sha_calc(meta, meta_len, sha_meta);

    src = fopen(cr2_path, "rb");
    if (!src) return SLN_IO;
    rc = write_record_stream(w, w->count, (const uint8_t *)meta, meta_len, sha_meta,
                             src, 0, size, sha_data);
    fclose(src);
    if (rc != SLN_OK) return rc;
    if (fflush(w->fp) != 0) return SLN_IO;
    return SLN_OK;
}

int sln_write_finalize(sln_writer_t *w) {
    uint8_t *idx = NULL;
    uint8_t sha[32];
    uint8_t th[SLN_TRAILER_SIZE];
    uint64_t index_off, index_len, pos;
    uint32_t i, n;

    if (!w || !w->fp) return SLN_IO;
    n = w->count;
    if (n < SLN_MIN_EXPOSURES || n > SLN_MAX_EXPOSURES) {
        sln_write_abort(w);
        return SLN_RANGE;
    }
    if (stream_size(w->fp, &index_off) != 0) { sln_write_abort(w); return SLN_IO; }
    index_len = (uint64_t)SLN_INDEX_HEADER_SIZE + (uint64_t)SLN_INDEX_ENTRY_SIZE * n + 32u;
    idx = (uint8_t *)malloc((size_t)index_len);
    if (!idx) { sln_write_abort(w); return SLN_IO; }

    memset(idx, 0, (size_t)index_len);
    memcpy(idx, SLN_INDEX_MAGIC, 8);
    put32(idx + I_COUNT, n);
    put32(idx + I_ENTRY_SIZE, SLN_INDEX_ENTRY_SIZE);
    for (i = 0; i < n; i++) {
        const sln_entry_t *e = &w->entries[i];
        uint8_t *d = idx + SLN_INDEX_HEADER_SIZE + i * SLN_INDEX_ENTRY_SIZE;
        put64(d + E_OFF, e->record_offset);
        put32(d + E_META_LEN, e->meta_len);
        put32(d + E_INDEX, (uint32_t)i);
        put64(d + E_DATA_LEN, e->data_len);
        memcpy(d + E_SHA_DATA, e->sha_data, 32);
        memcpy(d + E_SHA_META, e->sha_meta, 32);
    }
    sha_calc(idx, (size_t)(index_len - 32u), sha);
    memcpy(idx + index_len - 32u, sha, 32);

    memset(th, 0, sizeof th);
    memcpy(th, SLN_TRAILER_MAGIC, 8);
    put64(th + T_INDEX_OFF, index_off);
    put64(th + T_INDEX_LEN, index_len);
    put32(th + T_COUNT, n);
    put32(th + T_CRC, crc32_bytes(0, th, T_CRC));

    if (write_at(w->fp, index_off, idx, (size_t)index_len) != 0 ||
        write_at(w->fp, index_off + index_len, th, sizeof th) != 0 ||
        fflush(w->fp) != 0 ||
        write_header(w->fp, 1, index_off, index_len, n) != 0 ||
        fflush(w->fp) != 0) {
        free(idx);
        sln_write_abort(w);
        return SLN_IO;
    }
    free(idx);
    if (stream_size(w->fp, &pos) != 0) { sln_write_abort(w); return SLN_IO; }
    if (fclose(w->fp) != 0) { w->fp = NULL; remove(w->path); return SLN_IO; }
    w->fp = NULL;
    return SLN_OK;
}

void sln_write_abort(sln_writer_t *w) {
    if (!w) return;
    if (w->fp) { fclose(w->fp); w->fp = NULL; }
    if (w->path[0]) remove(w->path);
}

/* ---------------------------------------------------------------- reader */

int sln_validate(const char *path, sln_index_t *out) {
    FILE *f;
    sln_header_t h;
    sln_index_t local;
    uint64_t fsize, expected;
    int rc;

    if (!out) out = &local;
    memset(out, 0, sizeof *out);
    f = fopen(path, "rb");
    if (!f) return SLN_IO;
    if (stream_size(f, &fsize) != 0) { fclose(f); return SLN_IO; }
    if (read_header(f, &h) != 0) { fclose(f); return SLN_INVALID; }

    if (h.flags & SLN_FLAG_COMPLETE) {
        if (h.index_length > UINT64_MAX - SLN_TRAILER_SIZE ||
            h.index_offset > UINT64_MAX - SLN_TRAILER_SIZE - h.index_length) {
            fclose(f);
            return SLN_INVALID;
        }
        expected = h.index_offset + h.index_length + SLN_TRAILER_SIZE;
        if (expected > fsize) {
            rc = scan_records(f, fsize, out);
            fclose(f);
            return rc;
        }
        if (expected < fsize) { fclose(f); return SLN_INVALID; }
        if (load_committed(f, &h, fsize, out) != 0) { fclose(f); return SLN_INVALID; }
        {
            uint32_t i;
            for (i = 0; i < out->count; i++) {
                if (verify_record(f, &out->entries[i]) != 0) {
                    fclose(f);
                    return SLN_INVALID;
                }
            }
        }
        fclose(f);
        return SLN_OK;
    }

    rc = scan_records(f, fsize, out);
    fclose(f);
    return rc;
}

static int find_entry(const sln_index_t *idx, uint32_t index, uint32_t *slot) {
    uint32_t i;
    for (i = 0; i < idx->count; i++) {
        if (idx->entries[i].index == index) { *slot = i; return 0; }
    }
    return -1;
}

/* rename() does not replace an existing target on Windows */
static int replace_file(const char *src, const char *dst) {
#ifdef _WIN32
    remove(dst);
#endif
    return rename(src, dst);
}

int sln_extract(const char *path, uint32_t index, const char *out_cr2,
                const char *out_meta) {
    FILE *f;
    sln_header_t h;
    sln_index_t idx;
    uint64_t fsize, expected;
    uint32_t slot;
    const sln_entry_t *e;
    FILE *cr2 = NULL, *meta = NULL;
    char tmp_cr2[1200], tmp_meta[1200];
    uint8_t sha[32];
    int rc = SLN_INVALID;

    if (!out_cr2 && !out_meta) return SLN_IO;
    if ((out_cr2 && same_file(path, out_cr2)) || (out_meta && same_file(path, out_meta)))
        return SLN_IO;

    f = fopen(path, "rb");
    if (!f) return SLN_IO;
    if (stream_size(f, &fsize) != 0 || read_header(f, &h) != 0) {
        fclose(f);
        return SLN_INVALID;
    }
    if (h.index_length > UINT64_MAX - SLN_TRAILER_SIZE ||
        h.index_offset > UINT64_MAX - SLN_TRAILER_SIZE - h.index_length) {
        fclose(f);
        return SLN_INVALID;
    }
    expected = h.index_offset + h.index_length + SLN_TRAILER_SIZE;
    if (expected != fsize) { fclose(f); return SLN_INVALID; }
    if (load_committed(f, &h, fsize, &idx) != 0) { fclose(f); return SLN_INVALID; }
    if (find_entry(&idx, index, &slot) != 0) { fclose(f); return SLN_INVALID; }
    e = &idx.entries[slot];
    if (verify_record(f, e) != 0) { fclose(f); return SLN_INVALID; }

    tmp_cr2[0] = tmp_meta[0] = 0;
    if (out_cr2) {
        if (strlen(out_cr2) + 6 >= sizeof tmp_cr2) { fclose(f); return SLN_IO; }
        snprintf(tmp_cr2, sizeof tmp_cr2, "%s.part", out_cr2);
        cr2 = fopen(tmp_cr2, "wb");
        if (!cr2) { fclose(f); tmp_cr2[0] = 0; return SLN_IO; }
        if (copy_or_hash(f, e->record_offset + SLN_RECORD_HEADER + e->meta_len,
                         e->data_len, cr2, sha) != 0 ||
            memcmp(sha, e->sha_data, 32) != 0) {
            fclose(cr2);
            fclose(f);
            remove(tmp_cr2);
            return SLN_INVALID;
        }
        if (fflush(cr2) != 0 || fclose(cr2) != 0) {
            fclose(f);
            remove(tmp_cr2);
            return SLN_IO;
        }
        cr2 = NULL;
    }
    if (out_meta) {
        if (strlen(out_meta) + 6 >= sizeof tmp_meta) {
            fclose(f);
            if (tmp_cr2[0]) remove(tmp_cr2);
            return SLN_IO;
        }
        snprintf(tmp_meta, sizeof tmp_meta, "%s.part", out_meta);
        meta = fopen(tmp_meta, "wb");
        if (!meta) {
            fclose(f);
            if (tmp_cr2[0]) remove(tmp_cr2);
            tmp_meta[0] = 0;
            return SLN_IO;
        }
        if (copy_or_hash(f, e->record_offset + SLN_RECORD_HEADER,
                         e->meta_len, meta, sha) != 0 ||
            memcmp(sha, e->sha_meta, 32) != 0) {
            fclose(meta);
            fclose(f);
            remove(tmp_meta);
            if (tmp_cr2[0]) remove(tmp_cr2);
            return SLN_INVALID;
        }
        if (fflush(meta) != 0 || fclose(meta) != 0) {
            fclose(f);
            remove(tmp_meta);
            if (tmp_cr2[0]) remove(tmp_cr2);
            return SLN_IO;
        }
        meta = NULL;
    }
    fclose(f);

    if (out_cr2 && replace_file(tmp_cr2, out_cr2) != 0) {
        remove(tmp_cr2);
        if (tmp_meta[0]) remove(tmp_meta);
        return SLN_IO;
    }
    if (out_meta && replace_file(tmp_meta, out_meta) != 0) {
        remove(tmp_meta);
        if (out_cr2) remove(out_cr2);   /* roll back: no half-extracted pair */
        return SLN_IO;
    }
    rc = SLN_OK;
    return rc;
}

int sln_read_metadata(const char *path, uint32_t index, char *buf, size_t cap) {
    FILE *f;
    sln_header_t h;
    sln_index_t idx;
    uint64_t fsize, expected;
    uint32_t slot;
    const sln_entry_t *e;
    uint8_t *tmp;
    uint8_t sha[32];
    int rc = SLN_INVALID;

    if (!buf || cap == 0) return SLN_IO;
    f = fopen(path, "rb");
    if (!f) return SLN_IO;
    if (stream_size(f, &fsize) != 0 || read_header(f, &h) != 0) {
        fclose(f);
        return SLN_INVALID;
    }
    if (h.index_length > UINT64_MAX - SLN_TRAILER_SIZE ||
        h.index_offset > UINT64_MAX - SLN_TRAILER_SIZE - h.index_length) {
        fclose(f);
        return SLN_INVALID;
    }
    expected = h.index_offset + h.index_length + SLN_TRAILER_SIZE;
    if (expected != fsize) { fclose(f); return SLN_INVALID; }
    if (load_committed(f, &h, fsize, &idx) != 0) { fclose(f); return SLN_INVALID; }
    if (find_entry(&idx, index, &slot) != 0) { fclose(f); return SLN_INVALID; }
    e = &idx.entries[slot];
    if (e->meta_len + 1 > cap) { fclose(f); return SLN_RANGE; }
    tmp = (uint8_t *)malloc(e->meta_len);
    if (!tmp) { fclose(f); return SLN_IO; }
    if (read_at(f, e->record_offset + SLN_RECORD_HEADER, tmp, e->meta_len) != 0) {
        free(tmp);
        fclose(f);
        return SLN_INVALID;
    }
    sha_calc(tmp, e->meta_len, sha);
    if (memcmp(sha, e->sha_meta, 32) != 0) {
        free(tmp);
        fclose(f);
        return SLN_INVALID;
    }
    memcpy(buf, tmp, e->meta_len);
    buf[e->meta_len] = 0;
    free(tmp);
    fclose(f);
    rc = SLN_OK;
    return rc;
}

int sln_recover(const char *path, const char *out_path) {
    FILE *f;
    sln_header_t h;
    sln_index_t idx;
    uint64_t fsize;
    sln_writer_t w;
    uint32_t i;
    uint8_t *meta = NULL;
    int rc = SLN_INVALID;
    int opened = 0;

    if (same_file(path, out_path)) return SLN_IO;
    f = fopen(path, "rb");
    if (!f) return SLN_IO;
    if (stream_size(f, &fsize) != 0 || read_header(f, &h) != 0) { fclose(f); return SLN_INVALID; }
    rc = scan_records(f, fsize, &idx);
    if (rc != SLN_INCOMPLETE || idx.recoverable < SLN_MIN_EXPOSURES) {
        fclose(f);
        return SLN_INVALID;
    }

    meta = (uint8_t *)malloc(SLN_MAX_META_BYTES);
    if (!meta) { fclose(f); return SLN_IO; }

    rc = sln_write_begin(&w, out_path);
    if (rc != SLN_OK) { free(meta); fclose(f); return rc; }
    opened = 1;

    for (i = 0; i < idx.recoverable; i++) {
        const sln_entry_t *e = &idx.entries[i];
        uint8_t sha[32];
        if (e->meta_len > SLN_MAX_META_BYTES ||
            read_at(f, e->record_offset + SLN_RECORD_HEADER, meta, e->meta_len) != 0) {
            rc = SLN_INVALID;
            break;
        }
        sha_calc(meta, e->meta_len, sha);
        if (memcmp(sha, e->sha_meta, 32) != 0) { rc = SLN_INVALID; break; }
        rc = write_record_stream(&w, i, meta, e->meta_len, e->sha_meta,
                                 f, e->record_offset + SLN_RECORD_HEADER + e->meta_len,
                                 e->data_len, e->sha_data);
        if (rc != SLN_OK) break;
    }
    free(meta);
    fclose(f);

    if (rc == SLN_OK) rc = sln_write_finalize(&w);
    if (rc != SLN_OK) {
        if (opened) sln_write_abort(&w);
        return rc;
    }
    return SLN_OK;
}
