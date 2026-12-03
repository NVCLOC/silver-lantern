/* test_sln.c — .SLN container suite: byte-exact round trips, boundaries,
 * malformed inputs, interrupted writes, indexed extraction, bounded memory.
 * [HOST]. GPLv2. Part of Silver Lantern.
 *
 * Genuine fixtures: set SL_TEST_CR2_DIR to a directory containing the EOS 30D
 * CR2 files (IMG_8676, IMG_9013, IMG_9955, IMG_9963). Without it the suite
 * still exercises the format with synthetic CR2-signature files.
 */
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "sln_format.h"
#include "sha256.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks, fails;

#define CHECK(cond, msg) do { \
    checks++; \
    if (!(cond)) { fails++; printf("FAIL  %s  (line %d)\n", msg, __LINE__); } \
} while (0)

static char tmpdir[512];

static void path_join(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s/%s", tmpdir, name);
}

static int path_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static int files_equal(const char *a, const char *b) {
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    unsigned char ba[65536], bb[65536];
    int ok = 1;
    if (!fa || !fb) { if (fa) fclose(fa); if (fb) fclose(fb); return 0; }
    for (;;) {
        size_t na = fread(ba, 1, sizeof ba, fa);
        size_t nb = fread(bb, 1, sizeof bb, fb);
        if (na != nb || memcmp(ba, bb, na) != 0) { ok = 0; break; }
        if (na == 0) break;
    }
    fclose(fa);
    fclose(fb);
    return ok;
}

static int copy_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb"), *out = fopen(dst, "wb");
    unsigned char buf[65536];
    size_t n;
    if (!in) return -1;
    if (!out) { fclose(in); return -1; }
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { fclose(in); fclose(out); return -1; }
    }
    if (ferror(in)) { fclose(in); fclose(out); return -1; }
    fclose(in);
    return fclose(out) == 0 ? 0 : -1;
}

static int flip_byte(const char *path, uint64_t off) {
    FILE *f = fopen(path, "r+b");
    unsigned char b;
    if (!f) return -1;
    if (fseeko(f, (off_t)off, SEEK_SET) != 0 || fread(&b, 1, 1, f) != 1) {
        fclose(f);
        return -1;
    }
    b ^= 0xff;
    if (fseeko(f, (off_t)off, SEEK_SET) != 0 || fwrite(&b, 1, 1, f) != 1) {
        fclose(f);
        return -1;
    }
    return fclose(f) == 0 ? 0 : -1;
}

static int append_byte(const char *path) {
    FILE *f = fopen(path, "ab");
    if (!f) return -1;
    if (fputc(0x5a, f) == EOF) { fclose(f); return -1; }
    return fclose(f) == 0 ? 0 : -1;
}

static int make_cr2(const char *path, size_t size, unsigned seed) {
    FILE *f = fopen(path, "wb");
    unsigned char buf[512];
    size_t i, left = size;
    if (!f) return -1;
    for (i = 0; i < sizeof buf; i++)
        buf[i] = (unsigned char)((i * 31u + seed * 17u) & 0xffu);
    if (size >= 16) {
        buf[0] = 'I'; buf[1] = 'I'; buf[2] = 0x2a; buf[3] = 0x00;
        buf[4] = buf[5] = buf[6] = buf[7] = 0xff; /* out-of-range IFD0 */
        buf[8] = 'C'; buf[9] = 'R';
        for (i = 10; i < 16; i++) buf[i] = 0;
    }
    while (left > 0) {
        size_t n = left > sizeof buf ? sizeof buf : left;
        if (fwrite(buf, 1, n, f) != n) { fclose(f); return -1; }
        left -= n;
    }
    return fclose(f) == 0 ? 0 : -1;
}

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const unsigned char *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static int header_fields(const char *path, uint32_t *flags, uint64_t *ioff,
                         uint64_t *ilen, uint64_t *count, uint64_t *fsize) {
    unsigned char b[64];
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fread(b, 1, 64, f) != 64) { fclose(f); return -1; }
    if (fseeko(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    *fsize = (uint64_t)ftello(f);
    fclose(f);
    *flags = rd32(b + 12);
    *ioff = rd64(b + 16);
    *ilen = rd64(b + 24);
    *count = rd32(b + 32);
    return 0;
}

static int sha_of(const char *path, unsigned char out[32]) {
    return sln_sha256_file(path, out, NULL);
}

static int entry_of(const char *path, uint32_t index, sln_entry_t *out) {
    sln_index_t idx;
    uint32_t i;
    if (sln_validate(path, &idx) != SLN_OK) return -1;
    for (i = 0; i < idx.count; i++)
        if (idx.entries[i].index == index) { *out = idx.entries[i]; return 0; }
    return -1;
}

static long peak_rss_kb(void) {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) return (long)ru.ru_maxrss; /* Linux: KiB */
    return -1;
}

