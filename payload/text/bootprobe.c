/* bootprobe.c -- read-only EOS 30D bootloader fact probe, shown in the flasher dialog. GPLv2.
 *
 * Reads only [0xF87F0000, 0xF8800000): the 64 KB that Canon's own 1.0.6 flasher digests before
 * it would rewrite the bootloader (type-5 handler 0x8029D4: 0xF8000000 + 0x7F0000, length
 * 0x10000). It never reads the 0xFFFF0000 mirror, MMIO or any other flash, and writes only its
 * own variables. The facts it reports, and the page map, are in docs/BOOTLOADER_PROBE_30D.md;
 * tools/bootprobe_fir.py checks every page against an independent host model.
 * The first SET or dial event reads the ROM; then the Quick Control Dial pages through the
 * results (logical DOWN = next, UP = previous).
 */
#include "sl_text.h"
#include "sl_menu.h"
#include "sl_input.h"

#define BL_BASE 0xF87F0000u
#define BL_SIZE 0x10000u
#define MIRROR  0xFFFF0000u                 /* second base tried for string references only */
#define NONE    0xFFFFFFFFu
#define RD8(o)  (((const volatile unsigned char *)BL_BASE)[o])
#define RD32(o) (((const volatile unsigned *)BL_BASE)[(o) >> 2])

#define NN 4
#define NK 5
#define PAGES (5 + 3 * NN + 3 * NK)        /* 0x20 */

static const char *const needle[NN] = { "AUTOEXEC.BIN", "EOS_DEVELOP", "BOOTDISK", ".FIR" };
static const unsigned needle_len[NN] = { 12, 11, 8, 4 };
static const unsigned key[NK] = { 0x00800000, 0x00810000, 0xF0000004, 0xF8000000, 0xF8000004 };

static unsigned crc_tab[256], crc, used, sect[8];
static unsigned n_hit[NN], hit[NN], n_ref[NN], ref_val[NN], ref_at[NN], ldr_at[NN];
static unsigned n_word[NK], word_at[NK], n_imm[NK], imm_at[NK], use_at[NK];
static int page, done;
static char s[SL_TEXT_COLS + 1];   /* line buffer off the stack: draws are serialised by the GUI */

/* Target offset of `ldr rX, [pc, #+-imm12]` at word offset i, or NONE. */
static unsigned ldr_target(unsigned i)
{
    unsigned w = RD32(i), imm = w & 0xFFF;

    if ((w & 0x0F7F0000) != 0x051F0000 || (w >> 28) == 0xF)
        return NONE;
    return (w & 0x00800000) ? i + 8 + imm : i + 8 - imm;
}

/* Lowest word offset of an ldr that loads the literal at `lit`, or NONE. */
static unsigned find_ldr(unsigned lit)
{
    unsigned i = lit >= 0x1007 ? (lit - 0x1007 + 3) & ~3u : 0;
    unsigned hi = lit + 0xFF7 < BL_SIZE - 4 ? lit + 0xFF7 : BL_SIZE - 4;

    if (lit == NONE)
        return NONE;
    for (; i <= hi; i += 4)
        if (ldr_target(i) == lit)
            return i;
    return NONE;
}

/* 1 and *v = operand if w is a data-processing instruction with an immediate operand. */
static int dp_imm(unsigned w, unsigned *v)
{
    unsigned imm = w & 0xFF, rot = (w >> 7) & 0x1E;

    if ((w & 0x0E000000) != 0x02000000 || (w >> 28) == 0xF)
        return 0;
    *v = rot ? (imm >> rot) | (imm << (32 - rot)) : imm;
    return 1;
}

static unsigned cap(unsigned n) { return n > 0xFF ? 0xFF : n; }

__attribute__((noinline)) static void scan(void)   /* keeps its registers off the draw path */
{
    unsigned o, i, k, w, v, c;

    for (i = 0; i < 256; i++) {
        for (c = i, k = 0; k < 8; k++)
            c = (c & 1) ? 0xEDB88320 ^ (c >> 1) : c >> 1;
        crc_tab[i] = c;
    }
    crc = NONE;
    for (o = 0; o < BL_SIZE; o++) {
        c = RD8(o);
        crc = crc_tab[(crc ^ c) & 0xFF] ^ (crc >> 8);
        if (c != 0xFF) {
            used++;
            sect[o >> 13]++;
        }
        for (k = 0; k < NN; k++) {
            const char *nd = needle[k];
            unsigned n = needle_len[k], j;
            if (c != (unsigned char)nd[0] || o + n > BL_SIZE)
                continue;
            for (j = 1; j < n && RD8(o + j) == (unsigned char)nd[j]; j++)
                ;
            if (j == n && n_hit[k]++ == 0)
                hit[k] = o;
        }
    }
    crc = ~crc;

    for (k = 0; k < NN; k++)
        ref_at[k] = NONE;
    for (k = 0; k < NK; k++)
        word_at[k] = imm_at[k] = NONE;
    for (i = 0; i < BL_SIZE; i += 4) {
        w = RD32(i);
        for (k = 0; k < NN; k++)
            if (n_hit[k] && (w == BL_BASE + hit[k] || w == MIRROR + hit[k]) && n_ref[k]++ == 0) {
                ref_at[k] = i;
                ref_val[k] = w;
            }
        for (k = 0; k < NK; k++) {
            if (w == key[k] && n_word[k]++ == 0)
                word_at[k] = i;
            if (dp_imm(w, &v) && v == key[k] && n_imm[k]++ == 0)
                imm_at[k] = i;
        }
    }
    for (k = 0; k < NN; k++)
        ldr_at[k] = find_ldr(ref_at[k]);
    for (k = 0; k < NK; k++) {
        use_at[k] = find_ldr(word_at[k]);
        if (imm_at[k] < use_at[k])
            use_at[k] = imm_at[k];
    }
}

