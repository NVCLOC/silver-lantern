/* bootcap.c -- read-only EOS 30D bootloader capture for video, shown in the flasher dialog. GPLv2.
 *
 * The successor of bootprobe.c (hardware run 2026-12-01). Same container, same SL text and SL
 * input glue, same window: it reads only [0xF87F0000, 0xF8800000), the 64 KB that Canon's own
 * 1.0.6 flasher digests before it would rewrite the bootloader. Instead of 32 fact pages it
 * shows every byte of the window, 27 bytes per page, on 2428 pages that it steps through by
 * itself, so the LCD can be filmed instead of photographed page by page.
 * tools/bootcap_decode.py turns the video back into the 64 KB image.
 *
 * Pages (docs/BOOTLOADER_CAPTURE_30D.md is the normative description, tools/bootcap_fir.py
 * the host model):
 *   data page p:  "oooo dddddddddddddddddd"   oooo = window offset of the page's first byte
 *                 "cccc dddddddddddddddddd"   cccc = CRC-16/CCITT-FALSE of (oooo, pppp, data)
 *                 "pppp dddddddddddddddddd"   pppp = page number, 0..097B
 *                 offset = 27 * p, except the last page, which starts at 0xFFE5 (overlaps).
 *   control page: "CRC cccccccc USED uuuuu"   CRC-32 and non-FF count of the whole window
 *                 "NEXT pppp/097C PASS n"     next page to show, completed passes
 *                 "MODE m BURST 80" | "MODE 0 STEP"
 *
 * Input (Quick Control Dial and SET only; the Main Dial is silent in this mode):
 *   before the first key nothing is read (Canon's {0x61,1} handshake follows the first draw);
 *   the first SET or dial event reads the window once (CRC-32, used count) -> control page;
 *   control page, dial: MODE 0..8 (0 = STEP, m >= 1: auto, delay 2^(m+16) loop iterations);
 *   control page, SET: MODE >= 1 shows BURST pages from NEXT, then the control page again;
 *                      MODE 0 shows page NEXT and stays on it;
 *   data page, dial: previous/next page (off either end: control page); SET: next page.
 * A burst runs in Canon's message task, which also carries the power switch (TERMINATE is
 * message 5, the MPU's SHUT_DOWN message 6) and every key. Before each page of a burst the
 * capture looks at that task's queue and ends the burst as soon as any message is waiting, so
 * a key or the power switch waits at most for the page in progress (R-61).
 *
 * Reads: the window, in the message task only, byte by byte through rom8(); two words of
 * Canon's message queue object (pending()). Draws read RAM.
 * Writes: own variables and the stack. Calls: the SL text/input primitives only.
 */
#include "sl_text.h"
#include "sl_menu.h"
#include "sl_input.h"

typedef int (*win_fn)(int win);
typedef int (*void_fn)(void);

#define canon_show  ((win_fn)0x0088BAB0)  /* as sl_input.c: mark visible, invalidate      */
#define canon_flush ((void_fn)0x0088F6D0) /* as sl_input.c: run pending redraws (sl_draw) */
#define DLG_WIN     (*(volatile int *)0x1C20)
#define MSGQ        (*(volatile unsigned *)0x1BDC) /* message task's queue, made at 0x801350 */
#define RAM_TOP     0x200000u             /* flasher sysMemTop: the queue is heap memory    */

#define BL_BASE  0xF87F0000u
#define BL_SIZE  0x10000u
#define PB       27u                      /* bytes per data page: 3 lines x 9           */
#define NPAGES   2428u                    /* ceil(0x10000 / 27) = 0x97C                 */
#define LAST_OFF (BL_SIZE - PB)           /* 0xFFE5: the last page overlaps the one before */
#define BURST    0x80u                    /* pages per SET in auto mode                 */
#define NMODES   9u                       /* 0 = STEP, 1..8 = auto                      */
#define MODE0    5u                       /* default: 2^21 delay iterations per page    */

static unsigned crc32v, used, mode = MODE0, next_pg, passes;
static unsigned cur_pg, cur_off, cur_crc;
static unsigned char cur[PB];
static int done, on_data;                 /* window read once; data page (else control) */
static char s[SL_TEXT_COLS + 1];          /* draws are serialised by Canon's GUI        */

/* The only flash access: one byte of the window, offset bounded by the mask. noinline keeps
 * it the single load site (no strength-reduced pointer into flash elsewhere). */
__attribute__((noinline)) static unsigned rom8(unsigned o)
{
    return ((const volatile unsigned char *)BL_BASE)[o & (BL_SIZE - 1)];
}