/* ---------------------------------------------------------------- sha */

static void hash_hex(const void *data, size_t n, char out[65]) {
    static const char d[] = "0123456789abcdef";
    sln_sha256_t c;
    unsigned char h[32];
    int i;
    sln_sha256_init(&c);
    sln_sha256_update(&c, data, n);
    sln_sha256_final(&c, h);
    for (i = 0; i < 32; i++) {
        out[i * 2] = d[h[i] >> 4];
        out[i * 2 + 1] = d[h[i] & 15];
    }
    out[64] = 0;
}

static void test_sha(void) {
    char hex[65];
    char *big = (char *)malloc(1000000);

    hash_hex("", 0, hex);
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0,
          "SHA-256 empty vector");
    hash_hex("abc", 3, hex);
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
          "SHA-256 abc vector");
    CHECK(big != NULL, "allocate 1M hash buffer");
    if (big) {
        memset(big, 'a', 1000000);
        hash_hex(big, 1000000, hex);
        CHECK(strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") == 0,
              "SHA-256 million-a vector");
        free(big);
    }
}

/* ---------------------------------------------------------------- bounds */

static void test_bounds(void) {
    char files[65][1024];
    char out[1024];
    unsigned i;
    sln_writer_t w;
    sln_index_t idx;

    for (i = 0; i < 65; i++) {
        char name[64];
        snprintf(name, sizeof name, "syn_%02u.CR2", i);
        path_join(files[i], sizeof files[i], name);
        CHECK(make_cr2(files[i], 512 + (size_t)i * 37, i) == 0, "create synthetic CR2");
    }
    CHECK(sln_is_cr2_file(files[0]), "synthetic file carries CR2 signature");

    /* 1 exposure: finalize rejects, output removed. */
    path_join(out, sizeof out, "one.sln");
    CHECK(sln_write_begin(&w, out) == SLN_OK, "begin 1-exposure container");
    CHECK(sln_write_add(&w, files[0]) == SLN_OK, "add first exposure");
    CHECK(sln_write_finalize(&w) == SLN_RANGE, "1 exposure is below the minimum");
    CHECK(!path_exists(out), "rejected 1-exposure container is removed");

    /* 2 exposures: minimum accepted, byte-exact round trip. */
    path_join(out, sizeof out, "two.sln");
    CHECK(sln_write_begin(&w, out) == SLN_OK, "begin 2-exposure container");
    CHECK(sln_write_add(&w, files[0]) == SLN_OK, "add exp 0");
    CHECK(sln_write_add(&w, files[1]) == SLN_OK, "add exp 1");
    CHECK(sln_write_finalize(&w) == SLN_OK, "2 exposures accepted");
    CHECK(sln_validate(out, &idx) == SLN_OK && idx.count == 2, "2-exposure container validates");
    {
        char ex[1024];
        path_join(ex, sizeof ex, "two_0.cr2");
        CHECK(sln_extract(out, 0, ex, NULL) == SLN_OK, "extract exp 0 from 2");
        CHECK(files_equal(ex, files[0]), "exp 0 byte-exact");
        path_join(ex, sizeof ex, "two_1.cr2");
        CHECK(sln_extract(out, 1, ex, NULL) == SLN_OK, "extract exp 1 from 2");
        CHECK(files_equal(ex, files[1]), "exp 1 byte-exact");
    }

    /* 64 exposures: maximum accepted. */
    path_join(out, sizeof out, "sixtyfour.sln");
    CHECK(sln_write_begin(&w, out) == SLN_OK, "begin 64-exposure container");
    for (i = 0; i < 64; i++) CHECK(sln_write_add(&w, files[i]) == SLN_OK, "add one of 64");
    CHECK(sln_write_finalize(&w) == SLN_OK, "64 exposures accepted");
    CHECK(sln_validate(out, &idx) == SLN_OK && idx.count == 64, "64-exposure container validates");
    {
        char ex[1024];
        path_join(ex, sizeof ex, "sf_63.cr2");
        CHECK(sln_extract(out, 63, ex, NULL) == SLN_OK, "extract exp 63");
        CHECK(files_equal(ex, files[63]), "exp 63 byte-exact");
    }

    /* 65 exposures: rejected at add, output removed by abort. */
    path_join(out, sizeof out, "sixtyfive.sln");
    CHECK(sln_write_begin(&w, out) == SLN_OK, "begin over-limit container");
    for (i = 0; i < 64; i++) CHECK(sln_write_add(&w, files[i]) == SLN_OK, "add 64 of 65");
    CHECK(sln_write_add(&w, files[64]) == SLN_RANGE, "65th exposure is rejected");
    sln_write_abort(&w);
    CHECK(!path_exists(out), "aborted over-limit container is removed");

    /* A non-CR2 file is refused before it enters a container. */
    path_join(out, sizeof out, "not_cr2.bin");
    {
        FILE *f = fopen(out, "wb");
        CHECK(f != NULL, "create non-CR2 file");
        if (f) { fputs("this is not a raw file\n", f); fclose(f); }
    }
    CHECK(!sln_is_cr2_file(out), "text file is not CR2");
    {
        char arc[1024];
        path_join(arc, sizeof arc, "reject.sln");
        CHECK(sln_write_begin(&w, arc) == SLN_OK, "begin rejecting pack");
        CHECK(sln_write_add(&w, out) == SLN_INVALID, "non-CR2 add is refused");
        sln_write_abort(&w);
    }
}

