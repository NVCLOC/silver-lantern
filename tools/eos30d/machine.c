/* Virtual EOS 30D for qemu-system-arm. Emulator-only RAM image. GPLv2.
 * The ROM copy and guest RAM never leave the temporary virtual machine.
 * Low RAM is the ARM946 startup snapshot. ARM926 section mappings provide the
 * ROM address and the second SDRAM view. No hardware or host filesystem I/O. */
#include <stdint.h>
#include <string.h>
#include "q7.h"
#include "lvprobe.h"
#include "symbols.h"

typedef uint32_t u32;
#define W(a) (*(volatile u32 *)(a))
#define B(a) (*(volatile uint8_t *)(a))
#define CALL(a) ((u32 (*)())(a))
#define LOCK W(0x1ca4)
#define STATE W(0x27160)
#define LCD W(0x8d68)
#define NOW W(0xe01c)
#define UI ((q7_ui_state *)(RESIDENT + Q7_UI_OFFSET))
#define STEP() CALL(STEP_ADDR | 1)()
#define LV_BASE 0x01000000
#define CAP 0x110000
#define REC 0x110080
#define QUEUE 0x1100c0
#define FRAME (1080 * 240)
#define RECORD 0x900000
#define SENSOR 0x2000000
#define SCAN 0x3400000

enum { NORMAL, CANCEL, READ_ERROR, HALF_PRESS, STUCK, BAD_SLOT, DEFERRED, OLD_POST, POWER_OFF,
       MENU_CANCEL, PLAY_CANCEL, ALREADY_LIVE };

/* The supervisor reads these words only after done is published. */
static volatile struct {
    u32 done, stage, fault, mode, frames, file_bytes, starts, stops, raised, lowered;
    u32 last_task, last_act, status, wakeups, last_plane, fallback, samples, request;
} *const trace = (void *)0xb00000;
#define CHECK(x) do { if (!(x)) finish(__LINE__); } while (0)
static __attribute__((noreturn)) void finish(u32 code) {
    trace->fault = code;
    trace->done = 1;
    for (;;) __asm__ volatile("nop");
}

__asm__(".section .entry,\"ax\"\n.global _start\n_start: ldr sp, =0x600000\n"
        "b machine\n.ltorg\n.text\n"
        /* Switch between sl_task and the ROM LiveviewImage task at event waits. */
        "swap_task: push {r4-r11,lr}\nstr sp,[r0]\nldr sp,[r1]\npop {r4-r11,pc}\n"
        "trap: ldr r0,=0xb00000\nstr lr,[r0,#8]\nmov r1,#1\nstr r1,[r0]\nb .\n.ltorg");
extern void swap_task(u32 *, u32 *);
extern void trap(void);

static void map_ram(void) {
    volatile u32 *table = (void *)0x500000;
    for (u32 i = 0; i < 64; ++i) {
        table[i] = (i << 20) | 0xc02;
        if (i < 32) table[0x100 + i] = table[i];
    }
    /* One GPIO page for Canon's CFLampOn/Off. Leave adjacent pages unmapped. */
    table[0xc02] = 0x504001;
    W(0x504000 + 0x20 * 4) = 0xc00ff2;
    for (u32 i = 0; i < 4; ++i) table[0xff8 + i] = table[48 + i];
    __asm__ volatile("mcr p15,0,%0,c2,c0,0\n"
                     "mcr p15,0,%1,c3,c0,0\n"
                     "mcr p15,0,%2,c1,c0,0\n"
                     "nop\nnop\nnop" :: "r"(table), "r"(3), "r"(0x71) : "memory");
    for (u32 i = 0; i < 32; i += 4)
        W(i) = 0xea000000 | ((((u32)trap - i - 8) >> 2) & 0xffffff);
}

