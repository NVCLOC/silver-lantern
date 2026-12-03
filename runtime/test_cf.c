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
#include "sl_store.h"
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
    CHECK((c.flags & SL_CAP_FILE_CREATE_EXCL) != 0);  /* the emulated service creates atomically */
    CHECK(c.storage_flags == (SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |
                              SL_STORAGE_NAMESPACE_SAFE | SL_STORAGE_CAPTURE_ARBITRATED |
                              SL_STORAGE_EXCLUSIVE_CREATE));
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
    int produced = 0;
    uint8_t block[64];

    card_new(24576);                                  /* 12 MB: the largest fixture fits */
    mount();
    CHECK(sl_cf_emu_load(&cf, "A:/SL/SAMPLE.CR2", host_cr2) == SL_OK);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/SAMPLE.CR2") > 0);

    fd = pf.file_open(pf.ctx, "SAMPLE.CR2", SL_FILE_READ);
    CHECK(fd >= 0);
    CHECK(sl_cr2src_probe(&src, &pf, fd, hdr, sizeof(hdr), &hdr_len) == SL_OK);
    CHECK(src.width > 0 && src.height > 0);
    need = sl_cr2src_footprint(&src);
    CHECK(pf.arena_init(pf.ctx, &mem, need, SL_ALLOC_CLASS_ARENA) == SL_OK);
    CHECK(sl_cr2src_start(&src, &mem, hdr, hdr_len) == SL_OK);

    memset(&r, 0, sizeof(r));
    r.row = ref;
    if (src.slice_width) {
        const char *path = getenv("SL_TEST_CR2_RGB");
        FILE *f = path ? fopen(path, "rb") : NULL;
        r.w = src.width;
        r.seen = f && fread(ref, 3u, (size_t)r.w, f) == (size_t)r.w;
        if (f) fclose(f);
        CHECK(r.seen);
    } else {
        CHECK(sl_raw_develop_stream(host_cr2, ref_first_row, &r) == 0 && r.seen);
    }
    CHECK(r.w == src.width);
    sl_status_t st = SL_OK;
    for (int i = 0; i <= src.meta.height + src.crop_y && !produced && st == SL_OK; i++)
        st = sl_cr2src_row(&src, row, &produced);
    CHECK(st == SL_OK && produced);
    CHECK(memcmp(row, ref, (size_t)src.width * 3u) == 0);
    for (int i = 1; i < 8; i++) CHECK(sl_cr2src_row(&src, row, &produced) == SL_OK && produced);
    CHECK(cf.max_chunk > 0 && cf.max_chunk <= SL_FIO_MAX_IO);   /* 4 KB windows, never the file */

    /* random access over the card: the CR2 is addressed at offsets, not streamed */
    CHECK(pf.file_read_at(pf.ctx, fd, 0, block, sizeof(block), &n) == SL_OK && n == sizeof(block));
    CHECK(block[0] == 'I' && block[1] == 'I');

    CHECK(sl_cr2src_row(&src, row, &produced) == SL_OK && produced);
    CHECK(pf.file_close(pf.ctx, fd) == SL_OK);
    pf.arena_release(pf.ctx, &mem);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    CHECK(sl_cf_emu_open_handles(&cf) == 0);
}

/* ---- storage arbitration: Canon's capture path owns the card ---- */

static sl_store_t store;

static void store_setup(uint32_t blocks) {
    fio_setup(blocks);
    memset(&store, 0, sizeof(store));
    if (sl_store_init(&store, &fio) != SL_OK) {
        printf("store init failed\n");
        exit(2);
    }
}

/* A shot starts: the arbiter is told, and the card service refuses too, so a call that leaks
 * past the arbiter is counted instead of being quietly served. */
static void capture_on(void) {
    sl_store_set_capture(&store, 1);
    cf.capture = 1;
    cf.blocked = 0;
}

static void capture_off(void) {
    sl_store_set_capture(&store, 0);
    cf.capture = 0;
}

/* A service wrapper that starts a shot after the N-th byte landed, i.e. Canon preempts SL
 * between two FIO calls in the middle of a drain. */
static sl_fio_services_t base_svc;
static long g_shot_after = -1;

static sl_status_t hook_write(void *ctx, int32_t fd, const void *buf, size_t len, size_t *out) {
    sl_status_t st = base_svc.write(ctx, fd, buf, len, out);
    if (st == SL_OK && g_shot_after >= 0 && cf.written >= g_shot_after) {
        g_shot_after = -1;
        sl_store_set_capture(&store, 1);
        cf.capture = 1;
    }
    return st;
}

static sl_fio_services_t hooked_services(void) {
    sl_fio_services_t s = sl_cf_emu_services(&cf);
    base_svc = s;
    s.write = hook_write;
    return s;
}

