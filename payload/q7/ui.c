/* Q7 interactive 4-tab menu controller and 4bpp row renderer inside A:/SL/ENGINE.BIN.
 * Executes from Canon's application heap while the permanent 8 KiB resident owns the
 * CtrlSrv controller link, window record, context lock, and capture/shutdown gates.
 * GPLv2. Part of Silver Lantern. */
#include "q7.h"
#include "sl_30d_memmap.h"

#define WORD(addr) (*(volatile uint32_t *)(uintptr_t)(addr))

enum {
    GUI_MODE = 0x1E90u,
    GUI_HALF_HEIGHT = 0x5C2Cu,
    LCD_ON = 0x8D68u,
    LCD_DISABLED = 0x8E78u,
    APP_HEAP_PTR = 0xDFA8u,
    SCANOUT = 0x1B900u,
    LIVE_YUV_PALETTE = 0x1B908u,
    SHUTTER_STATE = 0x286C0u,
    PANEL_ROWS = 192u,
    PANEL_BYTES = 296u,
    CMD_MENU = 0x80Fu,
    CMD_JUMP = 0x810u,
    CMD_SET = 0x812u,
    CMD_INFO = 0x829u,
    CMD_DIAL_CW = 0x82Bu,
    CMD_DIAL_CCW = 0x82Cu,
    CMD_DELETE = 0x10000001u,
    CMD_SET_IDLE = 0x10000034u
};

static const char TABS_S[] = "FILM\0EXP\0SYS\0DEV";
static const char LABELS_S[] =
    "STOCK\0GRAIN\0HILIGHT\0CONTR\0KEEP CR2\0"
    "HDR\0MULTI-EXP\0NR\0BLEND";
static const char VALS_S[] =
    "STD\0PORTRA\0EKTAR\0GOLD\0TRI-X\0VELVIA\0CINE800T\0"
    "PORT160\0PROVIA\0SUPERIA\0UMAX400\0HP5+\0DELTA32\0TMAX32\0"
    "OFF\0FINE\0MED\0HEAVY\0"
    "SOFT\0STD\0CRISP\0"
    "-2\0-1\0""0\0+1\0+2\0"
    "LOCKED ON\0"
    "OFF\0""3F 1EV\0""3F 2EV\0"
    "OFF\0""2X\0""3X\0""4X\0"
    "OFF\0LOW\0HIGH\0"
    "ADD\0AVG\0LIGHTEN\0DARKEN";
static const uint8_t OPT_BASE[9] = {0, 14, 18, 21, 26, 27, 30, 34, 37};
static const uint8_t OPT_CNT[9]  = {14, 4,  3,  5,  1,  3,  4,  3,  4};

static const char DEV_STATES[] = "IDLE\0BUSY\0DONE\0ERR";
static const char SYS_FMT[] =
    "HEAP \10 KB:\4\0"
    "B:\10 V:\10\0"
    "M:\1 W:\1 L:\1\1 H:\1 F:\3 C:\4\0"
    "K:\10 T:\4 D:\4";
static const uint8_t SYS_VOFF[4] = {0, 2, 4, 11};
static const char DEV_FMT[] =
    "CODE:\4 ROW:\4\0"
    "OUT:S\4-\2\0"
    "FRAMES:\1 KEEP CR2:ON";
static const uint8_t DEV_VOFF[3] = {0, 2, 4};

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

static const char *nth_str(const char *s, unsigned n) {
    while (n--) { while (*s++) {} }
    return s;
}

static void fill_bytes(volatile uint8_t *dst, unsigned n, uint8_t b) {
    while (n--) *dst++ = b;
}

static volatile uint8_t *glyph_row(
        volatile uint8_t *dst, unsigned c, unsigned row, unsigned ink) {
    unsigned bits = 0;
    for (unsigned i = 0; GLYPHS[i]; ++i)
        if ((unsigned char)GLYPHS[i] == c) { bits = FONT[i][row]; break; }
    for (unsigned col = 0; col < 6u; ++col)
        *dst++ = (uint8_t)((bits & (16u >> col)) ? ink >> 8 : ink);
    return dst;
}

