/* test_cf.c -- offline tests for the CF file adapter and the runtime over it.
 *
 * The SUT is the real code: sl_fio.c (Platform Contract file calls over the evidenced
 * Canon FIO shape), sl_30d.c (the 30D adapter), the emulated card (sl_cf_emu.c), the real
 * runtime, GUI, config, profile and RAW decoder.  Only the card and the 30D services are
 * emulated.  Passing is [HOST] evidence and says nothing about the camera.
 *
 * Covered: service validation and lifecycle, path scope (an SL name can never reach a
 * Canon card file), handle ownership (close, double close, leak refusal), short and
 * bounded reads/writes, read_at position preservation and 32-bit offsets, error mapping
 * (missing file, full card, media I/O, card removal), capability reporting with and
 * without a mounted filesystem, configuration persistence through the dual slots,
 * develop jobs, and the genuine CR2 decoder over the card (SL_TEST_CR2).
 *
 * usage: test_cf    (host; no arguments)
 *        SL_TEST_CR2=<30D .CR2> adds the RAW-over-CF test (the file stays outside Git)
 * GPLv2. Part of Silver Lantern.
 */
#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_cf_emu.h"
#include "sl_runtime.h"
#include "sl_cr2src.h"
#include "config.h"
#include "raw_dev.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PROFILE_DIR
#define PROFILE_DIR "../engine/profiles"
#endif

static int g_pass, g_fail;
static sl_cf_emu_t cf;
static sl_30d_emu_t emu;          /* holds the 38 KB LCD and the 64 KB reserve */
static sl_30d_t ad;
static sl_platform_t pf;
static sl_runtime_t rt;
static sl_fio_t fio;

static uint8_t iobuf[8192];
static uint8_t hdr[SL_CR2SRC_HEADER];

#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static sl_30d_services_t services(void) {
    sl_30d_services_t svc = sl_30d_emu_services(&emu);
    svc.fio = sl_cf_emu_services(&cf);
    return svc;
}
/* Format a fresh volume; the card image does not survive this call. */
static void card_new(uint32_t blocks) {
    if (cf.data) sl_cf_emu_free(&cf);
    if (sl_cf_emu_init(&cf, blocks) != SL_OK) {
        printf("card emulation init failed (%u blocks)\n", blocks);
        exit(2);
    }
}

/* A 30D adapter over the emulated services and the current card image. */
static void mount(void) {
    sl_30d_services_t svc;
    sl_30d_emu_init(&emu);
    svc = services();
    memset(&ad, 0, sizeof(ad));
    if (sl_30d_init(&ad, &svc) != SL_OK) {
        printf("adapter init failed\n");
        exit(2);
    }
    pf = sl_30d_platform(&ad);
}

static void fio_setup(uint32_t blocks) {    sl_fio_services_t svc;
    card_new(blocks);
    svc = sl_cf_emu_services(&cf);
    memset(&fio, 0, sizeof(fio));
    if (sl_fio_init(&fio, &svc) != SL_OK) {
        printf("fio init failed\n");
        exit(2);
    }
}

static void fill(uint8_t *b, size_t n, unsigned seed) {
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)((i * 7u + seed) ^ (i >> 3));
}

static void load_profiles(void) {
    char host[512], path[64];
    for (int i = 0; sl_rt_profile_file(i); i++) {
        snprintf(host, sizeof(host), "%s/%s", PROFILE_DIR, sl_rt_profile_file(i));
        snprintf(path, sizeof(path), "A:/SL/%s", sl_rt_profile_file(i));
        CHECK(sl_cf_emu_load(&cf, path, host) == SL_OK);
    }
}

/* ---- the file adapter: initialisation, lifecycle, service validation ---- */