/* Redirect service calls in the private, hash-checked ROM copy only. */
static void hook(u32 addr, void *fn) {
    int delta = (u32)fn - addr - 8;
    CHECK(!(delta & 3) && delta < 0x2000000 && delta >= -0x2000000);
    W(addr) = 0xea000000 | ((delta >> 2) & 0xffffff);
}
static u32 ok(void) { return 0; }
static u32 handle(void) { return 0x120000; }
static u32 tick_rate(void) { return 100; }
static u32 available(void) { return 1; }
static u32 missing(void) { return ~0u; }
static void unexpected(void) { finish(__LINE__); }

static u32 allocations, heap_top = 0x240000, pos, fd;
static u32 alloc(u32 heap, u32 bytes) {
    CHECK(heap == 0x210000 && bytes && bytes < 0x81000);
    u32 p = heap_top;
    heap_top += (bytes + 31) & ~31;
    CHECK(heap_top < 0x400000);
    ++allocations;
    return p;
}
static void release(u32 heap, u32 p) {
    CHECK(heap == 0x210000 && p >= 0x240000 && p < heap_top && allocations);
    W(p) = 0xdddddddd; /* allocator reuse after preemption */
    if (!--allocations) heap_top = 0x240000;
}
static void cf_check(void) { CHECK(!(W(REC + 8) & 1)); }
static u32 open_file(const char *name) {
    cf_check();
    CHECK(!fd && !strcmp(name, "A:/SL/ENGINE.BIN"));
    pos = 0;
    return fd = 3;
}
static u32 read_file(u32 f, void *dst, u32 n) {
    cf_check();
    CHECK(fd == 3 && f == fd);
    if (n > MOD_LEN - pos) n = MOD_LEN - pos;
    memcpy(dst, (void *)(0x800000 + pos), n);
    pos += n;
    return n;
}
static u32 create_file(const char *name) {
    cf_check();
    CHECK(!(STATE & 0x600));
    CHECK(!fd && !strcmp(name, "A:/SL/LVPRB00.BIN") && !trace->file_bytes);
    return fd = 4;
}
static u32 write_file(u32 f, void *src, u32 n) {
    cf_check();
    CHECK(fd == 4 && f == fd && n <= 4096 && trace->file_bytes + n < 0x110000);
    memcpy((void *)(RECORD + trace->file_bytes), src, n);
    trace->file_bytes += n;
    return n;
}
static u32 close_file(u32 f) {
    cf_check();
    CHECK(fd && fd == f);
    return fd = 0;
}

static u32 main_sp, worker_sp, live_task, raw_task, end_task, defect_task, busy, stop, target;
static u32 flag_new(void) {
    static u32 next = 0x114000;
    next += 64;
    CHECK(next < 0x119000);
    W(next) = 5;
    return next;
}
static u32 set_flag(u32 p, u32 mask) { W(p + 8) |= mask; return 0; }
static u32 clear_flag(u32 p, u32 mask) { W(p + 8) &= ~mask; return 0; }
static u32 shared(u32 bytes, u32 type) {
    CHECK(!busy && type == 3 && (bytes == 0xc29238 || bytes == 0xc2b538));
    return busy = 0x125000;
}
static u32 shared_data(u32 h) { CHECK(busy && h == busy); return LV_BASE; }
static void shared_free(u32 h) { CHECK(busy && h == busy); busy = 0; }

static u32 spawn(u32 name, u32 prio, u32 stack, u32 entry) {
    (void)name; (void)stack;
    trace->last_task = entry;
    switch (entry) {
    case 0xffa05d20: CHECK(prio == 25); live_task = entry; break;
    case 0xffa06278: CHECK(prio == 25); end_task = entry; break;
    case 0xff81d144: CHECK(prio == 21); defect_task = entry; break;
    case 0xffa09e98: CHECK(prio == 29 && !raw_task); raw_task = entry; break;
    default: unexpected();
    }
    return 0x124000;
}

/* The virtual MPU only lets light reach the sensor after the real cleaning
 * handler has sent 60/1/0. 51 represents a return to the IDLE screen. */
