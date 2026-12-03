/* Offline EOS 30D 1.0.6 native startup task. See docs/R78_COEXISTENCE_30D.md.
 * Built by payload/r78/build.sh. GPLv2. Part of Silver Lantern. */
#include <stdint.h>

#include "sl_30d_memmap.h"
#include "sl_gui.h"
#include "rom30d.h"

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
    LCD_DISABLED = 0x8E78,
    DISPLAY_POWER_FLAG = 0x1175C,
    LIVE_YUV_PALETTE = 0x1B908,
    MAIN_STATE = 0x27160,
    CAPTURE_FLAG = 0x286E0,
    SHOOT_SHUTDOWN = 0x2CA20,
    JUMP = 0x810,
    LCD_WAKE_POLLS = 15,
    PANEL_X = 64,
    PANEL_Y = 84,
    LCD_W = 320,
    LCD_H = 240,
    FB_BYTES = LCD_W * LCD_H / 2,
    SDRAM_WINDOW = 0x08000000u,
    UNCACHED_RAM = 0x10000000u
};

/* Expected first ARM instruction words in EOS 30D 1.0.6 MAIN_FIRMWARE. */
enum {
    W0_CTRL_PASS = 0xE3A00001u,
    W0_CTRL_SET_PREFILTER = 0xE3500000u,
    W0_LOCK_IRQ = 0xE52DE004u,
    W0_UNLOCK_IRQ = 0xE52DE004u,
    W0_SLEEP_MS = 0xE92D4010u,
    W0_LOCK_WINDOWS = 0xE52DE004u,
    W0_GIVE_SEMAPHORE = 0xE92D4070u,
    W0_REPAINT_HELPER = 0xE92D4FF0u,
    W0_NOOP_DRAW = 0xE1A0F00Eu,
    W0_GET_TASK_SELF = 0xE92D4070u,
    W0_ACQUIRE_CONTEXT = 0xE1A03000u,
    W0_RELEASE_CONTEXT = 0xE52DE004u,
    W0_PEEK_FLAG = 0xE92D4070u,
    W0_MM_ALLOC = 0xE52DE004u,
    W0_MM_FREE = 0xE52DE004u,
    W0_DRAW_BACKGROUND = 0xE92D4010u,
    W0_REQUEST_LCD_ON = 0xE92D4010u,
    W0_REQUEST_LCD_OFF = 0xE92D4010u
};

typedef int (*prefilter_t)(unsigned command, unsigned argument);
typedef void (*draw_t)(uintptr_t window, unsigned user, int x, int y, int w, int h);
typedef void (*repaint_t)(uintptr_t window, uintptr_t previous, int x, int y, int w, int h);
/* EOS 30D 1.0.6 window layout, from the stock constructor/destructor. */
typedef struct {
    uint32_t tag, visible, deleting, layer;
    int x, y, width, height;
    draw_t draw;
    unsigned user;
    uintptr_t previous, next;
} native_window;
typedef char window_record_size[sizeof(native_window) == 0x30 ? 1 : -1];
typedef int (*window_op_t)(uintptr_t window);
typedef unsigned (*task_self_t)(void);
typedef int (*flag_peek_t)(uintptr_t flag, uint32_t *bits);

/* The CtrlSrv observer writes request. The private task writes dismissed and the
 * window lifetime fields (paired with list mutations under LOCK_WINDOWS + IRQ lock).
 * The window manager serializes draw callbacks, which publish blocked_draw and use
 * panel_row only while holding ACQUIRE_CONTEXT(ctx). */
static volatile uint32_t request;
static volatile uint32_t dismissed;
static volatile uint32_t blocked_draw;
static volatile uintptr_t window;
static volatile uint32_t window_request;
static volatile int retired;
static uint32_t window_magic;
static uint32_t window_lock;
static uint32_t wake_request;
static uint8_t woke_lcd;
static uint8_t lcd_wait;
static uint8_t panel_row[SL_GUI_R78_PANEL_WIDTH];

static void draw_panel(uintptr_t, unsigned, int, int, int, int);