static void test_fio_lifecycle(void) {
    static const char *bad_roots[] = {
        "", "A:/SL", "SL/", "A:SL/", "A:/", "1:/SL/", "A:/SL/x",
        "A:/thisrootislongerthantheboundedmax/"
    };
    sl_fio_services_t svc, bad;
    sl_fio_t f;
    size_t n = 99;
    uint8_t b[8] = {0};

    card_new(64);
    svc = sl_cf_emu_services(&cf);
    memset(&f, 0, sizeof(f));

    CHECK(sl_fio_init(NULL, &svc) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_init(&f, NULL) == SL_ERR_INVALID_ARG);
    CHECK(!f.running);

    bad = svc; bad.root = NULL;    CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    bad = svc; bad.open = NULL;    CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    bad = svc; bad.create = NULL;  CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    bad = svc; bad.read = NULL;    CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    bad = svc; bad.write = NULL;   CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    bad = svc; bad.seek = NULL;    CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    bad = svc; bad.close = NULL;   CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    bad = svc; bad.size = NULL;    CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    bad = svc; bad.remove = NULL;  CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    for (size_t i = 0; i < sizeof(bad_roots) / sizeof(bad_roots[0]); i++) {
        bad = svc; bad.root = bad_roots[i];
        CHECK(sl_fio_init(&f, &bad) == SL_ERR_INVALID_ARG);
    }
    CHECK(!f.running);

    CHECK(sl_fio_init(&f, &svc) == SL_OK && f.running);
    CHECK(f.opens == 0 && f.creates == 0 && f.rejects == 0);
    CHECK(sl_fio_init(&f, &svc) == SL_ERR_BUSY && f.running);
    CHECK(sl_fio_file_open(&f, "A.TXT", SL_FILE_READ) == SL_ERR_NOT_FOUND);
    CHECK(f.opens == 1 && cf.opens == 1);
    CHECK(sl_fio_file_sync(&f, 0) == SL_ERR_UNSUPPORTED);    /* no sync in the interface */
    CHECK(sl_fio_file_read(&f, 0, b, sizeof(b), &n) == SL_ERR_INVALID_ARG && n == 0);

    CHECK(sl_fio_shutdown(&f) == SL_OK && !f.running);
    CHECK(sl_fio_shutdown(&f) == SL_OK);                     /* idempotent */
    CHECK(sl_fio_shutdown(NULL) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&f, "A.TXT", SL_FILE_READ) == SL_ERR_UNSUPPORTED);
    CHECK(sl_fio_file_exists(&f, "A.TXT") == SL_ERR_UNSUPPORTED);
    CHECK(sl_fio_file_remove(&f, "A.TXT") == SL_ERR_UNSUPPORTED);
    CHECK(sl_fio_file_read(&f, 0, b, sizeof(b), &n) == SL_ERR_UNSUPPORTED && n == 0);
    CHECK(sl_fio_file_write(&f, 0, b, sizeof(b), &n) == SL_ERR_UNSUPPORTED && n == 0);
    CHECK(sl_fio_file_read_at(&f, 0, 0, b, sizeof(b), &n) == SL_ERR_UNSUPPORTED && n == 0);
    CHECK(sl_fio_file_close(&f, 0) == SL_ERR_UNSUPPORTED);
    CHECK(sl_fio_files_live(&f) == 0);
}

/* ---- path scope: SL names map into A:/SL/ only ---- */