/* ---------------------------------------------------------------- real */

static int real_files(char paths[4][1024]) {
    static const char *names[4] = {
        "IMG_8676.CR2", "IMG_9013.CR2", "IMG_9955.CR2", "IMG_9963.CR2"
    };
    const char *dir = getenv("SL_TEST_CR2_DIR");
    int n = 0, i;
    if (!dir) return 0;
    for (i = 0; i < 4; i++) {
        snprintf(paths[n], sizeof paths[n], "%s/%s", dir, names[i]);
        if (path_exists(paths[n])) n++;
    }
    return n;
}

static void test_real(char paths[4][1024], int n) {
    char arc[1024], ex[1024], meta[1024];
    char *text = (char *)malloc(SLN_MAX_META_BYTES);
    int i;
    sln_index_t idx;
    long rss;

    if (n < 2) {
        printf("SKIP  genuine CR2 round trip (set SL_TEST_CR2_DIR; found %d)\n", n);
        free(text);
        return;
    }
    CHECK(text != NULL, "allocate metadata buffer");

    path_join(arc, sizeof arc, "real.sln");
    {
        sln_writer_t w;
        CHECK(sln_write_begin(&w, arc) == SLN_OK, "begin real pack");
        for (i = 0; i < n; i++)
            CHECK(sln_write_add(&w, paths[i]) == SLN_OK, "pack genuine CR2");
        CHECK(sln_write_finalize(&w) == SLN_OK, "finalize real pack");
    }

    CHECK(sln_validate(arc, &idx) == SLN_OK, "real container validates");
    CHECK(idx.count == (uint32_t)n, "real container exposure count");

    for (i = 0; i < n; i++) {
        unsigned char h1[32], h2[32];
        char msg[128];
        snprintf(ex, sizeof ex, "%s/real_%d.cr2", tmpdir, i);
        snprintf(meta, sizeof meta, "%s/real_%d.meta.txt", tmpdir, i);
        CHECK(sln_extract(arc, (uint32_t)i, ex, meta) == SLN_OK, "extract genuine CR2");
        CHECK(files_equal(ex, paths[i]), "genuine CR2 round trip is byte-exact");
        CHECK(sha_of(ex, h1) == 0 && sha_of(paths[i], h2) == 0 &&
              memcmp(h1, h2, 32) == 0, "genuine CR2 SHA-256 matches");
        if (text && sln_read_metadata(arc, (uint32_t)i, text, SLN_MAX_META_BYTES) == SLN_OK) {
            CHECK(strstr(text, "model=Canon EOS 30D\n") != NULL, "capture metadata: model");
            CHECK(strstr(text, "width=1798\n") != NULL, "capture metadata: width");
            CHECK(strstr(text, "height=2360\n") != NULL, "capture metadata: height");
            CHECK(strstr(text, "parsed=1\n") != NULL, "capture metadata: parser flag");
            snprintf(msg, sizeof msg, "capture metadata: file name for exposure %d", i);
            CHECK(strstr(text, "original_name=") != NULL, msg);
        } else {
            CHECK(0, "read capture metadata");
        }
    }

    /* Incremental write: the file is a valid partial container after every add,
     * and only finalize commits the index. */
    {
        sln_writer_t w;
        uint32_t flags;
        uint64_t ioff, ilen, count, fsize;
        path_join(arc, sizeof arc, "incremental.sln");
        CHECK(sln_write_begin(&w, arc) == SLN_OK, "begin incremental pack");
        CHECK(sln_write_add(&w, paths[0]) == SLN_OK, "incremental add 0");
        CHECK(header_fields(arc, &flags, &ioff, &ilen, &count, &fsize) == 0, "read open header");
        CHECK(flags == 0, "open container is marked incomplete");
        CHECK(fsize == SLN_HEADER_SIZE + SLN_RECORD_HEADER + w.entries[0].meta_len +
                      w.entries[0].data_len, "first record is on disk before finalize");
        CHECK(sln_write_add(&w, paths[1]) == SLN_OK, "incremental add 1");
        CHECK(header_fields(arc, &flags, &ioff, &ilen, &count, &fsize) == 0, "read open header 2");
        CHECK(flags == 0 && count == 0, "count/index stay uncommitted while open");
        CHECK(sln_write_finalize(&w) == SLN_OK, "finalize incremental pack");
        CHECK(header_fields(arc, &flags, &ioff, &ilen, &count, &fsize) == 0, "read committed header");
        CHECK(flags == 1 && count == 2, "finalize commits flag and count");
        CHECK(sln_validate(arc, &idx) == SLN_OK && idx.count == 2, "incremental result validates");
    }

    rss = peak_rss_kb();
    printf("peak RSS after genuine packing/extraction: %ld KiB\n", rss);
#if defined(__SANITIZE_ADDRESS__)
    printf("sanitizer build: absolute RSS bound not asserted (ASan overhead)\n");
#else
    CHECK(rss > 0 && rss < 24 * 1024, "resident memory stays bounded (<24 MiB)");
#endif
    free(text);
}

