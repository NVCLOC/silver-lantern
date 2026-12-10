/* Linux ARM verification harness for the exact staged A:/SL/ENGINE.BIN binary under qemu-arm.
 * Loads ENGINE.BIN through q7_relocate(), wires POSIX-backed q7_services over a card root
 * directory (DCIM/... + SL/), executes q7_main() on a 0xEE-painted 8 KiB stack to measure
 * true ARM dynamic stack depth, and supports cancel-at-row / session-lost-at-row / max-arena
 * controls while asserting zero card calls after Q7_LOST. Q7b: an emulated resident head and
 * q7_ui_state (diagnostic record, DEV action), a deterministic clock, job sequences
 * (develop / VIEW / module reload), and the module's preview BSS read via engine.syms.
 * Q8: job L runs the Develop Lab with a scripted user (--lab SCRIPT: stock digits 0-D to
 * dial to and dump, b/c/k for Glitch modes, n/t for sync or both, then S commit or M exit),
 * a playback selection (--photo DDD-FFFF),
 * an emulated YUV palette device, wall-clock preview timings, and export faults
 * (--dcim-full, --export-cancel K, --export-lost K).
 * Live View film preview: job F passes one YUV 4:2:2 frame (--lv-in, Y0 U Y1 V pairs) through
 * Q8_OP_LV_FILM twice (fit, then cached) and writes the result (--lv-out); --lv-off leaves the
 * Film preview option off. GPLv2. */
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
#include <time.h>
#include <unistd.h>

static int g_cancel_row = -1;
static int g_lost_row = -1;
static int g_lost_cube = 0;
static int g_is_lost = 0;
static unsigned g_calls_after_loss = 0;
static unsigned g_open_fds = 0;
static unsigned g_open_dirs = 0;
static int g_luma_only = 0;
static int g_block_second_paint = 0;
static int g_replace_palette_before_set = 0;
static const char *g_lv_in, *g_lv_out;
static int g_lv_off = 0;

static void note_card_call(void) {
    if (g_is_lost) g_calls_after_loss++;
}

static int s_open(const char *path, int flags, int mode) {
    note_card_call();
    if (g_lost_cube && strstr(path, "/SL/LOOK.SL3")) { g_is_lost = 1; return -1; }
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
static int g_dcim_full = 0;          /* --dcim-full: files created under DCIM take 64 KiB */
static unsigned char g_fd_dcim[4096];
static unsigned long g_fd_bytes[4096];
static unsigned g_dcim_creates = 0;
static int s_create(const char *path, int mode) {
    note_card_call();
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, mode ? mode : 0644);
    if (fd >= 0) {
        g_open_fds++;
        if (fd < 4096) { g_fd_dcim[fd] = strstr(path, "/DCIM/") != NULL; g_fd_bytes[fd] = 0; }
        if (strstr(path, "/DCIM/")) g_dcim_creates++;
    }
    return fd;
}
static int s_write(int fd, const void *buf, int n) {
    note_card_call();
    if (g_dcim_full && fd >= 0 && fd < 4096 && g_fd_dcim[fd]) {
        if (g_fd_bytes[fd] + (unsigned)n > 65536u) return -1;   /* the card is full */
        g_fd_bytes[fd] += (unsigned)n;
    }
    return (int)write(fd, buf, (size_t)n);
}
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
static void *s_alloc(unsigned bytes) {
    if (g_luma_only && bytes == Q7_THUMB_W * Q7_THUMB_H * 3u) return NULL;
    return malloc(bytes ? bytes : 1u);
}
static void s_free(void *p) { free(p); }

/* Q7b: an emulated resident head + q7_ui_state laid out exactly as in sl_r78_30d.c's S. */
static uint32_t g_res[(Q7_UI_OFFSET + sizeof(q7_ui_state)) / 4u];
static q7_resident_head *const g_head = (q7_resident_head *)g_res;
static q7_ui_state *const g_ui = (q7_ui_state *)((uint8_t *)g_res + Q7_UI_OFFSET);
static unsigned g_why = 0;      /* Q7_WHY_* bits a cancel reports */
static int g_job = 0;           /* cancel/loss only fire in job 0 */
static uint32_t g_ms = 0;

static uint32_t now_cb(void) { return g_ms; }

static double wall_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}
static uint32_t now_wall(void) { return (uint32_t)wall_ms(); }

