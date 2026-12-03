/* Offline EOS 30D 1.0.6 native startup task (Q5c). See docs/R78_COEXISTENCE_30D.md and
 * docs/Q5C_LIVE_DIAGNOSTIC_30D.md. Built by payload/r78/build.sh. GPLv2. Part of Silver Lantern.
 *
 * Q5c corrects the display model to the 1.0.6 main firmware (RESEARCH.md §4aa): the GUI's
 * half-height flag [0x5C2C] is set to 1 once at GUI init, window space is 720x480 over a
 * 720x240 4bpp back buffer (stride field 721, 360 bytes per row), and the palette flag byte
 * is an opacity level (<= 0x3F transparent). It also adds a RAM-only live diagnostic: the
 * guard state is drawn as text in a strip at the bottom of Canon's scan-out buffer while
 * Canon has the rear LCD on.
 * Nothing here writes flash, NVRAM, the card or MPU state. */
#include <stdint.h>

#include "sl_30d_memmap.h"
#include "rom30d.h"

#define WORD(addr) (*(volatile uint32_t *)(addr))
#define BYTE(addr) (*(volatile uint8_t *)(addr))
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
    GUI_CONTEXT_TAG = 0x5C18,
    GUI_FRONT_SURFACE = 0x5C1C,
    GUI_HALF_HEIGHT = 0x5C2C,
    GUI_FRONT_CONTEXT = 0x5C30,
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
    DISPLAY_POWER_FLAG = 0x1175C,
    SCANOUT = 0x1B900,
    LIVE_YUV_PALETTE = 0x1B908,
    MAIN_STATE = 0x27160,
    CAPTURE_FLAG = 0x286E0,
    SHOOT_SHUTDOWN = 0x2CA20,
    JUMP = 0x810,
    LCD_WAKE_POLLS = 30,
    /* Display device 0xFFA11C90: 720x240 4bpp scan-out. Back context 0xFF925F88(720, 480)
     * with [0x5C2C] = 1: +4 = 721, +8 = 720, +0xC = 240, (721 >> 1) = 360 bytes per row. */
    VIEW_W = 720,
    VIEW_ROWS = 240,
    VIEW_STRIDE = 721,
    ROW_BYTES = 360,
    FB_BYTES = ROW_BYTES * VIEW_ROWS,
    /* Panel in buffer pixels; its window is (PANEL_X, PANEL_ROW << hh, PANEL_W, PANEL_ROWS << hh). */
    PANEL_X = 72,
    PANEL_ROW = 96,
    PANEL_W = 576,
    PANEL_ROWS = 22,
    PANEL_BYTES = PANEL_W / 2,
    /* Diagnostic strip: three 9-row text bands on the last 27 scan-out rows. */
    OVERLAY_ROW = VIEW_ROWS - 27,
    BAND_ROWS = 9,
    DIAG_LINES = 3,
    TITLE_ROW = 4,
    TITLE_BYTES = 14 * 6 * 2,
    SDRAM_WINDOW = 0x08000000u,
    UNCACHED_RAM = 0x10000000u
};

/* Guard bits, shown as G: (now) and Q: (at the last JUMP). Zero means eligible. */
enum {
    G_RETIRED = 1u << 0,
    G_POWER = 1u << 1,
    G_MODE = 1u << 2,
    G_LCD_DISABLED = 1u << 3,
    G_SUSPENDED = 1u << 4,
    G_BLIT = 1u << 5,
    G_HALF_HEIGHT = 1u << 6,
    G_HOLD = 1u << 7,
    G_MANAGER = 1u << 8,
    G_CONTEXT = 1u << 9,
    G_BACKGROUND = 1u << 10,
    G_STACK = 1u << 11,
    G_CAPTURE = 1u << 12
};