static int r78_rom_verified(void) {
    return WORD(CTRL_PASS) == W0_CTRL_PASS &&
           WORD(CTRL_SET_PREFILTER) == W0_CTRL_SET_PREFILTER &&
           WORD(LOCK_IRQ) == W0_LOCK_IRQ &&
           WORD(UNLOCK_IRQ) == W0_UNLOCK_IRQ &&
           WORD(SLEEP_MS) == W0_SLEEP_MS &&
           WORD(LOCK_WINDOWS) == W0_LOCK_WINDOWS &&
           WORD(GIVE_SEMAPHORE) == W0_GIVE_SEMAPHORE &&
           WORD(REPAINT_HELPER) == W0_REPAINT_HELPER &&
           WORD(NOOP_DRAW) == W0_NOOP_DRAW &&
           WORD(GET_TASK_SELF) == W0_GET_TASK_SELF &&
           WORD(ACQUIRE_CONTEXT) == W0_ACQUIRE_CONTEXT &&
           WORD(RELEASE_CONTEXT) == W0_RELEASE_CONTEXT &&
           WORD(PEEK_FLAG) == W0_PEEK_FLAG &&
           WORD(SL_MM_FN_ALLOC) == W0_MM_ALLOC &&
           WORD(SL_MM_FN_FREE) == W0_MM_FREE &&
           WORD(DRAW_BACKGROUND) == W0_DRAW_BACKGROUND &&
           WORD(REQUEST_LCD_ON) == W0_REQUEST_LCD_ON &&
           WORD(REQUEST_LCD_OFF) == W0_REQUEST_LCD_OFF;
}

static int app_heap_object(uintptr_t addr, unsigned bytes) {
    if (!bytes || (addr & 3u) || bytes > SL_MM_APP_HEAP_END) return 0;
    return addr >= SL_MM_APP_HEAP_START && addr <= SL_MM_APP_HEAP_END - bytes;
}

static int ram_object(uintptr_t addr, unsigned bytes) {
    if (!bytes || (addr & 3u) || bytes > SL_RESV_BASE) return 0;
    return (addr >= SL_MM_SYS_POOL_START && addr <= SL_RESV_BASE - bytes) ||
           app_heap_object(addr, bytes);
}

/* Framebuffer must be word-aligned inside DIGIC II SDRAM (cached region 5 or
 * uncached 0x10000000 alias from BL12), clear of low vectors/.data/.bss and
 * clear of the guest's 8 KiB reserve. Rejects sentinels, DTCM, MMIO and flash. */
static int fb_range_valid(uintptr_t fb) {
    uintptr_t phys;
    if (fb & 3u) return 0;
    if (fb < SDRAM_WINDOW) {
        phys = fb;
    } else if (fb >= UNCACHED_RAM && fb < UNCACHED_RAM + SDRAM_WINDOW) {
        phys = fb - UNCACHED_RAM;
    } else {
        return 0;
    }
    if (phys < SL_MM_SYS_POOL_START || phys > SDRAM_WINDOW - FB_BYTES) return 0;
    return phys + FB_BYTES <= SL_RESV_BASE || phys >= ROM_SYSMEMTOP;
}

static int powering_off(void) {
    /* MainCtrl 0x5C, its continuation, and ShootMain's own shutdown request. */
    return (WORD(MAIN_STATE) & 0x4040u) || WORD(SHOOT_SHUTDOWN);
}

/* CaptureEventFlag (0x286E0) is created at 0xFF816A08 with 0x10C (bits 3|2 idle).
 * 0xFF816B70 sets bit 0 / clears bit 1 (0x10D = capture active, wakes SCap_Power
 * WaitEventFlag(0x01) at 0xFF8164B0). 0xFF816B98 clears bit 0 / sets bit 1
 * (0x10E = capture finished, satisfies SCap_Power WaitEventFlag(0x0E)).
 * Checking (bits & 0x0D) == 0x0C accepts both cold-boot idle (0x10C) and
 * post-capture idle (0x10E) while rejecting active capture (0x10D) and any
 * running capture worker (bit 2 or 3 cleared). */
static int capture_idle(void) {
    uintptr_t flag = WORD(CAPTURE_FLAG);
    uint32_t bits = 0;
    return ram_object(flag, 0x14) &&
           ROM(PEEK_FLAG, flag_peek_t)(flag, &bits) == 0 &&
           (bits & 0x0Du) == 0x0Cu;
}

static int lcd_is_on(void) {
    return WORD(LCD_ON) == 1 && WORD(LCD_DISABLED) == 0;
}

static int manager_alive(void) {
    return ram_object(window_lock, 4) && window_magic != 0 && window_magic != 7u &&
           WORD(GUI_WINDOW_MAGIC) == window_magic &&
           WORD(GUI_WINDOW_LOCK) == window_lock;
}