/* Q8 lab emulation: the module's q8_lab (engine.syms), its command entry, the palette. */
static q8_lab_state *g_lab;
static void *g_entry;
static const char *g_script, *g_dump;
static unsigned g_step;
static double g_t0, g_t_dial, g_first = -1, g_sw_sum, g_sw_max;
static unsigned g_switches;
static uint8_t g_live[64], g_pal_calls;
static uint8_t *volatile *g_rgb_ptr;   /* module's q8_lab_rgb */
static int g_export_cancel = -1, g_export_lost = -1, g_export_checks;
static int g_block_paint = 0;          /* --block-paint: simulate repaint failure */
static uint8_t g_fb[192][296];         /* 4bpp panel framebuffer painted by Q7_OP_PAINT */
static void s_palette(const uint8_t *yuv) { memcpy(g_live, yuv, 64); g_pal_calls++; }
static int s_photo_dir = 0, s_photo_file = 0;
static int s_photo(unsigned *d, unsigned *f) {
    if (!s_photo_dir) return -1;
    *d = (unsigned)s_photo_dir; *f = (unsigned)s_photo_file;
    return 0;
}

static void send_cmd(unsigned cmd) {
    q7_cmd_arg a = {g_ui, g_ui->request, cmd};
    ((int (*)(unsigned, void *))g_entry)(Q7_OP_CMD, &a);
}

static uint8_t clip8(double v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5); }

/* Dump what the painted panel framebuffer shows (packed indices from g_fb through the live
 * YUV palette, 576x170), proving paint_lab actually rendered the preview on screen. */
static void dump_display(unsigned step) {
    if (!g_dump) return;
    char path[600];
    if (g_rgb_ptr && *g_rgb_ptr) {
        snprintf(path, sizeof path, "%s/pv_%02u_%X.ppm", g_dump, step, g_lab->shown);
        FILE *pf = fopen(path, "wb");
        if (pf) {
            fprintf(pf, "P6\n%u %u\n255\n", Q7_THUMB_W, Q7_THUMB_H);
            fwrite((const void *)*g_rgb_ptr, 1, Q7_THUMB_W * Q7_THUMB_H * 3u, pf);
            fclose(pf);
        }
    }
    snprintf(path, sizeof path, "%s/disp_%02u_%X.ppm", g_dump, step, g_lab->shown);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%u %u\n255\n", 2u * Q7_THUMB_W, Q7_THUMB_H);
    for (unsigned y = 0; y < Q7_THUMB_H; ++y) {
        for (unsigned x = 0; x < Q7_THUMB_W; ++x) {
            uint8_t px = g_fb[2u + y][4u + x];
            for (unsigned h = 0; h < 2u; ++h) {
                unsigned idx = h ? px & 15u : px >> 4;
                double yy = g_live[idx * 4 + 1], u = g_live[idx * 4 + 2] - 128.0, v = g_live[idx * 4 + 3] - 128.0;
                uint8_t rgb[3] = {clip8(yy + 1.402 * v), clip8(yy - 0.344136 * u - 0.714136 * v), clip8(yy + 1.772 * u)};
                fwrite(rgb, 1, 3, f);
            }
        }
    }
    fclose(f);
}

/* Exercise the same INFO/QCD handlers used on the camera. */
static void lab_select(unsigned target) {
    static const unsigned mask[] = {0x0Fu, 0x30u, 0xC0u, 0x00u};
    for (unsigned count = 0; count < Q8_LAB_FIELDS; ++count) {
        unsigned field = g_lab->field;
        for (unsigned k = 0; k < Q7_STOCKS + 1u && ((g_lab->selection ^ target) & mask[field]); ++k)
            send_cmd(field == Q8_LAB_SYNC ? 0x82Cu : 0x82Bu);
        send_cmd(0x829u);
    }
}

static unsigned lab_target(char c) {
    switch (c) {
    case 'b': return 0x10u; /* BRIDGE */
    case 'c': return 0x20u; /* CROSS */
    case 'k': return 0x30u; /* STUCK */
    case 'n': return 0x80u; /* sync only */
    case 't': return 0xA0u; /* CROSS plus sync */
    default: return (unsigned)(c >= 'A' ? 10 + c - 'A' : c - '0');
    }
}