static void test_store_lifecycle(void) {
    sl_store_t s;
    size_t n = 7;
    uint8_t b[4] = {0};
    unsigned long calls;

    CHECK(sl_store_init(NULL, &fio) == SL_ERR_INVALID_ARG);
    CHECK(sl_store_init(&s, NULL) == SL_ERR_INVALID_ARG);

    fio_setup(64);
    calls = cf.opens + cf.creates + cf.reads + cf.writes + cf.seeks + cf.sizes + cf.removes;
    memset(&s, 0, sizeof(s));
    {   /* a file adapter that is not running is not a service to arbitrate */
        sl_fio_t dead;
        memset(&dead, 0, sizeof(dead));
        CHECK(sl_store_init(&s, &dead) == SL_ERR_INVALID_ARG);
    }
    CHECK(sl_store_init(&s, &fio) == SL_OK);
    CHECK(sl_store_init(&s, &fio) == SL_ERR_BUSY);
    CHECK(sl_cf_emu_open_handles(&cf) == 0 && sl_store_files_live(&s) == 0);
    CHECK(cf.opens + cf.creates + cf.reads + cf.writes + cf.seeks + cf.sizes + cf.removes == calls);
    sl_store_set_capture(&s, 1);
    CHECK(sl_store_shutdown(&s) == SL_ERR_BUSY && s.running);  /* no card call while Canon records */
    sl_store_set_capture(&s, 0);
    CHECK(sl_store_file_open(&s, "NONE.BIN", SL_FILE_READ) == SL_ERR_NOT_FOUND);

    CHECK(sl_store_shutdown(&s) == SL_OK);
    CHECK(sl_store_shutdown(&s) == SL_OK);                     /* idempotent */
    CHECK(!s.running && !fio.running);
    CHECK(sl_store_file_open(&s, "NONE.BIN", SL_FILE_READ) == SL_ERR_UNSUPPORTED);
    CHECK(sl_store_file_write(&s, 0, b, sizeof(b), &n) == SL_ERR_UNSUPPORTED && n == 0);
    CHECK(sl_store_file_exists(&s, "NONE.BIN") == SL_ERR_UNSUPPORTED);
    CHECK(sl_store_drain(&s) == SL_ERR_UNSUPPORTED);
    sl_store_set_capture(&s, 1);                               /* ignored: not running */
    CHECK(!sl_store_capture_active(&s) && sl_store_pending_bytes(&s) == 0);
    CHECK(sl_store_abandon(&s) == 0);
}

/* The core rule: while Canon records, the arbiter makes no card call, and a write is queued
 * whole and applied in order once the shot is over. */