static void test_fio_scope(void) {
    static const uint8_t canon_root[] = { 0xFF, 0xD8, 'C', 'A', 'N', 'O', 'N', 0xFF, 0xD9 };
    static const uint8_t canon_dcim[] = { 'D', 'C', 'F', 'C', 'A', 'N', 'O', 'N' };
    static const uint8_t mine[] = { 'S', 'L', 'O', 'W', 'N', 'E', 'D' };
    char longname[SL_FIO_NAME_MAX + 1];
    sl_file_t fd;
    size_t n = 0;

    fio_setup(64);
    CHECK(sl_cf_emu_put(&cf, "A:/IMG_0001.JPG", canon_root, sizeof(canon_root)) == SL_OK);
    CHECK(sl_cf_emu_put(&cf, "A:/DCIM/100CANON/IMG_0002.JPG", canon_dcim, sizeof(canon_dcim)) == SL_OK);

    /* The same base name at the card root is NOT the SL file. */
    CHECK(sl_fio_file_exists(&fio, "IMG_0001.JPG") == SL_ERR_NOT_FOUND);
    CHECK(sl_fio_file_open(&fio, "IMG_0001.JPG", SL_FILE_READ) == SL_ERR_NOT_FOUND);

    /* Canon's directory syntax is refused before the service is called. */
    CHECK(sl_fio_file_open(&fio, "DCIM/100CANON/IMG_0002.JPG", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, "../DCIM/100CANON/IMG_0002.JPG", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, "A:/DCIM/100CANON/IMG_0002.JPG", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_exists(&fio, "DCIM/100CANON/IMG_0002.JPG") == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_remove(&fio, "DCIM/100CANON/IMG_0002.JPG") == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_remove(&fio, "A:/IMG_0001.JPG") == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, "", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, NULL, SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, ".", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, "..", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, "a:b", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, "a\\b", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, "a b", SL_FILE_READ) == SL_ERR_INVALID_ARG);
    memset(longname, 'A', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    CHECK(sl_fio_file_open(&fio, longname, SL_FILE_READ) == SL_ERR_INVALID_ARG);
    CHECK(cf.opens == 1 && cf.creates == 0);     /* only the "IMG_0001.JPG" open probe */
    CHECK(cf.removes == 0);

    /* The same name through SL really does write A:/SL/IMG_0001.JPG, not the Canon file. */
    fd = sl_fio_file_open(&fio, "IMG_0001.JPG", SL_FILE_WRITE);
    CHECK(fd >= 0 && sl_fio_file_write(&fio, fd, mine, sizeof(mine), &n) == SL_OK &&
          n == sizeof(mine));
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/IMG_0001.JPG") == (int64_t)sizeof(mine));
    CHECK(sl_cf_emu_get(&cf, "A:/IMG_0001.JPG", iobuf, sizeof(iobuf), &n) == SL_OK &&
          n == sizeof(canon_root) && memcmp(iobuf, canon_root, n) == 0);
    CHECK(sl_fio_file_exists(&fio, "IMG_0001.JPG") == SL_OK);
    CHECK(sl_fio_file_remove(&fio, "IMG_0001.JPG") == SL_OK);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/IMG_0001.JPG") == -1);
    CHECK(sl_cf_emu_size(&cf, "A:/IMG_0001.JPG") == (int64_t)sizeof(canon_root));

    CHECK(sl_fio_shutdown(&fio) == SL_OK);
}

/* ---- reads, writes, handles and bounds ---- */

static void test_fio_io(void) {
    static uint8_t data[10000], got[10000];
    sl_file_t fd, rd;
    size_t n = 0, total = 0, before;

    fio_setup(64);
    cf.max_io = 2 * SL_FIO_MAX_IO;    /* the card would answer larger calls: the adapter must not */
    fill(data, sizeof(data), 3);
    CHECK(sl_cf_emu_put(&cf, "A:/SL/BIG.BIN", data, sizeof(data)) == SL_OK);

    /* A big request is answered in bounded chunks; callers loop (v0.2 S6.4). */
    fd = sl_fio_file_open(&fio, "BIG.BIN", SL_FILE_READ);
    CHECK(fd >= 0);
    for (;;) {
        CHECK(sl_fio_file_read(&fio, fd, got + total, sizeof(got) - total, &n) == SL_OK);
        if (n == 0) break;
        CHECK(n <= SL_FIO_MAX_IO);
        total += n;
    }
    CHECK(total == sizeof(data) && memcmp(got, data, sizeof(data)) == 0);
    CHECK(cf.max_chunk == SL_FIO_MAX_IO && fio.max_chunk == SL_FIO_MAX_IO);
    CHECK(sl_fio_file_read(&fio, fd, got, sizeof(got), &n) == SL_OK && n == 0);   /* EOF */
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);

    /* read_at: exact bytes, bounded, and the sequential position is untouched. */
    rd = sl_fio_file_open(&fio, "BIG.BIN", SL_FILE_READ);
    CHECK(rd >= 0);
    CHECK(sl_fio_shutdown(&fio) == SL_ERR_BUSY && fio.running);   /* the handle is still owned */
    CHECK(sl_fio_file_read(&fio, rd, got, 10, &n) == SL_OK && n == 10 && memcmp(got, data, 10) == 0);
    CHECK(sl_fio_file_read_at(&fio, rd, 5000, got, 100, &n) == SL_OK && n == 100 &&
          memcmp(got, data + 5000, 100) == 0);
    CHECK(sl_fio_file_read_at(&fio, rd, 4090, got, 32, &n) == SL_OK && n == 32 &&
          memcmp(got, data + 4090, 32) == 0);            /* crosses a 512-byte block */
    CHECK(sl_fio_file_read(&fio, rd, got, 10, &n) == SL_OK && n == 10 &&
          memcmp(got, data + 10, 10) == 0);              /* still at offset 10 */
    CHECK(sl_fio_file_read_at(&fio, rd, sizeof(data), got, 16, &n) == SL_OK && n == 0);
    CHECK(sl_fio_file_read_at(&fio, rd, sizeof(data) + 100, got, 16, &n) == SL_OK && n == 0);
    CHECK(sl_fio_file_read_at(&fio, rd, 0x80000000u, got, 16, &n) == SL_ERR_INVALID_ARG && n == 0);
    before = cf.seeks;
    CHECK(sl_fio_file_read_at(&fio, rd, 0xFFFFFFFFFFFFFFFFull, got, 1, &n) == SL_ERR_INVALID_ARG);
    CHECK(cf.seeks == before);                           /* rejected before any service call */
    CHECK(sl_fio_file_read_at(&fio, rd, 0, got, sizeof(got), &n) == SL_OK &&
          n == SL_FIO_MAX_IO);
    CHECK(sl_fio_file_read_at(&fio, rd, 0, NULL, 16, &n) == SL_ERR_INVALID_ARG && n == 0);
    CHECK(sl_fio_file_read_at(&fio, rd, 0, got, 16, NULL) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_close(&fio, rd) == SL_OK);

    /* write: bounded, short writes legal, exact content on the card. */
    fd = sl_fio_file_open(&fio, "OUT.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    CHECK(sl_fio_file_write(&fio, fd, data, sizeof(data), &n) == SL_OK && n == SL_FIO_MAX_IO);
    total = n;
    while (total < sizeof(data)) {
        CHECK(sl_fio_file_write(&fio, fd, data + total, sizeof(data) - total, &n) == SL_OK);
        if (n == 0) break;
        total += n;
    }
    CHECK(total == sizeof(data));
    CHECK(sl_fio_file_write(&fio, fd, data, 0, &n) == SL_OK && n == 0);
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/OUT.BIN") == (int64_t)sizeof(data));
    CHECK(sl_cf_emu_get(&cf, "A:/SL/OUT.BIN", got, sizeof(got), &n) == SL_OK &&
          n == sizeof(data) && memcmp(got, data, n) == 0);

    /* create truncates an existing file (FIO_CreateFile = creat). */
    fd = sl_fio_file_open(&fio, "OUT.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    CHECK(sl_fio_file_write(&fio, fd, data, 16, &n) == SL_OK && n == 16);
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/OUT.BIN") == 16);

    /* modes: only read and write are evidenced/needed. */
    CHECK(sl_fio_file_open(&fio, "OUT.BIN", SL_FILE_APPEND) == SL_ERR_UNSUPPORTED);
    CHECK(sl_fio_file_open(&fio, "OUT.BIN", SL_FILE_RDWR) == SL_ERR_UNSUPPORTED);
    CHECK(sl_fio_file_open(&fio, "OUT.BIN", (SlFileMode)7) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_open(&fio, "NOPE.BIN", SL_FILE_READ) == SL_ERR_NOT_FOUND);

    /* handle ownership and direction: refused by the adapter, before the card is asked */
    rd = sl_fio_file_open(&fio, "OUT.BIN", SL_FILE_READ);
    fd = sl_fio_file_open(&fio, "TWO.BIN", SL_FILE_WRITE);
    CHECK(rd >= 0 && fd >= 0 && rd != fd);
    {
        unsigned long rej = fio.rejects, nreads = fio.reads, nwrites = fio.writes;
        CHECK(sl_fio_file_write(&fio, rd, data, 1, &n) == SL_ERR_INVALID_ARG && n == 0);
        CHECK(fio.rejects == rej + 1 && fio.writes == nwrites);
        CHECK(sl_fio_file_read(&fio, fd, got, 1, &n) == SL_ERR_INVALID_ARG && n == 0);
        CHECK(fio.rejects == rej + 2 && fio.reads == nreads);
    }
    CHECK(sl_fio_file_close(&fio, (sl_file_t)-1) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_close(&fio, (sl_file_t)99) == SL_ERR_INVALID_ARG);
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);
    CHECK(sl_fio_file_close(&fio, fd) == SL_ERR_INVALID_ARG);     /* never double close */
    CHECK(sl_fio_file_read(&fio, fd, got, 1, &n) == SL_ERR_INVALID_ARG && n == 0);

    /* the handle budget is a documented refusal, and closing really frees a slot */
    {
        sl_file_t held[SL_FIO_MAX_FILES], spare;
        int ok = 1;
        for (int i = 0; i < SL_FIO_MAX_FILES - 1; i++) {          /* rd is still live */
            held[i] = sl_fio_file_open(&fio, "OUT.BIN", SL_FILE_READ);
            ok &= held[i] >= 0;
        }
        CHECK(ok);
        CHECK(sl_fio_file_open(&fio, "OUT.BIN", SL_FILE_READ) == SL_ERR_BUSY);
        CHECK(sl_fio_file_close(&fio, held[0]) == SL_OK);
        spare = sl_fio_file_open(&fio, "OUT.BIN", SL_FILE_READ);
        CHECK(spare >= 0);
        CHECK(sl_fio_file_close(&fio, spare) == SL_OK);
        for (int i = 1; i < SL_FIO_MAX_FILES - 1; i++) CHECK(sl_fio_file_close(&fio, held[i]) == SL_OK);
    }
    CHECK(sl_fio_file_close(&fio, rd) == SL_OK);
    CHECK(sl_fio_files_live(&fio) == 0);

    CHECK(sl_fio_shutdown(&fio) == SL_OK);
}

/* ---- full card, media errors, card removal ---- */

static void test_fio_errors(void) {
    static uint8_t data[3000];
    sl_file_t fd;
    size_t n = 0;
    uint32_t seeks;

    /* A full card shortens a write and says NO_SPACE, with 0 counted as written. */
    fio_setup(8);                                    /* 4 KB, no files */
    fill(data, sizeof(data), 1);
    CHECK(sl_cf_emu_put(&cf, "A:/SL/FILLED.BIN", data, sizeof(data)) == SL_OK);
    fd = sl_fio_file_open(&fio, "MORE.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    CHECK(sl_fio_file_write(&fio, fd, data, 5000, &n) == SL_ERR_NO_SPACE && n == 1024);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/MORE.BIN") == 1024);
    CHECK(sl_fio_file_write(&fio, fd, data, 5000, &n) == SL_ERR_NO_SPACE && n == 0);
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);
    CHECK(sl_fio_shutdown(&fio) == SL_OK);

    /* Media failure mid-write: bytes before the failure land, the error is reported. */
    fio_setup(64);
    fd = sl_fio_file_open(&fio, "FAIL.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    cf.fail_write_after = cf.written + 100;
    CHECK(sl_fio_file_write(&fio, fd, data, 200, &n) == SL_ERR_IO && n == 100);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/FAIL.BIN") == 100);
    CHECK(sl_fio_file_write(&fio, fd, data, 10, &n) == SL_ERR_IO && n == 0);
    cf.fail_write_after = -1;
    CHECK(sl_fio_file_write(&fio, fd, data, 10, &n) == SL_OK && n == 10);
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);

    /* A bad-sector read fails with no data, and the handle stays usable. */
    CHECK(sl_cf_emu_put(&cf, "A:/SL/READ.BIN", data, sizeof(data)) == SL_OK);
    fd = sl_fio_file_open(&fio, "READ.BIN", SL_FILE_READ);
    CHECK(fd >= 0);
    {
        int32_t blk = -1;
        for (int i = 0; i < SL_CF_MAX_FILES; i++)
            if (cf.files[i].used && strcmp(cf.files[i].path, "A:/SL/READ.BIN") == 0)
                blk = cf.files[i].first;
        CHECK(blk >= 0);
        cf.fail_read_block = blk;
    }
    CHECK(sl_fio_file_read(&fio, fd, iobuf, 100, &n) == SL_ERR_IO && n == 0);
    seeks = cf.seeks;
    CHECK(sl_fio_file_read_at(&fio, fd, 0, iobuf, 100, &n) == SL_ERR_IO && n == 0);
    CHECK(cf.seeks == seeks + 3);                     /* seek, seek, restore: position kept */
    CHECK(sl_fio_file_read(&fio, fd, iobuf, 100, &n) == SL_ERR_IO && n == 0);
    cf.fail_read_block = -1;
    CHECK(sl_fio_file_read(&fio, fd, iobuf, 100, &n) == SL_OK && n == 100 &&
          memcmp(iobuf, data, 100) == 0);

    /* Removing a file that a handle still owns is refused; after close it succeeds. */
    CHECK(sl_fio_file_remove(&fio, "READ.BIN") == SL_ERR_BUSY);
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);
    CHECK(sl_fio_file_remove(&fio, "READ.BIN") == SL_OK);
    CHECK(sl_fio_file_exists(&fio, "READ.BIN") == SL_ERR_NOT_FOUND);
    CHECK(sl_fio_file_remove(&fio, "READ.BIN") == SL_ERR_NOT_FOUND);

    /* Card removed: every card call fails with IO; handle release still works. */
    fd = sl_fio_file_open(&fio, "FAIL.BIN", SL_FILE_READ);
    CHECK(fd >= 0);
    cf.card = 0;
    CHECK(sl_fio_file_open(&fio, "FAIL.BIN", SL_FILE_READ) == SL_ERR_IO);
    CHECK(sl_fio_file_exists(&fio, "FAIL.BIN") == SL_ERR_IO);
    CHECK(sl_fio_file_read(&fio, fd, iobuf, 16, &n) == SL_ERR_IO && n == 0);
    CHECK(sl_fio_file_read_at(&fio, fd, 0, iobuf, 16, &n) == SL_ERR_IO && n == 0);
    CHECK(sl_fio_file_close(&fio, fd) == SL_OK);
    cf.card = 1;

    CHECK(sl_fio_shutdown(&fio) == SL_OK);
}