static int shooting_background(uintptr_t background) {
    return WORD(GUI_BACKGROUND) == background && ram_object(background, sizeof(native_window)) &&
           WORD(background) == window_magic && WORD(background + 4) == 1 &&
           WORD(background + 8) == 0 && WORD(background + 0x0C) == 0 &&
           WORD(background + 0x20) == DRAW_BACKGROUND;
}

static int guest_window_matches(uintptr_t node, uintptr_t owned, uint32_t token) {
    return owned != 0 && node == owned && app_heap_object(node, sizeof(native_window)) &&
           WORD(node) == window_magic && WORD(node + 8) == 0 &&
           WORD(node + 0x20) == (uintptr_t)draw_panel &&
           WORD(node + 0x24) == token;
}

static int eligible_stack(void) {
    uintptr_t head = WORD(GUI_WINDOW_HEAD);
    uintptr_t background = WORD(GUI_WINDOW_TAIL);
    uintptr_t owned = window;
    uint32_t token = window_request;
    /* In EOS 30D IDLE shooting mode (GUI_MODE == 0), Canon keeps the rear LCD
     * asleep (LCD_ON == 0) while LCD_DISABLED (0x8E78, set by DisableTurnOnDisplay
     * 0xFF8496F4 and cleared by EnableTurnOnDisplay 0xFF849740) is 0. Allow
     * IDLE observer install and JUMP requests while LCD_DISABLED == 0; sl_task
     * wakes the LCD via REQUEST_LCD_ON before open_panel(), and may_draw() still
     * requires lcd_is_on() (LCD_ON == 1 && LCD_DISABLED == 0). */
    if (retired || powering_off() || WORD(GUI_MODE) != 0 ||
        WORD(LCD_DISABLED) != 0 ||
        WORD(GUI_SUSPENDED) != 0 || WORD(GUI_HALF_HEIGHT) != 0 ||
        *(volatile uint8_t *)CTRL_COMMAND_HOLD != 0 ||
        !manager_alive() || !shooting_background(background))
        return 0;
    if (head == background)
        return WORD(background + 0x28) == 0 && WORD(background + 0x2C) == 0;
    return guest_window_matches(head, owned, token) &&
           WORD(head + 0x28) == 0 && WORD(head + 0x2C) == background &&
           WORD(background + 0x28) == head && WORD(background + 0x2C) == 0;
}

/* The CtrlSrv observer can be preempted by GUI teardown. Sample the stack
 * and its records together on the single CPU. No blocking service here. */
static int stock_allows_panel(void) {
    unsigned irq = ROM(LOCK_IRQ, unsigned (*)(void))();
    int allowed = eligible_stack();
    ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
    return allowed;
}

/* Locate our owned window in the live manager's doubly-linked list, verifying
 * prev/next consistency, magic, draw callback, and monotonic request token. */
static native_window *find_owned_window_locked(void) {
    uintptr_t head = WORD(GUI_WINDOW_HEAD);
    uintptr_t tail = WORD(GUI_WINDOW_TAIL);
    uintptr_t node = head, prev = 0;
    uintptr_t owned = window;
    uint32_t token = window_request;
    for (unsigned i = 0; manager_alive() && i < 32 && ram_object(node, sizeof(native_window)); ++i) {
        if (WORD(node) != window_magic) break;
        if (WORD(node + 0x28) != prev) break;
        uintptr_t next = WORD(node + 0x2C);
        if (node == owned) {
            int next_ok = next == 0 ? (tail == node)
                                    : (ram_object(next, sizeof(native_window)) &&
                                       WORD(next + 0x28) == node);
            if (guest_window_matches(node, owned, token) && next_ok)
                return (native_window *)node;
            break;
        }
        prev = node;
        node = next;
    }
    return 0;
}

/* Only inspect handles reached from the live manager, including beneath a
 * stock modal. Park on an unfamiliar/deep or damaged list. */
static int owns_linked_window(void) {
    unsigned irq = ROM(LOCK_IRQ, unsigned (*)(void))();
    int owned = find_owned_window_locked() != 0;
    ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
    return owned;
}

/* Canon's setter is an unconditional aligned store. Serialize only the
 * compare-and-set with the same IRQ lock pairs used by Canon's flag getter. */
