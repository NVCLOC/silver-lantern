/* EOS 30D 1.0.6 native startup interactive menu (Q6). Built by payload/r78/build.sh.
 * GPLv2. Part of Silver Lantern.
 *
 * Builds on the hardware-verified Q5c display/coexistence baseline (891813f, [EXEC][FEAT]):
 * - 720x480 window space over Canon's 720x240 4bpp back buffer ([0x5C2C] <= 1, 721/720/240).
 * - Neutral-chroma YUV ink selection: Canon 0xFFA114AC loads [0x1B908] entries as
 *   {alpha, Y, U_off128, V_off128} and subtracts 0x80 before 0xFFA112F8, so neutral inks
 *   have |U-0x80|+|V-0x80| <= 24. Fixes the neon-green INFO palette background (R-26).
 * - Modal CtrlSrv controller stack attachment ([0x5958] under [0x5950]) while open so
 *   Quick Control Dial / Main Dial (0x82B/0x82C), SET (0x812/0x10000034), INFO (0x829),
 *   MENU (0x80F), and JUMP (0x810) drive Silver Lantern without leaking to IDLEHandler.
 * - Four interactive tabs: FILM, EXP, SYS (live free Canon app heap [0xDFA8]+0x20, buffers,
 *   flags, CtrlSrv command monitor), and PAL (all 16 live [0x1B908] swatches + AAYYUUVV).
 * - Pure-C UI/validation helpers compile as ARMv5TE Thumb (-mthumb-interwork); every
 *   Canon entry point and ROM-calling function stays ARM so Canon's mov pc, lr leaf
 *   returns never observe a Thumb link register. 100% RAM-only, fits in 8 KiB reserve.
 * Nothing here writes flash, bootflag, NVRAM, the CF card, or MPU state. */
#include <stdint.h>

#include "sl_30d_memmap.h"
#include "rom30d.h"

#define WORD(addr) (*(volatile uint32_t *)(addr))
#define BYTE(addr) (*(volatile uint8_t *)(addr))
#define ROM(addr, type) ((type)(uintptr_t)(addr))
#define NOINLINE __attribute__((noinline))
#define ARM_ROM __attribute__((noinline, optimize("no-optimize-sibling-calls")))
#define THUMB __attribute__((target("thumb")))
#define THUMB_NI __attribute__((target("thumb"), noinline))

enum {
    CTRL_LOCK = 0x5950,
    CTRL_CUR = 0x5954,
    CTRL_HEAD = 0x5958,
    CTRL_GEN = 0x595C,
    CTRL_COMMAND_HOLD = 0x597C,
    CTRL_PREFILTER = 0x13C4C,
    CTRL_PASS = 0xFF90FE94u,
    CTRL_SET_PREFILTER = 0xFF90FB80u,
    DISPATCH_CTRL = 0xFF90ECA4u,
    TAKE_RECURSIVE = 0xFFB162E0u,
    GIVE_RECURSIVE = 0xFFB16408u,
    LOCK_IRQ = 0xFFB219E8u,
    UNLOCK_IRQ = 0xFFB219F4u,
    SLEEP_MS = 0xFFB21D50u,
    LOCK_WINDOWS = 0xFF930AE0u,
    GIVE_SEMAPHORE = 0xFFB16B44u,
    REPAINT_HELPER = 0xFF92F8CCu,
    NOOP_DRAW = 0xFF92F1BCu,
    GET_TASK_SELF = 0xFFB1794Cu,
    ACQUIRE_CONTEXT = 0xFF92923Cu,
    RELEASE_CONTEXT = 0xFF929288u,
    PEEK_FLAG = 0xFFB151B8u,
    DRAW_BACKGROUND = 0xFF825D18u,
    REQUEST_LCD_ON = 0xFF8497BCu,
    REQUEST_LCD_OFF = 0xFF8497E4u,
    GUI_MODE = 0x1E90,
    GUI_BACKGROUND = 0x1EA0,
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
    DISPLAY_POWER_FLAG = 0x1175C,
    SCANOUT = 0x1B900,
    LIVE_YUV_PALETTE = 0x1B908,
    MAIN_STATE = 0x27160,
    SHUTTER_STATE = 0x286C0,
    CAPTURE_FLAG = 0x286E0,
    SHOOT_SHUTDOWN = 0x2CA20,
    CMD_MENU = 0x80Fu,
    CMD_JUMP = 0x810u,
    CMD_SET = 0x812u,
    CMD_INFO = 0x829u,
    CMD_DIAL_CW = 0x82Bu,
    CMD_DIAL_CCW = 0x82Cu,
    CMD_DELETE = 0x10000001u,
    CMD_SET_IDLE = 0x10000034u,
    LCD_WAKE_POLLS = 30,
    VIEW_W = 720,
    VIEW_ROWS = 240,
    VIEW_STRIDE = 721,
    ROW_BYTES = 360,
    FB_BYTES = ROW_BYTES * VIEW_ROWS,
    PANEL_X = 64,
    PANEL_ROW = 24,
    PANEL_W = 592,
    PANEL_ROWS = 192,
    PANEL_BYTES = PANEL_W / 2,
    SDRAM_WINDOW = 0x08000000u,
    UNCACHED_RAM = 0x10000000u
};

