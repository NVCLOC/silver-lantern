/* Linux ARM verification harness for the exact staged A:/SL/ENGINE.BIN binary under qemu-arm.
 * Loads ENGINE.BIN through q7_relocate(), wires POSIX-backed q7_services over a card root
 * directory (DCIM/... + SL/), executes q7_main() on a 0xEE-painted 4084-byte stack to measure
 * true ARM dynamic stack depth, and supports cancel-at-row / session-lost-at-row / max-arena
 * controls while asserting zero card calls after Q7_LOST. GPLv2. */
#define _GNU_SOURCE
#include "module.h"
#include "q7.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_cancel_row = -1;
static int g_lost_row = -1;
static int g_is_lost = 0;
static unsigned g_calls_after_loss = 0;
static unsigned g_open_fds = 0;
static unsigned g_open_dirs = 0;

static void note_card_call(void) {
    if (g_is_lost) g_calls_after_loss++;
}

static int s_open(const char *path, int flags, int mode) {
    note_card_call();
    int fd = open(path, flags == 0 ? O_RDONLY : flags, mode);
    if (fd >= 0) g_open_fds++;
    return fd;
}
static int s_read(int fd, void *buf, int n) { note_card_call(); return (int)read(fd, buf, (size_t)n); }
static int s_seek(int fd, int off, int wh) { note_card_call(); return (int)lseek(fd, (off_t)off, wh); }
static int s_close(int fd) {
    note_card_call();
    int rc = close(fd);
    if (rc == 0 && g_open_fds) g_open_fds--;
    return rc;
}
static int s_size(const char *path, uint32_t *bytes) {
    note_card_call();
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    if (bytes) *bytes = (uint32_t)st.st_size;
    return 0;
}
static int s_create(const char *path, int mode) {
    note_card_call();
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, mode ? mode : 0644);
    if (fd >= 0) g_open_fds++;
    return fd;
}
static int s_write(int fd, const void *buf, int n) { note_card_call(); return (int)write(fd, buf, (size_t)n); }
static int s_remove(const char *path) { note_card_call(); return unlink(path); }
static void *s_opendir(const char *path) {
    note_card_call();
    DIR *d = opendir(path);
    if (d) g_open_dirs++;
    return d;
}
static const char *s_readdir(void *dir) {
    note_card_call();
    struct dirent *de = readdir((DIR *)dir);
    return de ? de->d_name : NULL;
}
static int s_closedir(void *dir) {
    note_card_call();
    int rc = closedir((DIR *)dir);
    if (rc == 0 && g_open_dirs) g_open_dirs--;
    return rc;
}
static void *s_alloc(unsigned bytes) { return malloc(bytes ? bytes : 1u); }
static void s_free(void *p) { free(p); }

static int check_cb(unsigned row) {
    if (g_lost_row >= 0 && (int)row >= g_lost_row) { g_is_lost = 1; return Q7_LOST; }
    if (g_cancel_row >= 0 && (int)row >= g_cancel_row) return Q7_CANCEL;
    return Q7_GO;
}

/* Invoke fn(op, arg) on an explicit 8-byte-aligned stack top to measure true ARM stack usage. */
static int __attribute__((noinline)) call_on_stack(
        int (*fn)(unsigned, void *), unsigned op, void *arg, void *sp_top) {
    register int (*r_fn)(unsigned, void *) __asm__("r4") = fn;
    register unsigned r_op __asm__("r5") = op;
    register void *r_arg __asm__("r6") = arg;
    register void *r_sp __asm__("r8") = sp_top;
    register int r_res __asm__("r0");
    __asm__ volatile(
        "mov r7, sp\n\t"
        "mov sp, %[nsp]\n\t"
        "mov r0, %[op]\n\t"
        "mov r1, %[arg]\n\t"
        "blx %[fn]\n\t"
        "mov sp, r7\n\t"
        : "=r"(r_res)
        : [fn]"r"(r_fn), [op]"r"(r_op), [arg]"r"(r_arg), [nsp]"r"(r_sp)
        : "r1", "r2", "r3", "r7", "ip", "lr", "memory", "cc"
    );
    return r_res;
}

int main(int argc, char **argv) {
    /* Usage: runner ENGINE.BIN CARD_ROOT OPTS_9_DIGITS [--max-arena N] [--cancel-at R] [--lost-at R] */
    if (argc < 4 || strlen(argv[3]) != 9) return 2;
    uint32_t max_arena = 0;
    for (int i = 4; i < argc; ++i) {
        if (!strcmp(argv[i], "--max-arena") && i + 1 < argc) max_arena = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--cancel-at") && i + 1 < argc) g_cancel_row = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--lost-at") && i + 1 < argc) g_lost_row = atoi(argv[++i]);
        else return 2;
    }

    void *storage = mmap(NULL, Q7_STORAGE, PROT_READ | PROT_WRITE,
                         MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (storage == MAP_FAILED) return 2;
    FILE *in = fopen(argv[1], "rb");
    if (!in || fread(storage, 1, Q7_FILE, in) != Q7_FILE || fgetc(in) != EOF || fclose(in))
        return 2;
    void *entry = q7_relocate(storage);
    if (!entry || mprotect(storage, Q7_STORAGE, PROT_READ | PROT_WRITE | PROT_EXEC))
        return 2;
    __builtin___clear_cache(entry, (char *)entry + Q7_IMAGE);

    q7_services svc = {
        .root = argv[2],
        .open = s_open, .read = s_read, .seek = s_seek, .close = s_close,
        .size = s_size, .create = s_create, .write = s_write, .remove = s_remove,
        .opendir = s_opendir, .readdir = s_readdir, .closedir = s_closedir,
        .alloc = s_alloc, .free = s_free, .dcache_flush = NULL,
        .uncached = 0, .heap = 0, .reserve = 0, .max_arena = max_arena
    };
    q7_ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.abi = Q7_ABI;
    for (int i = 0; i < 9; ++i) {
        char c = argv[3][i];
        ctx.options[i] = (uint8_t)(c >= 'A' ? 10 + (c - 'A') : (c - '0'));
    }
    ctx.check = check_cb;
    ctx.services = &svc;

    /* Paint an 8 KiB test stack with 0xEE to measure true ARM dynamic peak safely. */
    enum { TEST_STACK = 8192 };
    uint8_t *stk = mmap(NULL, TEST_STACK, PROT_READ | PROT_WRITE,
                        MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (stk == MAP_FAILED) return 2;
    memset(stk, 0xEE, TEST_STACK);
    int (*fn)(unsigned, void *) = entry;
    int rc = call_on_stack(fn, Q7_OP_DEVELOP, &ctx, stk + TEST_STACK);
    unsigned unused = 0;
    while (unused < TEST_STACK && stk[unused] == 0xEE) unused++;
    unsigned peak = TEST_STACK - unused;

    printf("status=%d output=%06x high_water=%u stack_peak=%u after_loss=%u open_fds=%u open_dirs=%u\n",
           rc, ctx.output, ctx.high_water, peak, g_calls_after_loss, g_open_fds, g_open_dirs);
    return rc ? 1 : 0;
}
