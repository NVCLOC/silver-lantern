/* EOS 30D 1.0.6 permanent 8 KiB native resident + Q7 staged module loader.
 * Built by payload/r78/build.sh (SHA-256 paired with A:/SL/ENGINE.BIN).
 * GPLv2. Part of Silver Lantern.
 *
 * Lives strictly inside the 8 KiB route-B reserve [0x0017E000, 0x00180000), 100% RAM-only
 * (zero flash, bootflag, NVRAM, or MPU writes). Owns:
 * - 38-word EOS 30D 1.0.6 ROM fingerprint (rom_verified) before installing CtrlSrv observer.
 * - Permanent CtrlSrv observer (observe_command), modal controller stack (ctrl_stack_op),
 *   atomic window lifecycle (open_panel / repaint_panel / destroy_panel), JUMP entry through
 *   Canon's own MENU-mode request (0xFF825930, the call Canon's IDLE handler makes for MENU),
 *   neutral-chroma YUV ink selection (R-26), half-shutter/capture/shutdown guards.
 * - Safe CF/capture interlock (R-29/R-32, RESEARCH §4ac): proves Canon's SRec_Cf task is
 *   parked (RecForCfMessageQueue [0x27700] or RecordCfEventFlag [0x280E0] bit-0 waiter),
 *   snapshots [0x1BEC], calls CfProtectOn (0xFF81A8C0), and re-verifies under IRQ lock.
 * - On-demand heap-bounded loader (0xFFB17F1C, leaving >= 512 KiB free for Canon) that reads
 *   A:/SL/ENGINE.BIN via uncached DMA alias, verifies full FIPS 180-4 SHA-256 pairing,
 *   relocates, flushes D-cache & I-cache via Canon's ARM946E-S VxWorks cache routines, and
 *   frees ENGINE.BIN completely whenever the menu closes (0 B app heap while shooting). */
#include <stdint.h>

#include "sl_30d_memmap.h"
#include "rom30d.h"
#include "q7.h"
#include "pair.inc"

#define WORD(addr) (*(volatile uint32_t *)(addr))
#define BYTE(addr) (*(volatile uint8_t *)(addr))
#define ROM(addr, type) ((type)(uintptr_t)(addr))
#define NOINLINE __attribute__((noinline))
#define ARM_ROM __attribute__((noinline, optimize("no-optimize-sibling-calls")))
#define THUMB __attribute__((target("thumb")))
#define THUMB_NI __attribute__((target("thumb"), noinline))

enum {
    GUI_LOCK_FLAG = 0x1CA4,     /* MainCtrl ReqGuiLock flag (GUI mode 0x13, sensor cleaning OK) */
    CF_PROTECT_GEN = 0x1BEC,
    GUI_MODE = 0x1E90,
    GUI_BACKGROUND = 0x1EA0,
    CTRL_LOCK = 0x5950,
    CTRL_CUR = 0x5954,
    CTRL_HEAD = 0x5958,
    CTRL_GEN = 0x595C,
    CTRL_COMMAND_HOLD = 0x597C,
    GUI_CONTEXT_TAG = 0x5C18,
    GUI_HALF_HEIGHT = 0x5C2C,
    GUI_LIVE_CONTEXT = 0x5C34,
    GUI_WINDOW_HEAD = 0x5C48,
    GUI_WINDOW_TAIL = 0x5C4C,
    GUI_WINDOW_MAGIC = 0x5C50,
    GUI_WINDOW_LOCK = 0x5C54,
    GUI_DRAW_WINDOW = 0x5C58,
    GUI_DRAW_TASK = 0x5C5C,
    GUI_BLIT_SUSPENDED = 0x5C6C,
    GUI_SUSPENDED = 0x5C74,
    LCD_ON = 0x8D68,
    LCD_DISABLED = 0x8E78,
    APP_HEAP_PTR = 0xDFA8,
    CTRL_PREFILTER = 0x13C4C,
    SCANOUT = 0x1B900,
    LIVE_YUV_PALETTE = 0x1B908,
    MAIN_STATE = 0x27160,
    RECORD_CF_QUEUE = 0x27700,
    RECORD_CF_FLAG = 0x280E0,
    SHUTTER_STATE = 0x286C0,
    CAPTURE_FLAG = 0x286E0,
    SHOOT_SHUTDOWN = 0x2CA20,
    CTRL_PASS = 0xFF90FE94u,
    NOOP_DRAW = 0xFF92F1BCu,
    REPAINT_HELPER = 0xFF92F8CCu,
    DRAW_BACKGROUND = 0xFF825D18u,
    LOCK_IRQ = 0xFFB219E8u,
    SLEEP_MS = 0xFFB21D50u,
    CMD_MENU = 0x80Fu,
    CMD_JUMP = 0x810u,
    CMD_SET = 0x812u,
    CMD_INFO = 0x829u,
    CMD_DIAL_CW = 0x82Bu,
    CMD_DIAL_CCW = 0x82Cu,
    CMD_DELETE = 0x10000001u,
    CMD_CLOCK_TICK = 0x10000006u, /* Canon 1 s Menu/Info RTC minute-rollover UI refresh */
    CMD_SET_IDLE = 0x10000034u,
    JUMP_POLLS = 20, /* 2 s for MainCtrl's MPU GUI-mode handshake and Canon's Menu */
    VIEW_W = 720,
    VIEW_ROWS = 240,
    VIEW_STRIDE = 721,
    ROW_BYTES = 360,
    FB_BYTES = ROW_BYTES * VIEW_ROWS,
    /* The guest window is the whole overlay: Canon's Menu, which JUMP enters for the MPU's
     * dial/SET handshake, stays fully covered. ENGINE.BIN paints the panel and its margins. */
    PANEL_X = 0,
    PANEL_ROW = 0,
    PANEL_W = VIEW_W,
    PANEL_ROWS = VIEW_ROWS,
    SDRAM_WINDOW = 0x08000000u,
    UNCACHED_RAM = 0x10000000u
};