static u32 mpu(u32 op, u32 n, u32 value) {
    trace->request = op;
    if (op == 0x60 && n == 1) {
        if (!value) ++trace->raised;
        else ++trace->lowered;
    }
    if (op == 0x50 || op == 0x51) {
        W(0x1e90) = op == 0x50 ? W(0xfedc) : 0;
        LCD = op == 0x50;
    }
    return 0;
}
/* MainCtrl runs at priority 21 and can consume a post before sl_task (30)
 * resumes. The real queue loop blocks again in ReceiveMessageQueue. */
static u32 caller_sp, ctrl_sp, queue_index;
static u32 receive(u32 q, u32 *index) {
    (void)q;
    if (!queue_index) swap_task(&ctrl_sp, &caller_sp);
    CHECK(queue_index);
    *index = queue_index - 1;
    queue_index = 0;
    return 0;
}
static u32 message(u32 q, u32 index) {
    (void)q;
    CHECK(index < 100 && !queue_index);
    u32 addr = 0xfa20 + index * 12;
    u32 type = W(addr), act = W(addr + 4);
    trace->last_act = act;
    if (type == 4) {
        CHECK(act == 0x83 || act == 0x84);
        if (act == 0x83) ++trace->starts;
        else ++trace->stops;
    } else CHECK(type == 6);
    if (!ctrl_sp) {
        ctrl_sp = 0x640000 - 36;
        W(ctrl_sp + 32) = 0xff81b470;
    }
    queue_index = index + 1;
    swap_task(&caller_sp, &ctrl_sp);
    return 0;
}

/* Host mailbox. Publish a checkpoint only after the frame and controls are
 * ready. The host can pause QEMU here without advancing the camera clock. */
static u32 input(u32 phase) {
    W(0xb00100) = phase;
    while (W(0xb00100)) {}
    return W(0xb00104);
}

/* Model the GUI event service and property replies. Canon decides which
 * replies lead to the error box and which allow the cleaning dialog. */
static u32 callback, dialog, prop61, prop64, errors;
static void subscribe(u32 id, u32 fn) { CHECK(!id); callback = fn; }
static u32 property(u32 id) { CHECK(id == 0x61 || id == 0x64); return id == 0x61 ? prop61 : prop64; }
static u32 make_dialog(u32 a, u32 b, u32 handler, u32 id) {
    CHECK(!a && !b && id == 0x5d);
    dialog = handler;
    return handle();
}
static void show_error(u32 id) { CHECK(id == 0x9c); ++errors; }
static void gui_event(u32 id) { CHECK(id == 0x4d); CALL(W(0x43d8))(); }
static void open_dialog(u32 previous, u32 create) {
    (void)previous;
    CHECK(create == 0xff8683d8);
    CALL(create)();
}
static void cleaning(u32 a, u32 b, u32 action) {
    prop61 = a; prop64 = b;
    callback = dialog = 0;
    u32 old = errors;
    CALL(0xff86823c)();
    CHECK(trace->request == 0x62 && !LOCK && callback == 0xff8682b4);
    CALL(callback)(0, 0, 0, 0);
    if (!action) {
        CHECK(errors == old + 1 && !dialog && !LOCK);
        return;
    }
    CHECK(errors == old && dialog == 0xff867fc4);
    if (action == 2) {
        action = input(2);
        CHECK(action == 1 || action == 2);
    }
    CALL(dialog)(0, 0, action);
}

static void repaint(u32 win, u32 prev, int x, int y, int w, int h) {
    (void)prev;
    if (win != W(RESIDENT)) return;
    W(0x5c58) = win;
    W(0x5c5c) = handle();
    CALL(W(win + 0x20))(win, W(win + 0x24), x, y, w, h);
    W(0x5c58) = W(0x5c5c) = 7;
}
static void palette(const void *p) { memcpy((void *)0x1b908, p, 64); }