static void test_store_capture(void) {
    sl_file_t fd;
    size_t n = 0, got = 0;
    uint8_t w1[1000], w2[3000], out[4096];
    unsigned long opens, reads, sizes, removes, closes, writes;

    store_setup(512);
    fill(w1, sizeof(w1), 3);
    fill(w2, sizeof(w2), 9);

    fd = sl_store_file_open(&store, "CAP.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0 && sl_store_files_live(&store) == 1);
    CHECK(sl_store_file_write(&store, fd, w1, sizeof(w1), &n) == SL_OK && n == sizeof(w1));
    CHECK(store.deferred == 0 && cf.writes == 1 && sl_store_pending_bytes(&store) == 0);

    capture_on();
    writes = cf.writes; opens = cf.opens; reads = cf.reads;
    sizes = cf.sizes; removes = cf.removes; closes = cf.closes;

    CHECK(sl_store_file_write(&store, fd, w2, sizeof(w2), &n) == SL_OK && n == sizeof(w2));
    CHECK(store.deferred == 1 && sl_store_pending_bytes(&store) == sizeof(w2));
    CHECK(cf.blocked == 0 && cf.writes == writes);             /* queued, card untouched */

    CHECK(sl_store_file_read(&store, fd, out, 16, &n) == SL_ERR_BUSY && n == 0);
    CHECK(sl_store_file_read_at(&store, fd, 0, out, 16, &n) == SL_ERR_BUSY && n == 0);
    CHECK(sl_store_file_exists(&store, "CAP.BIN") == SL_ERR_BUSY);
    CHECK(sl_store_file_remove(&store, "CAP.BIN") == SL_ERR_BUSY);
    CHECK(sl_store_file_open(&store, "OTHER.BIN", SL_FILE_WRITE) == SL_ERR_BUSY);
    CHECK(sl_store_file_close(&store, fd) == SL_ERR_BUSY);     /* queued bytes must land first */
    CHECK(sl_store_drain(&store) == SL_ERR_BUSY);              /* no drain while Canon records */
    CHECK(sl_store_shutdown(&store) == SL_ERR_BUSY);
    CHECK(store.running && sl_store_files_live(&store) == 1);
    CHECK(cf.blocked == 0 && cf.writes == writes && cf.opens == opens && cf.reads == reads &&
          cf.sizes == sizes && cf.removes == removes && cf.closes == closes);

    capture_off();
    /* The next ordinary call drains first, so a handle can never skip over unlanded bytes. */
    CHECK(sl_store_file_exists(&store, "CAP.BIN") == SL_OK);
    CHECK(sl_store_pending_bytes(&store) == 0 && store.drains == 3);   /* 3000 = 3 chunks */
    CHECK(sl_store_file_close(&store, fd) == SL_OK);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/CAP.BIN", out, sizeof(out), &got) == SL_OK && got == 4000);
    CHECK(memcmp(out, w1, sizeof(w1)) == 0);
    CHECK(memcmp(out + sizeof(w1), w2, sizeof(w2)) == 0);
    CHECK(sl_store_shutdown(&store) == SL_OK);
}

/* The queue is 4 KB: one full adapter write, whole or not at all. */
static void test_store_queue(void) {
    sl_file_t fd;
    uint8_t big[SL_FIO_MAX_IO], huge[6000], out[SL_FIO_MAX_IO * 3];
    size_t n = 0, got = 0;

    store_setup(1024);
    fill(big, sizeof(big), 5);
    fill(huge, sizeof(huge), 6);
    fd = sl_store_file_open(&store, "Q.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);

    CHECK(sl_store_file_write(&store, fd, big, sizeof(big), &n) == SL_OK && n == sizeof(big));
    CHECK(store.deferred == 0 && cf.writes == 1);              /* idle: straight through */

    capture_on();
    CHECK(sl_store_file_write(&store, fd, big, sizeof(big), &n) == SL_OK && n == sizeof(big));
    CHECK(sl_store_pending_bytes(&store) == SL_STORE_PENDING_BYTES);
    n = 123;
    CHECK(sl_store_file_write(&store, fd, big, 1, &n) == SL_ERR_BUSY && n == 0);
    CHECK(sl_store_pending_bytes(&store) == SL_STORE_PENDING_BYTES);   /* nothing half-taken */
    CHECK(cf.blocked == 0 && cf.writes == 1);
    capture_off();
    CHECK(sl_store_drain(&store) == SL_OK && sl_store_pending_bytes(&store) == 0);

    /* A deferred write keeps the adapter's per-call bound (SL_FIO_MAX_IO). */
    capture_on();
    CHECK(sl_store_file_write(&store, fd, huge, sizeof(huge), &n) == SL_OK && n == SL_FIO_MAX_IO);
    CHECK(sl_store_pending_bytes(&store) == SL_FIO_MAX_IO);
    capture_off();
    CHECK(sl_store_drain(&store) == SL_OK);
    CHECK(sl_store_file_close(&store, fd) == SL_OK);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/Q.BIN", out, sizeof(out), &got) == SL_OK &&
          got == sizeof(big) * 2 + SL_FIO_MAX_IO);
    CHECK(memcmp(out + sizeof(big), big, sizeof(big)) == 0);
    CHECK(memcmp(out + sizeof(big) * 2, huge, SL_FIO_MAX_IO) == 0);
    CHECK(sl_store_shutdown(&store) == SL_OK);
}

/* A shot that starts while the queue drains: the drain stops between service calls. */
static void test_store_interrupt(void) {
    sl_file_t fd;
    size_t n = 0, got = 0;
    uint8_t a[1024], b[2048], out[4096];
    sl_fio_services_t svc;

    card_new(512);
    svc = hooked_services();
    memset(&fio, 0, sizeof(fio));
    CHECK(sl_fio_init(&fio, &svc) == SL_OK);
    memset(&store, 0, sizeof(store));
    CHECK(sl_store_init(&store, &fio) == SL_OK);

    fill(a, sizeof(a), 1);
    fill(b, sizeof(b), 2);
    fd = sl_store_file_open(&store, "MID.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    CHECK(sl_store_file_write(&store, fd, a, sizeof(a), &n) == SL_OK && n == sizeof(a));

    capture_on();
    CHECK(sl_store_file_write(&store, fd, b, sizeof(b), &n) == SL_OK && n == sizeof(b));
    capture_off();
    g_shot_after = 2048;                                       /* one chunk lands, then a shot */
    CHECK(sl_store_drain(&store) == SL_ERR_BUSY);
    CHECK(sl_store_capture_active(&store) && sl_store_pending_bytes(&store) == SL_STORE_CHUNK_BYTES);
    CHECK(cf.blocked == 0);

    capture_off();
    CHECK(sl_store_drain(&store) == SL_OK && sl_store_pending_bytes(&store) == 0);
    /* The shot was signalled inside the first chunk's service call, so that write could have
     * interleaved with Canon's: the handle closes but reports the output untrustworthy. */
    CHECK(store.exclusion_lost == 1 && store.suspect[fd] == 1);
    CHECK(sl_store_file_close(&store, fd) == SL_ERR_UNTRUSTED);
    CHECK(sl_store_files_live(&store) == 0);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/MID.BIN", out, sizeof(out), &got) == SL_OK && got == 3072);
    CHECK(memcmp(out, a, sizeof(a)) == 0);
    CHECK(memcmp(out + sizeof(a), b, sizeof(b)) == 0);
    CHECK(sl_store_shutdown(&store) == SL_OK);
}

/* A card that goes away with bytes still queued: the queue is retained, the caller is told,
 * and shutdown is refused until the bytes land or the caller abandons them. */
static void test_store_failure(void) {
    sl_file_t fd;
    size_t n = 0;
    uint8_t b[512], out[8];

    store_setup(64);
    fill(b, sizeof(b), 7);
    fd = sl_store_file_open(&store, "ERR.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    capture_on();
    CHECK(sl_store_file_write(&store, fd, b, sizeof(b), &n) == SL_OK && n == sizeof(b));
    sl_store_set_capture(&store, 0);
    cf.capture = 0;
    cf.card = 0;                                               /* the card is gone */

    CHECK(sl_store_drain(&store) == SL_ERR_IO);
    CHECK(sl_store_pending_bytes(&store) == sizeof(b));
    CHECK(store.drain_errors == 1);
    n = 99;
    CHECK(sl_store_file_write(&store, fd, b, 1, &n) == SL_ERR_IO && n == 0);
    CHECK(sl_store_file_read(&store, fd, out, 1, &n) == SL_ERR_IO && n == 0);
    CHECK(sl_store_shutdown(&store) == SL_ERR_IO && store.running);

    CHECK(sl_store_abandon(&store) == sizeof(b));               /* the output is given up */
    CHECK(sl_store_pending_bytes(&store) == 0 && store.abandoned == sizeof(b));
    CHECK(sl_store_file_close(&store, fd) == SL_OK);
    CHECK(sl_store_shutdown(&store) == SL_OK);
}

/* Ownership: only the caller's own write handle accepts a deferred write, and a handle is not
 * released while its bytes are queued. */
static void test_store_ownership(void) {
    sl_file_t r, w;
    size_t n = 0;
    uint8_t b[8] = {0};

    store_setup(64);
    CHECK(sl_cf_emu_put(&cf, "A:/SL/RO.BIN", "hello", 5) == SL_OK);
    r = sl_store_file_open(&store, "RO.BIN", SL_FILE_READ);
    CHECK(r >= 0);

    capture_on();
    n = 5;
    CHECK(sl_store_file_write(&store, r, b, 1, &n) == SL_ERR_INVALID_ARG && n == 0);
    CHECK(sl_store_file_write(&store, 7, b, 1, &n) == SL_ERR_INVALID_ARG && n == 0);
    CHECK(sl_store_file_write(&store, -1, b, 1, &n) == SL_ERR_INVALID_ARG && n == 0);
    CHECK(sl_store_pending_bytes(&store) == 0 && cf.blocked == 0);
    capture_off();

    w = sl_store_file_open(&store, "W.BIN", SL_FILE_WRITE);
    CHECK(w >= 0 && sl_store_files_live(&store) == 2 && sl_cf_emu_open_handles(&cf) == 2);
    CHECK(sl_store_file_close(&store, r) == SL_OK);
    CHECK(sl_store_file_close(&store, r) == SL_ERR_INVALID_ARG);      /* no double close */
    CHECK(sl_store_files_live(&store) == 1);
    CHECK(sl_store_shutdown(&store) == SL_ERR_BUSY);                  /* a handle is still ours */
    CHECK(sl_store_file_close(&store, w) == SL_OK);
    CHECK(sl_cf_emu_open_handles(&cf) == 0 && sl_store_files_live(&store) == 0);
    CHECK(sl_store_shutdown(&store) == SL_OK);
}

/* ---- SL-026..SL-033: storage defects, reproduced over the emulated services ---- */

/* A service table wrapped for one test. `wrapped` keeps the untouched emulator calls. */
static sl_fio_services_t wrapped;
static long g_capture_at = -1;         /* cf.written threshold that starts a shot */
static int g_race_create;              /* 1: a competitor creates the output first */
static int g_close_fail_once;          /* 1: the next service close fails, fd retained */
static int g_signal_in_write;          /* 1: the capture signal arrives inside the next write */
static int g_handshake;                /* what sl_store_set_capture reported */

/* Bind the adapter to a service table derived from the emulator, then expose its platform. */
static void mount_wrapped(const sl_fio_services_t *svc) {
    sl_30d_services_t s;
    sl_30d_emu_init(&emu);
    s = sl_30d_emu_services(&emu);
    s.fio = *svc;
    memset(&ad, 0, sizeof(ad));
    if (sl_30d_init(&ad, &s) != SL_OK) {
        printf("adapter init failed\n");
        exit(2);
    }
    pf = sl_30d_platform(&ad);
}

/* A shot starts while SL is inside a service write: the adapter's signal is delivered from
 * inside the call, exactly the preemption the model permits. */
static sl_status_t w_capture_write(void *ctx, int32_t fd, const void *buf, size_t len, size_t *out) {
    sl_status_t st = wrapped.write(ctx, fd, buf, len, out);
    if (st == SL_OK && g_capture_at >= 0 && cf.written >= (uint32_t)g_capture_at) {
        g_capture_at = -1;
        sl_30d_capture_signal(&ad, 1);
    }
    return st;
}

/* The same signal, delivered from inside a store-level write, to observe the handshake. */
static sl_status_t w_signal_write(void *ctx, int32_t fd, const void *buf, size_t len, size_t *out) {
    sl_status_t st = wrapped.write(ctx, fd, buf, len, out);
    if (g_signal_in_write) {
        g_signal_in_write = 0;
        g_handshake = sl_store_set_capture(&store, 1);
    }
    return st;
}

/* Another creator wins at the instant the runtime asks for create-if-absent. */
static sl_status_t w_race_excl(void *ctx, const char *path, int32_t *out_fd) {
    if (g_race_create && strcmp(path, "A:/SL/RACE.JPG") == 0) {
        g_race_create = 0;
        (void)sl_cf_emu_put(&cf, path, "COMPETITOR", 10);
    }
    return wrapped.create_excl(ctx, path, out_fd);
}

/* The service reports a close failure but keeps its fd open (an untraced mapping). */
static sl_status_t w_close_once(void *ctx, int32_t fd) {
    if (g_close_fail_once) {
        g_close_fail_once = 0;
        return SL_ERR_IO;
    }
    return wrapped.close(ctx, fd);
}

static void test_repro_interrupted_job(void) {
    static uint8_t ppm[256];
    sl_fio_services_t svc;
    size_t ppm_len;
    int id, steps = 0;

    card_new(2048);
    load_profiles();
    ppm_len = make_ppm(ppm, 8, 6);
    CHECK(sl_cf_emu_put(&cf, "A:/SL/IN.PPM", ppm, ppm_len) == SL_OK);
    wrapped = sl_cf_emu_services(&cf);
    svc = wrapped;
    svc.write = w_capture_write;
    mount_wrapped(&svc);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);

    g_capture_at = (long)cf.written + 1;      /* the shot starts inside the first output write */
    id = sl_rt_submit_develop(&rt, "IN.PPM", "RACE.JPG");
    CHECK(id > 0);
    while (steps++ < 100000 && !sl_rt_idle(&rt)) (void)sl_rt_step(&rt);

    printf("  interrupted job: idle=%d live=%d pending=%lu last=%d\n",
           sl_rt_idle(&rt), sl_store_files_live(&ad.store),
           (unsigned long)sl_store_pending_bytes(&ad.store), (int)rt.last_job_status);
    /* The job cannot be called finished while its handles and buffered bytes are still
     * owned: the runtime must keep the teardown pending and keep running. */
    CHECK(!sl_rt_idle(&rt));
    CHECK(sl_store_files_live(&ad.store) == 2);       /* input and output both retained */
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_BUSY && rt.running);

    /* Canon finishes: the retained handle is closed, the untrusted output removed. */
    sl_30d_capture_signal(&ad, 0);
    steps = 0;
    while (steps++ < 100000 && !sl_rt_idle(&rt)) (void)sl_rt_step(&rt);
    CHECK(sl_rt_idle(&rt));
    CHECK(sl_store_files_live(&ad.store) == 0 && sl_store_pending_bytes(&ad.store) == 0);
    CHECK(rt.last_job_status == SL_ERR_UNTRUSTED);  /* a raced write is never reported as success */
    CHECK(sl_cf_emu_size(&cf, "A:/SL/RACE.JPG") == -1);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    CHECK(sl_cf_emu_open_handles(&cf) == 0);
}

static void test_repro_output_race(void) {
    static uint8_t ppm[256];
    sl_fio_services_t svc;
    size_t ppm_len, n = 0;
    uint8_t got[32];

    card_new(2048);
    load_profiles();
    ppm_len = make_ppm(ppm, 8, 6);
    CHECK(sl_cf_emu_put(&cf, "A:/SL/IN.PPM", ppm, ppm_len) == SL_OK);
    wrapped = sl_cf_emu_services(&cf);
    svc = wrapped;
    svc.create_excl = w_race_excl;
    mount_wrapped(&svc);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);

    g_race_create = 1;
    CHECK(develop("IN.PPM", "RACE.JPG") == SL_ERR_EXISTS);   /* never overwrite the winner */
    CHECK(rt.last_job_status == SL_ERR_EXISTS);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/RACE.JPG", got, sizeof(got), &n) == SL_OK);
    CHECK(n == 10 && memcmp(got, "COMPETITOR", 10) == 0);

    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    CHECK(sl_cf_emu_open_handles(&cf) == 0);
}