/* ---- the 30D adapter: storage capabilities, with and without a card ---- */

static SlCapabilitySet caps(void) {
    SlCapabilitySet c;
    memset(&c, 0, sizeof(c));
    c.struct_size = sizeof(c);
    pf.get_capabilities(pf.ctx, &c);
    return c;
}

static void test_adapter_storage(void) {
    sl_30d_services_t svc;
    SlCapabilitySet c;
    sl_file_t fd;
    size_t n = 0;

    /* The updater context: no filesystem service. Unchanged, and nothing is called. */
    sl_30d_emu_init(&emu);
    memset(&ad, 0, sizeof(ad));
    svc = sl_30d_emu_services(&emu);                  /* fio stays NULL */
    CHECK(sl_30d_init(&ad, &svc) == SL_OK);
    pf = sl_30d_platform(&ad);
    c = caps();
    CHECK((c.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK |
                      SL_CAP_FILE_READ_AT | SL_CAP_FILE_SYNC)) == 0);
    CHECK(c.storage_flags == SL_STORAGE_UPDATER_CONTEXT && c.max_path_bytes == 0);
    CHECK(pf.file_open(pf.ctx, "SLCFG.A", SL_FILE_READ) == SL_ERR_UNSUPPORTED);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    /* Normal operation: the card is mounted and the file capabilities are exact. */
    card_new(64);
    mount();
    c = caps();
    CHECK(c.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK | SL_CAP_FILE_READ_AT));
    CHECK((c.flags & SL_CAP_FILE_SYNC) == 0);         /* the interface has no sync */
    CHECK(c.storage_flags == (SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |
                              SL_STORAGE_WRITE_SAFE));
    CHECK((c.storage_flags & (SL_STORAGE_UPDATER_CONTEXT | SL_STORAGE_ATOMIC_RENAME)) == 0);
    CHECK(c.has_cf == 1 && c.max_path_bytes == SL_FIO_NAME_MAX);

    fd = pf.file_open(pf.ctx, "AB.TXT", SL_FILE_WRITE);
    CHECK(fd >= 0);
    CHECK(pf.file_write(pf.ctx, fd, "x", 1, &n) == SL_OK && n == 1);
    CHECK(sl_30d_shutdown(&ad) == SL_ERR_BUSY && ad.running);   /* a handle is still owned */
    CHECK(pf.file_close(pf.ctx, fd) == SL_OK);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    CHECK(pf.file_open(pf.ctx, "AB.TXT", SL_FILE_READ) == SL_ERR_UNSUPPORTED);   /* inert now */

    /* A service without a card: nothing is mounted, so nothing is claimed. */
    card_new(64);
    sl_30d_emu_init(&emu);
    emu.card = 0;
    svc = services();
    memset(&ad, 0, sizeof(ad));
    CHECK(sl_30d_init(&ad, &svc) == SL_OK && ad.has_cf == 0 && ad.has_fs == 0);
    pf = sl_30d_platform(&ad);
    c = caps();
    CHECK((c.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_READ_AT)) == 0);
    CHECK(c.storage_flags == 0 && c.max_path_bytes == 0 && c.has_cf == 0);
    CHECK(pf.file_open(pf.ctx, "AB.TXT", SL_FILE_READ) == SL_ERR_UNSUPPORTED);
    CHECK(cf.opens == 0);                             /* no card call either */
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    /* A rejected filesystem service fails init and retains nothing. */
    card_new(64);
    sl_30d_emu_init(&emu);
    svc = services();
    svc.fio.root = "A:/";                              /* would let SL names touch Canon's root */
    memset(&ad, 0, sizeof(ad));
    CHECK(sl_30d_init(&ad, &svc) == SL_ERR_INVALID_ARG);
    CHECK(!ad.running && ad.has_fs == 0 && !ad.fs.running);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
}