/* ---------------------------------------------------------------- malformed */

static void test_malformed(void) {
    char base[1024], casef[1024], orig[4][1024], ex[1024];
    sln_entry_t e0, e1, e2, e3;
    sln_index_t idx;
    uint32_t flags;
    uint64_t ioff, ilen, count, fsize;
    int i;
    char name[64];

    for (i = 0; i < 4; i++) {
        snprintf(name, sizeof name, "mal_%d.CR2", i);
        path_join(orig[i], sizeof orig[i], name);
        CHECK(make_cr2(orig[i], 1000 + (size_t)i * 1000 + (size_t)i, (unsigned)i + 9) == 0,
              "create malformed-test source");
    }
    path_join(base, sizeof base, "base.sln");
    {
        sln_writer_t w;
        CHECK(sln_write_begin(&w, base) == SLN_OK, "begin base container");
        for (i = 0; i < 4; i++) CHECK(sln_write_add(&w, orig[i]) == SLN_OK, "add base exposure");
        CHECK(sln_write_finalize(&w) == SLN_OK, "finalize base container");
    }
    CHECK(sln_validate(base, &idx) == SLN_OK && idx.count == 4, "base validates");
    CHECK(entry_of(base, 0, &e0) == 0 && entry_of(base, 1, &e1) == 0 &&
          entry_of(base, 2, &e2) == 0 && entry_of(base, 3, &e3) == 0, "base entries");
    CHECK(header_fields(base, &flags, &ioff, &ilen, &count, &fsize) == 0, "base header");

    /* Complete container, one corrupted field at a time: INVALID, not a torn write. */
#define MUTATE_CASE(tag, action, expect) do { \
        path_join(casef, sizeof casef, tag); \
        CHECK(copy_file(base, casef) == 0, "copy base for " tag); \
        action; \
        CHECK(sln_validate(casef, &idx) == (expect), tag " is rejected"); \
    } while (0)

    MUTATE_CASE("bad_payload.sln", flip_byte(casef, e0.record_offset + SLN_RECORD_HEADER +
                e0.meta_len + 17), SLN_INVALID);
    MUTATE_CASE("bad_meta.sln", flip_byte(casef, e1.record_offset + SLN_RECORD_HEADER + 3),
                SLN_INVALID);
    MUTATE_CASE("bad_index_sha.sln", flip_byte(casef, ioff + ilen - 1), SLN_INVALID);
    MUTATE_CASE("bad_trailer.sln", flip_byte(casef, fsize - SLN_TRAILER_SIZE), SLN_INVALID);
    MUTATE_CASE("bad_rec_magic.sln", flip_byte(casef, e2.record_offset), SLN_INVALID);
    MUTATE_CASE("bad_rec_crc.sln", flip_byte(casef, e2.record_offset + 104), SLN_INVALID);
    MUTATE_CASE("bad_header_magic.sln", flip_byte(casef, 0), SLN_INVALID);
    MUTATE_CASE("bad_header_count.sln", flip_byte(casef, 32), SLN_INVALID);
    MUTATE_CASE("trailing_garbage.sln", append_byte(casef), SLN_INVALID);

    path_join(casef, sizeof casef, "empty.sln");
    {
        FILE *f = fopen(casef, "wb");
        CHECK(f != NULL, "create empty file");
        if (f) fclose(f);
    }
    CHECK(sln_validate(casef, &idx) == SLN_INVALID, "empty file is invalid");

    path_join(casef, sizeof casef, "text.sln");
    {
        FILE *f = fopen(casef, "wb");
        CHECK(f != NULL, "create text file");
        if (f) { fputs("SLNEGv1 but not really\n", f); fclose(f); }
    }
    CHECK(sln_validate(casef, &idx) == SLN_INVALID, "text file is invalid");

    path_join(casef, sizeof casef, "short_header.sln");
    CHECK(copy_file(base, casef) == 0, "copy for short header");
    CHECK(truncate(casef, 32) == 0, "truncate into the header");
    CHECK(sln_validate(casef, &idx) == SLN_INVALID, "truncated header is invalid");

    /* Indexed extraction is independent of other exposures' payloads. */
    path_join(casef, sizeof casef, "indexed.sln");
    CHECK(copy_file(base, casef) == 0, "copy for indexed extraction");
    CHECK(flip_byte(casef, e0.record_offset + SLN_RECORD_HEADER + e0.meta_len + 5) == 0,
          "corrupt exposure 0 payload");
    CHECK(sln_validate(casef, &idx) == SLN_INVALID, "container with bad payload is invalid");
    path_join(ex, sizeof ex, "indexed_3.cr2");
    CHECK(sln_extract(casef, 3, ex, NULL) == SLN_OK, "indexed extraction of healthy exposure 3");
    CHECK(files_equal(ex, orig[3]), "exposure 3 remains byte-exact");
    path_join(ex, sizeof ex, "indexed_0.cr2");
    CHECK(sln_extract(casef, 0, ex, NULL) == SLN_INVALID, "extraction of corrupt exposure fails");

    /* Bad index digest: extraction must not fall through to the payload. */
    path_join(casef, sizeof casef, "bad_index2.sln");
    CHECK(copy_file(base, casef) == 0, "copy for bad index extraction");
    CHECK(flip_byte(casef, ioff + ilen - 10) == 0, "corrupt index digest");
    CHECK(sln_extract(casef, 1, ex, NULL) == SLN_INVALID, "extraction with bad index fails");
}