static void test_repro_close_retained(void) {
    sl_fio_services_t svc;
    sl_store_t s;
    sl_file_t fd;
    size_t n = 0;
    uint8_t b[4] = {1, 2, 3, 4};

    card_new(64);
    wrapped = sl_cf_emu_services(&cf);
    svc = wrapped;
    svc.close = w_close_once;
    memset(&fio, 0, sizeof(fio));
    CHECK(sl_fio_init(&fio, &svc) == SL_OK);
    memset(&s, 0, sizeof(s));
    CHECK(sl_store_init(&s, &fio) == SL_OK);

    fd = sl_store_file_open(&s, "OWN.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    CHECK(sl_store_file_write(&s, fd, b, sizeof(b), &n) == SL_OK && n == sizeof(b));
    g_close_fail_once = 1;
    CHECK(sl_store_file_close(&s, fd) == SL_ERR_IO);
    /* The service kept its fd; losing the SL handle would leak it with no way to retry. */
    CHECK(sl_store_files_live(&s) == 1 && s.close_retained == 1 && s.fio->close_retained == 1);
    CHECK(sl_cf_emu_open_handles(&cf) == 1);
    CHECK(sl_store_shutdown(&s) == SL_ERR_BUSY);
    CHECK(sl_store_file_close(&s, fd) == SL_OK);              /* retained and retried */
    CHECK(sl_store_files_live(&s) == 0 && sl_cf_emu_open_handles(&cf) == 0);
    CHECK(sl_store_shutdown(&s) == SL_OK);
}

/* SL-027: a capture signal inside a card call cannot be obeyed, so it must be reported and the
 * handle's output treated as untrusted (close says SL_ERR_IO), not silently counted as clean. */
static void test_store_handshake(void) {
    sl_fio_services_t svc;
    sl_store_t s;
    sl_file_t fd;
    size_t n = 0;
    uint8_t b[64];

    card_new(64);
    wrapped = sl_cf_emu_services(&cf);
    svc = wrapped;
    svc.write = w_signal_write;
    memset(&fio, 0, sizeof(fio));
    CHECK(sl_fio_init(&fio, &svc) == SL_OK);
    memset(&store, 0, sizeof(store));
    CHECK(sl_store_init(&store, &fio) == SL_OK);
    fd = sl_store_file_open(&store, "RACE.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    fill(b, sizeof(b), 8);
    g_signal_in_write = 1;
    g_handshake = -1;
    CHECK(sl_store_file_write(&store, fd, b, sizeof(b), &n) == SL_OK && n == sizeof(b));
    CHECK(g_handshake == 1);                     /* exclusion was lost inside the call */
    CHECK(store.exclusion_lost == 1 && store.suspect[fd] == 1);
    CHECK(cf.blocked == 0);                      /* the bytes did land, which is the problem */
    sl_store_set_capture(&store, 0);
    CHECK(sl_store_file_close(&store, fd) == SL_ERR_UNTRUSTED);  /* closed, not trustworthy */
    CHECK(sl_store_files_live(&store) == 0 && cf.blocked == 0);
    CHECK(sl_store_shutdown(&store) == SL_OK);

    /* A signal between calls is exact: the card is untouched. */
    card_new(64);
    memset(&fio, 0, sizeof(fio));
    wrapped = sl_cf_emu_services(&cf);
    CHECK(sl_fio_init(&fio, &wrapped) == SL_OK);
    memset(&s, 0, sizeof(s));
    CHECK(sl_store_init(&s, &fio) == SL_OK);
    fd = sl_store_file_open(&s, "CALM.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    CHECK(sl_store_set_capture(&s, 1) == 0);
    CHECK(sl_store_file_write(&s, fd, b, sizeof(b), &n) == SL_OK && n == sizeof(b));
    CHECK(sl_store_pending_bytes(&s) == sizeof(b) && cf.writes == 0);
    sl_store_set_capture(&s, 0);
    CHECK(sl_store_drain(&s) == SL_OK);
    CHECK(sl_store_file_close(&s, fd) == SL_OK);
    CHECK(cf.blocked == 0);
    CHECK(sl_store_shutdown(&s) == SL_OK);
}

/* The card is pulled immediately after SL creates its output: the first write cannot land. */
static int g_card_on_create;
static sl_status_t w_card_create(void *ctx, const char *path, int32_t *out_fd) {
    sl_status_t st = wrapped.create_excl(ctx, path, out_fd);
    if (st == SL_OK && g_card_on_create) {
        g_card_on_create = 0;
        cf.card = 0;
    }
    return st;
}

static void test_card_removal_cleanup(void) {
    static uint8_t ppm[256];
    sl_fio_services_t svc;
    size_t ppm_len;
    int id, steps = 0;

    card_new(2048);
    load_profiles();
    ppm_len = make_ppm(ppm, 8, 6);
    CHECK(sl_cf_emu_put(&cf, "A:/SL/IN.PPM", ppm, ppm_len) == SL_OK);
    wrapped = sl_cf_emu_services(&cf);
    svc = wrapped;
    svc.create_excl = w_card_create;
    mount_wrapped(&svc);
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);

    g_card_on_create = 1;
    id = sl_rt_submit_develop(&rt, "IN.PPM", "GONE.JPG");
    CHECK(id > 0);
    while (steps++ < 100000 && !sl_rt_idle(&rt)) (void)sl_rt_step(&rt);
    printf("  card removed: idle=%d live=%d last=%d\n", sl_rt_idle(&rt),
           sl_store_files_live(&ad.store), (int)rt.last_job_status);
    CHECK(!sl_rt_idle(&rt));                          /* the partial output cannot be removed */
    CHECK(sl_cf_emu_open_handles(&cf) == 0);          /* but no handle leaked */
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_IO && rt.running);

    cf.card = 1;                                      /* the card is back */
    CHECK(sl_cf_emu_size(&cf, "A:/SL/GONE.JPG") == 0);/* the partial output is still there */
    steps = 0;
    while (steps++ < 100000 && !sl_rt_idle(&rt)) (void)sl_rt_step(&rt);
    CHECK(sl_rt_idle(&rt));
    CHECK(sl_cf_emu_size(&cf, "A:/SL/GONE.JPG") == -1);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
}

/* SL-032: a save that cannot reach the media must leave the last valid slot intact. Three
 * faults: Canon owns the card (no write at all), a torn write, and a close failure whose data
 * may or may not have landed. No path may leave a corrupt configuration. */
static void test_config_faults(void) {
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    sl_config_t c;
    size_t n = 0;

    card_new(2048);
    load_profiles();
    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK);
    rt.cfg.profile_index = 6;
    rt.cfg_dirty = 1;
    CHECK(sl_rt_shutdown(&rt) == SL_OK);              /* slot A, sequence 1 */
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    /* Canon is recording: the save must not open, queue or truncate anything. A save with no
     * retained handle is abandoned at shutdown (its record is invalid, the live slot stands). */
    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == 0);
    rt.cfg.profile_index = 7;
    rt.cfg_dirty = 1;
    sl_30d_capture_signal(&ad, 1);
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_BUSY);
    CHECK(!rt.running && sl_store_pending_bytes(&ad.store) == 0);
    CHECK(sl_cf_emu_size(&cf, "A:/SL/SLCFG.B") == -1);          /* nothing was written */
    sl_30d_capture_signal(&ad, 0);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == 0 && rt.cfg.profile_index == 6);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);              /* clean: nothing to save */
    CHECK(sl_30d_shutdown(&ad) == SL_OK);

    /* A close failure retains the slot handle; the next shutdown closes it and commits. */
    wrapped = sl_cf_emu_services(&cf);
    {
        sl_fio_services_t svc = wrapped;
        svc.close = w_close_once;
        mount_wrapped(&svc);
    }
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg.profile_index == 6);
    rt.cfg.profile_index = 7;
    rt.cfg_dirty = 1;
    g_close_fail_once = 1;
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_IO);
    CHECK(rt.running && rt.cfg_fd >= 0);              /* the slot handle is still ours */
    CHECK(sl_rt_shutdown(&rt) == SL_OK);              /* close retried, record committed */
    CHECK(!rt.running);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/SLCFG.B", buf, sizeof(buf), &n) == SL_OK && n > 0);
    CHECK(sl_config_parse(&c, buf, n, NULL) == SL_CFG_OK && c.profile_index == 7 && c.sequence == 2);

    /* A torn write leaves the alternate slot invalid and the live slot intact. */
    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == 1 && rt.cfg.profile_index == 7);
    rt.cfg.profile_index = 0;
    rt.cfg_dirty = 1;
    cf.fail_write_after = cf.written + 5;
    CHECK(sl_rt_shutdown(&rt) == SL_ERR_IO);
    CHECK(!rt.running);                               /* no handle was retained: the save stops */
    cf.fail_write_after = -1;
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    mount();
    CHECK(sl_rt_init(&rt, &pf) == SL_OK && rt.cfg_slot == 1 && rt.cfg.profile_index == 7);
    CHECK(sl_rt_shutdown(&rt) == SL_OK);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
}