/* Indexed EOS 30D 1.0.6 ROM table: hashed at startup AND used by rom_fn(idx, ...). */
enum {
    R_CTRL_PASS, R_CTRL_SET_PREFILTER, R_DISPATCH_CTRL, R_TAKE_RECURSIVE, R_GIVE_RECURSIVE,
    R_LOCK_IRQ, R_UNLOCK_IRQ, R_SLEEP_MS, R_LOCK_WINDOWS, R_GIVE_SEMAPHORE,
    R_REPAINT_HELPER, R_NOOP_DRAW, R_GET_TASK_SELF, R_ACQUIRE_CONTEXT, R_RELEASE_CONTEXT,
    R_PEEK_FLAG, R_ALLOC, R_FREE, R_DRAW_BG, R_GUI_MODE_REQ,
    R_HALF_HEIGHT_CALL, R_DISP_W_IMM,
    R_CF_PROTECT_ON, R_CF_PROTECT_OFF, R_FIO_OPEN, R_FIO_READ, R_FIO_CLOSE,
    R_DC_CLEAN_ALL, R_IC_INV_ALL, R_IC_INV_MCR, R_DC_CLEAN_INV_ALL, R_DC_CINV_MCR,
    R_REC_WAIT_GATE, R_REC_GATE_MASK, R_REC_RECV, R_FLAG_WL, R_QUEUE_WL, R_GEN_INC,
    R_COUNT,
    R_LAMP_OFF = R_COUNT, R_LAMP_ON   /* SL_LV_DIAG only; outside the fingerprint */
};