static volatile uint8_t *draw_str(
        volatile uint8_t *dst, const char *s, unsigned row, unsigned ink) {
    while (*s) dst = glyph_row(dst, (unsigned char)*s++, row, ink);
    return dst;
}

static volatile uint8_t *draw_hex(
        volatile uint8_t *dst, uint32_t v, unsigned digits, unsigned row, unsigned ink) {
    while (digits-- > 0) {
        unsigned n = (v >> (4u * digits)) & 15u;
        dst = glyph_row(dst, n < 10 ? '0' + n : 'A' - 10 + n, row, ink);
    }
    return dst;
}

static void draw_fmt(volatile uint8_t *p, const char *f, const uint32_t *vals,
                     unsigned vi, unsigned gr, unsigned ink) {
    for (unsigned c; (c = (unsigned char)*f++) != 0;)
        p = c <= 8u ? draw_hex(p, vals[vi++], c, gr, ink) : glyph_row(p, c, gr, ink);
}

int q7_menu_cmd(q7_cmd_arg *a) {
    q7_ui_state *u = a->ui;
    unsigned cmd = a->cmd;
    uint32_t pending = a->pending;
    if (cmd == CMD_JUMP || cmd == CMD_MENU || cmd == CMD_DELETE) {
        u->request = pending + 1u;
        return 0;
    }
    if (u->dev_busy) {
        if (cmd == CMD_DIAL_CW || cmd == CMD_DIAL_CCW || cmd == CMD_SET ||
            cmd == CMD_SET_IDLE || cmd == CMD_INFO)
            return 0;
        u->request = pending + 1u;
        return 1;
    }
    unsigned t = u->cur_tab;
    if (cmd == CMD_INFO) {
        u->cur_tab = (uint8_t)((t + 1u) & 3u);
    } else if (cmd == CMD_DIAL_CW || cmd == CMD_DIAL_CCW) {
        if (t < 2u) {
            unsigned n = t ? 4u : 5u, r = u->cur_row[t];
            u->cur_row[t] = (uint8_t)(cmd == CMD_DIAL_CW ? (r + 1u < n ? r + 1u : 0u)
                                                         : (r ? r - 1u : n - 1u));
        } else {
            u->cur_tab = (uint8_t)((cmd == CMD_DIAL_CW ? t + 1u : t + 3u) & 3u);
        }
    } else if (cmd == CMD_SET || cmd == CMD_SET_IDLE) {
        if (t < 2u) {
            unsigned oi = (t ? 5u : 0u) + u->cur_row[t];
            if (oi < 9u && OPT_CNT[oi] > 1u) {
                unsigned v = u->opts[oi] + 1u;
                v = v < OPT_CNT[oi] ? v : 0u;
                u->opts[oi] = (uint8_t)v;
                if (oi == 5u && v) u->opts[6] = 0;
                if (oi == 6u && v) u->opts[5] = 0;
            }
        } else if (t == TAB_DEV) {
            u->dev_req = pending;
        }
    } else {
        u->request = pending + 1u;
        return 1;
    }
    u->menu_dirty = 1;
    return 0;
}