/* CRC-16/CCITT-FALSE update (poly 0x1021, MSB first). */
static unsigned crc16(unsigned c, unsigned b)
{
    int k;

    c ^= b << 8;
    for (k = 0; k < 8; k++)
        c = (c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1;
    return c & 0xFFFF;
}

/* Copy page p into cur[] and compute its check. Message task only. */
static void load(unsigned p)
{
    unsigned i, c = 0xFFFF;

    cur_pg = p;
    cur_off = p + 1 < NPAGES ? p * PB : LAST_OFF;
    for (i = 0; i < PB; i++)
        cur[i] = rom8(cur_off + i);
    c = crc16(c, cur_off >> 8);
    c = crc16(c, cur_off & 0xFF);
    c = crc16(c, p >> 8);
    c = crc16(c, p & 0xFF);
    for (i = 0; i < PB; i++)
        c = crc16(c, cur[i]);
    cur_crc = c;
}

/* Whole-window CRC-32 (zlib) and non-FF count, bitwise: no table. */
__attribute__((noinline)) static void scan(void)
{
    unsigned o, c, k, v = 0xFFFFFFFFu;

    for (o = 0; o < BL_SIZE; o++) {
        c = rom8(o);
        if (c != 0xFF)
            used++;
        v ^= c;
        for (k = 0; k < 8; k++)
            v = (v & 1) ? (v >> 1) ^ 0xEDB88320u : v >> 1;
    }
    crc32v = ~v;
}

/* Busy delay of n loop iterations (n = 0 behaves as 1). No kernel call, no memory access. */
__attribute__((noinline)) static void pace(unsigned n)
{
    __asm__ volatile("1: subs %0, %0, #1\n\tbhi 1b" : "+r"(n) : : "cc");
}

/* Messages waiting for the message task, read the way Canon's own accessor 0x8C0DB4 reads them
 * from a CreateMessageQueue (0x8C01A8) object: word 0 is the type, 4; word 6 (+0x18) counts the
 * posted messages not yet received. Read only, RAM only. An object that is not recognisable
 * counts as a waiting message, so a burst stops instead of running on. */
__attribute__((noinline)) static unsigned pending(void)
{
    const volatile unsigned *q = (const volatile unsigned *)MSGQ;

    if ((unsigned)q - 0x1000u >= RAM_TOP - 0x1000u - 0x20u || ((unsigned)q & 3) || q[0] != 4)
        return 1;
    return q[6];
}

static void redraw(void)
{
    canon_show(DLG_WIN);
    canon_flush();
}

/* SET on the control page or on a data page. */
static void run(void)
{
    unsigned k, n = mode ? BURST : 1;

    for (k = 0; k < n; k++) {
        if (mode && pending())
            break;                        /* a key or the power switch is waiting */
        load(next_pg);
        on_data = 1;
        if (++next_pg == NPAGES) {
            next_pg = 0;
            passes++;
        }
        if (!mode)
            return;                       /* STEP: sl_msg's own redraw shows this page */
        redraw();
        pace(1u << (mode + 16));
        if (!next_pg)
            break;                        /* a pass ends at the last page */
    }
    on_data = 0;                          /* sl_msg's redraw shows the control page */
}

/* Runs in Canon's message task (sl_msg), before sl_msg's own redraw. */
void sl_input_event(int btn)
{
    if (!done) {
        scan();
        done = 1;
    } else if (btn == SL_BTN_SET) {
        run();
    } else if (!on_data) {
        if (btn == SL_BTN_DOWN)
            mode = mode + 1 < NMODES ? mode + 1 : 0;
        else if (btn == SL_BTN_UP)
            mode = mode ? mode - 1 : NMODES - 1;
    } else if (btn == SL_BTN_DOWN) {
        if (cur_pg + 1 < NPAGES) {
            load(cur_pg + 1);
            next_pg = cur_pg + 1 < NPAGES ? cur_pg + 1 : 0;
        } else {
            on_data = 0;
            next_pg = 0;
        }
    } else if (btn == SL_BTN_UP) {
        if (cur_pg) {
            load(cur_pg - 1);
            next_pg = cur_pg + 1;
        } else {
            on_data = 0;
            next_pg = 0;
        }
    }
}

/* "xxxx " + 9 bytes of cur[] in hex. */
static void data_line(unsigned l, unsigned head)
{
    char *p = sl_hex(s, head, 4);
    unsigned i;

    p = sl_str(p, " ");
    for (i = 9 * l; i < 9 * l + 9; i++)
        p = sl_hex(p, cur[i], 2);
    sl_text_line((int)l, s);
}

void sl_text_render(int x, int y, int w, int h)
{
    char *p;

    (void)x; (void)y; (void)w; (void)h;
    if (!done) {                                      /* nothing read yet */
        sl_text_line(0, "CAP F87F0000-F87FFFFF");
        sl_text_line(1, "SET OR DIAL: READ ROM");
        p = sl_str(s, "BOOTCAP 1 PAGES ");
        sl_hex(p, NPAGES, 4);
        sl_text_line(2, s);
    } else if (on_data) {
        data_line(0, cur_off);
        data_line(1, cur_crc);
        data_line(2, cur_pg);
    } else {
        p = sl_str(s, "CRC ");
        p = sl_hex(p, crc32v, 8);
        p = sl_str(p, " USED ");
        sl_hex(p, used, 5);
        sl_text_line(0, s);
        p = sl_str(s, "NEXT ");
        p = sl_hex(p, next_pg, 4);
        p = sl_str(p, "/");
        p = sl_hex(p, NPAGES, 4);
        p = sl_str(p, " PASS ");
        sl_hex(p, passes, 1);
        sl_text_line(1, s);
        p = sl_str(s, "MODE ");
        p = sl_hex(p, mode, 1);
        sl_str(p, mode ? " BURST 80" : " STEP");
        sl_text_line(2, s);
    }
}