/* ---------------------------------------------------------------- interrupted */

static void test_interrupted(void) {
    char base[1024], casef[1024], out[1024], orig[4][1024], ex[1024];
    sln_entry_t e0, e1, e2, e3;
    sln_index_t idx;
    uint64_t ioff, ilen, fsize;
    uint32_t flags;
    uint64_t count;
    int i;
    char name[64];

    for (i = 0; i < 4; i++) {
        snprintf(name, sizeof name, "int_%d.CR2", i);
        path_join(orig[i], sizeof orig[i], name);
        CHECK(make_cr2(orig[i], 2000 + (size_t)i * 1111, (unsigned)i + 40) == 0,
              "create interrupted-test source");
    }
    path_join(base, sizeof base, "int_base.sln");
    {
        sln_writer_t w;
        CHECK(sln_write_begin(&w, base) == SLN_OK, "begin interrupted base");
        for (i = 0; i < 4; i++) CHECK(sln_write_add(&w, orig[i]) == SLN_OK, "add interrupted source");
        CHECK(sln_write_finalize(&w) == SLN_OK, "finalize interrupted base");
    }
    CHECK(entry_of(base, 0, &e0) == 0 && entry_of(base, 1, &e1) == 0 &&
          entry_of(base, 2, &e2) == 0 && entry_of(base, 3, &e3) == 0, "interrupted entries");
    CHECK(header_fields(base, &flags, &ioff, &ilen, &count, &fsize) == 0, "interrupted header");

    /* Torn write after two whole exposures. */
    path_join(casef, sizeof casef, "torn_two.sln");
    CHECK(copy_file(base, casef) == 0 && truncate(casef, (off_t)e2.record_offset) == 0,
          "truncate after two records");
    CHECK(sln_validate(casef, &idx) == SLN_INCOMPLETE, "torn file is incomplete");
    CHECK(idx.recoverable == 2 && idx.corrupt == 0, "two records recoverable");
    path_join(ex, sizeof ex, "torn_direct.cr2");
    CHECK(sln_extract(casef, 0, ex, NULL) == SLN_INVALID, "direct extract refuses incomplete file");

    path_join(out, sizeof out, "torn_two_fixed.sln");
    CHECK(sln_recover(casef, out) == SLN_OK, "recover torn file");
    CHECK(sln_validate(out, &idx) == SLN_OK && idx.count == 2, "recovered file is complete");
    path_join(ex, sizeof ex, "torn_two_0.cr2");
    CHECK(sln_extract(out, 0, ex, NULL) == SLN_OK && files_equal(ex, orig[0]),
          "recovered exposure 0 byte-exact");
    path_join(ex, sizeof ex, "torn_two_1.cr2");
    CHECK(sln_extract(out, 1, ex, NULL) == SLN_OK && files_equal(ex, orig[1]),
          "recovered exposure 1 byte-exact");

    /* Torn in the middle of exposure 1's payload: only one whole exposure. */
    path_join(casef, sizeof casef, "torn_mid.sln");
    CHECK(copy_file(base, casef) == 0, "copy for mid-payload tear");
    CHECK(truncate(casef, (off_t)(e1.record_offset + SLN_RECORD_HEADER + e1.meta_len +
                                 e1.data_len / 2)) == 0, "truncate mid payload");
    CHECK(sln_validate(casef, &idx) == SLN_INCOMPLETE, "mid-payload tear is incomplete");
    CHECK(idx.recoverable == 1, "only exposure 0 survives a mid-payload tear");
    path_join(out, sizeof out, "torn_mid_fixed.sln");
    CHECK(sln_recover(casef, out) == SLN_INVALID, "recover needs at least two exposures");
    CHECK(!path_exists(out), "failed recovery leaves no output");

    /* Torn inside the first record header: nothing recoverable. */
    path_join(casef, sizeof casef, "torn_zero.sln");
    CHECK(copy_file(base, casef) == 0 && truncate(casef, SLN_HEADER_SIZE + 50) == 0,
          "truncate inside first record header");
    CHECK(sln_validate(casef, &idx) == SLN_INCOMPLETE, "header-only tear is incomplete");
    CHECK(idx.recoverable == 0, "no exposure recoverable from a first-record tear");
    path_join(out, sizeof out, "torn_zero_fixed.sln");
    CHECK(sln_recover(casef, out) == SLN_INVALID, "recover of empty prefix fails");
    CHECK(!path_exists(out), "empty-prefix recovery leaves no output");

    /* Missing only the last byte of the trailer. */
    path_join(casef, sizeof casef, "torn_tail.sln");
    CHECK(copy_file(base, casef) == 0 && truncate(casef, (off_t)(fsize - 1)) == 0,
          "truncate one trailer byte");
    CHECK(sln_validate(casef, &idx) == SLN_INCOMPLETE, "trailer tear is incomplete");
    CHECK(idx.recoverable == 4, "all exposures recoverable from trailer tear");
    path_join(out, sizeof out, "torn_tail_fixed.sln");
    CHECK(sln_recover(casef, out) == SLN_OK, "recover trailer tear");
    CHECK(sln_validate(out, &idx) == SLN_OK && idx.count == 4, "trailer recovery is complete");
    path_join(ex, sizeof ex, "tail_3.cr2");
    CHECK(sln_extract(out, 3, ex, NULL) == SLN_OK && files_equal(ex, orig[3]),
          "trailer recovery preserves exposure 3");

    /* Corrupt middle record inside a torn file: skip it and recover the rest. */
    path_join(casef, sizeof casef, "torn_skip.sln");
    CHECK(copy_file(base, casef) == 0, "copy for skipped-record recovery");
    CHECK(flip_byte(casef, e1.record_offset + SLN_RECORD_HEADER + e1.meta_len + 9) == 0,
          "corrupt exposure 1 payload");
    CHECK(truncate(casef, (off_t)e3.record_offset) == 0, "truncate before exposure 3");
    CHECK(sln_validate(casef, &idx) == SLN_INCOMPLETE, "corrupt-prefix file is incomplete");
    CHECK(idx.recoverable == 2 && idx.corrupt == 1, "corrupt middle record is counted, not used");
    path_join(out, sizeof out, "torn_skip_fixed.sln");
    CHECK(sln_recover(casef, out) == SLN_OK, "recover around corrupt record");
    CHECK(sln_validate(out, &idx) == SLN_OK && idx.count == 2, "skipped recovery has two exposures");
    path_join(ex, sizeof ex, "skip_0.cr2");
    CHECK(sln_extract(out, 0, ex, NULL) == SLN_OK && files_equal(ex, orig[0]),
          "skipped recovery: exposure 0 byte-exact");
    path_join(ex, sizeof ex, "skip_1.cr2");
    CHECK(sln_extract(out, 1, ex, NULL) == SLN_OK && files_equal(ex, orig[2]),
          "skipped recovery renumbers exposure 2 into slot 1");

    /* Refuse to rewrite the source over itself. */
    CHECK(sln_recover(casef, casef) == SLN_IO, "recover refuses to overwrite its source");
}