static unsigned visible_inks(void) {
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

unsigned q7_prep_draw(q7_prep_arg *a) {
    unsigned ink = visible_inks();
    if (!ink) return 0;
    q7_ui_state *u = a->ui;
    if (u->cur_tab == TAB_SYS) {
        uintptr_t heap = WORD(APP_HEAP_PTR);
        int ok = !(heap & 3u) && heap >= SL_MM_APP_HEAP_START && heap <= SL_MM_APP_HEAP_END - 0x24u;
        uint32_t hfree = ok ? WORD(heap + 0x20u) : 0u;
        u->sys[0] = hfree; u->sys[1] = hfree >> 10;
        u->sys[2] = a->ctx_fb; u->sys[3] = WORD(SCANOUT);
        u->sys[4] = WORD(GUI_MODE); u->sys[5] = WORD(SHUTTER_STATE);
        u->sys[6] = WORD(LCD_ON); u->sys[7] = WORD(LCD_DISABLED);
        u->sys[8] = WORD(GUI_HALF_HEIGHT); u->sys[9] = a->cap_bits;
        u->sys[10] = a->cmd_count; u->sys[11] = u->last_cmd;
        u->sys[12] = a->tick_count; u->sys[13] = a->draw_count;
    } else if (u->cur_tab == TAB_DEV) {
        u->sys[0] = u->dev_code & 0xFFFFu;
        u->sys[1] = u->dev_prog;
        u->sys[2] = (u->dev_out >> 8) & 0xFFFFu;
        u->sys[3] = u->dev_out & 0xFFu;
        u->sys[4] = u->opts[5] ? 3u : (unsigned)u->opts[6] + 1u;
    }
    return ink;
}

void q7_paint_row(const q7_paint_arg *a) {
    volatile uint8_t *dst = a->dst;
    unsigned r = a->row, ink = a->ink;
    const q7_ui_state *u = a->ui;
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
        if (r >= 6u && r < 13u) draw_str(dst + 93, "SILVER LANTERN Q7", r - 6u, inv);
        return;
    }
    if (r >= 22u && r < 33u) {
        for (unsigned t = 0; t < TAB_COUNT; ++t) {
            volatile uint8_t *p = dst + 16u + t * 68u;
            unsigned ci = t == u->cur_tab ? inv : ink;
            fill_bytes(p, 56u, (uint8_t)ci);
            if (r >= 24u && r < 31u) draw_str(p + 8u, nth_str(TABS_S, t), r - 24u, ci);
        }
        return;
    }
    if (r >= 175u && r < 182u) {
        volatile uint8_t *p = draw_str(dst + 8, "DIAL:NAV SET:EDIT INFO:TAB MENU:EXIT K:", r - 175u, ink);
        draw_hex(p, u->last_cmd & 0xFFFFu, 4, r - 175u, ink);
        return;
    }
    if (r < 38u || r >= 166u) return;
    unsigned t = u->cur_tab, idx = (r - 38u) >> 4, off = (r - 38u) & 15u;
    if (off < 1u || off >= 14u) return;
    unsigned gr = off - 4u;
    if (t < 2u && idx < (t ? 4u : 5u)) {
        unsigned oi = (t ? 5u : 0u) + idx, sel = idx == u->cur_row[t];
        unsigned ri = sel ? inv : ink;
        fill_bytes(dst + 4, PANEL_BYTES - 8u, (uint8_t)ri);
        if (off >= 4u && gr < 7u) {
            glyph_row(dst + 8, sel ? '>' : ' ', gr, ri);
            draw_str(dst + 18, nth_str(LABELS_S, oi), gr, ri);
            draw_str(dst + 150, nth_str(VALS_S, OPT_BASE[oi] + u->opts[oi]), gr, ri);
        }
    } else if (t == TAB_SYS && idx < 4u && off >= 4u && gr < 7u) {
        draw_fmt(dst + 10, nth_str(SYS_FMT, idx), u->sys, SYS_VOFF[idx], gr, ink);
    } else if (t == TAB_DEV && idx < 5u) {
        if (idx == 0u) {
            fill_bytes(dst + 4, PANEL_BYTES - 8u, (uint8_t)inv);
            if (off >= 4u && gr < 7u) draw_str(dst + 10, "> DEVELOP LATEST", gr, inv);
        } else if (off >= 4u && gr < 7u) {
            if (idx == 1u) {
                volatile uint8_t *p = draw_str(dst + 10, "STATE:", gr, ink);
                draw_str(p, nth_str(DEV_STATES, u->dev_state & 3u), gr, ink);
            } else {
                draw_fmt(dst + 10, nth_str(DEV_FMT, idx - 2u), u->sys, DEV_VOFF[idx - 2u], gr, ink);
            }
        }
    }
}
