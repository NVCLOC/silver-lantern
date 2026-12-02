/* Offline EOS 30D 1.0.6 coexistence prototype. See docs/R78_COEXISTENCE_30D.md.
 * Built only by tools/r78_check.py. GPLv2. Part of Silver Lantern. */
#include <stdint.h>

#include "sl_30d_memmap.h"
#include "sl_gui.h"

#define WORD(addr) (*(volatile uint32_t *)(addr))
#define ROM(addr, type) ((type)(uintptr_t)(addr))

enum {
    CTRL_PREFILTER = 0x13C4C,
    CTRL_COMMAND_HOLD = 0x597C,
    CTRL_PASS = 0xFF90FE94u,
    CTRL_SET_PREFILTER = 0xFF90FB80u,
    LOCK_IRQ = 0xFFB219E8u,
    UNLOCK_IRQ = 0xFFB219F4u,
    SLEEP_MS = 0xFFB21D50u,
    CREATE_WINDOW = 0xFF92FD38u,
    SHOW_WINDOW = 0xFF930130u,
    DELETE_WINDOW = 0xFF92F0DCu,
    GET_TASK_SELF = 0xFFB1794Cu,
    ACQUIRE_CONTEXT = 0xFF92923Cu,
    RELEASE_CONTEXT = 0xFF929288u,
    PEEK_FLAG = 0xFFB151B8u,
    DRAW_BACKGROUND = 0xFF825D18u,
    GUI_MODE = 0x1E90,
    GUI_BACKGROUND = 0x1EA0,
    GUI_LIVE_CONTEXT = 0x5C34,
    GUI_WINDOW_HEAD = 0x5C48,
    GUI_WINDOW_TAIL = 0x5C4C,
    GUI_WINDOW_MAGIC = 0x5C50,
    GUI_WINDOW_LOCK = 0x5C54,
    GUI_DRAW_WINDOW = 0x5C58,
    GUI_DRAW_TASK = 0x5C5C,
    GUI_HALF_HEIGHT = 0x5C2C,
    GUI_SUSPENDED = 0x5C74,
    LCD_ON = 0x8D68,
    LCD_REQUESTED = 0x8E78,
    LIVE_YUV_PALETTE = 0x1B908,
    MAIN_STATE = 0x27160,
    CAPTURE_FLAG = 0x286E0,
    SHOOT_SHUTDOWN = 0x2CA20,
    JUMP = 0x810,
    PANEL_X = 64,
    PANEL_Y = 84,
    LCD_W = 320,
    LCD_H = 240
};

typedef int (*prefilter_t)(unsigned command, unsigned argument);
typedef void (*draw_t)(uintptr_t window, unsigned user, int x, int y, int w, int h);
typedef uintptr_t (*create_window_t)(int x, int y, int w, int h, draw_t draw, unsigned user);
typedef int (*window_op_t)(uintptr_t window);
typedef unsigned (*task_self_t)(void);
typedef int (*flag_peek_t)(uintptr_t flag, uint32_t *bits);

/* The CtrlSrv observer writes request. The private task writes dismissed and the
 * window lifetime fields. The window manager serializes draw callbacks, which
 * publish blocked_draw. One aligned word publishes each decision. */
static volatile uint32_t request;
static volatile uint32_t dismissed;
static volatile uint32_t blocked_draw;
static volatile uintptr_t window;
static volatile uint32_t window_request;
static volatile int retired;
static uint32_t window_magic;
static uint32_t window_lock;

static int ram_object(uintptr_t addr, unsigned bytes) {
    if (addr & 3u) return 0;
    return (addr >= SL_MM_SYS_POOL_START && addr <= SL_MM_SYS_POOL_END - bytes) ||
           (addr >= SL_MM_APP_HEAP_START && addr <= SL_MM_APP_HEAP_END - bytes);
}

static int powering_off(void) {
    /* MainCtrl 0x5C, its continuation, and ShootMain's own shutdown request. */
    return (WORD(MAIN_STATE) & 0x4040u) || WORD(SHOOT_SHUTDOWN);
}

static int capture_idle(void) {
    uintptr_t flag = WORD(CAPTURE_FLAG);
    uint32_t bits = 0;
    return ram_object(flag, 0x14) &&
           ROM(PEEK_FLAG, flag_peek_t)(flag, &bits) == 0 &&
           (bits & 0x0Fu) == 0x0Du;
}