/* Runs in Canon's message task (sl_msg), before the redraw takes any GUI semaphore. The first
 * event of any kind reads the ROM: the first draw happens in the main task before Canon's
 * {0x61,1} MPU handshake, which a 64 KB scan there would delay. */
void sl_input_event(int btn)
{
    if (!done) {
        scan();
        done = 1;
    } else if (btn == SL_BTN_DOWN)
        page = page + 1 < PAGES ? page + 1 : 0;
    else if (btn == SL_BTN_UP)
        page = page > 0 ? page - 1 : PAGES - 1;
}

static char *hex_or(char *p, unsigned v, int digits)
{
    int i;

    if (v != NONE)
        return sl_hex(p, v, digits);
    for (i = 0; i < digits; i++)
        *p++ = '-';
    *p = 0;
    return p;
}

/* Page `part` (0..) of a window of words starting at `start`: 3 lines of 2 words. */
static void window(unsigned start, int part)
{
    char *p;
    unsigned o;
    int l;

    for (l = 0; l < 3; l++) {
        if (start == NONE) {
            sl_text_line(l, "----");
            continue;
        }
        o = start + 0x18 * part + 8 * l;
        p = sl_hex(s, o, 4);
        p = sl_str(p, " ");
        p = sl_hex(p, RD32(o), 8);
        p = sl_str(p, " ");
        sl_hex(p, RD32(o + 4), 8);
        sl_text_line(l, s);
    }
}

/* 12 words around `use`, clamped into the 64 KB. */
static unsigned around(unsigned use)
{
    if (use == NONE)
        return NONE;
    use = use >= 0x10 ? use - 0x10 : 0;
    return use > BL_SIZE - 0x30 ? BL_SIZE - 0x30 : use;
}

void sl_text_render(int x, int y, int w, int h)
{
    char *p;
    int k, part;

    (void)x; (void)y; (void)w; (void)h;
    p = sl_hex(s, page, 2);
    p = sl_str(p, " ");
    if (page == 0) {
        sl_str(p, "F87F0000-F87FFFFF");
        sl_text_line(0, s);
        if (!done) {                              /* nothing read yet */
            sl_text_line(1, "SET OR DIAL: READ ROM");
            sl_text_line(2, "PROBE 1 PAGES 20");
            return;
        }
        p = sl_str(s, "CRC ");
        p = sl_hex(p, crc, 8);
        p = sl_str(p, " USED ");
        sl_hex(p, used, 5);
        sl_text_line(1, s);
        p = sl_str(s, "PROBE 1 PAGES ");
        sl_hex(p, PAGES, 2);
        sl_text_line(2, s);
    } else if (page == 1) {
        sl_str(p, "USED PER 2000 BLOCK");
        sl_text_line(0, s);
        for (k = 0; k < 2; k++) {
            p = sl_hex(s, sect[4 * k], 4);
            p = sl_str(p, " ");
            p = sl_hex(p, sect[4 * k + 1], 4);
            p = sl_str(p, " ");
            p = sl_hex(p, sect[4 * k + 2], 4);
            p = sl_str(p, " ");
            sl_hex(p, sect[4 * k + 3], 4);
            sl_text_line(1 + k, s);
        }
    } else if (page < 5) {
        window(0, page - 2);                      /* vectors and their literals, 0x00..0x44 */
    } else if (page < 5 + 3 * NN) {
        for (k = 0, part = page - 5; part >= 3; k++)   /* no division: the link has no libgcc */
            part -= 3;
        if (part) {
            window(around(ldr_at[k]), part - 1);
            return;
        }
        sl_str(p, needle[k]);
        sl_text_line(0, s);
        p = sl_str(s, "AT ");
        p = hex_or(p, n_hit[k] ? hit[k] : NONE, 4);
        p = sl_str(p, " N");
        p = sl_hex(p, cap(n_hit[k]), 2);
        p = sl_str(p, " R");
        sl_hex(p, cap(n_ref[k]), 2);
        sl_text_line(1, s);
        p = sl_str(s, "REF ");
        p = hex_or(p, n_ref[k] ? ref_val[k] : NONE, 8);
        p = sl_str(p, " LDR ");
        hex_or(p, ldr_at[k], 4);
        sl_text_line(2, s);
    } else {
        for (k = 0, part = page - 5 - 3 * NN; part >= 3; k++)
            part -= 3;
        if (part) {
            window(around(use_at[k]), part - 1);
            return;
        }
        p = sl_str(p, "KEY ");
        sl_hex(p, key[k], 8);
        sl_text_line(0, s);
        p = sl_str(s, "W");
        p = sl_hex(p, cap(n_word[k]), 2);
        p = sl_str(p, " ");
        p = hex_or(p, word_at[k], 4);
        p = sl_str(p, " I");
        p = sl_hex(p, cap(n_imm[k]), 2);
        p = sl_str(p, " ");
        hex_or(p, imm_at[k], 4);
        sl_text_line(1, s);
        p = sl_str(s, "USE ");
        hex_or(p, use_at[k], 4);
        sl_text_line(2, s);
    }
}