#ifdef SL_LV_DIAG
static const uint32_t ROM_ADDR[R_COUNT + 2] = {
#else
static const uint32_t ROM_ADDR[R_COUNT] = {
#endif
    0xFF90FE94u, 0xFF90FB80u, 0xFF90ECA4u, 0xFFB162E0u, 0xFFB16408u,
    0xFFB219E8u, 0xFFB219F4u, 0xFFB21D50u, 0xFF930AE0u, 0xFFB16B44u,
    0xFF92F8CCu, 0xFF92F1BCu, 0xFFB1794Cu, 0xFF92923Cu, 0xFF929288u,
    0xFFB151B8u, SL_MM_FN_ALLOC, SL_MM_FN_FREE, 0xFF825D18u, 0xFF825930u,
    0xFF8250B4u, 0xFFA11CC8u,
    0xFF81A8C0u, 0xFF81A8A4u, 0xFFAAEBA4u, 0xFFAAEBDCu, 0xFFAAEC00u,
    0xFFB2FE98u, 0xFFB2FEDCu, 0xFFB2FEE0u, 0xFFB2FEF4u, 0xFFB2FF18u,
    0xFF818F78u, 0xFF818F6Cu, 0xFF818EDCu, 0xFFB14F10u, 0xFFB159ECu, 0xFF812590u,
#ifdef SL_LV_DIAG
    ROM_CFLampOff, ROM_CFLampOn
#endif
};
#define ROM_FP_H1 0x8411939Du
#define ROM_FP_H2 0xAA5FA395u

typedef int (*prefilter_t)(unsigned command, unsigned argument);
typedef int (*ctrl_fn_t)(uintptr_t priv, unsigned command, unsigned a1, unsigned a2);
typedef void (*draw_t)(uintptr_t window, unsigned user, int x, int y, int w, int h);
typedef void (*repaint_t)(uintptr_t window, uintptr_t previous, int x, int y, int w, int h);

typedef struct {
    uint32_t tag, visible, deleting, layer;
    int x, y, width, height;
    draw_t draw;
    unsigned user;
    uintptr_t previous, next;
} native_window;
typedef char window_record_size[sizeof(native_window) == 0x30 ? 1 : -1];

typedef struct {
    ctrl_fn_t handler;
    uintptr_t priv;
    uintptr_t next;
    uint32_t gen;
} ctrl_node;
typedef char ctrl_node_size[sizeof(ctrl_node) == 0x10 ? 1 : -1];

/* Single state block keeps every ARM/Thumb function to one base literal load. */
static struct {
    volatile uintptr_t window;         /* +0x00 */
    volatile uint32_t window_request;  /* +0x04 */
    volatile uint32_t blocked_draw;    /* +0x08 */
    volatile uint32_t dismissed;       /* +0x0C */
    volatile uint32_t cmd_count;       /* +0x10 */
    volatile uint32_t tick_count;      /* +0x14 */
    volatile uint32_t draw_count;      /* +0x18 */
    uint32_t window_magic;             /* +0x1C */
    uint32_t window_lock;              /* +0x20 */
    uint32_t jump_request;             /* +0x24 JUMP session that asked Canon for MENU mode */
    uintptr_t under_win;               /* +0x28 */
    void *mod_raw;                     /* +0x2C */
    ctrl_node ctrl;                    /* +0x30 */
    volatile uintptr_t mod_entry;      /* +0x40 */
    q7_ui_state ui;                    /* +0x44 */
    volatile uint8_t cf_locked;
    uint8_t cf_gen;
    volatile uint8_t retired;
    uint8_t jump_wait;
    volatile uint8_t ctrl_linked;
    uint8_t open_mode;
    uint8_t diag;                      /* SL_LV_DIAG: furthest probe gate reached */
    uint32_t yield_row;
} S;
/* ENGINE.BIN reads this header read-only for its Q7b diagnostic record (q7.h). */
#define S_AT(field) __builtin_offsetof(__typeof__(S), field)
#define H_AT(field) __builtin_offsetof(q7_resident_head, field)
typedef char s_layout[S_AT(ui) == Q7_UI_OFFSET && S_AT(window) == H_AT(window) &&
                      S_AT(blocked_draw) == H_AT(blocked_draw) &&
                      S_AT(dismissed) == H_AT(dismissed) && S_AT(cmd_count) == H_AT(cmd_count) &&
                      S_AT(draw_count) == H_AT(draw_count) ? 1 : -1];

static void draw_panel(uintptr_t, unsigned, int, int, int, int);
static int observe_command(unsigned, unsigned);

/* Thin ARM trampolines: Canon ROM never observes a Thumb link register. */
static ARM_ROM unsigned lock_irq(void) { return ROM(LOCK_IRQ, unsigned (*)(void))(); }
static ARM_ROM uint32_t rom_fn(unsigned idx, uint32_t a0, uint32_t a1, uint32_t a2) {
    return ROM(ROM_ADDR[idx], uint32_t (*)(uint32_t, uint32_t, uint32_t))(a0, a1, a2);
}
static ARM_ROM int call_mod(uintptr_t entry, unsigned op, void *arg) {
    return ((int (*)(unsigned, void *))entry)(op, arg);
}
static ARM_ROM void *alloc_heap(unsigned bytes) {
    return ROM(SL_MM_FN_ALLOC, void *(*)(unsigned))(bytes);
}
static ARM_ROM void repaint_win(uintptr_t w, uintptr_t prev, int x, int y, int width, int height) {
    ROM(REPAINT_HELPER, repaint_t)(w, prev, x, y, width, height);
}

static THUMB_NI uint32_t rc0(unsigned idx) { return rom_fn(idx, 0, 0, 0); }
static THUMB_NI uint32_t rc1(unsigned idx, uint32_t a0) { return rom_fn(idx, a0, 0, 0); }
static THUMB void unlock_irq(unsigned irq) { rc1(R_UNLOCK_IRQ, irq); }

#ifdef SL_LV_DIAG
/* Diagnostic build only: Canon's CF-lamp routines with hold 0 (rom30d.h), so Canon's hold wins. */
#define cf_lamp(on) rc1(R_LAMP_OFF + (unsigned)(on), 0)
#define DIAG(n) (S.diag = (uint8_t)(n))
#else
#define DIAG(n) ((void)0)
#endif
static THUMB void free_win(void *p) { rc1(R_FREE, (uintptr_t)p); }

static THUMB int app_heap_object(uintptr_t addr, unsigned bytes) {
    return bytes && !(addr & 3u) && bytes <= SL_MM_APP_HEAP_END &&
           addr >= SL_MM_APP_HEAP_START && addr <= SL_MM_APP_HEAP_END - bytes;
}

static THUMB_NI int ram_object(uintptr_t addr, unsigned bytes) {
    if (!bytes || (addr & 3u) || bytes > SL_RESV_BASE) return 0;
    return (addr >= SL_MM_SYS_POOL_START && addr <= SL_RESV_BASE - bytes) ||
           app_heap_object(addr, bytes);
}

static THUMB void unlock_windows(uintptr_t lock, uintptr_t expected) {
    rc1(R_GIVE_SEMAPHORE, ram_object(lock, 4) ? lock : expected);
}

static THUMB_NI int back_context_ok(uintptr_t ctx) {
    if (!ram_object(ctx, 0x2C) || WORD(ctx) != WORD(GUI_CONTEXT_TAG) ||
        WORD(ctx + 4) != VIEW_STRIDE || WORD(ctx + 8) != VIEW_W ||
        WORD(ctx + 0xC) != VIEW_ROWS)
        return 0;
    uintptr_t fb = WORD(ctx + 0x10), phys = fb & ~UNCACHED_RAM;
    if ((fb & 0xE0000003u) || phys < SL_MM_SYS_POOL_START || phys > SDRAM_WINDOW - FB_BYTES)
        return 0;
    return phys + FB_BYTES <= SL_RESV_BASE || phys >= ROM_SYSMEMTOP;
}

static THUMB int powering_off(void) {
    return (WORD(MAIN_STATE) & 0x4040u) || WORD(SHOOT_SHUTDOWN);
}

static THUMB_NI uint32_t sample_capture_bits(void) {
    uintptr_t flag = WORD(CAPTURE_FLAG);
    uint32_t bits = 0;
    if (!ram_object(flag, 0x14) || rom_fn(R_PEEK_FLAG, flag, (uintptr_t)&bits, 0) != 0)
        return 0xFFFu;
    return bits;
}

static THUMB_NI int capture_idle(void) {
    uint32_t b = sample_capture_bits();
    return b != 0xFFFu && (b & 0x0Du) == 0x0Cu;
}

static THUMB int lcd_is_on(void) {
    return WORD(LCD_ON) == 1 && WORD(LCD_DISABLED) == 0;
}

static THUMB int manager_alive(void) {
    return ram_object(S.window_lock, 4) && S.window_magic != 0 && S.window_magic != 7u &&
           WORD(GUI_WINDOW_MAGIC) == S.window_magic && WORD(GUI_WINDOW_LOCK) == S.window_lock;
}

static THUMB_NI int shooting_background(uintptr_t bg, unsigned hh) {
    return hh <= 1 && WORD(GUI_BACKGROUND) == bg && ram_object(bg, sizeof(native_window)) &&
           WORD(bg) == S.window_magic && WORD(bg + 4) == 1 &&
           (WORD(bg + 8) | WORD(bg + 0x0C) | WORD(bg + 0x10) | WORD(bg + 0x14)) == 0 &&
           WORD(bg + 0x18) == VIEW_W && WORD(bg + 0x1C) == (VIEW_ROWS << hh) &&
           WORD(bg + 0x20) == DRAW_BACKGROUND;
}

static THUMB int guest_window_matches(uintptr_t node, uintptr_t owned, uint32_t token) {
    return owned != 0 && node == owned && app_heap_object(node, sizeof(native_window)) &&
           WORD(node) == S.window_magic && WORD(node + 8) == 0 &&
           WORD(node + 0x20) == (uintptr_t)draw_panel && WORD(node + 0x24) == token;
}

static THUMB_NI int stock_allows_panel(void) {
    /* E1: Canon's sensor cleaning turns the display off (0xFF81CD00 -> 0xFF8496F4 sets
     * [0x8E78] through 0xFFA14C14), so the Canon screen checks below refuse for the whole
     * cleaning. While the probe is armed and MainCtrl's GUI lock holds, they are skipped:
     * card_lock() still needs capture idle and the recorder parked, the trigger runs only
     * in a step that found the guest live and not powering off, card_session_held()
     * re-checks both before every card call, and no panel opens with the display off. */
    if (S.ui.lv_probe & WORD(GUI_LOCK_FLAG)) return 1;
    unsigned irq = lock_irq();
    uintptr_t head = WORD(GUI_WINDOW_HEAD), bg = WORD(GUI_WINDOW_TAIL);
    unsigned hh = WORD(GUI_HALF_HEIGHT), mode = WORD(GUI_MODE);
    int ok = !S.retired && !powering_off() && (WORD(SHUTTER_STATE) & 7u) == 0 &&
             (mode == 0 || mode == 2u) &&
             WORD(LCD_DISABLED) == 0 && WORD(GUI_SUSPENDED) == 0 &&
             WORD(GUI_BLIT_SUSPENDED) == 0 && BYTE(CTRL_COMMAND_HOLD) == 0 &&
             manager_alive() && back_context_ok(WORD(GUI_LIVE_CONTEXT)) &&
             shooting_background(bg, hh);
    if (ok) {
        if (S.window) {
            uintptr_t u = S.under_win;
            ok = mode == S.open_mode &&
                 guest_window_matches(head, S.window, S.window_request) &&
                 WORD(head + 0x28) == 0 && WORD(head + 0x2C) == u &&
                 ram_object(u, sizeof(native_window)) && WORD(u + 0x28) == head;
        } else if (mode == 0) {
            ok = head == bg && WORD(bg + 0x28) == 0 && WORD(bg + 0x2C) == 0;
        } else {
            ok = ram_object(head, sizeof(native_window)) && WORD(head) == S.window_magic &&
                 WORD(head + 8) == 0 && WORD(head + 0x0C) == 0 && WORD(head + 0x28) == 0;
        }
    }
    unlock_irq(irq);
    return ok;
}

static THUMB_NI native_window *find_owned_window_locked(void) {
    uintptr_t node = WORD(GUI_WINDOW_HEAD), tail = WORD(GUI_WINDOW_TAIL), prev = 0;
    uintptr_t owned = S.window;
    uint32_t token = S.window_request;
    for (unsigned i = 0; manager_alive() && i < 32u && ram_object(node, sizeof(native_window)); ++i) {
        if (WORD(node) != S.window_magic || WORD(node + 0x28) != prev) break;
        uintptr_t next = WORD(node + 0x2C);
        if (node == owned) {
            int next_ok = next == 0 ? (tail == node)
                                    : (ram_object(next, sizeof(native_window)) &&
                                       WORD(next + 0x28) == node);
            return guest_window_matches(node, owned, token) && next_ok ? (native_window *)node : 0;
        }
        prev = node;
        node = next;
    }
    return 0;
}

static THUMB_NI void replace_prefilter(prefilter_t expected, prefilter_t rep, int req_mgr) {
    unsigned irq = lock_irq();
    if (!powering_off() && (!req_mgr || manager_alive()) &&
        WORD(CTRL_PREFILTER) == (uintptr_t)expected)
        rc1(R_CTRL_SET_PREFILTER, (uintptr_t)rep);
    unlock_irq(irq);
}

static THUMB int panel_active(uint32_t pending) {
    return S.window && (pending & 1u) && pending != S.dismissed && pending != S.blocked_draw;
}

static THUMB int is_menu_cmd(unsigned c) {
    return c == CMD_DIAL_CW || c == CMD_DIAL_CCW || c == CMD_SET || c == CMD_SET_IDLE ||
           c == CMD_INFO || c == CMD_MENU || c == CMD_JUMP || c == CMD_DELETE;
}

static THUMB_NI int menu_ctrl_body(unsigned cmd) {
    uint32_t pending = S.ui.request;
    uintptr_t entry = S.mod_entry;
    if (!entry || S.retired || powering_off() || !panel_active(pending) ||
        !stock_allows_panel() || !capture_idle())
        return 1;
    q7_cmd_arg arg = {&S.ui, pending, cmd};
    return call_mod(entry, Q7_OP_CMD, &arg) != 0;
}

static ARM_ROM int menu_controller(uintptr_t priv, unsigned cmd, unsigned a1, unsigned a2) {
    (void)priv; (void)a1; (void)a2;
    return menu_ctrl_body(cmd);
}

static THUMB_NI void ctrl_stack_op(int attach) {
    uintptr_t lock = WORD(CTRL_LOCK);
    if (attach == (int)S.ctrl_linked) return;
    if (powering_off() || !ram_object(lock, 4) || (lock & 1u)) {
        if (!attach) S.ctrl_linked = 0;
        return;
    }
    if (rom_fn(R_TAKE_RECURSIVE, lock, 0, 0) != 0) return;
    unsigned irq = lock_irq();
    if (attach) {
        uintptr_t head = WORD(CTRL_HEAD);
        if (ram_object(head, sizeof(ctrl_node)) && head != (uintptr_t)&S.ctrl) {
            S.ctrl.handler = menu_controller;
            S.ctrl.priv = 0;
            S.ctrl.next = head;
            S.ctrl.gen = WORD(CTRL_GEN);
            WORD(CTRL_HEAD) = (uintptr_t)&S.ctrl;
            S.ctrl_linked = 1;
        }
    } else {
        uintptr_t node = WORD(CTRL_HEAD), prev = 0;
        for (unsigned i = 0; i < 16u && (node == (uintptr_t)&S.ctrl ||
                                         ram_object(node, sizeof(ctrl_node))); ++i) {
            uintptr_t next = WORD(node + 8);
            if (node == (uintptr_t)&S.ctrl) {
                if (prev) WORD(prev + 8) = next;
                else WORD(CTRL_HEAD) = next;
                if (WORD(CTRL_CUR) == (uintptr_t)&S.ctrl) WORD(CTRL_CUR) = next;
                S.ctrl.next = 0;
                break;
            }
            prev = node;
            node = next;
        }
        S.ctrl_linked = 0;
    }
    unlock_irq(irq);
    rc1(R_GIVE_RECURSIVE, lock);
}

static THUMB_NI int observe_body(unsigned command) {
    uint32_t pending = S.ui.request;
    if (S.retired || WORD(CTRL_PREFILTER) != (uintptr_t)observe_command) return 1;
    S.cmd_count++;
    S.ui.last_cmd = command;
    if (command == CMD_CLOCK_TICK) return 1;
    if (panel_active(pending)) {
        if (S.ctrl_linked && is_menu_cmd(command)) return 1;
        S.jump_request = 0;   /* Canon's own command (PLAY...) ends it: Canon picks the mode */
        S.ui.request = pending + 1u;
        return 1;
    }
    unsigned mode = WORD(GUI_MODE);
    int trigger = (command == CMD_JUMP && mode == 0) || (command == CMD_DELETE && mode == 2u);
    if (trigger && stock_allows_panel() && capture_idle()) {
        int closed = pending == S.dismissed || pending == S.blocked_draw;
        uint32_t next = pending + (closed && (pending & 1u) ? 2u : 1u);
        S.ui.request = next;
        if (!mode && (next & 1u)) {
            /* Same request, same task context as Canon's IDLE handler on MENU: MainCtrl runs
             * the MPU GUI-mode handshake, so the MPU hands dials/SET to the GUI (R-78). */
            S.jump_request = next;
            S.jump_wait = JUMP_POLLS;
            rc1(R_GUI_MODE_REQ, 2u);
        }
        return 1;
    }
    /* Canon's own commands while it enters MENU for a JUMP session do not cancel it. */
    if ((pending & 1u) && pending == S.jump_request && !S.window && !is_menu_cmd(command))
        return 1;
    if (pending & 1u) S.ui.request = pending + 1u;
    return 1;
}

static ARM_ROM int observe_command(unsigned command, unsigned argument) {
    (void)argument;
    return observe_body(command);
}

static THUMB int may_draw(uint32_t pending, uintptr_t owned) {
    return S.mod_entry != 0 && pending == S.ui.request &&
           pending != S.dismissed && pending != S.blocked_draw &&
           WORD(CTRL_PREFILTER) == (uintptr_t)observe_command &&
           WORD(GUI_WINDOW_HEAD) == owned && app_heap_object(owned, sizeof(native_window)) &&
           WORD(owned + 4) == 1 && WORD(owned + 8) == 0 &&
           stock_allows_panel() && lcd_is_on() && capture_idle();
}

static THUMB_NI void draw_panel_body(uintptr_t owned, unsigned user, int x, int y, int w, int h) {
    uint32_t pending = S.ui.request;
    uintptr_t ctx = WORD(GUI_LIVE_CONTEXT), entry = S.mod_entry;
    unsigned hh = WORD(GUI_HALF_HEIGHT), ink, row, last;
    int win_w = PANEL_W, win_h = PANEL_ROWS << (hh & 1u);

    if (!entry || hh > 1 || x < 0 || y < 0 || x >= win_w || y >= win_h ||
        w <= 0 || h <= 0 || w > win_w - x || h > win_h - y ||
        !(pending & 1u) || S.window != owned || S.window_request != pending || user != pending ||
        WORD(GUI_DRAW_WINDOW) != owned || WORD(GUI_DRAW_TASK) != rc0(R_GET_TASK_SELF))
        return;
    if (!may_draw(pending, owned) || !back_context_ok(ctx) || rc1(R_ACQUIRE_CONTEXT, ctx) != 0) {
        S.blocked_draw = pending;
        return;
    }
    q7_prep_arg prep = {&S.ui, WORD(ctx + 0x10), sample_capture_bits(),
                        S.cmd_count, S.tick_count, S.draw_count};
    ink = (unsigned)call_mod(entry, Q7_OP_PREP, &prep);
    if (WORD(GUI_LIVE_CONTEXT) != ctx || !back_context_ok(ctx) || !ink) {
        S.blocked_draw = pending;
    } else {
        uintptr_t base = WORD(ctx + 0x10) + PANEL_ROW * ROW_BYTES + PANEL_X / 2;
        last = (unsigned)(y + h - 1) >> hh;
        /* The module treats row PANEL_ROWS (Q7_SCREEN_ROWS) as a palette commit, with no
         * VRAM write. It must pass the same ownership check as the visible rows. */
        if (last == PANEL_ROWS - 1u) ++last;
        q7_paint_arg pa = {0, 0, ink, &S.ui};
        for (row = (unsigned)y >> hh; row <= last; ++row) {
            if (!may_draw(pending, owned)) { S.blocked_draw = pending; break; }
            pa.dst = (volatile uint8_t *)(base + row * ROW_BYTES);
            pa.row = row;
            call_mod(entry, Q7_OP_SCREEN, &pa);
        }
        if (row > last) S.draw_count++;
    }
    rc1(R_RELEASE_CONTEXT, ctx);
}

static ARM_ROM void draw_panel(uintptr_t owned, unsigned user, int x, int y, int w, int h) {
    draw_panel_body(owned, user, x, y, w, h);
}

static THUMB int can_open_head(uint32_t pending, uintptr_t head, unsigned mode) {
    return pending == S.ui.request && WORD(CTRL_PREFILTER) == (uintptr_t)observe_command &&
           stock_allows_panel() && lcd_is_on() && capture_idle() &&
           WORD(GUI_MODE) == mode && WORD(GUI_WINDOW_HEAD) == head &&
           ram_object(head, sizeof(native_window)) && WORD(head + 0x28) == 0;
}

static THUMB_NI int open_panel(uint32_t pending) {
    uintptr_t expected_lock = S.window_lock;
    if (!manager_alive() || rc0(R_LOCK_WINDOWS) != 0) return 0;
    uintptr_t lock = WORD(GUI_WINDOW_LOCK), head = WORD(GUI_WINDOW_HEAD);
    unsigned hh = WORD(GUI_HALF_HEIGHT) & 1u, mode = WORD(GUI_MODE);
    native_window *record = 0;
    if (lock == expected_lock && can_open_head(pending, head, mode)) {
        record = alloc_heap(sizeof(native_window));
        if (record) {
            if (!app_heap_object((uintptr_t)record, sizeof *record) || (uintptr_t)record == head) {
                record = 0;
            } else if (!can_open_head(pending, head, mode)) {
                free_win(record);
                record = 0;
            } else {
                record->tag = S.window_magic;
                record->visible = 1;
                record->deleting = 0;
                record->layer = 0;
                record->x = PANEL_X;
                record->y = PANEL_ROW << hh;
                record->width = PANEL_W;
                record->height = PANEL_ROWS << hh;
                record->draw = draw_panel;
                record->user = pending;
                record->previous = 0;
                record->next = head;
                unsigned irq = lock_irq();
                S.open_mode = (uint8_t)mode;
                S.under_win = head;
                S.window_request = pending;
                S.window = (uintptr_t)record;
                WORD(head + 0x28) = (uintptr_t)record;
                WORD(GUI_WINDOW_HEAD) = (uintptr_t)record;
                unlock_irq(irq);
                repaint_win((uintptr_t)record, 0,
                    PANEL_X, PANEL_ROW << hh, PANEL_W, PANEL_ROWS << hh);
            }
        }
    }
    unlock_windows(lock, expected_lock);
    return record != 0;
}

static THUMB_NI void repaint_panel(uint32_t pending) {
    uintptr_t expected_lock = S.window_lock;
    if (!manager_alive() || !capture_idle() || rc0(R_LOCK_WINDOWS) != 0) return;
    uintptr_t lock = WORD(GUI_WINDOW_LOCK);
    if (lock == expected_lock && manager_alive() && pending == S.ui.request &&
        stock_allows_panel() && lcd_is_on() && capture_idle()) {
        native_window *record = find_owned_window_locked();
        if (record) {
            S.ui.menu_dirty = 0;
            repaint_win((uintptr_t)record, 0,
                record->x, record->y, record->width, record->height);
        }
    }
    unlock_windows(lock, expected_lock);
}

static THUMB_NI int destroy_panel(void) {
    uintptr_t expected_lock = S.window_lock;
    if (powering_off()) { S.retired = 1; return -1; }
    if (!manager_alive()) {
        S.retired = 1;
        replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t), 0);
        return -1;
    }
    if (!capture_idle() || rc0(R_LOCK_WINDOWS) != 0) return 0;

    uintptr_t lock = WORD(GUI_WINDOW_LOCK);
    native_window *record = 0;
    int lost = 0;
    if (lock != expected_lock || !manager_alive()) {
        lost = 1;
    } else if (!powering_off() && capture_idle()) {
        record = find_owned_window_locked();
        if (!record) {
            lost = 1;
        } else {
            unsigned irq = lock_irq();
            int vis = record->visible != 0;
            uintptr_t rprev = record->previous;
            int rx = record->x, ry = record->y, rw = record->width, rh = record->height;
            record->draw = ROM(NOOP_DRAW, draw_t);
            record->deleting = 1;
            unlock_irq(irq);
            if (vis) repaint_win((uintptr_t)record, rprev, rx, ry, rw, rh);
            irq = lock_irq();
            uintptr_t unext = record->next, uprev = record->previous;
            if (unext) WORD(unext + 0x28) = uprev;
            if (uprev) WORD(uprev + 0x2C) = unext;
            if (WORD(GUI_WINDOW_HEAD) == (uintptr_t)record) WORD(GUI_WINDOW_HEAD) = unext;
            if (WORD(GUI_WINDOW_TAIL) == (uintptr_t)record) WORD(GUI_WINDOW_TAIL) = uprev;
            record->tag = 0;
            S.window = 0;
            S.window_request = 0;
            unlock_irq(irq);
        }
    }
    unlock_windows(lock, expected_lock);
    if (record) { free_win(record); return 1; }
    if (lost) {
        S.retired = 1;
        if (!powering_off()) replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t), 0);
        return -1;
    }
    return 0;
}

