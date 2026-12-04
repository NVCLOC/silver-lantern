/* Linux ARM verification harness for the exact staged A:/SL/ENGINE.BIN binary under qemu-arm.
 * Loads ENGINE.BIN through q7_relocate(), wires POSIX-backed q7_services over a card root
 * directory (DCIM/... + SL/), executes q7_main() on a 0xEE-painted 8 KiB stack to measure
 * true ARM dynamic stack depth, and supports cancel-at-row / session-lost-at-row / max-arena
 * controls while asserting zero card calls after Q7_LOST. Q7b: an emulated resident head and
 * q7_ui_state (diagnostic record, DEV action), a deterministic clock, job sequences
 * (develop / VIEW / module reload), and the module's preview BSS read via engine.syms. GPLv2. */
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

/* Q7b: an emulated resident head + q7_ui_state laid out exactly as in sl_r78_30d.c's S. */
static uint32_t g_res[(Q7_UI_OFFSET + sizeof(q7_ui_state)) / 4u];
static q7_resident_head *const g_head = (q7_resident_head *)g_res;
static q7_ui_state *const g_ui = (q7_ui_state *)((uint8_t *)g_res + Q7_UI_OFFSET);
static unsigned g_why = 0;      /* Q7_WHY_* bits a cancel reports */
static int g_job = 0;           /* cancel/loss only fire in job 0 */
static uint32_t g_ms = 0;

static uint32_t now_cb(void) { return g_ms; }

static int check_cb(unsigned row) {
    g_ms += 3u;                  /* deterministic clock: 3 ms per check */
    if (g_job == 0 && g_lost_row >= 0 && (int)row >= g_lost_row) { g_is_lost = 1; return Q7_LOST; }
    if (g_job == 0 && g_cancel_row >= 0 && (int)row >= g_cancel_row) {
        if (g_why & Q7_WHY_REQUEST) {  /* what the resident observer does on MENU */
            g_ui->request = g_ui->dev_req + 1u;
            g_ui->last_cmd = 0x80Fu;
            g_head->cmd_count++;
        }
        return (int)(Q7_CANCEL | g_why);
    }
    return Q7_GO;
}