static void lab_drive(void) {
    if (!g_lab || !g_script) return;
    char c = g_script[g_step];
    if (!c) return;
    if (c == 'S' || c == 'M') {
        if (!g_lab->show || g_lab->selection != g_lab->shown || g_lab->rendering) return;
        if (c == 'S' && g_replace_palette_before_set) g_live[1] ^= 128u;
        send_cmd(c == 'S' ? 0x812u : 0x80Fu);
        g_step++;
        return;
    }
    unsigned target = lab_target(c);
    if (g_lab->show && g_lab->shown == target && g_lab->selection == target && !g_lab->rendering) {
        double now = wall_ms();
        if (g_first < 0) g_first = now - g_t0;
        else { double sw = now - g_t_dial; g_sw_sum += sw; if (sw > g_sw_max) g_sw_max = sw; g_switches++; }
        dump_display(g_step);
        g_step++;
        return;
    }
    if (g_lab->show && g_lab->selection != target && g_lab->selection == g_lab->shown &&
        !g_lab->rendering) {
        g_t_dial = wall_ms();
        lab_select(target);
        if (c == 't') send_cmd(0x812u); /* SET on a stale preview must be ignored */
    }
}

static void emulate_repaint(void) {
    if (!g_ui->menu_dirty) return;
    g_ui->menu_dirty = 0;
    if (g_block_paint || (g_block_second_paint && g_lab && g_lab->render_gen == 2u)) {
        /* Negative test: simulate repaint failing while preview is requested, and inject SET
         * to prove ui.c never commits an unpainted preview. */
        if (g_lab && g_lab->show) send_cmd(0x812u);
        return;
    }
    if (g_lab && g_lab->show) {
        q7_prep_arg prep = {g_ui, 0, 0x10Cu, g_head->cmd_count, 0, g_head->draw_count};
        unsigned ink = (unsigned)((int (*)(unsigned, void *))g_entry)(Q7_OP_PREP, &prep);
        if (ink) {
            q7_paint_arg pa = {0, 0, ink, g_ui};
            for (unsigned r = 0; r < 192u; ++r) {
                pa.dst = g_fb[r];
                pa.row = r;
                ((int (*)(unsigned, void *))g_entry)(Q7_OP_PAINT, &pa);
            }
            g_head->draw_count++;
        }
    } else {
        g_head->draw_count++;
    }
}