enum { TAB_FILM, TAB_EXP, TAB_SYS, TAB_PAL, TAB_COUNT };

static const uint32_t ROM_WORDS[][2] = {
    {CTRL_PASS, 0xE3A00001u},       {CTRL_SET_PREFILTER, 0xE3500000u},
    {DISPATCH_CTRL, 0xE92D47F0u},   {TAKE_RECURSIVE, 0xE92D4070u},
    {GIVE_RECURSIVE, 0xE92D4070u},  {LOCK_IRQ, 0xE52DE004u},
    {UNLOCK_IRQ, 0xE52DE004u},      {SLEEP_MS, 0xE92D4010u},
    {LOCK_WINDOWS, 0xE52DE004u},    {GIVE_SEMAPHORE, 0xE92D4070u},
    {REPAINT_HELPER, 0xE92D4FF0u},  {NOOP_DRAW, 0xE1A0F00Eu},
    {GET_TASK_SELF, 0xE92D4070u},   {ACQUIRE_CONTEXT, 0xE1A03000u},
    {RELEASE_CONTEXT, 0xE52DE004u}, {PEEK_FLAG, 0xE92D4070u},
    {SL_MM_FN_ALLOC, 0xE52DE004u},  {SL_MM_FN_FREE, 0xE52DE004u},
    {DRAW_BACKGROUND, 0xE92D4010u}, {REQUEST_LCD_ON, 0xE92D4010u},
    {REQUEST_LCD_OFF, 0xE92D4010u}, {0xFF8250B4u, 0xEB041058u},
    {0xFFA11CC8u, 0xE3A03E2Du}
};

typedef int (*prefilter_t)(unsigned command, unsigned argument);
typedef int (*ctrl_fn_t)(uintptr_t priv, unsigned command, unsigned a1, unsigned a2);
typedef void (*draw_t)(uintptr_t window, unsigned user, int x, int y, int w, int h);
typedef void (*repaint_t)(uintptr_t window, uintptr_t previous, int x, int y, int w, int h);
typedef int (*window_op_t)(uintptr_t window);
typedef int (*take_rec_t)(uintptr_t lock, unsigned timeout);
typedef unsigned (*task_self_t)(void);
typedef int (*flag_peek_t)(uintptr_t flag, uint32_t *bits);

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

/* Single state block keeps every ARM function to one base literal load. */
static struct {
    volatile uintptr_t window;         /* +0x00 */
    volatile uint32_t window_request;  /* +0x04 */
    volatile uint32_t blocked_draw;    /* +0x08 */
    volatile uint32_t request;         /* +0x0C */
    volatile uint32_t dismissed;       /* +0x10 */
    volatile uint32_t last_cmd;        /* +0x14 */
    volatile uint32_t cmd_count;       /* +0x18 */
    volatile uint32_t tick_count;      /* +0x1C */
    volatile uint32_t draw_count;      /* +0x20 */
    uint32_t window_magic;             /* +0x24 */
    uint32_t window_lock;              /* +0x28 */
    uint32_t wake_request;             /* +0x2C */
    ctrl_node ctrl;                    /* +0x30 */
    uint32_t sys[14];                  /* +0x40 */
    uintptr_t under_win;               /* +0x78 */
    volatile uint8_t retired;          /* +0x7C */
    volatile uint8_t menu_dirty;
    volatile uint8_t cur_tab;
    volatile uint8_t cur_row[2];
    volatile uint8_t opts[9];
    uint8_t woke_lcd;
    uint8_t lcd_wait;
    volatile uint8_t ctrl_linked;
    uint8_t open_mode;
} S;