/* I: observer state, R: last panel outcome, D:../../x draw block reason. */
enum { I_WAITING, I_INSTALLED, I_ROM_MISMATCH };
enum { R_NONE, R_OPENED, R_WAKE_TIMEOUT, R_REFUSED, R_NO_POWER_FLAG, R_CLOSED };
enum { B_NONE, B_STATE, B_CONTEXT, B_PALETTE };

/* Expected words in EOS 30D 1.0.6 MAIN_FIRMWARE: entry points R-78 calls or compares
 * against, then the Q5c display facts (RESEARCH.md §4aa) the geometry depends on. */
static const uint32_t ROM_WORDS[][2] = {
    {CTRL_PASS, 0xE3A00001u},
    {CTRL_SET_PREFILTER, 0xE3500000u},
    {LOCK_IRQ, 0xE52DE004u},
    {UNLOCK_IRQ, 0xE52DE004u},
    {SLEEP_MS, 0xE92D4010u},
    {LOCK_WINDOWS, 0xE52DE004u},
    {GIVE_SEMAPHORE, 0xE92D4070u},
    {REPAINT_HELPER, 0xE92D4FF0u},
    {NOOP_DRAW, 0xE1A0F00Eu},
    {GET_TASK_SELF, 0xE92D4070u},
    {ACQUIRE_CONTEXT, 0xE1A03000u},
    {RELEASE_CONTEXT, 0xE52DE004u},
    {PEEK_FLAG, 0xE92D4070u},
    {SL_MM_FN_ALLOC, 0xE52DE004u},
    {SL_MM_FN_FREE, 0xE52DE004u},
    {DRAW_BACKGROUND, 0xE92D4010u},
    {REQUEST_LCD_ON, 0xE92D4010u},
    {REQUEST_LCD_OFF, 0xE92D4010u},
    {0xFF8250B4u, 0xEB041058u}, /* GUI init: bl 0xFF92921C, the only [0x5C2C] store */
    {0xFFA11CC8u, 0xE3A03E2Du}  /* display device: mov r3, #0x2D0 (720 pixels)     */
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

/* The CtrlSrv observer writes request and the command counters. The private task writes
 * dismissed, the window lifetime fields (paired with list mutations under LOCK_WINDOWS +
 * IRQ lock) and the sampled diagnostic words. Draw callbacks are serialized by the window
 * lock of whichever task repaints; they write blocked_draw and the draw counters. */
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

/* Diagnostic words, in the order FORMAT prints them. */
enum {
    DV_TICKS, DV_INSTALL, DV_JUMPS, DV_ACCEPTED, DV_COMMANDS, DV_COMMAND, DV_RESULT,
    DV_GUARDS, DV_JUMP_GUARDS, DV_MODE, DV_LCD_ON, DV_LCD_DISABLED, DV_SUSPENDED, DV_BLIT,
    DV_HALF, DV_CAPTURE, DV_INKS,
    DV_STRIDE, DV_WIDTH, DV_ROWS, DV_BACK, DV_SCANOUT, DV_DRAWS, DV_BLOCKS, DV_BLOCK,
    DV_COUNT
};
static volatile uint32_t diag[DV_COUNT];

/* Canon words mirrored as DV_MODE..DV_HALF. */
static const uint32_t MIRRORED[] = {
    GUI_MODE, LCD_ON, LCD_DISABLED, GUI_SUSPENDED, GUI_BLIT_SUSPENDED, GUI_HALF_HEIGHT
};

/* Three NUL-separated lines; a byte 1..8 prints the next diag word in that many hex digits.
 * 1: SL Q5C T:ticks I:install J:jumps/accepted C:commands K:last command R:result
 * 2: G:guards Q:JUMP guards M:mode L:on,disabled S:suspend,blit H:half F:capture flag
 *    N:visible palette entries
 * 3: X:stride/width/rows B:back buffer V:scan-out D:draws/blocks/reason */
static const char FORMAT[] =
    "SL Q5C T:\4 I:\1 J:\2/\2 C:\4 K:\10 R:\1" "\0"
    "G:\4 Q:\4 M:\1 L:\1\1 S:\1\1 H:\1 F:\3 N:\2" "\0"
    "X:\3/\3/\3 B:\10 V:\10 D:\2/\2/\1";

/* 5x7 glyphs (bit 4 = left column) for the characters TITLE and FORMAT use. */
static const char GLYPHS[] = "0123456789ABCDEFGHIJKLMNQRSTVX:/";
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
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    {0x00,0x06,0x06,0x00,0x06,0x06,0x00}, {0x01,0x01,0x02,0x04,0x08,0x10,0x10}
};