static void replace_prefilter(prefilter_t expected, prefilter_t replacement, int require_manager) {
    unsigned irq = ROM(LOCK_IRQ, unsigned (*)(void))();
    if (!powering_off() && (!require_manager || manager_alive()) &&
        WORD(CTRL_PREFILTER) == (uintptr_t)expected)
        ROM(CTRL_SET_PREFILTER, void (*)(prefilter_t))(replacement);
    ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
}

static int observe_command(unsigned command, unsigned argument) {
    uint32_t pending = request;
    (void)argument;
    if (retired || WORD(CTRL_PREFILTER) != (uintptr_t)observe_command) return 1;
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
           WORD(GUI_WINDOW_HEAD) == owned &&
           app_heap_object(owned, sizeof(native_window)) &&
           WORD(owned + 4) == 1 && WORD(owned + 8) == 0 &&
           stock_allows_panel() && lcd_is_on() && capture_idle();
}

static void draw_panel(uintptr_t owned, unsigned user, int x, int y, int w, int h) {
    uint32_t pending = request;
    uintptr_t ctx = WORD(GUI_LIVE_CONTEXT), fb;
    unsigned dark = 0, light = 0, low_y = 256, high_y = 0;

    if (x < 0 || y < 0 || x >= SL_GUI_R78_PANEL_WIDTH || y >= SL_GUI_R78_PANEL_HEIGHT ||
        w <= 0 || h <= 0 || w > SL_GUI_R78_PANEL_WIDTH - x ||
        h > SL_GUI_R78_PANEL_HEIGHT - y ||
        !(pending & 1u) || window != owned || window_request != pending || user != pending ||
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
     * Validate it lies in DIGIC II SDRAM clear of kernel .data/.bss and the
     * guest reserve, with the traced packed 320x240 geometry. */
    int valid = WORD(GUI_LIVE_CONTEXT) == ctx && fb_range_valid(fb) &&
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
                /* panel_row is serialized by ACQUIRE_CONTEXT(ctx) and GUI_WINDOW_LOCK. */
                sl_gui_render_r78_panel_row(j, panel_row, (uint8_t)dark, (uint8_t)light);
                for (int i = x; i < x + w; ++i) {
                    unsigned px = (unsigned)(PANEL_X + i);
                    unsigned shift = (px & 1u) * 4u;
                    dst[px / 2] = (uint8_t)((dst[px / 2] & ~(15u << shift)) |
                                             ((unsigned)panel_row[i] << shift));
                }
            }
        }
    }
    if (!valid || low_y >= high_y) blocked_draw = pending;
    ROM(RELEASE_CONTEXT, window_op_t)(ctx);
}

/* Atomically create, publish, and show the guest window under one manager lock
 * acquisition. Uses Canon's non-fatal heap allocator 0xFFB17F1C (paired with
 * 0xFFB17F38) and Canon's compositor helper 0xFF92F8CC (as ShowWindow does),
 * eliminating both the fatal OOM path and the create-to-show TOCTOU window. */
static int open_panel(uint32_t pending) {
    uintptr_t expected_lock = window_lock;
    if (!manager_alive() || ROM(LOCK_WINDOWS, int (*)(void))() != 0) return 0;
    uintptr_t lock = WORD(GUI_WINDOW_LOCK);
    uintptr_t background = WORD(GUI_WINDOW_TAIL);
    native_window *record = 0;
    if (lock == expected_lock && pending == request &&
        WORD(CTRL_PREFILTER) == (uintptr_t)observe_command &&
        stock_allows_panel() && lcd_is_on() && WORD(GUI_WINDOW_HEAD) == background &&
        WORD(background + 0x28) == 0 && WORD(background + 0x2c) == 0 && capture_idle()) {
        record = ROM(SL_MM_FN_ALLOC, native_window *(*)(unsigned))(sizeof *record);
        if (record) {
            /* Until linked this block belongs to the guest. A stock transition
             * during allocation cancels publication and returns it directly. */
            if (!app_heap_object((uintptr_t)record, sizeof *record) ||
                (uintptr_t)record == background) {
                record = 0;
            } else if (pending != request || !stock_allows_panel() || !lcd_is_on() ||
                       !capture_idle() ||
                       WORD(CTRL_PREFILTER) != (uintptr_t)observe_command ||
                       WORD(GUI_WINDOW_HEAD) != background ||
                       WORD(GUI_WINDOW_TAIL) != background ||
                       WORD(background + 0x28) != 0 || WORD(background + 0x2c) != 0) {
                ROM(SL_MM_FN_FREE, void (*)(void *))(record);
                record = 0;
            } else {
                unsigned irq;
                record->tag = window_magic;
                record->visible = 1;
                record->deleting = 0;
                record->layer = 0;
                record->x = PANEL_X;
                record->y = PANEL_Y;
                record->width = SL_GUI_R78_PANEL_WIDTH;
                record->height = SL_GUI_R78_PANEL_HEIGHT;
                record->draw = draw_panel;
                record->user = pending;
                record->previous = 0;
                record->next = background;
                irq = ROM(LOCK_IRQ, unsigned (*)(void))();
                window_request = pending;
                window = (uintptr_t)record;
                WORD(background + 0x28) = (uintptr_t)record;
                WORD(GUI_WINDOW_HEAD) = (uintptr_t)record;
                ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
                ROM(REPAINT_HELPER, repaint_t)((uintptr_t)record, 0,
                    PANEL_X, PANEL_Y, SL_GUI_R78_PANEL_WIDTH, SL_GUI_R78_PANEL_HEIGHT);
            }
        }
    }
    ROM(GIVE_SEMAPHORE, window_op_t)(ram_object(lock, 4) ? lock : expected_lock);
    return record != 0;
}