static void install(void) {
    /* Same parked recorder, window manager and idle capture state as the R78 fixture. */
    W(0xe014) = 0;
    STATE = 2;
    W(0x1c88) = 0;   /* normal IDLE accepts the Menu close request */
    W(0x1e98) = 0xff81b7c4;
    W(0x13c4c) = 0xff90fe94;
    W(0x5c50) = 0x1234;
    W(0x5c54) = 0x110300;
    W(0x5950) = 0x110400;
    W(0x5958) = 0x110500;
    W(0x5c2c) = 1;
    W(0x1ea0) = W(0x5c48) = W(0x5c4c) = 0x220000;
    W(0x220000) = 0x1234;
    W(0x220004) = 1;
    W(0x220018) = 720;
    W(0x22001c) = 480;
    W(0x220020) = 0xff825d18;
    W(0x5c34) = 0x111000;
    W(0x111000) = W(0x5c18) = 0xabcd;
    W(0x111004) = 721;
    W(0x111008) = 720;
    W(0x11100c) = 240;
    W(0x111010) = 0x700000;
    W(0xdfa8) = 0x210000;
    W(0x210020) = 0x200000;
    W(0x286e0) = CAP;
    W(CAP) = W(REC) = 5;
    W(CAP + 8) = 0x10c;
    W(0x280e0) = REC;
    W(REC + 8) = 3;
    W(0x27700) = QUEUE;
    W(QUEUE) = 4;
    W(QUEUE + 16) = 0x110120;
    W(0x110124) = QUEUE + 16;
    W(0x1175c) = 0x110040;
    W(0x1bb54) = 0x1bb50;
    W(0x8d58) = 0x110380;
    W(0x8b44 + 0xdc) = 0x110384;
    W(0x8b44 + 0xec) = 0x110388;
    CHECK(!STEP() && W(0x13c4c) == OBSERVER);  /* resident ROM fingerprint before hooks */
}

static void key(u32 cmd) {
    CALL(OBSERVER)(cmd, 0);
    if (W(RESIDENT)) CALL(CONTROLLER)(0, cmd, 0, 0);
    CHECK(!STEP());
}

static void arm(void) {
    key(0x810);  /* JUMP */
    CHECK(W(RESIDENT) && W(RESIDENT + 0x18));
    for (;;) {
        memcpy((void *)0x720000, (void *)0x700000, 86400);
        memcpy((void *)(0x720000 + 86400), (void *)0x1b908, 64);
        W(0xb00108) = UI->lv_probe;
        W(0xb0010c) = UI->cur_tab == T_LIVE_VIEW;
        u32 cmd = input(1);
        if (cmd == 0x810) {
            CHECK(UI->lv_probe == 1);
            key(cmd);
            break;
        }
        CHECK(cmd == 0x82c || cmd == 0x82b || cmd == 0x829 ||
              (cmd == 0x812 && UI->cur_tab == T_LIVE_VIEW));
        key(cmd);
    }
    CHECK(!W(RESIDENT) && !allocations && !fd && !trace->starts && LCD == DIAGNOSTIC);
}

/* Model a reduced RGGB sensor and the DIGIC colour conversion at the raw DMA
 * boundary. Input = 704x240 photosites, output = signed-chroma U Y V Y Y Y.
 * Nothing in this model implies the 30D actually powers the sensor in cleaning. */