static uint32_t fnv1a(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

/* Offsets of module BSS symbols from engine.syms (nm -n of engine.elf, linked at 0). */
static long sym_offset(const char *syms, const char *name) {
    FILE *f = fopen(syms, "r");
    if (!f) return -1;
    char line[256], type, sym[200];
    unsigned long addr;
    long found = -1;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%lx %c %199s", &addr, &type, sym) == 3 && !strcmp(sym, name)) found = (long)addr;
    fclose(f);
    return found;
}

static void *g_storage;

static void *load_module(const char *path) {
    if (g_storage) munmap(g_storage, Q7_STORAGE);
    g_storage = mmap(NULL, Q7_STORAGE, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (g_storage == MAP_FAILED) return NULL;
    FILE *in = fopen(path, "rb");
    if (!in || fread(g_storage, 1, Q7_FILE, in) != Q7_FILE || fgetc(in) != EOF || fclose(in))
        return NULL;
    void *entry = q7_relocate(g_storage);
    if (!entry || mprotect(g_storage, Q7_STORAGE, PROT_READ | PROT_WRITE | PROT_EXEC))
        return NULL;
    __builtin___clear_cache(entry, (char *)entry + Q7_IMAGE);
    return entry;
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
    /* Usage: runner ENGINE.BIN CARD_ROOT OPTS_9_DIGITS [--max-arena N] [--cancel-at R]
     *        [--lost-at R] [--why HEX] [--ui] [--jobs SEQ] [--syms engine.syms]
     * --ui passes ctx.ui (emulated resident head + q7_ui_state) and a clock; --jobs runs
     * D (develop), V (VIEW), R (reload the module: fresh BSS) and X (delete every .THM in CARD/SL)
     * in order on one process; one result line per D/V job. Exit status: the last job's
     * (0 done, 1 failed). */
    if (argc < 4 || strlen(argv[3]) != 9) return 2;
    uint32_t max_arena = 0;
    int with_ui = 0;
    const char *jobs = "D", *syms = NULL;
    for (int i = 4; i < argc; ++i) {
        if (!strcmp(argv[i], "--max-arena") && i + 1 < argc) max_arena = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--cancel-at") && i + 1 < argc) g_cancel_row = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--lost-at") && i + 1 < argc) g_lost_row = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--why") && i + 1 < argc) g_why = (unsigned)strtoul(argv[++i], NULL, 16) & 0xF0u;
        else if (!strcmp(argv[i], "--ui")) with_ui = 1;
        else if (!strcmp(argv[i], "--jobs") && i + 1 < argc) jobs = argv[++i];
        else if (!strcmp(argv[i], "--syms") && i + 1 < argc) syms = argv[++i];
        else return 2;
    }
    long off_thumb = -1, off_out = -1, off_view = -1;
    if (syms) {
        off_thumb = sym_offset(syms, "q7_thumb");
        off_out = sym_offset(syms, "q7_thumb_out");
        off_view = sym_offset(syms, "q7_viewing");
        if (off_thumb < 0 || off_out < 0 || off_view < 0) return 2;
    }

    void *entry = load_module(argv[1]);
    if (!entry) return 2;

    q7_services svc = {
        .root = argv[2],
        .open = s_open, .read = s_read, .seek = s_seek, .close = s_close,
        .size = s_size, .create = s_create, .write = s_write, .remove = s_remove,
        .opendir = s_opendir, .readdir = s_readdir, .closedir = s_closedir,
        .alloc = s_alloc, .free = s_free, .dcache_flush = NULL,
        .uncached = 0, .heap = 0, .reserve = 0, .max_arena = max_arena,
        .now_ms = with_ui ? now_cb : NULL
    };
    g_head->window = 0x5A5A0000u;
    g_head->cmd_count = 40u;
    g_head->draw_count = 7u;

    /* Paint an 8 KiB test stack with 0xEE to measure true ARM dynamic peak safely. */
    enum { TEST_STACK = 8192 };
    uint8_t *stk = mmap(NULL, TEST_STACK, PROT_READ | PROT_WRITE,
                        MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (stk == MAP_FAILED) return 2;
    int rc = 0;
    for (const char *j = jobs; *j; ++j) {
        if (*j == 'R') {
            if (!(entry = load_module(argv[1]))) return 2;
            continue;
        }
        if (*j == 'X') {                 /* the card loses every A:/SL preview (harness only) */
            char dir[512], path[1024];
            snprintf(dir, sizeof dir, "%s/SL", argv[2]);
            DIR *d = opendir(dir);
            for (struct dirent *de; d && (de = readdir(d));) {
                size_t n = strlen(de->d_name);
                if (n > 4 && !strcmp(de->d_name + n - 4, ".THM")) {
                    snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
                    unlink(path);
                }
            }
            if (d) closedir(d);
            continue;
        }
        if (*j != 'D' && *j != 'V') return 2;
        g_is_lost = 0;                   /* each job runs in a fresh resident card session */
        g_calls_after_loss = 0;
        g_open_fds = g_open_dirs = 0;    /* a LOST job's handles stay open by design */
        q7_ctx ctx;
        memset(&ctx, 0, sizeof ctx);
        ctx.abi = Q7_ABI;
        for (int i = 0; i < 9; ++i) {
            char c = argv[3][i];
            ctx.options[i] = (uint8_t)(c >= 'A' ? 10 + (c - 'A') : (c - '0'));
        }
        ctx.check = check_cb;
        ctx.services = &svc;
        if (with_ui) {                   /* the resident's SET on the DEV tab */
            g_ui->request = g_ui->dev_req = 2u * (unsigned)g_job + 1u;
            g_ui->dev_act = *j == 'V' ? Q7_ACT_VIEW : Q7_ACT_DEVELOP;
            ctx.ui = g_ui;
        }
        memset(stk, 0xEE, TEST_STACK);
        int (*fn)(unsigned, void *) = entry;
        rc = call_on_stack(fn, Q7_OP_DEVELOP, &ctx, stk + TEST_STACK);
        unsigned unused = 0;
        while (unused < TEST_STACK && stk[unused] == 0xEE) unused++;
        unsigned peak = TEST_STACK - unused;

        printf("job=%d act=%c status=%d output=%06x high_water=%u stack_peak=%u after_loss=%u "
               "open_fds=%u open_dirs=%u", g_job, *j, rc, ctx.output, ctx.high_water, peak,
               g_calls_after_loss, g_open_fds, g_open_dirs);
        if (with_ui) {
            printf(" flags=%02x diag=", g_ui->diag_flags);
            for (unsigned i = 0; i < Q7D_WORDS; ++i) printf(i ? ",%08x" : "%08x", g_ui->sys[i]);
        }
        if (syms) {
            const uint8_t *base = entry;
            printf(" thumb_out=%06x viewing=%u thumb_fnv=%08x",
                   *(const volatile uint32_t *)(base + off_out), *(const volatile uint8_t *)(base + off_view),
                   fnv1a(base + off_thumb, Q7_THUMB_W * Q7_THUMB_H));
        }
        printf("\n");
        g_job++;
    }
    return rc ? 1 : 0;
}