static const char TITLE[] = "SILVER LANTERN";

static void draw_panel(uintptr_t, unsigned, int, int, int, int);

static int r78_rom_verified(void) {
    for (unsigned i = 0; i < sizeof ROM_WORDS / sizeof ROM_WORDS[0]; ++i)
        if (WORD(ROM_WORDS[i][0]) != ROM_WORDS[i][1]) return 0;
    return 1;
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

/* A 720x240 packed 4bpp buffer must be word-aligned inside DIGIC II SDRAM (cached region,
 * or the uncached 0x10000000 alias Canon's 0xFFB28BE8 returns), clear of low vectors,
 * .data/.bss and the guest's 8 KiB reserve. Rejects sentinels, DTCM, MMIO and flash. */
static int fb_range_valid(uintptr_t fb) {
    uintptr_t phys = fb & ~UNCACHED_RAM;
    if ((fb & 0xE0000003u) || phys < SL_MM_SYS_POOL_START || phys > SDRAM_WINDOW - FB_BYTES)
        return 0;
    return phys + FB_BYTES <= SL_RESV_BASE || phys >= ROM_SYSMEMTOP;
}

/* Canon's back context 0xFF925F88 for the 720x480 window space. */
static int back_context_ok(uintptr_t ctx) {
    return ram_object(ctx, 0x2C) && WORD(ctx) == WORD(GUI_CONTEXT_TAG) &&
           WORD(ctx + 4) == VIEW_STRIDE && WORD(ctx + 8) == VIEW_W &&
           WORD(ctx + 0xC) == VIEW_ROWS && fb_range_valid(WORD(ctx + 0x10));
}

/* Canon's front surface 0xFF925E7C: the display device's own buffer, also [0x1B900]. */
static int front_context_ok(uintptr_t front) {
    return front == WORD(GUI_FRONT_SURFACE) && ram_object(front, 0x2C) &&
           WORD(front) == WORD(GUI_CONTEXT_TAG) && WORD(front + 4) == VIEW_W &&
           WORD(front + 8) == VIEW_W && WORD(front + 0xC) == VIEW_ROWS &&
           WORD(front + 0x10) == WORD(SCANOUT) && fb_range_valid(WORD(front + 0x10));
}

static int powering_off(void) {
    /* MainCtrl 0x5C, its continuation, and ShootMain's own shutdown request. */
    return (WORD(MAIN_STATE) & 0x4040u) || WORD(SHOOT_SHUTDOWN);
}

/* CaptureEventFlag (0x286E0) is created at 0xFF816A08 with 0x10C (bits 3|2 idle).
 * 0xFF816B70 sets bit 0 / clears bit 1 (0x10D = capture active). 0xFF816B98 clears bit 0
 * / sets bit 1 (0x10E = capture finished). (bits & 0x0D) == 0x0C accepts both idle
 * states and rejects active capture or a running capture worker (bit 2 or 3 cleared). */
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

/* Canon's palette encoder 0xFFA112F8 maps a flag byte <= 0x3F to transparent and the rest
 * to four levels; > 0xEF is the top level. Pick the darkest and lightest top-level entries,
 * else the darkest and lightest non-transparent ones. Returns (light << 8 | dark) as
 * two-pixel bytes, or 0 without a pair; *count is the number of top-level entries. */
static unsigned visible_inks(unsigned *count) {
    for (unsigned floor = 0xEF;; floor = 0x3F) {
        unsigned dark = 0, light = 0, low = 256, high = 0, n = 0;
        for (unsigned i = 0; i < 16; ++i) {
            const volatile uint8_t *entry = (const volatile uint8_t *)(LIVE_YUV_PALETTE + i * 4u);
            unsigned luma = entry[1];
            if (entry[0] <= floor) continue;
            ++n;
            if (luma < low) { low = luma; dark = i; }
            if (luma > high) { high = luma; light = i; }
        }
        if (count && floor == 0xEF) *count = n;
        if (low < high) return (light * 0x11u) << 8 | dark * 0x11u;
        if (floor == 0x3F) return 0;
    }
}

static int manager_alive(void) {
    return ram_object(window_lock, 4) && window_magic != 0 && window_magic != 7u &&
           WORD(GUI_WINDOW_MAGIC) == window_magic &&
           WORD(GUI_WINDOW_LOCK) == window_lock;
}

/* Canon's IDLE background (0xFF8251F0): CreateWindow(0, 0, 720, 240 << hh, 0xFF825D18). */
static int shooting_background(uintptr_t background, unsigned hh) {
    return hh <= 1 && WORD(GUI_BACKGROUND) == background &&
           ram_object(background, sizeof(native_window)) &&
           WORD(background) == window_magic && WORD(background + 4) == 1 &&
           (WORD(background + 8) | WORD(background + 0x0C) | WORD(background + 0x10) |
            WORD(background + 0x14)) == 0 &&
           WORD(background + 0x18) == VIEW_W && WORD(background + 0x1C) == (VIEW_ROWS << hh) &&
           WORD(background + 0x20) == DRAW_BACKGROUND;
}

static int guest_window_matches(uintptr_t node, uintptr_t owned, uint32_t token) {
    return owned != 0 && node == owned && app_heap_object(node, sizeof(native_window)) &&
           WORD(node) == window_magic && WORD(node + 8) == 0 &&
           WORD(node + 0x20) == (uintptr_t)draw_panel &&
           WORD(node + 0x24) == token;
}

/* Every reason the panel may not open or draw now, sampled with IRQs masked by the caller.
 * The plain IDLE shooting screen is GUI_MODE 0 with the rear LCD allowed on, no redraw or
 * blit suspension, Canon's half-height window space, no command hold, the bound window
 * manager and back context, and the traced background alone (or under the guest window). */
static uint32_t panel_guards_locked(void) {
    uintptr_t head = WORD(GUI_WINDOW_HEAD);
    uintptr_t background = WORD(GUI_WINDOW_TAIL);
    uintptr_t owned = window;
    uint32_t token = window_request, guards = 0;
    unsigned hh = WORD(GUI_HALF_HEIGHT);
    if (retired) guards |= G_RETIRED;
    if (powering_off()) guards |= G_POWER;
    if (WORD(GUI_MODE) != 0) guards |= G_MODE;
    if (WORD(LCD_DISABLED) != 0) guards |= G_LCD_DISABLED;
    if (WORD(GUI_SUSPENDED) != 0) guards |= G_SUSPENDED;
    if (WORD(GUI_BLIT_SUSPENDED) != 0) guards |= G_BLIT;
    if (hh > 1) guards |= G_HALF_HEIGHT;
    if (BYTE(CTRL_COMMAND_HOLD) != 0) guards |= G_HOLD;
    if (!manager_alive()) guards |= G_MANAGER;
    if (!back_context_ok(WORD(GUI_LIVE_CONTEXT))) guards |= G_CONTEXT;
    if (!shooting_background(background, hh)) {
        guards |= G_BACKGROUND;
    } else if (head == background) {
        if (WORD(background + 0x28) != 0 || WORD(background + 0x2C) != 0) guards |= G_STACK;
    } else if (!guest_window_matches(head, owned, token) ||
               WORD(head + 0x28) != 0 || WORD(head + 0x2C) != background ||
               WORD(background + 0x28) != head || WORD(background + 0x2C) != 0) {
        guards |= G_STACK;
    }
    return guards;
}

/* The CtrlSrv observer can be preempted by GUI teardown. Sample the stack
 * and its records together on the single CPU. No blocking service here. */
static uint32_t panel_guards(void) {
    unsigned irq = ROM(LOCK_IRQ, unsigned (*)(void))();
    uint32_t guards = panel_guards_locked();
    ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
    return guards;
}

static int stock_allows_panel(void) {
    return panel_guards() == 0;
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

/* Passive for every command: the factory callback returns 1 and so does this one. It
 * counts commands for the diagnostic and toggles the panel request on an eligible JUMP. */
static int observe_command(unsigned command, unsigned argument) {
    uint32_t pending = request;
    (void)argument;
    if (retired || WORD(CTRL_PREFILTER) != (uintptr_t)observe_command) return 1;
    diag[DV_COMMANDS]++;
    diag[DV_COMMAND] = command;
    if (command == JUMP) {
        uint32_t guards = panel_guards() | (capture_idle() ? 0u : G_CAPTURE);
        diag[DV_JUMPS]++;
        diag[DV_JUMP_GUARDS] = guards;
        if (!guards) {
            /* A dismissed opening is already closed, even if its request is odd. */
            int closed = pending == dismissed || pending == blocked_draw;
            request = pending + (closed && (pending & 1u) ? 2u : 1u);
            diag[DV_ACCEPTED]++;
            return 1;
        }
    }
    if (pending & 1u) request = pending + 1u;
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

static const uint8_t *glyph(unsigned c) {
    for (unsigned i = 0; GLYPHS[i]; ++i)
        if ((unsigned char)GLYPHS[i] == c) return FONT[i];
    return 0;
}

/* One pixel row of glyph c in two-pixel bytes: each glyph column is (1 << wide) bytes of
 * ink or paper, then one paper column. Returns the next character position. */
static volatile uint8_t *glyph_row(volatile uint8_t *dst, unsigned c, unsigned row,
                                   unsigned wide, unsigned ink) {
    const uint8_t *g = glyph(c);
    unsigned bits = g ? g[row] : 0;
    for (unsigned col = 0; col < (6u << wide); ++col)
        *dst++ = (uint8_t)((bits & (16u >> (col >> wide))) ? ink >> 8 : ink);
    return dst;
}

/* Panel row r of PANEL_ROWS, all PANEL_BYTES of it: a light frame around the title,
 * centred at double width and height on rows 4..17. */
static void paint_panel_row(volatile uint8_t *dst, unsigned r, unsigned ink) {
    unsigned edge = r == 0 || r == PANEL_ROWS - 1;
    for (unsigned i = 0; i < PANEL_BYTES; ++i)
        dst[i] = (uint8_t)(edge || i == 0 || i == PANEL_BYTES - 1 ? ink >> 8 : ink);
    if (r - TITLE_ROW < 14u) {
        dst += (PANEL_BYTES - TITLE_BYTES) / 2;
        for (const char *t = TITLE; *t; ++t)
            dst = glyph_row(dst, (unsigned char)*t, (r - TITLE_ROW) >> 1, 1, ink);
    }
}

static void block_draw(uint32_t pending, unsigned reason) {
    blocked_draw = pending;
    diag[DV_BLOCKS]++;
    diag[DV_BLOCK] = reason;
}

/* Window space is 720x(240 << hh); buffer row = window y >> hh, as Canon's own fill
 * 0xFF926070 maps it. Whole panel rows are painted inside the guest window, which
 * may_draw() requires to be the head of the list (no window above it). */
static void draw_panel(uintptr_t owned, unsigned user, int x, int y, int w, int h) {
    uint32_t pending = request;
    uintptr_t ctx = WORD(GUI_LIVE_CONTEXT);
    unsigned hh = WORD(GUI_HALF_HEIGHT), ink, row, last;
    int win_w = PANEL_W, win_h = PANEL_ROWS << (hh & 1u);

    if (hh > 1 || x < 0 || y < 0 || x >= win_w || y >= win_h ||
        w <= 0 || h <= 0 || w > win_w - x || h > win_h - y ||
        !(pending & 1u) || window != owned || window_request != pending || user != pending ||
        WORD(GUI_DRAW_WINDOW) != owned ||
        WORD(GUI_DRAW_TASK) != ROM(GET_TASK_SELF, task_self_t)())
        return;
    if (!may_draw(pending, owned)) {
        block_draw(pending, B_STATE);
        return;
    }
    if (!back_context_ok(ctx) || ROM(ACQUIRE_CONTEXT, window_op_t)(ctx) != 0) {
        block_draw(pending, B_CONTEXT);
        return;
    }
    ink = visible_inks(0);
    if (WORD(GUI_LIVE_CONTEXT) != ctx || !back_context_ok(ctx)) {
        block_draw(pending, B_CONTEXT);
    } else if (!ink) {
        block_draw(pending, B_PALETTE);
    } else {
        uintptr_t base = WORD(ctx + 0x10) + PANEL_ROW * ROW_BYTES + PANEL_X / 2;
        last = (unsigned)(y + h - 1) >> hh;
        for (row = (unsigned)y >> hh; row <= last; ++row) {
            if (!may_draw(pending, owned)) {
                block_draw(pending, B_STATE);
                break;
            }
            /* The back buffer is serialized by ACQUIRE_CONTEXT(ctx) and GUI_WINDOW_LOCK. */
            paint_panel_row((volatile uint8_t *)(base + row * ROW_BYTES), row, ink);
        }
        if (row > last) diag[DV_DRAWS]++;
    }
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
    unsigned hh = WORD(GUI_HALF_HEIGHT) & 1u;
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
                record->y = PANEL_ROW << hh;
                record->width = PANEL_W;
                record->height = PANEL_ROWS << hh;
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
                    PANEL_X, PANEL_ROW << hh, PANEL_W, PANEL_ROWS << hh);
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

/* One pass from the private low-priority task. A negative result parks the panel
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
            diag[DV_INSTALL] = I_ROM_MISMATCH;
            return -1;
        }
        if (WORD(CTRL_PREFILTER) != CTRL_PASS) return 0;
        /* The observer is passive, so it is installed as soon as Canon's window manager
         * and IDLE background exist, whatever screen is up. Eligibility is per JUMP. */
        unsigned irq = ROM(LOCK_IRQ, unsigned (*)(void))();
        window_magic = WORD(GUI_WINDOW_MAGIC);
        window_lock = WORD(GUI_WINDOW_LOCK);
        int ready = manager_alive() &&
                    shooting_background(WORD(GUI_BACKGROUND), WORD(GUI_HALF_HEIGHT));
        if (!ready) {
            window_magic = 0;
            window_lock = 0;
        }
        ROM(UNLOCK_IRQ, void (*)(unsigned))(irq);
        if (!ready) return 0;
        replace_prefilter(ROM(CTRL_PASS, prefilter_t), observe_command, 1);
        if (WORD(CTRL_PREFILTER) == (uintptr_t)observe_command) {
            diag[DV_INSTALL] = I_INSTALLED;
        }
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
        if (rc > 0) {
            diag[DV_RESULT] = R_CLOSED;
            sleep_lcd_if_woke();
        }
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
                diag[DV_RESULT] = R_NO_POWER_FLAG;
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
        diag[DV_RESULT] = R_WAKE_TIMEOUT;
        sleep_lcd_if_woke();
        return 0;
    }
    wake_request = 0;
    lcd_wait = 0;

    /* A new event may arrive inside creation or repaint. The callback rechecks
     * the request, owner and stock state before writing any pixels. */
    if (open_panel(pending)) {
        diag[DV_RESULT] = R_OPENED;
        if (pending != request || pending == blocked_draw ||
            !stock_allows_panel() || !capture_idle() || !lcd_is_on())
            dismissed = pending;
        return 0;
    }
    dismissed = pending;
    diag[DV_RESULT] = R_REFUSED;
    sleep_lcd_if_woke();
    return 0;
}

static void diag_sample(void) {
    uintptr_t ctx = WORD(GUI_LIVE_CONTEXT), flag = WORD(CAPTURE_FLAG);
    uint32_t bits = 0;
    unsigned n = 0;
    diag[DV_GUARDS] = panel_guards() | (capture_idle() ? 0u : G_CAPTURE);
    for (unsigned i = 0; i < sizeof MIRRORED / sizeof MIRRORED[0]; ++i)
        diag[DV_MODE + i] = WORD(MIRRORED[i]);
    if (!ram_object(flag, 0x14) || ROM(PEEK_FLAG, flag_peek_t)(flag, &bits) != 0) bits = 0xFFF;
    diag[DV_CAPTURE] = bits;
    visible_inks(&n);
    diag[DV_INKS] = n;
    for (unsigned i = 0; i < 4; ++i)
        diag[DV_STRIDE + i] = ram_object(ctx, 0x2C) ? WORD(ctx + 4 + 4 * i) : 0;
    diag[DV_SCANOUT] = WORD(SCANOUT);
}

/* Paint the three diagnostic lines into the bottom rows of Canon's scan-out buffer while
 * Canon has the rear LCD on, formatting FORMAT on the fly for each glyph row. Lock-free
 * pixel writes: Canon's next blit of those rows replaces them until the next pass. */
static void diag_overlay(void) {
    uintptr_t front = WORD(GUI_FRONT_CONTEXT);
    const char *line = FORMAT, *f = FORMAT;
    unsigned first = 0, v = 0, ink;
    volatile uint8_t *fb;
    if (!lcd_is_on() || !capture_idle() || !front_context_ok(front)) return;
    ink = visible_inks(0);
    if (!ink) return;
    fb = (volatile uint8_t *)(WORD(front + 0x10) + OVERLAY_ROW * ROW_BYTES);
    for (unsigned k = 0; k < DIAG_LINES; ++k) {
        for (unsigned row = 0; row < BAND_ROWS; ++row, fb += ROW_BYTES) {
            volatile uint8_t *dst = fb;
            for (unsigned i = 0; i < ROW_BYTES; ++i) dst[i] = (uint8_t)ink;
            if (row - 1u >= 7u) continue;
            dst += 4;
            f = line;
            v = first;
            for (unsigned c; (c = (unsigned char)*f++) != 0;) {
                uint32_t x;
                if (c > 8) {
                    dst = glyph_row(dst, c, row - 1u, 0, ink);
                    continue;
                }
                x = diag[v++];
                while (c-- > 0) {
                    unsigned nibble = (x >> (4u * c)) & 15u;
                    dst = glyph_row(dst, nibble < 10 ? '0' + nibble : 'A' - 10 + nibble,
                                    row - 1u, 0, ink);
                }
            }
        }
        line = f;
        first = v;
    }
}

static void diag_step(void) {
    /* Canon owns teardown once shutdown begins: stop drawing. */
    if (powering_off()) return;
    diag[DV_TICKS]++;
    diag_sample();
    diag_overlay();
}

/* Created by the reviewed native root at priority 30. */
void sl_task(void *arg) {
    int parked = 0;
    (void)arg;
    for (;;) {
        if (!parked && sl_r78_30d_step() != 0) parked = 1;
        diag_step();
        ROM(SLEEP_MS, int (*)(int))(parked ? 1000 : 100);
    }
}