/* Atomically verify ownership, repaint covered windows, unlink, clear guest
 * tracking, release the manager lock, and free the record. Unlike DeleteWindow
 * (which checks only tag == GUI_WINDOW_MAGIC), this checks callback, monotonic
 * token, and list linkage while holding GUI_WINDOW_LOCK, so a handle recycled
 * by Canon before lock acquisition can never be destroyed.
 * Returns 1 if destroyed, 0 if deferred (capture/busy lock), -1 if retired. */
static int destroy_panel(void) {
    uintptr_t expected_lock = window_lock;
    if (powering_off()) {
        retired = 1;
        return -1;
    }
    if (!manager_alive()) {
        retired = 1;
        replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t), 0);
        return -1;
    }
    if (!capture_idle()) return 0;
    if (ROM(LOCK_WINDOWS, int (*)(void))() != 0) return 0;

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
            unsigned irq = ROM(LOCK_IRQ, unsigned (*)(void))();
            int was_visible = record->visible != 0;
            uintptr_t rprev = record->previous;
            int rx = record->x, ry = record->y, rw = record->width, rh = record->height;
            record->draw = ROM(NOOP_DRAW, draw_t);
            record->deleting = 1;
            ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);

            if (was_visible)
                ROM(REPAINT_HELPER, repaint_t)((uintptr_t)record, rprev, rx, ry, rw, rh);

            irq = ROM(LOCK_IRQ, unsigned (*)(void))();
            uintptr_t unext = record->next;
            uintptr_t uprev = record->previous;
            if (unext) WORD(unext + 0x28) = uprev;
            if (uprev) WORD(uprev + 0x2C) = unext;
            if (WORD(GUI_WINDOW_HEAD) == (uintptr_t)record) WORD(GUI_WINDOW_HEAD) = unext;
            if (WORD(GUI_WINDOW_TAIL) == (uintptr_t)record) WORD(GUI_WINDOW_TAIL) = uprev;
            record->tag = 0;
            window = 0;
            window_request = 0;
            ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
        }
    }
    ROM(GIVE_SEMAPHORE, window_op_t)(ram_object(lock, 4) ? lock : expected_lock);

    if (record) {
        ROM(SL_MM_FN_FREE, void (*)(void *))(record);
        return 1;
    }
    if (lost) {
        retired = 1;
        if (!powering_off()) replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t), 0);
        return -1;
    }
    return 0;
}

static void clear_lcd_wake(void) {
    woke_lcd = 0;
    wake_request = 0;
    lcd_wait = 0;
}

/* Return the rear LCD to sleep only if sl_task woke it and Canon is still in
 * plain idle shooting mode (not MENU/INFO/PLAY/modal/capture/shutdown). */
static void sleep_lcd_if_woke(void) {
    if (!woke_lcd) return;
    clear_lcd_wake();
    if (!retired && !powering_off() && stock_allows_panel() && capture_idle() &&
        ram_object(WORD(DISPLAY_POWER_FLAG), 0x14))
        ROM(REQUEST_LCD_OFF, void (*)(void))();
}