/* ---------------------------------------------------------------- cli */

static int run(const char *cmd) {
    int rc = system(cmd);
    return rc == 0 ? 0 : -1;
}

static void test_cli(char paths[4][1024], int n) {
    char cmd[8192], arc[1024], dir[1024], out[1024];
    int i;
    sln_index_t idx;

    if (n < 2) return;
    path_join(arc, sizeof arc, "cli.sln");
    snprintf(cmd, sizeof cmd, "./sln pack '%s' '%s' '%s'", arc, paths[0], paths[1]);
    CHECK(run(cmd) == 0, "CLI pack");
    snprintf(cmd, sizeof cmd, "./sln validate '%s'", arc);
    CHECK(run(cmd) == 0, "CLI validate complete");
    CHECK(sln_validate(arc, &idx) == SLN_OK && idx.count == 2, "CLI archive validates via API");

    path_join(dir, sizeof dir, "cli_out");
    snprintf(cmd, sizeof cmd, "./sln unpack '%s' '%s'", arc, dir);
    CHECK(run(cmd) == 0, "CLI unpack");
    for (i = 0; i < 2; i++) {
        const char *base = strrchr(paths[i], '/');
        char extracted[5200];
        base = base ? base + 1 : paths[i];
        snprintf(extracted, sizeof extracted, "%s/%s", dir, base);
        CHECK(path_exists(extracted), "CLI unpack wrote the original name");
        CHECK(files_equal(extracted, paths[i]), "CLI unpack is byte-exact");
        snprintf(cmd, sizeof cmd, "%s.meta.txt", extracted);
        CHECK(path_exists(cmd), "CLI unpack wrote the metadata sidecar");
    }

    path_join(out, sizeof out, "cli_one.cr2");
    snprintf(cmd, sizeof cmd, "./sln extract '%s' 1 '%s'", arc, out);
    CHECK(run(cmd) == 0, "CLI indexed extract");
    CHECK(files_equal(out, paths[1]), "CLI indexed extract is byte-exact");

    snprintf(cmd, sizeof cmd, "./sln validate '%s'", arc);
    CHECK(run(cmd) == 0, "CLI validate passes again");
}