static void develop(u32 *params) {
    u32 n = trace->frames, slot = B(0x7718);
    CHECK(slot == 1 || slot == 2);
    CHECK(params[1] == W(0x1b648 + slot * 4) && n < NFRAMES);
    CHECK(trace->raised == 1 && !trace->lowered && LOCK && busy);
    const uint8_t *raw = (void *)(SENSOR + n * 704 * 240);
    uint8_t *dst = (void *)params[1];
    for (int y = 0; y < 240; ++y) {
        uint8_t *d = dst + y * 1080;
        const uint8_t *row = raw + y * 704;
        const uint8_t *up = row + (y ? -704 : 704), *down = row + (y < 239 ? 704 : -704);
        for (int i = 0; i < 704; i += 4, d += 6) {
            int u = 0, v = 0;
            for (int k = 0; k < 4; ++k) {
                int x = i + k, l = x ? x - 1 : 1, h = x < 703 ? x + 1 : 702;
                int a = (row[l] + row[h]) / 2, b = (up[x] + down[x]) / 2;
                int diag = (up[l] + up[h] + down[l] + down[h]) / 4;
                int r, g, blue;
                if ((x ^ y) & 1) {
                    g = row[x]; r = y & 1 ? b : a; blue = y & 1 ? a : b;
                } else {
                    g = (a + b) / 2; r = y & 1 ? diag : row[x]; blue = y & 1 ? row[x] : diag;
                }
                d[k ? k + 2 : 1] = (77*r + 150*g + 29*blue + 128) >> 8;
                u += -43*r - 85*g + 128*blue;
                v += 128*r - 107*g - 21*blue;
            }
            d[0] = u / 1024;
            d[2] = v / 1024;
        }
    }
}
static u32 timing(void) { return 10000; }
static void configure(u32 *p) { p[0] = 300 + 10000 * 1000; }
static u32 wb(void) {
    W(0x130000 + 0xa58) = W(0x130000 + 0xa64) = 1024;
    return 0x130000;
}
static void scanout(void) {
    u32 addr = W(0x1baec);
    CHECK(LCD && addr != trace->last_plane && W(0x1baf8) == 704 && W(0x1bafc) == 240);
    CHECK(addr == LV_BASE + 1080 || addr == LV_BASE + 1080 + 0x98670);
    CHECK(trace->frames < NFRAMES);
    memcpy((void *)(SCAN + FRAME * trace->frames), (void *)addr, FRAME);
    trace->last_plane = addr;
    ++trace->frames;
    input(3);
}
static u32 events(u32 flag, u32 mask) {
    if (mask == 0x4e) {
        if (raw_task) { CALL(raw_task)(0); raw_task = 0; }
        CHECK(flag == W(0x1b62c) && ++trace->wakeups < 500);
        if (trace->frames == target && !stop) swap_task(&worker_sp, &main_sp);
        /* ROM event callbacks: timing interrupt + completed readout. */
        CALL(0xffa0834c)(0);
        if (!stop && trace->mode != READ_ERROR) CALL(0xffa082e0)(0);
        if (trace->mode == READ_ERROR) CALL(0xffa08378)(0);
    } else if (mask == 1) {
        stop = 1;
        if (!worker_sp) { NOW += 5000; return 9; }
        swap_task(&main_sp, &worker_sp);
        CHECK(W(flag + 8) & 1);
    } else CHECK(mask == 8);
    return 0;
}
static void worker(void) {
    CALL(live_task)(0);
    live_task = 0;
    swap_task(&worker_sp, &main_sp);
    unexpected();
}
static void pump(void) {
    if (!live_task) return;
    if (!worker_sp) {
        worker_sp = 0x680000 - 36;
        W(worker_sp + 32) = (u32)worker;
    }
    swap_task(&main_sp, &worker_sp);
    if (!live_task) worker_sp = 0;
}
static u32 delay(u32 ticks) {
    NOW += ticks * 10;
    if (ticks == 2 && trace->mode == CANCEL && LOCK) CALL(0xff81bd50)(0x13, 0);
    if (live_task && STATE == 0x400 && !stop && trace->frames < NFRAMES) {
        if (trace->frames == 1) {
            if (trace->mode == MENU_CANCEL || trace->mode == PLAY_CANCEL) {
                CALL(OBSERVER)(trace->mode == MENU_CANCEL ? 0x80f : 0x10000000, 0);
                return 0;
            }
            if (trace->mode == STUCK) return 0;
            if (trace->mode == HALF_PRESS) { W(0x286c0) = 1; return 0; }
            if (trace->mode == POWER_OFF) { W(0x2ca20) = 1; return 0; }
        }
        if (++trace->samples % 2) return 0;
        target = trace->frames + 1;
        pump();
        if (trace->mode == BAD_SLOT) W(0x1baec) = 0xc0221000; /* must never dereference */
    }
    return 0;
}
static void fallback(void) { trace->fallback++; }