/* One pass from the private low-priority task. A negative result parks the task
 * for the remainder of this boot. Canon owns teardown once shutdown begins. */
static int sl_r78_30d_step(void) {
    uint32_t pending;
    if (powering_off()) {
        retired = 1;
        clear_lcd_wake();
        return -1;
    }
    if (!window_lock) {
        if (!r78_rom_verified()) {
            retired = 1;
            return -1;
        }
        if (WORD(CTRL_PREFILTER) != CTRL_PASS) return 0;
        unsigned irq = ROM(LOCK_IRQ, unsigned (*)(void))();
        window_magic = WORD(GUI_WINDOW_MAGIC);
        window_lock = WORD(GUI_WINDOW_LOCK);
        int ready = eligible_stack();
        if (!ready) {
            window_magic = 0;
            window_lock = 0;
        }
        ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
        if (!ready || !capture_idle()) {
            window_magic = 0;
            window_lock = 0;
            return 0;
        }
        replace_prefilter(ROM(CTRL_PASS, prefilter_t), observe_command, 1);
    }

    if (!retired && (!manager_alive() || WORD(CTRL_PREFILTER) != (uintptr_t)observe_command)) {
        retired = 1;
        clear_lcd_wake();
        replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t), 0);
    }

    pending = request;
    if ((pending & 1u) || woke_lcd) {
        int stock_ok = stock_allows_panel();
        int cap_ok = capture_idle();
        /* If Canon left IDLE or entered capture, Canon now owns the display; do not
         * later issue REQUEST_LCD_OFF when our window is reclaimed. */
        if (!stock_ok || !cap_ok) clear_lcd_wake();
        if ((pending & 1u) && (pending == blocked_draw || !stock_ok || !cap_ok ||
                               (window && !lcd_is_on())))
            dismissed = pending;
    }
    if (window) {
        if (!owns_linked_window()) {
            retired = 1;
            clear_lcd_wake();
            if (!powering_off()) replace_prefilter(observe_command, ROM(CTRL_PASS, prefilter_t), 0);
            return -1;
        }
        if (!retired && pending != dismissed && (pending & 1u) && window_request == pending)
            return 0;
        /* Loss revokes the callback immediately. Defer resource calls until Canon's
         * capture path is idle. A busy lock retains the handle for the next pass. */
        int rc = destroy_panel();
        if (rc < 0) {
            clear_lcd_wake();
            return -1;
        }
        if (rc > 0) sleep_lcd_if_woke();
        return 0;
    }
    if (retired) {
        clear_lcd_wake();
        return -1;
    }
    if (!(pending & 1u) || pending == dismissed) {
        sleep_lcd_if_woke();
        return 0;
    }

    /* EOS 30D IDLE keeps the rear LCD off (LCD_ON == 0, LCD_DISABLED == 0).
     * Wake it asynchronously through TurnDisplayTask (0xFF8497BC) and wait with
     * a bounded poll timeout before allocating and painting the guest window. */
    if (!lcd_is_on()) {
        if (wake_request != pending) {
            if (!ram_object(WORD(DISPLAY_POWER_FLAG), 0x14)) {
                dismissed = pending;
                return 0;
            }
            ROM(REQUEST_LCD_ON, void (*)(void))();
            wake_request = pending;
            woke_lcd = 1;
            lcd_wait = LCD_WAKE_POLLS;
            return 0;
        }
        if (lcd_wait > 0) {
            --lcd_wait;
            return 0;
        }
        dismissed = pending;
        sleep_lcd_if_woke();
        return 0;
    }
    wake_request = 0;
    lcd_wait = 0;

    /* A new event may arrive inside creation or repaint. The callback rechecks
     * the request, owner and stock state before writing any pixels. */
    if (open_panel(pending)) {
        if (pending != request || pending == blocked_draw ||
            !stock_allows_panel() || !capture_idle() || !lcd_is_on())
            dismissed = pending;
        return 0;
    }
    dismissed = pending;
    sleep_lcd_if_woke();
    return 0;
}

/* Created by the reviewed native root at priority 30. */
void sl_task(void *arg) {
    (void)arg;
    while (sl_r78_30d_step() == 0)
        ROM(SLEEP_MS, int (*)(int))(100);
    for (;;)
        ROM(SLEEP_MS, int (*)(int))(1000);
}