static const char TABS_S[] = "FILM\0EXP\0SYS\0PAL";
static const char LABELS_S[] =
    "STOCK\0GRAIN\0HILIGHT\0CONTR\0KEEP CR2\0"
    "HDR\0MULTI-EXP\0NR\0ISO";
static const char VALS_S[] =
    "STD\0PORTRA\0EKTAR\0GOLD\0TRI-X\0VELVIA\0CINE800T\0"
    "OFF\0FINE\0MED\0HEAVY\0"
    "SOFT\0STD\0CRISP\0"
    "-2\0-1\0""0\0+1\0+2\0"
    "LOCKED ON\0"
    "OFF\0""3F 1EV\0""3F 2EV\0"
    "OFF\0""2X\0""3X\0""4X\0"
    "OFF\0LOW\0HIGH\0"
    "NATIVE\0CANON";
static const uint8_t OPT_BASE[9] = {0, 7, 11, 14, 19, 20, 23, 27, 30};
static const uint8_t OPT_CNT[9]  = {7, 4,  3,  5,  1,  3,  4,  3,  2};

static const char SYS_FMT[] =
    "HEAP \10 KB:\4\0"
    "B:\10 V:\10\0"
    "M:\1 W:\1 L:\1\1 H:\1 F:\3 C:\4\0"
    "K:\10 T:\4 D:\4";
static const uint8_t SYS_VOFF[4] = {0, 2, 4, 11};

static const char GLYPHS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ:+-/>";
static const uint8_t FONT[sizeof GLYPHS - 1][7] = {
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, {0x11,0x11,0x19,0x15,0x13,0x11,0x11},
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
    {0x00,0x06,0x06,0x00,0x06,0x06,0x00}, {0x00,0x04,0x04,0x1F,0x04,0x04,0x00},
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, {0x01,0x01,0x02,0x04,0x08,0x10,0x10},
    {0x10,0x08,0x04,0x02,0x04,0x08,0x10}
};

static void draw_panel(uintptr_t, unsigned, int, int, int, int);

static ARM_ROM unsigned lock_irq(void) { return ROM(LOCK_IRQ, unsigned (*)(void))(); }
static ARM_ROM void unlock_irq(unsigned irq) { ROM(UNLOCK_IRQ, void (*)(unsigned))(irq); }
static ARM_ROM int lock_windows(void) { return ROM(LOCK_WINDOWS, int (*)(void))(); }
static ARM_ROM int take_rec(uintptr_t l) { return ROM(TAKE_RECURSIVE, take_rec_t)(l, 0); }
static ARM_ROM void give_rec(uintptr_t l) { ROM(GIVE_RECURSIVE, window_op_t)(l); }
static ARM_ROM native_window *alloc_win(void) {
    return ROM(SL_MM_FN_ALLOC, native_window *(*)(unsigned))(sizeof(native_window));
}
static ARM_ROM void free_win(void *p) { ROM(SL_MM_FN_FREE, void (*)(void *))(p); }
static ARM_ROM void repaint_win(uintptr_t w, uintptr_t prev, int x, int y, int width, int height) {
    ROM(REPAINT_HELPER, repaint_t)(w, prev, x, y, width, height);
}
static ARM_ROM void req_lcd(int on) {
    ROM(on ? REQUEST_LCD_ON : REQUEST_LCD_OFF, void (*)(void))();
}

static THUMB const char *nth_str(const char *s, unsigned n) {
    while (n--) { while (*s++) {} }
    return s;
}