/* ---- configuration persistence through the card ---- */

static void test_config_persistence(void) {
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    sl_config_t c;
    size_t n = 0;

    card_new(2048);
    load_profiles();

    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == -1);      /* no config yet */
    CHECK(sl_rt_step(&rt) == SL_OK && rt.frames == 1);
    rt.cfg.profile_index = 6;                                        /* a setting changed */
    rt.cfg_dirty = 1;
    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/SLCFG.A", buf, sizeof(buf), &n) == SL_OK && n > 0);
    CHECK(sl_config_parse(&c, buf, n, NULL) == SL_CFG_OK && c.profile_index == 6 && c.sequence == 1);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/SLCFG.B") == -1);              /* live slot never rewritten */
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    /* A new session loads it, and the GUI shows the stored selection. */
    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == 0 && rt.cfg.profile_index == 6);
    {
        const sl_gui_item_t *it = sl_gui_find_item(rt.gui, "emulsion", "profile");
        CHECK(it && it->value_index == 6);
    }
    CHECK(sl_rt_step(&rt) == SL_OK);

    /* Power loss mid-save: the other slot is torn, the live config survives. */
    rt.cfg.profile_index = 7;
    rt.cfg_dirty = 1;
    cf.fail_write_after = cf.written + 10;
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_IO);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/SLCFG.B") == 10);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    cf.fail_write_after = -1;
    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == 0 && rt.cfg.profile_index == 6);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);                             /* clean, nothing to save */
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    /* The next save writes the other slot; the newer sequence wins on load. */
    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 6);
    rt.cfg.profile_index = 7;
    rt.cfg_dirty = 1;
    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/SLCFG.B", buf, sizeof(buf), &n) == SL_OK);
    CHECK(sl_config_parse(&c, buf, n, NULL) == SL_CFG_OK && c.sequence == 2 && c.profile_index == 7);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == 1 && rt.cfg.profile_index == 7);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
}

