/* bootflag.c -- Q2: the EOS 30D bootflag enabler, shown in the flasher dialog. GPLv2. M4.
 *
 * One persistent write, made by Canon's code: the flasher's own block read-modify-write
 * 0x8022A8(0xF8000004, 0xFFFFFFFF), the routine Canon's update runs twice per update on the
 * marker word in the same sector (case 2, 0x806360/0x806390), from the same task (Canon's
 * message task). The blob itself never stores to flash and sends nothing to the MPU.
 *
 * Sequence (docs/Q2_BOOTFLAG_ENABLER_30D.md):
 *   1. Nothing is read before the first key (Canon's {0x61,1} handshake is not delayed).
 *   2. The first key reads sector 0 (words 0-3, bytes 16..8191 not 0xFF) and the board ID,
 *      and decides: flag already -1 -> no write; any precondition broken -> refused, no write;
 *      else ready. The dial pages through the words, the rest/ID and the action page.
 *   3. On the action page, SET arms and a second SET writes. Any dial event disarms.
 *   4. Before the write: the words and the rest are read again and must be unchanged, and
 *      Canon's MTD lookup must place 0xF8000004 in the 8 KB block at 0xF8000000.
 *   5. After the write: rc == 0, word 1 == -1, words 0/2/3 unchanged, rest still erased.
 *      One write per session: nothing after the write can write again.
 */
#include "sl_text.h"
#include "sl_menu.h"
#include "sl_input.h"

#define S0      0xF8000000u
#define ON      0xFFFFFFFFu
#define SECTOR  0x2000u
#define BOARD   0xF8002014u                    /* board ID word (D-FLAGS AC7), shown only */
#define RD32(a) (*(const volatile unsigned *)(a))

typedef unsigned (*find_fn)(unsigned addr);                       /* MTD device holding addr */
typedef int (*info_fn)(unsigned dev, unsigned *base, const unsigned **blocks);
typedef int (*rmw_fn)(unsigned addr, unsigned value);
typedef int (*win_fn)(int win);
typedef int (*void_fn)(void);

#define canon_find  ((find_fn)0x008CD080)      /* 0 = no device                         */
#define canon_info  ((info_fn)0x008CCF50)      /* 0 = ok; base and {offset, size} table */
#define canon_rmw   ((rmw_fn)0x008022A8)       /* copy block, set word, erase, program  */
#define canon_show  ((win_fn)0x0088BAB0)
#define canon_flush ((void_fn)0x0088F6D0)
#define DLG_WIN     (*(volatile int *)0x1C20)

enum { IDLE, READY, ARMED, WRITING, ALREADY, REFUSED, DONE_OK, DONE_FAIL };
enum { R_NONE, R_MARKER, R_RAMEXEC, R_LAUNCH, R_MTD, R_CHANGED };
#define PAGES 3

static unsigned w[4], used, board, rc;
static int st, page, why;
static char s[SL_TEXT_COLS + 1];

/* Words 0-3 into v, and the count of bytes 16..8191 that are not 0xFF. */
static unsigned read_sector(unsigned *v)
{
    unsigned i, n = 0, x;

    for (i = 0; i < 4; i++)
        v[i] = RD32(S0 + 4 * i);
    for (i = 16; i < SECTOR; i += 4) {
        x = RD32(S0 + i);
        n += ((x & 0xFF) != 0xFF) + ((x >> 8 & 0xFF) != 0xFF) + ((x >> 16 & 0xFF) != 0xFF)
             + (x >> 24 != 0xFF);
    }
    return n;
}

/* Canon's lookup, as 0x8022A8 does it, must find block {0, 0x2000} of a device at S0. */
static int mtd_ok(void)
{
    unsigned dev = canon_find(S0 + 4), base = 0;
    const unsigned *blocks = 0;

    if (!dev || canon_info(dev, &base, &blocks) != 0 || base != S0 || !blocks)
        return 0;
    return blocks[0] == 0 && blocks[1] == SECTOR;
}