static int manager_alive(void) {
    return window_lock && WORD(GUI_WINDOW_MAGIC) == window_magic &&
           WORD(GUI_WINDOW_LOCK) == window_lock;
}

static int shooting_background(uintptr_t background) {
    return WORD(GUI_BACKGROUND) == background && ram_object(background, 0x30) &&
           WORD(background) == window_magic && WORD(background + 4) == 1 &&
           WORD(background + 0x20) == DRAW_BACKGROUND;
}

static int stock_allows_panel(void) {
    uintptr_t head = WORD(GUI_WINDOW_HEAD);
    uintptr_t background = WORD(GUI_WINDOW_TAIL);
    return !retired && !powering_off() && WORD(GUI_MODE) == 0 &&
           WORD(LCD_ON) == 1 && WORD(LCD_REQUESTED) == 1 &&
           WORD(GUI_SUSPENDED) == 0 && WORD(GUI_HALF_HEIGHT) == 0 &&
           *(volatile uint8_t *)CTRL_COMMAND_HOLD == 0 &&
           manager_alive() && shooting_background(background) &&
           (head == background || (head == window && ram_object(head, 0x30) &&
                                    WORD(head + 0x2C) == background));
}

/* Canon's setter is an unconditional aligned store. Serialize only the
 * compare-and-set with the same IRQ lock pairs used by Canon's flag getter. */
static void replace_prefilter(prefilter_t expected, prefilter_t replacement) {
    unsigned irq = ROM(LOCK_IRQ, unsigned (*)(void))();
    if (!powering_off() && WORD(CTRL_PREFILTER) == (uintptr_t)expected)
        ROM(CTRL_SET_PREFILTER, void (*)(prefilter_t))(replacement);
    ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
}

static int observe_command(unsigned command, unsigned argument) {
    uint32_t pending = request;
    (void)argument;
    if (command == JUMP && stock_allows_panel() && capture_idle()) {
        /* A dismissed opening is already closed, even if its request is odd. */
        int closed = pending == dismissed || pending == blocked_draw;
        request = pending + (closed && (pending & 1u) ? 2u : 1u);
    } else if (pending & 1u) {
        request = pending + 1u;
    }
    /* The factory callback returns 1. Preserve that decision for every command. */
    return 1;
}

static int may_draw(uint32_t pending, uintptr_t owned) {
    return pending == request && pending != dismissed && pending != blocked_draw &&
           WORD(CTRL_PREFILTER) == (uintptr_t)observe_command &&
           WORD(GUI_WINDOW_HEAD) == owned && stock_allows_panel() && capture_idle();
}

static void draw_panel(uintptr_t owned, unsigned user, int x, int y, int w, int h) {
    uint32_t pending = request;
    uintptr_t ctx = WORD(GUI_LIVE_CONTEXT), fb;
    uint8_t row[SL_GUI_R78_PANEL_WIDTH];
    unsigned dark = 0, light = 0, low_y = 256, high_y = 0;
    (void)user;
    if (x < 0 || y < 0 || x >= SL_GUI_R78_PANEL_WIDTH || y >= SL_GUI_R78_PANEL_HEIGHT ||
        w <= 0 || h <= 0 || w > SL_GUI_R78_PANEL_WIDTH - x ||
        h > SL_GUI_R78_PANEL_HEIGHT - y ||
        !(pending & 1u) || window != owned || window_request != pending ||
        WORD(GUI_DRAW_WINDOW) != owned ||
        WORD(GUI_DRAW_TASK) != ROM(GET_TASK_SELF, task_self_t)())
        return;
    if (!may_draw(pending, owned) || !ram_object(ctx, 0x2c) ||
        ROM(ACQUIRE_CONTEXT, window_op_t)(ctx) != 0) {
        blocked_draw = pending;
        return;
    }

    fb = WORD(ctx + 0x10);
    /* Canon's pixel buffer can live outside its application heap (see R-26).
     * This profile uses only a context published by the window manager with
     * the fully traced packed geometry. */
    int valid = WORD(GUI_LIVE_CONTEXT) == ctx && fb && fb <= UINTPTR_MAX - LCD_W * LCD_H / 2 &&
                WORD(ctx + 4) == LCD_W && WORD(ctx + 8) == LCD_W && WORD(ctx + 0xC) == LCD_H;
    if (valid) {
        for (unsigned i = 0; i < 16; ++i) {
            const volatile uint8_t *entry = (const volatile uint8_t *)(LIVE_YUV_PALETTE + i * 4u);
            unsigned luma = entry[1];
            if (entry[0] != 0 && entry[0] != 0xFF) continue;
            if (luma < low_y) { low_y = luma; dark = i; }
            if (luma > high_y) { high_y = luma; light = i; }
        }
        if (low_y < high_y) {
            for (int j = y; j < y + h; ++j) {
                if (!may_draw(pending, owned)) {
                    blocked_draw = pending;
                    break;
                }
                volatile uint8_t *dst = (volatile uint8_t *)(fb + (PANEL_Y + j) * (LCD_W / 2));
                sl_gui_render_r78_panel_row(j, row, (uint8_t)dark, (uint8_t)light);
                for (int i = x; i < x + w; ++i) {
                    unsigned px = (unsigned)(PANEL_X + i);
                    unsigned shift = (px & 1u) * 4u;
                    dst[px / 2] = (uint8_t)((dst[px / 2] & ~(15u << shift)) |
                                             ((unsigned)row[i] << shift));
                }
            }
        }
    }
    if (!valid || low_y >= high_y) blocked_draw = pending;
    ROM(RELEASE_CONTEXT, window_op_t)(ctx);
}