/* ---- develop jobs over the card ---- */

static size_t make_ppm(uint8_t *buf, int w, int h) {
    size_t n = (size_t)snprintf((char *)buf, 64, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            buf[n++] = (uint8_t)(x * 255 / w);
            buf[n++] = (uint8_t)(y * 255 / h);
            buf[n++] = 128;
        }
    return n;
}

static int develop(const char *in, const char *out) {
    int id = sl_rt_submit_develop(&rt, in, out);
    int steps = 0;
    if (id <= 0) return id;
    while (steps++ < 100000 && !sl_rt_idle(&rt))
        if (sl_rt_step(&rt) != SL_OK) return -100;
    if (rt.last_job_id != id) return -101;
    return rt.last_job_status;
}

static void test_develop_jobs(void) {
    static uint8_t ppm[256];
    uint8_t *jpg = iobuf;
    size_t ppm_len, out_len = 0;

    card_new(2048);
    load_profiles();
    ppm_len = make_ppm(ppm, 8, 6);
    CHECK(sl_cf_emu_put(&cf, "A:/SL/IN.PPM", ppm, ppm_len) == SL_OK);
    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    cf.max_chunk = 0;

    CHECK(develop("IN.PPM", "OUT.JPG") == SL_OK);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/OUT.JPG", jpg, sizeof(iobuf), &out_len) == SL_OK);
    CHECK(out_len > 100 && jpg[0] == 0xFF && jpg[1] == 0xD8);
    CHECK(cf.max_chunk > 0 && cf.max_chunk <= SL_FIO_MAX_IO);       /* bounded I/O only */
    CHECK(cf.writes > 0 && cf.removes == 0);

    /* A job never overwrites an existing output. */
    CHECK(develop("IN.PPM", "OUT.JPG") == SL_ERR_EXISTS);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/OUT.JPG") == (int64_t)out_len);

    /* A media error during the write fails the job and removes the partial output. */
    CHECK(sl_cf_emu_put(&cf, "A:/SL/IN2.PPM", ppm, ppm_len) == SL_OK);
    cf.fail_write_after = cf.written + 200;
    CHECK(develop("IN2.PPM", "BAD.JPG") == SL_ERR_IO);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/BAD.JPG") == -1);
    cf.fail_write_after = -1;

    /* A missing input is reported, and no output is created. */
    CHECK(develop("NONE.PPM", "NONE.JPG") == SL_ERR_NOT_FOUND);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/NONE.JPG") == -1);

    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    CHECK(sl_cf_emu_open_handles(&cf) == 0);
}