static void decide(void)
{
    used = read_sector(w);
    board = RD32(BOARD);
    if (w[1] == ON)
        st = ALREADY;
    else if (w[0] == ON)
        why = R_MARKER;
    else if (w[2] != ON)
        why = R_RAMEXEC;
    else if (w[3] != ON || used)                /* the launch rewrite forces both (DF1) */
        why = R_LAUNCH;
    else if (!mtd_ok())
        why = R_MTD;
    else
        st = READY;
    if (why)
        st = REFUSED;
}

static void enable(void)
{
    unsigned v[4], n, i;

    n = read_sector(v);
    for (i = 0; i < 4; i++)
        if (v[i] != w[i])
            n = 1;
    if (n || !mtd_ok()) {
        why = R_CHANGED;
        st = REFUSED;
        return;
    }
    st = WRITING;                               /* shown while Canon's routine runs */
    canon_show(DLG_WIN);
    canon_flush();
    rc = canon_rmw(S0 + 4, ON);
    n = read_sector(v);
    st = rc == 0 && v[0] == w[0] && v[1] == ON && v[2] == w[2] && v[3] == w[3] && n == 0
         ? DONE_OK : DONE_FAIL;
    for (i = 0; i < 4; i++)
        w[i] = v[i];
    used = n;
}

/* Runs in Canon's message task (sl_msg), the task in which Canon's own case 2 writes. */
void sl_input_event(int btn)
{
    if (st == IDLE) {
        decide();
        return;
    }
    if (btn == SL_BTN_DOWN || btn == SL_BTN_UP) {
        if (st == ARMED)
            st = READY;
        page = btn == SL_BTN_DOWN ? (page + 1 < PAGES ? page + 1 : 0)
                                  : (page > 0 ? page - 1 : PAGES - 1);
    } else if (btn == SL_BTN_SET && page == PAGES - 1) {
        if (st == READY)
            st = ARMED;
        else if (st == ARMED)
            enable();
    }
}

static void word_line(int line, int k)
{
    char *p = s;

    p = sl_str(p, "W");
    p = sl_hex(p, k, 1);
    p = sl_str(p, " ");
    p = sl_hex(p, w[k], 8);
    p = sl_str(p, " W");
    p = sl_hex(p, k + 1, 1);
    p = sl_str(p, " ");
    sl_hex(p, w[k + 1], 8);
    sl_text_line(line, s);
}

static const char *const state_text[] = {
    "", "CLEAR: SET TWICE WRITES", "ARMED: SET WRITES", "WRITING: DO NOT TOUCH",
    "ALREADY SET: NO WRITE", "REFUSED: NO WRITE", "BOOTFLAG SET: VERIFIED", "WRITE FAILED"
};

void sl_text_render(int x, int y, int w_, int h)
{
    char *p;

    (void)x; (void)y; (void)w_; (void)h;
    if (st == IDLE) {
        sl_text_line(0, "Q2 BOOTFLAG ENABLER 1");
        sl_text_line(1, "SET: READ SECTOR 0");
        sl_text_line(2, "NOTHING WRITTEN");
        return;
    }
    p = sl_hex(s, page, 2);
    if (page == 0) {
        sl_str(p, " SECTOR 0 F8000000");
        sl_text_line(0, s);
        word_line(1, 0);
        word_line(2, 2);
    } else if (page == 1) {
        sl_str(p, " REST AND BOARD ID");
        sl_text_line(0, s);
        p = sl_str(s, "REST USED ");
        sl_hex(p, used, 4);
        sl_text_line(1, s);
        p = sl_str(s, "ID ");
        sl_hex(p, board, 8);
        sl_text_line(2, s);
    } else {
        sl_str(p, " ENABLE BOOTFLAG");
        sl_text_line(0, s);
        sl_text_line(1, state_text[st]);
        p = sl_str(s, "WHY ");
        p = sl_hex(p, why, 2);
        p = sl_str(p, " RC ");
        sl_hex(p, rc, 8);
        sl_text_line(2, s);
    }
}