static void services(void) {
    /* Scheduler, interrupts, UI services, cache maintenance and peripheral drivers. */
    static const u32 skip[] = {
        0xffb153d4,0xffb153e0,0xffb1f4c0,0xffb2fe98,0xffb2fedc,0xffb2fef8,
        0xffb162e0,0xffb16408,0xff930ae0,0xff92923c,0xff929288,0xffb16b44,
        0xff93080c,0xff930720,0xff9307f8,0xff93075c,0xff82fe80,0xff82fea0,
        0xff870c28,0xff826180,0xff910184,0xff911600,0xff93557c,0xff823364,0xff823300,0xff81e270,0xff816b98,
        0xff821588,0xff81af90,0xffb17020,0xffb29088,0xffb27068,0xffb16944,
        0xffb14adc,0xffb266b4,0xffb266f0,0xffb16700,0xffb17590,0xffa05f14,
        0xffa0762c,0xffa074f0,0xffa068b4,0xffa06720,0xffa0aa18,0xffa069d0,
        0xffa06df0,0xffa07a30,0xffa0813c,0xffa0ad70,0xffa0ab34,0xffa07fbc,
        0xffa081e4,0xffa08200,0xffa0ab50,0xffa080bc,0xffa08190,0xffa07c1c,
        0xffa3dd04,0xffa3dd54,0xffa3dc7c,0xffa3a1c8,0xffa0a3e0,0xffa0a048,
        0xffa0a394,0xffa0a310,0xffa148ac,0xffa148c8,0xffa148e0,
        0xffa148fc,0xffa12190,0xffa125c0,0xffa13ba0,0xffb0e9d0,0xffb0e9dc,
        0xffb0ea88,0xffb0da80,0xffa1358c,0xffa13ecc,0xffb0d9c4,0xffb0dc74,
        0xffa13d4c,0xffb0db58,0xffb0dc38,0xffb0dc9c,0xffb0da14,0xffa3d1fc,
        0xffa3caec,0xffa3c318,0xffb0dae8,0xffb0eb0c,0xffb0ea60,0xffa10754,
    };
    for (unsigned i = 0; i < sizeof skip / sizeof *skip; ++i) hook(skip[i], ok);
    hook(0xffb286f4, unexpected);
    hook(0xffb15800, receive);
    hook(0xff8260b0, subscribe); hook(0xff83015c, property); hook(0xff8306ec, available);
    hook(0xff9209c0, show_error); hook(0xff82a954, gui_event);
    hook(0xff853c38, open_dialog); hook(0xff90fedc, make_dialog);
    hook(0xffb1794c, handle);
    hook(0xff92f8cc, repaint);
    W(0xffa11744) = 0xe8bd4ff0; /* undo the push, keep palette entry fingerprint */
    hook(0xffa11748, palette);
    for (u32 i = 0; i < 16; ++i) W(0x1b908 + i*4) = 0x808000ff | (i << 12);
    hook(0xffb18524, alloc); hook(0xffb186ac, release);
    hook(0xffb4715c, open_file); hook(0xffb46cd4, read_file); hook(0xffb46dc8, close_file);
    hook(0xffb4716c, create_file); hook(0xffb46c5c, write_file); hook(0xffb4a268, missing);
    hook(0xffb14fa4, set_flag); hook(0xffb15168, clear_flag);
    hook(0xffb2b7f0, tick_rate); hook(0xffb363c0, delay);
    hook(0xffa66a18, mpu); hook(0xffb15ee4, message); hook(0xff8116e4, fallback);
    hook(0xff93ece0, shared); hook(0xff93fcd0, shared_data); hook(0xff93eed4, shared_free);
    hook(0xffb171c0, spawn); hook(0xffb1650c, handle); hook(0xffb149d0, flag_new);
    hook(0xffa0766c, timing); hook(0xffa07d44, configure); hook(0xffa22a5c, wb);
    hook(0xffa3dbf8, handle); hook(0xffa3a130, handle);
    hook(0xffb14f84, events); hook(0xffb14f94, events);
    hook(0xffa0a348, develop); hook(0xffa0a434, scanout);
}