/* ---- genuine RAW decoding through the card (SL_TEST_CR2) ---- */

typedef struct { unsigned char *row; int w; int seen; } ref_row_t;

static int ref_first_row(int y, const unsigned char *rgb, int w, void *u) {
    ref_row_t *r = (ref_row_t *)u;
    if (y == 0) {
        memcpy(r->row, rgb, (size_t)w * 3u);
        r->w = w;
        r->seen = 1;
    }
    return 0;
}

static void test_raw_over_cf(const char *host_cr2) {
    static uint8_t row[SL_RT_MAX_DIM * 3];
    static uint8_t ref[SL_RT_MAX_DIM * 3];
    ref_row_t r;
    sl_cr2src_t src;
    SlArena mem;
    sl_file_t fd;
    size_t hdr_len = 0, need, n = 0;
    uint8_t block[64];

    card_new(24576);                                  /* 12 MB: the largest fixture fits */
    mount();
    CHECK(sl_cf_emu_load(&cf, "A:/SL/SAMPLE.CR2", host_cr2) == SL_OK);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/SAMPLE.CR2") > 0);

    fd = pf.file_open(pf.ctx, "SAMPLE.CR2", SL_FILE_READ);
    CHECK(fd >= 0);
    CHECK(sl_cr2src_probe(&src, &pf, fd, hdr, sizeof(hdr), &hdr_len) == SL_OK);
    CHECK(src.width > 0 && src.height > 0);
    need = sl_cr2src_footprint(src.width) + 64;
    CHECK(pf.arena_init(pf.ctx, &mem, need, SL_ALLOC_CLASS_ARENA) == SL_OK);
    CHECK(sl_cr2src_start(&src, &mem, hdr, hdr_len) == SL_OK);

    memset(&r, 0, sizeof(r));
    r.row = ref;
    CHECK(sl_raw_develop_stream(host_cr2, ref_first_row, &r) == 0 && r.seen);
    CHECK(r.w == src.width);
    CHECK(sl_cr2src_row(&src, row) == SL_OK);
    CHECK(memcmp(row, ref, (size_t)src.width * 3u) == 0);   /* the engine's row 0, via the card */
    for (int i = 1; i < 8; i++) CHECK(sl_cr2src_row(&src, row) == SL_OK);
    CHECK(cf.max_chunk > 0 && cf.max_chunk <= SL_FIO_MAX_IO);   /* 4 KB windows, never the file */

    /* random access over the card: the CR2 is addressed at offsets, not streamed */
    CHECK(pf.file_read_at(pf.ctx, fd, 0, block, sizeof(block), &n) == SL_OK && n == sizeof(block));
    CHECK(block[0] == 'I' && block[1] == 'I');

    CHECK(sl_cr2src_row(&src, row) == SL_OK);           /* still decoding after the read_at */
    CHECK(pf.file_close(pf.ctx, fd) == SL_OK);
    pf.arena_release(pf.ctx, &mem);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    CHECK(sl_cf_emu_open_handles(&cf) == 0);
}