/* The 30D adapter's capture signal is the integration point the arbiter listens on. */
static void test_adapter_capture(void) {
    sl_30d_services_t svc;
    SlCapabilitySet c;
    sl_file_t fd;
    size_t n = 0, got = 0;
    uint8_t b[64], out[128];

    card_new(64);
    mount();
    c = caps();
    CHECK((c.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_SEEK | SL_CAP_FILE_READ_AT)));
    CHECK((c.flags & SL_CAP_FILE_SYNC) == 0);                  /* still disabled */
    CHECK((c.flags & (SL_CAP_FRAME_ACQUIRE | SL_CAP_RAW_CAPTURE | SL_CAP_EXPOSURE_INFO |
                      SL_CAP_TIMING)) == 0);                   /* unproven, never advertised */
    CHECK(!c.has_live_view && !c.has_full_field_preview && c.max_preview_fps == 0);
    CHECK(c.storage_flags == (SL_STORAGE_FS_MOUNTED | SL_STORAGE_FIO_AVAILABLE |
                              SL_STORAGE_NAMESPACE_SAFE | SL_STORAGE_CAPTURE_ARBITRATED |
                              SL_STORAGE_EXCLUSIVE_CREATE));
    CHECK((c.storage_flags & (SL_STORAGE_ATOMIC_RENAME | SL_STORAGE_DURABLE_SYNC)) == 0);
    CHECK((c.flags & SL_CAP_FILE_CREATE_EXCL) != 0);
    CHECK(c.max_path_bytes == SL_FIO_NAME_MAX);

    fill(b, sizeof(b), 4);
    fd = pf.file_open(pf.ctx, "SIG.BIN", SL_FILE_WRITE);
    CHECK(fd >= 0);
    sl_30d_capture_signal(&ad, 1);
    CHECK(ad.store.capture == 1 && ad.store.running);
    CHECK(pf.file_write(pf.ctx, fd, b, sizeof(b), &n) == SL_OK && n == sizeof(b));
    CHECK(ad.store.pending_bytes == sizeof(b) && cf.writes == 0);
    CHECK(pf.file_read(pf.ctx, fd, out, 1, &n) == SL_ERR_BUSY && n == 0);
    CHECK(pf.file_exists(pf.ctx, "SIG.BIN") == SL_ERR_BUSY);
    CHECK(sl_30d_shutdown(&ad) == SL_ERR_BUSY);                /* Canon owns the card */
    CHECK(ad.running && ad.has_fs);

    sl_30d_capture_signal(&ad, 0);
    CHECK(pf.file_exists(pf.ctx, "SIG.BIN") == SL_OK);         /* the next call drains first */
    CHECK(ad.store.pending_bytes == 0 && cf.writes == 1);
    CHECK(pf.file_close(pf.ctx, fd) == SL_OK);
    CHECK(sl_cf_emu_get(&cf, "A:/SL/SIG.BIN", out, sizeof(out), &got) == SL_OK && got == sizeof(b));
    CHECK(memcmp(out, b, sizeof(b)) == 0);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
    sl_30d_capture_signal(&ad, 1);                             /* no-op: stopped */
    CHECK(!ad.running && !ad.store.running && !ad.store.capture);

    /* No mounted filesystem: the signal is a no-op and the store never exists. */
    card_new(64);
    sl_30d_emu_init(&emu);
    emu.card = 0;
    svc = services();
    memset(&ad, 0, sizeof(ad));
    CHECK(sl_30d_init(&ad, &svc) == SL_OK && ad.has_fs == 0);
    pf = sl_30d_platform(&ad);
    sl_30d_capture_signal(&ad, 1);
    CHECK(!ad.store.running && !ad.store.capture);
    CHECK(pf.file_write(pf.ctx, 0, b, 1, &n) == SL_ERR_UNSUPPORTED && n == 0);
    CHECK(sl_30d_shutdown(&ad) == SL_OK);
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
    test_store_lifecycle();
    test_store_capture();
    test_store_queue();
    test_store_interrupt();
    test_store_failure();
    test_store_ownership();
    test_repro_interrupted_job();
    test_repro_output_race();
    test_repro_close_retained();
    test_store_handshake();
    test_card_removal_cleanup();
    test_config_faults();
    test_adapter_capture();
    test_cycles();
    if (cr2 && *cr2) test_raw_over_cf(cr2);
    else printf("SL_TEST_CR2 not set: RAW-over-CF test skipped\n");

    printf("test_cf: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