/* Sample bit 1 over a full 32-tick cycle. Canon's GPIO routines run in ROM. */
static void lamp(u32 gate) {
    for (u32 i = 0; i < 32; ++i) {
        NOW += 100;
        CHECK(!STEP());
        u32 tick = W(RESIDENT + 0x14) & 31;
        u32 on = (W(0xc02200a0) >> 1) & 1;
        B(0xb00200 + (gate-1)*32 + tick) = on;
        CHECK(!W(0xd254) && on == (DIAGNOSTIC && tick < gate*4 && !(tick & 2)));
        CHECK(!fd && !allocations && (gate == 4 || (!trace->starts && UI->lv_probe)));
    }
}

void machine(void) {
    map_ram();
    trace->stage = 1;
    install();
    services();
    trace->stage = 2;
    arm();
    trace->stage = 3;
    cleaning(1, 1, 0);
    cleaning(0, 0, 0);
    do {
        cleaning(0, 1, 2);  /* Cancel retries. OK -> GUI requests 0x13, 0. */
        if (!LOCK) CHECK(!STEP() && !trace->starts && !trace->raised);
    } while (!LOCK);
    CHECK(LOCK == 1 && W(0x1c84) == 1 && trace->raised && !LCD && !W(0x8e78));
    /* No card access until both capture and the recorder are idle. */
    W(CAP+8) |= 1;
    CHECK(!STEP() && UI->lv_probe && !trace->starts && !fd);
    if (trace->mode == NORMAL) lamp(1);
    W(CAP+8) &= ~1u;
    W(REC) = 4;
    CHECK(!STEP() && UI->lv_probe && !trace->starts && !fd);
    if (trace->mode == NORMAL) lamp(2);
    W(REC) = 5;
    if (trace->mode == NORMAL) {
        W(0x210020) = 0x1000;  /* insufficient module heap */
        CHECK(!STEP() && UI->lv_probe && !trace->starts && !fd);
        lamp(3);
        W(0x210020) = 0x200000;
    }
    trace->stage = 4;
    if (trace->mode == DEFERRED || trace->mode == OLD_POST) W(0x27720) = 1;
    if (trace->mode == OLD_POST) {
        /* Old IFControl sequence must take the unexpected fallback when MainCtrl
         * preempts and the allocator immediately recycles the queued act copy. */
        static const uint8_t data[4] = {1, 0, 0x60, 0};
        CALL(0xff81da80)(0x83, data, 5);
        CHECK(STATE == 0x200 && trace->fallback == 1);
        CALL(0xff81da80)(0x84, data, 2);
        CHECK(STATE == 2 && !allocations);
        finish(0);
    }
    if (trace->mode == ALREADY_LIVE) STATE = 0x400;
    CHECK(!STEP());
    trace->status = UI->dev_code;
    if (trace->mode == ALREADY_LIVE) {
        CHECK(STATE == 0x400 && !trace->file_bytes && !trace->starts && !trace->stops);
        STATE = 2;  /* external owner exits */
    }
    CHECK(!UI->lv_probe && !fd && !allocations && (W(REC+8) & 1));
    trace->stage = 5;
    if (end_task) CALL(end_task)(0);
    CHECK(!busy && !live_task && !LCD && !trace->fallback);
    if (trace->mode == NORMAL) lamp(4);
    if (trace->mode == POWER_OFF) CHECK((int)STEP() < 0);
    else CHECK(!STEP());
    CHECK(trace->starts == trace->stops);
    if (!trace->mode) CHECK(trace->frames == NFRAMES && trace->starts == 1);
    trace->stage = 6;
    if (LOCK) {
        CALL(0xff824494)(0);  /* shutdown notification -> defects task -> unlock */
        CHECK(defect_task);
        CALL(defect_task)(0);
    }
    CHECK(!LOCK && !W(0x1c84) && trace->lowered == 1 && !busy);
    finish(0);
}