/* ---- repeated sessions leave nothing behind ---- */

static void test_cycles(void) {
    card_new(2048);
    load_profiles();
    for (int i = 0; i < 20; i++) {
        mount();
        if (sl_rt_init(&rt, &pf) != SL_OK) { CHECK(0); return; }
        if (sl_rt_step(&rt) != SL_OK) CHECK(0);
        if (sl_rt_shutdown(&rt) != SL_OK) CHECK(0);
        if (sl_30d_shutdown(&ad) != SL_OK) CHECK(0);
        if (sl_cf_emu_open_handles(&cf) != 0 || ad.has_fs || ad.fs.running) {
            CHECK(0);
            return;
        }
        if (sl_cf_emu_files(&cf) != 13) {               /* profiles only: config stayed clean */
            CHECK(0);
            return;
        }
    }
    CHECK(1);
}

int main(void) {
    const char *cr2 = getenv("SL_TEST_CR2");

    test_fio_lifecycle();
    test_fio_scope();
    test_fio_io();
    test_fio_errors();
    test_adapter_storage();
    test_config_persistence();
    test_develop_jobs();
    test_cycles();
    if (cr2 && *cr2) test_raw_over_cf(cr2);
    else printf("SL_TEST_CR2 not set: RAW-over-CF test skipped\n");

    printf("test_cf: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