/* --- Q7 CF interlock (R-29/R-32), SHA-256 pairing, and staged module loader --- */

static THUMB_NI int recorder_parked_locked(uintptr_t flag, uintptr_t q) {
    if (!ram_object(flag, 0x1Cu) || WORD(flag) != 5u ||
        !ram_object(q, 0x34u) || WORD(q) != 4u)
        return 0;
    uintptr_t qhead = q + 0x10u, qnode = WORD(qhead);
    if (WORD(q + 0x18u) == 0u && qnode != qhead &&
        ram_object(qnode, 0x1Cu) && WORD(qnode + 4u) == qhead)
        return 1;
    uintptr_t fhead = flag + 0x0Cu, node = WORD(fhead), prev = fhead;
    for (unsigned i = 0; i < 16u && node != fhead; ++i) {
        if (!ram_object(node, 0x1Cu) || WORD(node + 4u) != prev) return 0;
        if (WORD(node + 8u) & 1u) return 1;
        prev = node;
        node = WORD(node);
    }
    return 0;
}

static THUMB_NI int card_lock(void) {
    if (S.cf_locked) return 0;
    unsigned irq = lock_irq();
    uintptr_t flag = WORD(RECORD_CF_FLAG), q = WORD(RECORD_CF_QUEUE);
    uint8_t gen = BYTE(CF_PROTECT_GEN);
    int pre = stock_allows_panel() && capture_idle() &&
              recorder_parked_locked(flag, q) && (WORD(flag + 8u) & 1u) != 0u;
    unlock_irq(irq);
    if (!pre) return 0;
    DIAG(3);
    S.cf_gen = gen;
    rc0(R_CF_PROTECT_ON);
    irq = lock_irq();
    int same = BYTE(CF_PROTECT_GEN) == gen;
    int ok = same && WORD(RECORD_CF_FLAG) == flag && WORD(RECORD_CF_QUEUE) == q &&
             stock_allows_panel() && capture_idle() &&
             (WORD(flag + 8u) & 1u) == 0u && recorder_parked_locked(flag, q);
    if (ok) S.cf_locked = 1;
    unlock_irq(irq);
    if (!ok) {
        if (same) rc0(R_CF_PROTECT_OFF);
        return 0;
    }
    return 1;
}