/* One pass from the private low-priority task. A negative result parks the task
 * for the remainder of this boot. Canon owns teardown once shutdown begins. */
static int sl_r78_30d_step(void) {
    uint32_t pending;
    if (powering_off()) {
        retired = 1;
        return -1;
    }
    if (!window_lock) {
        if (WORD(CTRL_PREFILTER) != CTRL_PASS) return 0;
        window_magic = WORD(GUI_WINDOW_MAGIC);
        window_lock = WORD(GUI_WINDOW_LOCK);
        if (!stock_allows_panel() || !capture_idle()) {
            window_lock = 0;
            return 0;
        }
        replace_prefilter(ROM(CTRL_PASS, prefilter_t), observe_command);
    }

    if (!retired && (!manager_alive() || WORD(CTRL_PREFILTER) != (uintptr_t)observe_command)) {
        retired = 1;
        replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t));
    }

    pending = request;
    if ((pending & 1u) && (pending == blocked_draw || !stock_allows_panel() || !capture_idle()))
        dismissed = pending;
    if (window) {
        if (!manager_alive() || WORD(window) != window_magic ||
            WORD(window + 0x20) != (uintptr_t)draw_panel) {
            retired = 1;
            if (!powering_off()) replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t));
            return -1;
        }
        if (pending != dismissed && (pending & 1u) && window_request == pending) return 0;
        /* Loss revokes the callback immediately. Defer resource calls until Canon's
         * capture path is idle. A failed delete retains the handle for the next pass. */
        if (!powering_off() && capture_idle() && manager_alive() &&
            ROM(DELETE_WINDOW, window_op_t)(window) == 0)
            window = 0;
        return 0;
    }
    if (retired) return -1;
    if (!(pending & 1u) || pending == dismissed) return 0;

    /* A new event may arrive inside creation or show. The callback rechecks the
     * request, owner and stock state before writing any pixels. */
    uintptr_t created = ROM(CREATE_WINDOW, create_window_t)(
        PANEL_X, PANEL_Y, SL_GUI_R78_PANEL_WIDTH, SL_GUI_R78_PANEL_HEIGHT, draw_panel, 0);
    if (ram_object(created, 0x30)) {
        window = created;
        window_request = pending;
        if (pending == request && stock_allows_panel() && capture_idle() &&
            ROM(SHOW_WINDOW, window_op_t)(created) == 0) return 0;
    }
    dismissed = pending;
    return 0;
}

/* The 4c8408f startup contract places this alongside Canon's tasks at priority
 * 30. The offline build has no loader and supplies task entry via Unicorn. */
void sl_r78_30d_task(void) {
    while (sl_r78_30d_step() == 0)
        ROM(SLEEP_MS, int (*)(int))(100);
    for (;;)
        ROM(SLEEP_MS, int (*)(int))(1000);
}