/* Reuse the malformed base for the CLI failure path. */
static void test_cli_negative(void) {
    char cmd[2048], bad[1024], base[1024];
    path_join(base, sizeof base, "base.sln");
    if (!path_exists(base)) return;
    path_join(bad, sizeof bad, "cli_bad.sln");
    CHECK(copy_file(base, bad) == 0, "copy for CLI negative");
    CHECK(flip_byte(bad, 0) == 0, "corrupt CLI archive");
    snprintf(cmd, sizeof cmd, "./sln validate '%s'", bad);
    CHECK(run(cmd) != 0, "CLI validate rejects a corrupted archive");
    snprintf(cmd, sizeof cmd, "./sln unpack '%s' '%s'", bad, tmpdir);
    CHECK(run(cmd) != 0, "CLI unpack rejects a corrupted archive");
}

int main(void) {
    char real[4][1024];
    char gave[4][1024];
    int n, i;
    long rss;

    snprintf(tmpdir, sizeof tmpdir, "/tmp/sln-%ld-XXXXXX", (long)getpid());
    if (!mkdtemp(tmpdir)) {
        fprintf(stderr, "test_sln: cannot create temp dir\n");
        return 1;
    }

    printf("temp: %s\n", tmpdir);
    test_sha();
    test_bounds();

    n = real_files(real);
    /* Keep the first n fixture paths contiguous for the remaining tests. */
    for (i = 0; i < n; i++) memcpy(gave[i], real[i], sizeof gave[i]);
    test_real(gave, n);
    test_malformed();
    test_interrupted();
    test_cli(gave, n);
    test_cli_negative();

    rss = peak_rss_kb();
    printf("peak RSS: %ld KiB\n", rss);
#if defined(__SANITIZE_ADDRESS__)
    printf("sanitizer build: absolute RSS bound not asserted (ASan overhead)\n");
#else
    CHECK(rss > 0 && rss < 32 * 1024, "total suite peak RSS stays bounded (<32 MiB)");
#endif

    printf("\n== %d passed, %d failed ==\n", checks - fails, fails);
    return fails ? 1 : 0;
}