static THUMB void card_unlock(void) {
    unsigned irq = lock_irq();
    if (!S.cf_locked) { unlock_irq(irq); return; }
    S.cf_locked = 0;
    int restore = BYTE(CF_PROTECT_GEN) == S.cf_gen;
    unlock_irq(irq);
    if (restore) rc0(R_CF_PROTECT_OFF);
}

static THUMB_NI int card_session_held(void) {
    unsigned irq = lock_irq();
    uintptr_t flag = WORD(RECORD_CF_FLAG), q = WORD(RECORD_CF_QUEUE);
    int held = S.cf_locked && !S.retired && !powering_off() &&
               BYTE(CF_PROTECT_GEN) == S.cf_gen &&
               ram_object(flag, 0x1Cu) && (WORD(flag + 8u) & 1u) == 0u &&
               recorder_parked_locked(flag, q);
    unlock_irq(irq);
    return held;
}

/* Called by ENGINE.BIN before every card call and every developed row. sl_task (30) runs
 * the whole job, so every 8th row it sleeps one 10 ms tick: PowerMgr (32) and other
 * lower-priority Canon tasks keep running (CtrlSrv 25 and GuiMainTask 24 preempt it
 * anyway). The session is re-proven after the sleep. MENU/JUMP/DELETE/PLAY advance
 * S.ui.request in the CtrlSrv task, which cancels the job here on the next call.
 * Q7b: a cancel reports every failed condition (Q7_WHY_*) for the diagnostic record. */