static int check_cb(unsigned row) {
    if (g_is_lost) return Q7_LOST;
    g_ms += 3u;                  /* deterministic clock: 3 ms per check */
    if (g_lab) {
        static unsigned long watchdog;
        if (++watchdog > 4000000ul) return (int)(Q7_CANCEL | Q7_WHY_PANEL); /* script stalled */
        if (row >= (unsigned)g_ui->dev_prog + 64u) {
            g_ui->dev_prog = (uint16_t)row;
            g_ui->menu_dirty = 1;
        }
        emulate_repaint();
        lab_drive();
        /* the resident: a request moved by MENU/JUMP cancels the job */
        if (g_ui->request != g_ui->dev_req) return (int)(Q7_CANCEL | Q7_WHY_REQUEST);
        if (g_lab->phase == Q8_PH_EXPORT) {
            g_export_checks++;
            if (g_export_lost >= 0 && g_export_checks > g_export_lost) { g_is_lost = 1; return Q7_LOST; }
            if (g_export_cancel >= 0 && g_export_checks > g_export_cancel) return (int)(Q7_CANCEL | Q7_WHY_STOCK);
        }
        return Q7_GO;
    }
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
    unsigned output_size = Q8_SIZE_AUTO;
    int with_ui = 0;
    const char *jobs = "D", *syms = NULL;
    for (int i = 4; i < argc; ++i) {
        if (!strcmp(argv[i], "--max-arena") && i + 1 < argc) max_arena = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--cancel-at") && i + 1 < argc) g_cancel_row = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--lost-at") && i + 1 < argc) g_lost_row = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--lose-cube-open")) g_lost_cube = 1;
        else if (!strcmp(argv[i], "--why") && i + 1 < argc) g_why = (unsigned)strtoul(argv[++i], NULL, 16) & 0xF0u;
        else if (!strcmp(argv[i], "--ui")) with_ui = 1;
        else if (!strcmp(argv[i], "--full")) output_size = Q8_SIZE_FULL;
        else if (!strcmp(argv[i], "--fast")) output_size = Q8_SIZE_FAST;
        else if (!strcmp(argv[i], "--luma-only")) g_luma_only = 1;
        else if (!strcmp(argv[i], "--jobs") && i + 1 < argc) jobs = argv[++i];
        else if (!strcmp(argv[i], "--syms") && i + 1 < argc) syms = argv[++i];
        else if (!strcmp(argv[i], "--lab") && i + 1 < argc) g_script = argv[++i];
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) g_dump = argv[++i];
        else if (!strcmp(argv[i], "--photo") && i + 1 < argc) {
            if (sscanf(argv[++i], "%d-%d", &s_photo_dir, &s_photo_file) != 2) return 2;
        }
        else if (!strcmp(argv[i], "--dcim-full")) g_dcim_full = 1;
        else if (!strcmp(argv[i], "--export-cancel") && i + 1 < argc) g_export_cancel = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--export-lost") && i + 1 < argc) g_export_lost = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--block-paint")) g_block_paint = 1;
        else if (!strcmp(argv[i], "--block-second-paint")) g_block_second_paint = 1;
        else if (!strcmp(argv[i], "--replace-palette-before-set")) g_replace_palette_before_set = 1;
        else if (!strcmp(argv[i], "--lv-in") && i + 1 < argc) g_lv_in = argv[++i];
        else if (!strcmp(argv[i], "--lv-out") && i + 1 < argc) g_lv_out = argv[++i];
        else if (!strcmp(argv[i], "--lv-off")) g_lv_off = 1;
        else return 2;
    }
    long off_thumb = -1, off_out = -1, off_view = -1, off_lab = -1, off_rgb = -1;
    if (syms) {
        off_thumb = sym_offset(syms, "q7_thumb");
        off_out = sym_offset(syms, "q7_thumb_out");
        off_view = sym_offset(syms, "q7_viewing");
        off_lab = sym_offset(syms, "q8_lab");
        off_rgb = sym_offset(syms, "q8_lab_rgb");
        if (off_thumb < 0 || off_out < 0 || off_view < 0 || off_lab < 0) return 2;
    }

    void *entry = load_module(argv[1]);
    if (!entry) return 2;
    for (unsigned i = 0; i < 16u; ++i) {   /* a Canon-like neutral live palette */
        g_live[i * 4] = 0xFFu; g_live[i * 4 + 1] = (uint8_t)(i * 17u);
        g_live[i * 4 + 2] = g_live[i * 4 + 3] = 0x80u;
    }
    uint8_t live0[64];
    memcpy(live0, g_live, sizeof live0);

    q7_services svc = {
        .root = argv[2],
        .open = s_open, .read = s_read, .seek = s_seek, .close = s_close,
        .size = s_size, .create = s_create, .write = s_write, .remove = s_remove,
        .opendir = s_opendir, .readdir = s_readdir, .closedir = s_closedir,
        .alloc = s_alloc, .free = s_free, .dcache_flush = NULL,
        .uncached = 0, .heap = 0, .reserve = 0, .max_arena = max_arena,
        .now_ms = with_ui ? (g_script ? now_wall : now_cb) : NULL,
        .photo = s_photo, .palette = s_palette, .live_palette = g_live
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
        if (*j == 'F') {                 /* Live View film preview on one frame */
            if (!g_lv_in || !g_lv_out) return 2;
            FILE *fi = fopen(g_lv_in, "rb");
            if (!fi) return 2;
            fseek(fi, 0, SEEK_END);
            long bytes = ftell(fi);
            fseek(fi, 0, SEEK_SET);
            uint8_t *frame = malloc((size_t)bytes), *copy = malloc((size_t)bytes);
            void *work = aligned_alloc(8, Q8_LV_WORK);
            if (!frame || !copy || !work || bytes % 4 || fread(frame, 1, (size_t)bytes, fi) != (size_t)bytes) return 2;
            fclose(fi);
            memcpy(copy, frame, (size_t)bytes);
            memset(work, 0, Q8_LV_WORK);
            for (int i = 0; i < 9; ++i) {
                char c = argv[3][i];
                g_ui->opts[i] = (uint8_t)(c >= 'A' ? 10 + (c - 'A') : (c - '0'));
            }
            g_ui->lv_film = (uint8_t)!g_lv_off;
            q8_lv_arg la = {g_ui, frame, (uint32_t)(bytes / 4), 0, 0, work};
            double t0 = wall_ms();
            int r1 = ((int (*)(unsigned, void *))entry)(Q8_OP_LV_FILM, &la);
            double t1 = wall_ms();
            la.frame = copy;
            int r2 = ((int (*)(unsigned, void *))entry)(Q8_OP_LV_FILM, &la);
            double t2 = wall_ms();
            q8_lv_arg bad = la;
            bad.work = (uint8_t *)work + 4;
            int r3 = ((int (*)(unsigned, void *))entry)(Q8_OP_LV_FILM, &bad);
            FILE *fo = fopen(g_lv_out, "wb");
            if (!fo || fwrite(frame, 1, (size_t)bytes, fo) != (size_t)bytes) return 2;
            fclose(fo);
            printf("job=%d act=F status=%d first=%d cached=%d misaligned=%d same=%d fit_ms=%.1f frame_ms=%.1f\n",
                   g_job, r1 < 0 || r1 >= 0x100 ? r1 : 0, r1, r2, r3,
                   !memcmp(frame, copy, (size_t)bytes), t1 - t0, t2 - t1);
            rc = r1 >= 0x100 ? 1 : 0;
            free(frame); free(copy); free(work);
            g_job++;
            continue;
        }
        if (*j != 'D' && *j != 'V' && *j != 'L') return 2;
        if (*j == 'L' && (!with_ui || !syms || !g_script)) return 2;
        g_entry = entry;
        g_lab = *j == 'L' ? (q8_lab_state *)((uint8_t *)entry + off_lab) : NULL;
        g_rgb_ptr = syms && off_rgb >= 0 ? (uint8_t *volatile *)((uint8_t *)entry + off_rgb) : NULL;
        g_step = 0; g_first = -1; g_sw_sum = g_sw_max = 0; g_switches = 0; g_export_checks = 0;
        g_pal_calls = 0; g_dcim_creates = 0;
        memset(g_fb, 0, sizeof g_fb);
        if (with_ui) {
            g_ui->dev_prog = 0;
            g_ui->menu_dirty = 0;
            g_ui->diag_flags = (uint8_t)((g_ui->diag_flags & ~Q8_SIZE_MASK) | output_size);
        }
        memcpy(g_live, live0, sizeof live0);
        g_t0 = wall_ms();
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
            g_ui->dev_act = *j == 'V' ? Q7_ACT_VIEW : *j == 'L' ? Q8_ACT_LAB : Q7_ACT_DEVELOP;
            g_ui->dev_busy = 1;          /* q7_run_develop sets it for the whole job */
            ctx.ui = g_ui;
        }
        memset(stk, 0xEE, TEST_STACK);
        int (*fn)(unsigned, void *) = entry;
        rc = call_on_stack(fn, Q7_OP_DEVELOP, &ctx, stk + TEST_STACK);
        if (with_ui) g_ui->dev_busy = 0;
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
        if (*j == 'D' && syms) {        /* DEVELOP LATEST's DCIM copy (q8_lab fields) */
            const q8_lab_state *ls = (const q8_lab_state *)((uint8_t *)entry + off_lab);
            printf(" dir=%u file=%u latest=%u out_file=%u dcim_creates=%u",
                   ls->dir, ls->file, ls->latest, ls->out_file, g_dcim_creates);
        }
        if (g_lab) {
            printf(" lab_first_ms=%.0f lab_switch_avg_ms=%.0f lab_switch_max_ms=%.0f switches=%u "
                   "renders=%u phase=%u dir=%u file=%u latest=%u out_file=%u palette_calls=%u "
                   "palette_restored=%d dcim_creates=%u steps=%u mod_first=%u mod_switch=%u "
                   "render_gen=%u painted_gen=%u commit=%u",
                   g_first, g_switches ? g_sw_sum / g_switches : 0.0, g_sw_max, g_switches,
                   g_lab->renders, g_lab->phase, g_lab->dir, g_lab->file, g_lab->latest, g_lab->out_file,
                   g_pal_calls, !memcmp(g_live, live0, sizeof live0), g_dcim_creates, g_step,
                   g_lab->t_first, g_lab->t_switch, g_lab->render_gen, g_lab->painted_gen, g_lab->commit);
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