static THUMB int app_heap_object(uintptr_t addr, unsigned bytes) {
    return bytes && !(addr & 3u) && bytes <= SL_MM_APP_HEAP_END &&
           addr >= SL_MM_APP_HEAP_START && addr <= SL_MM_APP_HEAP_END - bytes;
}

static THUMB_NI int ram_object(uintptr_t addr, unsigned bytes) {
    if (!bytes || (addr & 3u) || bytes > SL_RESV_BASE) return 0;
    return (addr >= SL_MM_SYS_POOL_START && addr <= SL_RESV_BASE - bytes) ||
           app_heap_object(addr, bytes);
}

static ARM_ROM void unlock_windows(uintptr_t lock, uintptr_t expected) {
    ROM(GIVE_SEMAPHORE, window_op_t)(ram_object(lock, 4) ? lock : expected);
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

static ARM_ROM uint32_t sample_capture_bits(void) {
    uintptr_t flag = WORD(CAPTURE_FLAG);
    uint32_t bits = 0;
    if (!ram_object(flag, 0x14) || ROM(PEEK_FLAG, flag_peek_t)(flag, &bits) != 0)
        return 0xFFFu;
    return bits;
}

static ARM_ROM int capture_idle(void) {
    uint32_t b = sample_capture_bits();
    return b != 0xFFFu && (b & 0x0Du) == 0x0Cu;
}

static THUMB int lcd_is_on(void) {
    return WORD(LCD_ON) == 1 && WORD(LCD_DISABLED) == 0;
}

static THUMB_NI unsigned visible_inks(void) {
    for (unsigned p = 0; p < 4u; ++p) {
        unsigned fl = p < 2u ? 0xEFu : 0x3Fu, mc = (p & 1u) ? 512u : 24u;
        unsigned dark = 0, light = 0, low = 256, high = 0;
        for (unsigned i = 0; i < 16u; ++i) {
            const volatile uint8_t *e = (const volatile uint8_t *)(LIVE_YUV_PALETTE + i * 4u);
            if (e[0] <= fl) continue;
            int u = (int)e[2] - 0x80, v = (int)e[3] - 0x80;
            if ((unsigned)(u < 0 ? -u : u) + (unsigned)(v < 0 ? -v : v) > mc) continue;
            if (e[1] < low) { low = e[1]; dark = i; }
            if (e[1] > high) { high = e[1]; light = i; }
        }
        if (low < high) return (light * 0x11u) << 8 | dark * 0x11u;
    }
    return 0;
}

static THUMB_NI int manager_alive(void) {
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

static THUMB_NI int guest_window_matches(uintptr_t node, uintptr_t owned, uint32_t token) {
    return owned != 0 && node == owned && app_heap_object(node, sizeof(native_window)) &&
           WORD(node) == S.window_magic && WORD(node + 8) == 0 &&
           WORD(node + 0x20) == (uintptr_t)draw_panel && WORD(node + 0x24) == token;
}

static THUMB_NI int stock_allows_panel(void) {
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

static ARM_ROM void replace_prefilter(prefilter_t expected, prefilter_t rep, int req_mgr) {
    unsigned irq = lock_irq();
    if (!powering_off() && (!req_mgr || manager_alive()) &&
        WORD(CTRL_PREFILTER) == (uintptr_t)expected)
        ROM(CTRL_SET_PREFILTER, void (*)(prefilter_t))(rep);
    unlock_irq(irq);
}

static THUMB int panel_active(uint32_t pending) {
    return S.window && (pending & 1u) && pending != S.dismissed && pending != S.blocked_draw;
}

static THUMB_NI int is_menu_cmd(unsigned c) {
    return c == CMD_DIAL_CW || c == CMD_DIAL_CCW || c == CMD_SET || c == CMD_SET_IDLE ||
           c == CMD_INFO || c == CMD_MENU || c == CMD_JUMP || c == CMD_DELETE;
}

static THUMB_NI int menu_apply_cmd(uint32_t pending, unsigned cmd) {
    if (cmd == CMD_JUMP || cmd == CMD_MENU || cmd == CMD_DELETE) {
        S.request = pending + 1u;
        return 0;
    }
    unsigned t = S.cur_tab;
    if (cmd == CMD_INFO) {
        S.cur_tab = (uint8_t)((t + 1u) & 3u);
    } else if (cmd == CMD_DIAL_CW || cmd == CMD_DIAL_CCW) {
        if (t < 2u) {
            unsigned n = t ? 4u : 5u, r = S.cur_row[t];
            S.cur_row[t] = (uint8_t)(cmd == CMD_DIAL_CW ? (r + 1u < n ? r + 1u : 0u)
                                                        : (r ? r - 1u : n - 1u));
        } else {
            S.cur_tab = (uint8_t)((cmd == CMD_DIAL_CW ? t + 1u : t + 3u) & 3u);
        }
    } else if (cmd == CMD_SET || cmd == CMD_SET_IDLE) {
        if (t < 2u) {
            unsigned oi = (t ? 5u : 0u) + S.cur_row[t];
            if (oi < 9u && OPT_CNT[oi] > 1u) {
                unsigned v = S.opts[oi] + 1u;
                S.opts[oi] = (uint8_t)(v < OPT_CNT[oi] ? v : 0u);
            }
        }
    } else {
        S.request = pending + 1u;
        return 1;
    }
    S.menu_dirty = 1;
    return 0;
}

static int menu_controller(uintptr_t priv, unsigned cmd, unsigned a1, unsigned a2) {
    uint32_t pending = S.request;
    (void)priv; (void)a1; (void)a2;
    if (S.retired || powering_off() || !panel_active(pending) ||
        !stock_allows_panel() || !capture_idle())
        return 1;
    return menu_apply_cmd(pending, cmd) != 0;
}

static THUMB_NI void ctrl_stack_op(int attach) {
    uintptr_t lock = WORD(CTRL_LOCK);
    if (attach == (int)S.ctrl_linked) return;
    if (powering_off() || !ram_object(lock, 4) || (lock & 1u)) {
        if (!attach) S.ctrl_linked = 0;
        return;
    }
    if (take_rec(lock) != 0) return;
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
    give_rec(lock);
}

static int observe_command(unsigned command, unsigned argument) {
    uint32_t pending = S.request;
    (void)argument;
    if (S.retired || WORD(CTRL_PREFILTER) != (uintptr_t)observe_command) return 1;
    S.cmd_count++;
    S.last_cmd = command;
    if (panel_active(pending)) {
        if (S.ctrl_linked && is_menu_cmd(command)) return 1;
        S.request = pending + 1u;
        return 1;
    }
    unsigned mode = WORD(GUI_MODE);
    int trigger = (command == CMD_JUMP && mode == 0) || (command == CMD_DELETE && mode == 2u);
    if (trigger && stock_allows_panel() && capture_idle()) {
        int closed = pending == S.dismissed || pending == S.blocked_draw;
        S.request = pending + (closed && (pending & 1u) ? 2u : 1u);
        return 1;
    }
    if (pending & 1u) S.request = pending + 1u;
    return 1;
}

static THUMB_NI int may_draw(uint32_t pending, uintptr_t owned) {
    return pending == S.request && pending != S.dismissed && pending != S.blocked_draw &&
           WORD(CTRL_PREFILTER) == (uintptr_t)observe_command &&
           WORD(GUI_WINDOW_HEAD) == owned && app_heap_object(owned, sizeof(native_window)) &&
           WORD(owned + 4) == 1 && WORD(owned + 8) == 0 &&
           stock_allows_panel() && lcd_is_on() && capture_idle();
}

static THUMB_NI void fill_bytes(volatile uint8_t *dst, unsigned n, uint8_t b) {
    while (n--) *dst++ = b;
}

static THUMB_NI volatile uint8_t *glyph_row(
        volatile uint8_t *dst, unsigned c, unsigned row, unsigned ink) {
    unsigned bits = 0;
    for (unsigned i = 0; GLYPHS[i]; ++i)
        if ((unsigned char)GLYPHS[i] == c) { bits = FONT[i][row]; break; }
    for (unsigned col = 0; col < 6u; ++col)
        *dst++ = (uint8_t)((bits & (16u >> col)) ? ink >> 8 : ink);
    return dst;
}

static THUMB_NI volatile uint8_t *draw_str(
        volatile uint8_t *dst, const char *s, unsigned row, unsigned ink) {
    while (*s) dst = glyph_row(dst, (unsigned char)*s++, row, ink);
    return dst;
}

static THUMB_NI volatile uint8_t *draw_hex(
        volatile uint8_t *dst, uint32_t v, unsigned digits, unsigned row, unsigned ink) {
    while (digits-- > 0) {
        unsigned n = (v >> (4u * digits)) & 15u;
        dst = glyph_row(dst, n < 10 ? '0' + n : 'A' - 10 + n, row, ink);
    }
    return dst;
}

static THUMB_NI void paint_panel_row(volatile uint8_t *dst, unsigned r, unsigned ink) {
    unsigned inv = ((ink & 0xFFu) << 8) | (ink >> 8);
    uint8_t bg = (uint8_t)ink, fg = (uint8_t)(ink >> 8);
    if (r == 0 || r == PANEL_ROWS - 1u || r == 19u || r == 35u || r == 168u) {
        fill_bytes(dst, PANEL_BYTES, fg);
        return;
    }
    fill_bytes(dst, PANEL_BYTES, bg);
    dst[0] = fg;
    dst[PANEL_BYTES - 1u] = fg;
    if (r < 19u) {
        fill_bytes(dst + 1, PANEL_BYTES - 2u, fg);
        if (r >= 6u && r < 13u) draw_str(dst + 93, "SILVER LANTERN Q6B", r - 6u, inv);
        return;
    }
    if (r >= 22u && r < 33u) {
        for (unsigned t = 0; t < TAB_COUNT; ++t) {
            volatile uint8_t *p = dst + 16u + t * 68u;
            unsigned ci = t == S.cur_tab ? inv : ink;
            fill_bytes(p, 56u, (uint8_t)ci);
            if (r >= 24u && r < 31u) draw_str(p + 8u, nth_str(TABS_S, t), r - 24u, ci);
        }
        return;
    }
    if (r >= 175u && r < 182u) {
        volatile uint8_t *p = draw_str(dst + 8, "DIAL:NAV SET:EDIT INFO:TAB MENU:EXIT K:", r - 175u, ink);
        draw_hex(p, S.last_cmd & 0xFFFFu, 4, r - 175u, ink);
        return;
    }
    if (r < 38u || r >= 166u) return;
    unsigned t = S.cur_tab, idx = (r - 38u) >> 4, off = (r - 38u) & 15u;
    if (t == TAB_PAL) {
        if (idx < 8u && off >= 4u && off < 11u) {
            for (unsigned s = 0; s < 2u; ++s) {
                unsigned pi = idx + s * 8u;
                volatile uint8_t *p = dst + (s ? 150u : 8u);
                uint32_t raw = WORD(LIVE_YUV_PALETTE + pi * 4u);
                uint32_t ayuv = ((raw & 0xFFu) << 24) | ((raw & 0xFF00u) << 8) |
                                ((raw >> 8) & 0xFF00u) | (raw >> 24);
                fill_bytes(p, 16u, (uint8_t)(pi * 0x11u));
                p = draw_hex(p + 20u, pi, 1, off - 4u, ink);
                p = glyph_row(p, ':', off - 4u, ink);
                draw_hex(p, ayuv, 8, off - 4u, ink);
            }
        }
        return;
    }
    if (off >= 1u && off < 14u) {
        unsigned gr = off - 4u;
        if (t < 2u && idx < (t ? 4u : 5u)) {
            unsigned oi = (t ? 5u : 0u) + idx, sel = idx == S.cur_row[t];
            unsigned ri = sel ? inv : ink;
            fill_bytes(dst + 4, PANEL_BYTES - 8u, (uint8_t)ri);
            if (off >= 4u && gr < 7u) {
                glyph_row(dst + 8, sel ? '>' : ' ', gr, ri);
                draw_str(dst + 18, nth_str(LABELS_S, oi), gr, ri);
                draw_str(dst + 150, nth_str(VALS_S, OPT_BASE[oi] + S.opts[oi]), gr, ri);
            }
        } else if (t == TAB_SYS && idx < 4u && off >= 4u && gr < 7u) {
            const char *f = nth_str(SYS_FMT, idx);
            unsigned vi = SYS_VOFF[idx];
            volatile uint8_t *p = dst + 10;
            for (unsigned c; (c = (unsigned char)*f++) != 0;)
                p = c <= 8u ? draw_hex(p, S.sys[vi++], c, gr, ink) : glyph_row(p, c, gr, ink);
        }
    }
}

static ARM_ROM void draw_panel(uintptr_t owned, unsigned user, int x, int y, int w, int h) {
    uint32_t pending = S.request;
    uintptr_t ctx = WORD(GUI_LIVE_CONTEXT);
    unsigned hh = WORD(GUI_HALF_HEIGHT), ink, row, last;
    int win_w = PANEL_W, win_h = PANEL_ROWS << (hh & 1u);

    if (hh > 1 || x < 0 || y < 0 || x >= win_w || y >= win_h ||
        w <= 0 || h <= 0 || w > win_w - x || h > win_h - y ||
        !(pending & 1u) || S.window != owned || S.window_request != pending || user != pending ||
        WORD(GUI_DRAW_WINDOW) != owned ||
        WORD(GUI_DRAW_TASK) != ROM(GET_TASK_SELF, task_self_t)())
        return;
    if (!may_draw(pending, owned) || !back_context_ok(ctx) ||
        ROM(ACQUIRE_CONTEXT, window_op_t)(ctx) != 0) {
        S.blocked_draw = pending;
        return;
    }
    ink = visible_inks();
    if (WORD(GUI_LIVE_CONTEXT) != ctx || !back_context_ok(ctx) || !ink) {
        S.blocked_draw = pending;
    } else {
        if (S.cur_tab == TAB_SYS) {
            uintptr_t heap = WORD(APP_HEAP_PTR);
            uint32_t hfree = ram_object(heap, 0x24) ? WORD(heap + 0x20) : 0;
            S.sys[0] = hfree; S.sys[1] = hfree >> 10;
            S.sys[2] = WORD(ctx + 0x10); S.sys[3] = WORD(SCANOUT);
            S.sys[4] = WORD(GUI_MODE); S.sys[5] = WORD(SHUTTER_STATE);
            S.sys[6] = WORD(LCD_ON); S.sys[7] = WORD(LCD_DISABLED);
            S.sys[8] = hh; S.sys[9] = sample_capture_bits();
            S.sys[10] = S.cmd_count; S.sys[11] = S.last_cmd;
            S.sys[12] = S.tick_count; S.sys[13] = S.draw_count;
        }
        uintptr_t base = WORD(ctx + 0x10) + PANEL_ROW * ROW_BYTES + PANEL_X / 2;
        last = (unsigned)(y + h - 1) >> hh;
        for (row = (unsigned)y >> hh; row <= last; ++row) {
            if (!may_draw(pending, owned)) { S.blocked_draw = pending; break; }
            paint_panel_row((volatile uint8_t *)(base + row * ROW_BYTES), row, ink);
        }
        if (row > last) S.draw_count++;
    }
    ROM(RELEASE_CONTEXT, window_op_t)(ctx);
}

static THUMB_NI int can_open_head(uint32_t pending, uintptr_t head, unsigned mode) {
    return pending == S.request && WORD(CTRL_PREFILTER) == (uintptr_t)observe_command &&
           stock_allows_panel() && lcd_is_on() && capture_idle() &&
           WORD(GUI_MODE) == mode && WORD(GUI_WINDOW_HEAD) == head &&
           ram_object(head, sizeof(native_window)) && WORD(head + 0x28) == 0;
}

static THUMB_NI int open_panel(uint32_t pending) {
    uintptr_t expected_lock = S.window_lock;
    if (!manager_alive() || lock_windows() != 0) return 0;
    uintptr_t lock = WORD(GUI_WINDOW_LOCK), head = WORD(GUI_WINDOW_HEAD);
    unsigned hh = WORD(GUI_HALF_HEIGHT) & 1u, mode = WORD(GUI_MODE);
    native_window *record = 0;
    if (lock == expected_lock && can_open_head(pending, head, mode)) {
        record = alloc_win();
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
    if (!manager_alive() || !capture_idle() || lock_windows() != 0) return;
    uintptr_t lock = WORD(GUI_WINDOW_LOCK);
    if (lock == expected_lock && manager_alive() && pending == S.request &&
        stock_allows_panel() && lcd_is_on() && capture_idle()) {
        native_window *record = find_owned_window_locked();
        if (record) {
            S.menu_dirty = 0;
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
    if (!capture_idle() || lock_windows() != 0) return 0;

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

static THUMB void clear_lcd_wake(void) {
    S.woke_lcd = 0;
    S.wake_request = 0;
    S.lcd_wait = 0;
}

static THUMB_NI void sleep_lcd_if_woke(void) {
    if (!S.woke_lcd) return;
    clear_lcd_wake();
    if (!S.retired && !powering_off() && stock_allows_panel() && capture_idle() &&
        ram_object(WORD(DISPLAY_POWER_FLAG), 0x14))
        req_lcd(0);
}

static THUMB_NI int retire_guest(int restore_filter) {
    S.retired = 1;
    clear_lcd_wake();
    ctrl_stack_op(0);
    if (restore_filter && !powering_off())
        replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t), 0);
    return -1;
}

static THUMB_NI int sl_r78_30d_step(void) {
    uint32_t pending;
    S.tick_count++;
    if (powering_off()) return retire_guest(0);
    if (!S.window_lock) {
        for (unsigned i = 0; i < sizeof ROM_WORDS / sizeof ROM_WORDS[0]; ++i)
            if (WORD(ROM_WORDS[i][0]) != ROM_WORDS[i][1]) return retire_guest(0);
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

    pending = S.request;
    if ((pending & 1u) || S.woke_lcd) {
        int stock_ok = stock_allows_panel(), cap_ok = capture_idle();
        if (!stock_ok || !cap_ok) clear_lcd_wake();
        if ((pending & 1u) && (pending == S.blocked_draw || !stock_ok || !cap_ok ||
                               (S.window && !lcd_is_on())))
            S.dismissed = pending;
    }
    if (S.window) {
        unsigned irq = lock_irq();
        int owned = find_owned_window_locked() != 0;
        unlock_irq(irq);
        if (!owned) return retire_guest(1);
        if (!S.retired && pending != S.dismissed && (pending & 1u) && S.window_request == pending) {
            if (S.menu_dirty) repaint_panel(pending);
            return 0;
        }
        ctrl_stack_op(0);
        int rc = destroy_panel();
        if (rc < 0) { clear_lcd_wake(); return -1; }
        if (rc > 0) sleep_lcd_if_woke();
        return 0;
    }
    if (S.ctrl_linked) ctrl_stack_op(0);
    if (S.retired) { clear_lcd_wake(); return -1; }
    if (!(pending & 1u) || pending == S.dismissed) { sleep_lcd_if_woke(); return 0; }

    if (!lcd_is_on()) {
        if (S.wake_request != pending) {
            if (!ram_object(WORD(DISPLAY_POWER_FLAG), 0x14)) { S.dismissed = pending; return 0; }
            req_lcd(1);
            S.wake_request = pending;
            S.woke_lcd = 1;
            S.lcd_wait = LCD_WAKE_POLLS;
            return 0;
        }
        if (S.lcd_wait > 0) { --S.lcd_wait; return 0; }
        S.dismissed = pending;
        sleep_lcd_if_woke();
        return 0;
    }
    S.wake_request = 0;
    S.lcd_wait = 0;

    if (open_panel(pending)) {
        ctrl_stack_op(1);
        S.menu_dirty = 0;
        if (pending != S.request || pending == S.blocked_draw ||
            !stock_allows_panel() || !capture_idle() || !lcd_is_on())
            S.dismissed = pending;
        return 0;
    }
    S.dismissed = pending;
    sleep_lcd_if_woke();
    return 0;
}

void sl_task(void *arg) {
    (void)arg;
    while (sl_r78_30d_step() == 0)
        ROM(SLEEP_MS, int (*)(int))(100);
    for (;;)
        ROM(SLEEP_MS, int (*)(int))(1000);
}