static THUMB_NI int q7_check_body(unsigned progress) {
    if (!(progress & 7u) && progress != S.yield_row) {
        S.yield_row = progress;
        rc1(R_SLEEP_MS, 10);
    }
    if (!card_session_held()) return Q7_LOST;
    q7_ui_state *u = &S.ui;
    uint32_t req = u->dev_req;
    unsigned why = (req != u->request ? Q7_WHY_REQUEST : 0u) |
                   (panel_active(req) ? 0u : Q7_WHY_PANEL) |
                   (stock_allows_panel() ? 0u : Q7_WHY_STOCK) |
                   (capture_idle() ? 0u : Q7_WHY_CAPTURE);
    if (why) return (int)(why | Q7_CANCEL);
    if (progress >= (unsigned)u->dev_prog + 64u) {
        u->dev_prog = (uint16_t)progress;
        u->menu_dirty = 1;
    }
    if (u->menu_dirty) repaint_panel(req);
    return Q7_GO;
}

static ARM_ROM int q7_check(unsigned progress) { return q7_check_body(progress); }

static THUMB uint32_t ror32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static const uint32_t SHA_K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static THUMB_NI void *q7_verify_relocate(uint8_t *storage, uint32_t *scratch) {
    static const uint32_t iv[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    static const uint32_t digest[8] = Q7_DIGEST;
    uint32_t *h = scratch, *w = scratch + 8;
    for (unsigned i = 0; i < 8u; ++i) h[i] = iv[i];
    unsigned padded = (Q7_FILE + 9u + 63u) & ~63u;
    for (unsigned blk = 0; blk < padded; blk += 64u) {
        for (unsigned i = 0; i < 64u; ++i) {
            unsigned p = blk + i;
            uint8_t b = p < Q7_FILE ? storage[p] : (p == Q7_FILE ? 0x80u :
                        (p >= padded - 4u ? (uint8_t)((Q7_FILE * 8u) >> (8u * (padded - 1u - p))) : 0u));
            w[i >> 2] = (w[i >> 2] << 8) | b;
        }
        uint32_t a=h[0], b=h[1], c=h[2], d=h[3], e=h[4], f=h[5], g=h[6], z=h[7];
        for (unsigned i = 0; i < 64u; ++i) {
            if (i >= 16u) {
                uint32_t x = w[(i - 15u) & 15u], y = w[(i - 2u) & 15u];
                w[i & 15u] += (ror32(x,7)^ror32(x,18)^(x>>3)) + w[(i - 7u) & 15u] +
                              (ror32(y,17)^ror32(y,19)^(y>>10));
            }
            uint32_t t1 = z + (ror32(e,6)^ror32(e,11)^ror32(e,25)) + ((e&f)^(~e&g)) +
                          SHA_K[i] + w[i & 15u];
            uint32_t t2 = (ror32(a,2)^ror32(a,13)^ror32(a,22)) + ((a&b)^(a&c)^(b&c));
            z=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=z;
    }
    for (unsigned i = 0; i < 8u; ++i) if (h[i] != digest[i]) return 0;
    uint8_t *code = storage + Q7_HEADER;
    const uint32_t *rel = (const uint32_t *)(code + Q7_IMAGE);
    for (unsigned i = 0; i < Q7_RELOCS; ++i)
        *(uint32_t *)(code + rel[i]) += (uintptr_t)code;
    for (unsigned i = Q7_IMAGE; i < Q7_MEMORY; ++i) code[i] = 0;
    return code;
}

static THUMB_NI void q7_unload_module(int do_free) {
    uintptr_t entry = S.mod_entry;
    if (entry) call_mod(entry, Q7_OP_THEME_OFF, 0);
    unsigned irq = lock_irq();
    void *raw = S.mod_raw;
    S.mod_entry = 0;
    if (do_free) S.mod_raw = 0;
    unlock_irq(irq);
    if (do_free && raw) free_win(raw);
}

static THUMB_NI int q7_load_module(void) {
    if (S.mod_entry) return 1;
    if (!card_lock()) return 0;

    void *raw = 0, *entry = 0;
    uintptr_t heap = WORD(APP_HEAP_PTR);
    unsigned req = ((Q7_STORAGE + 31u) & ~31u) + 128u;
    uint32_t fb = app_heap_object(heap, 0x4Cu) ? WORD(heap + 0x20u) : 0u;
    if (fb > SL_MM_APP_HEAP_END - SL_MM_APP_HEAP_START || fb < Q7_CANON_RESERVE + req + 32u)
        goto unlock;
    raw = alloc_heap(req);
    if (!raw || !app_heap_object((uintptr_t)raw, req)) { raw = 0; goto unlock; }
    if (WORD(heap + 0x20u) < Q7_CANON_RESERVE) goto unlock;

    uint8_t *storage = (uint8_t *)(((uintptr_t)raw + 31u) & ~(uintptr_t)31u);
    uint8_t *io_buf = (uint8_t *)((uintptr_t)storage | UNCACHED_RAM);
    uint32_t *scratch = (uint32_t *)(storage + ((Q7_STORAGE + 31u) & ~31u));
    rc0(R_DC_CLEAN_INV_ALL);

    if (!card_session_held()) goto unlock;
    int fd = (int)rom_fn(R_FIO_OPEN, (uintptr_t)"A:/SL/ENGINE.BIN", 0, 0);
    if (fd < 0) goto unlock;

    unsigned n = 0;
    int lost = 0;
    while (n < Q7_FILE) {
        if (!card_session_held()) { lost = 1; break; }
        unsigned want = Q7_FILE - n;
        if (want > 4096u) want = 4096u;
        int got = (int)rom_fn(R_FIO_READ, (uint32_t)fd, (uintptr_t)(io_buf + n), want);
        if (got <= 0 || (unsigned)got > want) break;
        n += (unsigned)got;
    }
    int exact = 0;
    if (!lost && n == Q7_FILE) {
        if (!card_session_held()) lost = 1;
        else exact = (int)rom_fn(R_FIO_READ, (uint32_t)fd, (uintptr_t)(io_buf + Q7_FILE), 1u) == 0;
    }
    int closed = -1;
    if (!lost && card_session_held()) closed = (int)rc1(R_FIO_CLOSE, (uint32_t)fd);

    card_unlock();
    if (!lost && closed == 0 && exact) {
        rc0(R_DC_CLEAN_INV_ALL);
        entry = q7_verify_relocate(storage, scratch);
        if (entry) {
            rc0(R_DC_CLEAN_ALL);
            rc0(R_IC_INV_ALL);
            S.mod_raw = raw;
            S.mod_entry = (uintptr_t)entry;
            return 1;
        }
    }
    free_win(raw);
    return 0;

unlock:
    card_unlock();
    if (raw) free_win(raw);
    return 0;
}

static THUMB_NI void q7_run_develop(uint32_t pending) {
    S.ui.dev_busy = 1; S.ui.dev_state = DEV_BUSY;
    S.ui.dev_code = 0; S.ui.dev_out = 0; S.ui.dev_prog = 0;
    S.yield_row = 0;
    repaint_panel(pending);

    int status = Q7_E_LOCK;
    if (q7_load_module() && card_lock()) {   /* loaded already unless E1's probe runs */
        DIAG(4);
        q7_ctx ctx;
        ctx.abi = Q7_ABI;
        for (unsigned i = 0; i < 9u; ++i) ctx.options[i] = S.ui.opts[i];
        ctx.check = q7_check;   /* q7_main zeroes output and high_water; reserved is unread */
        ctx.services = 0;
        ctx.ui = &S.ui;
        status = call_mod(S.mod_entry, Q7_OP_DEVELOP, &ctx);
        S.ui.dev_out = ctx.output;
        card_unlock();
    }
    S.ui.dev_code = (uint32_t)status;
    S.ui.dev_state = (uint8_t)(status == Q7_DONE ? DEV_DONE : DEV_ERR);
    S.ui.dev_prog = 0;
    S.ui.dev_busy = 0;
    S.ui.dev_req = 0;
    S.ui.menu_dirty = 1;
    if (panel_active(pending)) repaint_panel(pending);
}

/* A JUMP session closed by SL's own keys (JUMP/MENU/Trash), or one that failed to open,
 * leaves Canon's Menu the way it entered: Canon's IDLE handler answers MENU in mode 2 with
 * 0xFF825930(0, 0). Dismissals by Canon state (half-shutter, capture, modal) and Canon's own
 * commands leave the mode to Canon. Callers run only while not retired or powering off,
 * after destroy_panel proved capture idle; MainCtrl arbitrates the request like a MENU press. */
static THUMB_NI void leave_jump_menu(uint32_t session) {
#ifdef SL_LV_DIAG
    (void)session;   /* diagnostic build: Canon's Menu stays open for Sensor cleaning */
#else
    if (session == S.jump_request && session != S.dismissed && WORD(GUI_MODE) == 2u)
        rc1(R_GUI_MODE_REQ, 0);
#endif
}

static THUMB_NI int retire_guest(int restore_filter) {
    S.retired = 1;
    ctrl_stack_op(0);
    q7_unload_module(0);
    if (restore_filter && !powering_off())
        replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t), 0);
    return -1;
}

static THUMB int rom_verified(void) {
    uint32_t h1 = 0x811c9dc5u, h2 = 0x9e3779b9u;
    for (unsigned i = 0; i < R_COUNT; ++i) {
        uint32_t w = WORD(ROM_ADDR[i]);
        h1 = (h1 ^ w) * 0x01000193u;
        h2 = ((h2 ^ w) * 0x85ebca6bu) ^ (h1 >> 13);
    }
    return h1 == ROM_FP_H1 && h2 == ROM_FP_H2;
}

static THUMB_NI int sl_r78_30d_step(void) {
    uint32_t pending;
    S.tick_count++;
    if (powering_off()) return retire_guest(0);
    if (!S.window_lock) {
        if (!rom_verified()) return retire_guest(0);
        if (WORD(CTRL_PREFILTER) != CTRL_PASS) return 0;
        unsigned irq = lock_irq();
        S.window_magic = WORD(GUI_WINDOW_MAGIC);
        S.window_lock = WORD(GUI_WINDOW_LOCK);
        int ready = manager_alive() &&
                    shooting_background(WORD(GUI_BACKGROUND), WORD(GUI_HALF_HEIGHT));
        if (!ready) { S.window_magic = 0; S.window_lock = 0; }
        unlock_irq(irq);
        if (!ready) return 0;
        replace_prefilter(ROM(CTRL_PASS, prefilter_t), observe_command, 1);
    }

    if (!S.retired && (!manager_alive() || WORD(CTRL_PREFILTER) != (uintptr_t)observe_command))
        retire_guest(1);

    pending = S.ui.request;
    if ((pending & 1u) && !S.window && pending == S.jump_request && pending != S.dismissed &&
        (WORD(GUI_MODE) != 2u || !lcd_is_on() || !stock_allows_panel())) {
        /* JUMP session: wait for Canon's Menu (mode 2, LCD on, its window up). */
        if (S.jump_wait && !powering_off()) { --S.jump_wait; return 0; }
        S.dismissed = pending;
    }
    if (pending & 1u) {
        if (pending == S.blocked_draw || !stock_allows_panel() || !capture_idle() ||
            (S.window && !lcd_is_on()))
            S.dismissed = pending;
    }
    if (S.window) {
        unsigned irq = lock_irq();
        int owned = find_owned_window_locked() != 0;
        unlock_irq(irq);
        if (!owned) return retire_guest(1);
        if (!S.retired && pending != S.dismissed && (pending & 1u) && S.window_request == pending) {
#ifndef SL_LV_DIAG   /* the diagnostic build runs no panel Develop job */
            if (S.ui.dev_req == pending && !S.ui.dev_busy) {
                q7_run_develop(pending);
                return 0;
            }
#endif
            if (S.ui.menu_dirty) repaint_panel(pending);
            return 0;
        }
        uint32_t session = S.window_request;
        ctrl_stack_op(0);
        int rc = destroy_panel();
        if (rc < 0) { q7_unload_module(0); return -1; }
        if (rc > 0) { q7_unload_module(1); leave_jump_menu(session); }
        return 0;
    }
    ctrl_stack_op(0);                  /* returns at once when not linked */
    if (S.retired) { q7_unload_module(0); return -1; }
    if (!(pending & 1u) || pending == S.dismissed || !lcd_is_on()) {
        if (pending & 1u) S.dismissed = pending;
        /* Live View probe (E1): armed on the Live View page, it runs once, with no panel,
         * when Canon's own sensor cleaning has started. Only the cleaning dialog's OK requests
         * GUI mode 0x13, which sets MainCtrl's GUI-lock flag (docs/LIVE_VIEW_PLAN_30D.md).
         * The module's develop entry disarms lv_probe, then runs the probe instead of a develop.
         * stock_allows_panel() lets the card lock past Canon's screen checks while the probe
         * is due; a refused module load or card lock leaves it armed for the next tick. */
#ifdef SL_LV_DIAG
        /* While the cleaning lock holds, the CF lamp blinks S.diag times every 3.2 s:
         * 1 capture busy, 2 card lock refused, 3 module load failed, 4 module ran. */
        if (WORD(GUI_LOCK_FLAG)) {
            unsigned p = S.tick_count & 31u;
            cf_lamp((p >> 2) < S.diag && !(p & 2u));
        }
        if (S.ui.lv_probe & WORD(GUI_LOCK_FLAG)) { DIAG(1 + capture_idle()); q7_run_develop(0); }
#else
        if (S.ui.lv_probe & WORD(GUI_LOCK_FLAG)) q7_run_develop(0);   /* both are 0 or 1 */
#endif
        q7_unload_module(1);
        return 0;
    }

    if (q7_load_module() && open_panel(pending)) {
        ctrl_stack_op(1);
        if (pending != S.ui.request || pending == S.blocked_draw ||
            !stock_allows_panel() || !capture_idle() || !lcd_is_on())
            S.dismissed = pending;
        return 0;
    }
    q7_unload_module(1);
    leave_jump_menu(pending);
    S.dismissed = pending;
    return 0;
}

void sl_task(void *arg) {
    (void)arg;
    while (sl_r78_30d_step() == 0)
        ROM(SLEEP_MS, int (*)(int))(100);
    for (;;) {
#ifdef SL_LV_DIAG
        if (WORD(GUI_LOCK_FLAG)) cf_lamp(1);   /* steady lamp: the guest retired */
#endif
        ROM(SLEEP_MS, int (*)(int))(1000);
    }
}
