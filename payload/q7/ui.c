/* Q7 interactive 4-tab menu controller and 4bpp row renderer inside A:/SL/ENGINE.BIN.
 * Executes from Canon's application heap while the permanent 8 KiB resident owns the
 * CtrlSrv controller link, window record, context lock, and capture/shutdown gates.
 * GPLv2. Part of Silver Lantern. */
#include "q7.h"
#include "develop.h"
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
    CMD_CLOCK_TICK = 0x10000006u,
    CMD_SET_IDLE = 0x10000034u
};
enum { THEMED = 0x10000u, VIEW_COLOR = 0x11100u };

/* Indices in main.c's GUI_DESIGN_SPEC palette, doubled into both 4bpp nibbles. */
enum {
    CHARCOAL = 0x00, PANEL = 0x11, SELECTED = 0x22, LINE = 0x33,
    SILVER = 0x44, DIM = 0x55, AMBER = 0x66, AMBER_DIM = 0x77,
    RED = 0x88, GREEN = 0x99, CYAN = 0xAA, AMBER_BG = 0xBB
};
static const char TAB_LABELS[] = "EMULSION\0EXPOSURE\0SYSTEM\0DEVELOP";
static const char OPTION_LABELS[] =
    "FILM STOCK\0FILM GRAIN\0HIGHLIGHTS\0CONTRAST\0KEEP CR2\0"
    "HDR BRACKET\0MULTI-EXPOSURE\0CHROMA NR\0BLEND MODE\0OUTPUT SIZE";
static const char OPTION_HELP[] =
    "COLOR AND TONE OF THE JPEG\0TEXTURE ADDED TO THE JPEG\0"
    "HOW BRIGHT TONES ROLL OFF\0SEPARATION OF LIGHT AND DARK\0"
    "THE RAW ORIGINAL IS PRESERVED\0MERGE A 3-SHOT AEB BRACKET\0"
    "BLEND 2 TO 4 CONSECUTIVE RAWS\0REDUCE COLOR NOISE\0"
    "HOW MULTIPLE RAWS COMBINE\0AUTO: FAST FOR CUBE  FULL FOR STOCKS";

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
static const char DEV_ACTS[] = "DEVELOP LATEST\0VIEW LAST\0DEVELOP LAB";
/* Q8 statuses 0x10D..0x113 as one DEV-tab line each (glyph set: 0-9 A-Z : + - / >). */
static const char Q8_ERRS[] =
    "NO RAW: JPEG ONLY PHOTO\0PHOTO NOT ON CARD\0CR2 HAS NO PREVIEW\0"
    "NO FREE DCF NUMBER\0DCIM COPY FAILED - CARD FULL\0DUPLICATE CR2 NUMBER\0"
    "PREVIEW DISPLAY FAILED\0CHECK SL/LOOK.SL3";
static const char PHASES[] = "\0PREVIEW\0DEVELOP\0EXPORT\0DONE";
static const char SYS_FMT[] =
    "HEAP \10 KB:\4\0"
    "B:\10 V:\10\0"
    "M:\1 W:\1 L:\1\1 H:\1 F:\3 C:\4\0"
    "K:\10 T:\4 D:\4";
static const uint8_t SYS_VOFF[4] = {0, 2, 4, 11};
/* Q7b diagnostic record q7_ui_state.sys[] (q7.h Q7D_*), three words per line in record
 * order: DEV tab lines 4..7 show words 0..11, SYS tab line 4 shows words 12..13. */
static const char DIAG_FMT[] =
    "D:\10 T:\10 R:\10\0"
    "E:\10 P:\10 Q:\10\0"
    "V:\10 K:\10 N:\10\0"
    "G:\10 C:\10 S:\10\0"
    "H:\10 W:\10";

/* Display values computed by q7_prep_draw (module BSS; sys[] is the diagnostic record). */
static uint32_t g_disp[14];
/* Lab paint verification: tracks render_gen and photo rows painted within one draw pass. */
static uint32_t g_paint_gen;
static uint16_t g_paint_rows;
static unsigned g_frame_rows, g_frame_view;
static uint32_t g_frame_request;
/* VIEW: per-luma palette pair and 1/16 mix (lo | hi << 4 | frac << 8) for the live inks. */
static uint16_t g_lut[256];
static const uint16_t BAYER4[4] = {0xA280u, 0x6E4Cu, 0x91B3u, 0x5D7Fu}; /* 4x4, nibble x */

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

/* HDR and multi-exposure always develop at FULL (main.c latest_job), whatever OUTPUT SIZE says. */
static const char *size_label(const q7_ui_state *u) {
    unsigned multi = q7_frames((const uint8_t *)u->opts) > 1u;
    return nth_str("AUTO\0FAST\0FULL", multi ? 2u : (u->diag_flags & Q8_SIZE_MASK) >> 4);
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

static volatile uint8_t *draw_fmt(volatile uint8_t *p, const char *f, const uint32_t *vals,
                                  unsigned vi, unsigned gr, unsigned ink) {
    for (unsigned c; (c = (unsigned char)*f++) != 0;)
        p = c <= 8u ? draw_hex(p, vals[vi++], c, gr, ink) : glyph_row(p, c, gr, ink);
    return p;
}

/* Q8: options live in zeroed resident BSS, so index 0 everywhere meant HILIGHT SOFT and
 * CONTR -2, the flattest rendering (Q7c's physical develop used it). The module sets the
 * neutral preset once per boot; the flag persists in resident BSS across module loads. */
static void q8_defaults(q7_ui_state *u) {
    if (u->diag_flags & Q8_OPTS_SET) return;
    u->opts[2] = 1u; /* HILIGHT STD */
    u->opts[3] = 2u; /* CONTR 0 */
    u->diag_flags |= Q8_OPTS_SET;
}

static void lab_dial(int clockwise) {
    static const uint8_t shift[Q8_LAB_FIELDS] = {0, Q8_LAB_GLITCH_SHIFT, Q8_LAB_SYNC_SHIFT};
    unsigned field = q8_lab.field;
    unsigned count = field == Q8_LAB_STOCK ? Q7_STOCKS + q8_lab.cube_ready : 4u;
    unsigned mask = field == Q8_LAB_STOCK ? Q8_LAB_STOCK_MASK : 3u;
    unsigned selected = q8_lab.selection;
    unsigned value = (selected >> shift[field]) & mask;
    value = clockwise ? (value + 1u == count ? 0u : value + 1u) : (value ? value - 1u : count - 1u);
    q8_lab.selection = (uint8_t)((selected & ~(mask << shift[field])) | (value << shift[field]));
}

int q7_menu_cmd(q7_cmd_arg *a) {
    q7_ui_state *u = a->ui;
    q8_defaults(u);
    unsigned cmd = a->cmd;
    uint32_t pending = a->pending;
    if (cmd == CMD_CLOCK_TICK) return 0;
    if (q7_viewing && cmd == CMD_MENU) {
        q7_viewing = 0;
        u->menu_dirty = 1;
        return 0;
    }
    if (cmd == CMD_JUMP || cmd == CMD_MENU || cmd == CMD_DELETE) {
        u->request = pending + 1u;
        return 0;
    }
    if (u->dev_busy) {
        if (q8_lab.show && !q8_lab.commit) {
            if (cmd == CMD_DIAL_CW || cmd == CMD_DIAL_CCW) lab_dial(cmd == CMD_DIAL_CW);
            else if (cmd == CMD_INFO) {
                unsigned field = q8_lab.field + 1u;
                q8_lab.field = (uint8_t)(field < Q8_LAB_FIELDS ? field : 0u);
                u->menu_dirty = 1;
            } else if (cmd == CMD_SET || cmd == CMD_SET_IDLE) {
#ifdef Q8_MUTANT_ALLOW_UNPAINTED_SET /* negative control only */
                if (!q8_lab.rendering && q8_lab.selection == q8_lab.shown) q8_lab.commit = 1;
#else
                if (!q8_lab.rendering && q8_lab.render_gen != 0u &&
                    q8_lab.painted_gen == q8_lab.render_gen &&
                    q8_lab.selection == q8_lab.shown)
                    q8_lab.commit = 1;
#endif
            }
        }
        if (cmd == CMD_DIAL_CW || cmd == CMD_DIAL_CCW || cmd == CMD_SET ||
            cmd == CMD_SET_IDLE || cmd == CMD_INFO)
            return 0;
        u->request = pending + 1u;
        return 1;
    }
    unsigned t = u->cur_tab;
    if (q7_viewing && (cmd == CMD_DIAL_CW || cmd == CMD_DIAL_CCW || cmd == CMD_SET ||
                       cmd == CMD_SET_IDLE || cmd == CMD_INFO)) {
        q7_viewing = 0;          /* any navigation key returns from VIEW to the DEV tab */
    } else if (cmd == CMD_INFO) {
        u->cur_tab = (uint8_t)((t + 1u) & 3u);
    } else if (cmd == CMD_DIAL_CW || cmd == CMD_DIAL_CCW) {
        unsigned cw = cmd == CMD_DIAL_CW;
        if (t < 2u) {
            unsigned n = t ? 4u : 6u, r = u->cur_row[t];
            u->cur_row[t] = (uint8_t)(cw ? (r + 1u < n ? r + 1u : 0u)
                                         : (r ? r - 1u : n - 1u));
        } else if (t == TAB_DEV && (cw ? u->dev_act < Q8_ACT_LAB : u->dev_act > 0u)) {
            u->dev_act = (uint8_t)(cw ? u->dev_act + 1u : u->dev_act - 1u); /* DEV's 3 lines */
        } else {
            u->dev_act = Q7_ACT_DEVELOP;
            u->cur_tab = (uint8_t)((cw ? t + 1u : t + 3u) & 3u);
        }
    } else if (cmd == CMD_SET || cmd == CMD_SET_IDLE) {
        if (t < 2u) {
            unsigned oi = (t ? 5u : 0u) + u->cur_row[t];
            if (!t && u->cur_row[t] == 5u) {
                unsigned size = u->diag_flags & Q8_SIZE_MASK;
                size = size == Q8_SIZE_FULL ? Q8_SIZE_AUTO : size + Q8_SIZE_FAST;
                u->diag_flags = (uint8_t)((u->diag_flags & ~Q8_SIZE_MASK) | size);
            } else if (oi < 9u && OPT_CNT[oi] > 1u) {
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

/* The live palette entry i passes pass p: opaque enough and near-neutral chroma. */
static int ink_ok(unsigned p, unsigned i) {
    unsigned fl = p < 2u ? 0xEFu : 0x3Fu, mc = (p & 1u) ? 512u : 24u;
    const volatile uint8_t *e = (const volatile uint8_t *)(LIVE_YUV_PALETTE + i * 4u);
    if (e[0] <= fl) return 0;
    int u = (int)e[2] - 0x80, v = (int)e[3] - 0x80;
    return (unsigned)(u < 0 ? -u : u) + (unsigned)(v < 0 ? -v : v) <= mc;
}

static unsigned ink_y(unsigned i) {
    return ((const volatile uint8_t *)(LIVE_YUV_PALETTE + i * 4u))[1];
}

unsigned q7_visible_inks(void) {
    for (unsigned p = 0; p < 4u; ++p) {
        unsigned dark = 0, light = 0, low = 256, high = 0;
        for (unsigned i = 0; i < 16u; ++i) {
            if (!ink_ok(p, i)) continue;
            if (ink_y(i) < low) { low = ink_y(i); dark = i; }
            if (ink_y(i) > high) { high = ink_y(i); light = i; }
        }
        if (low < high) return (light * 0x11u) << 8 | dark * 0x11u;
    }
    return 0;
}

/* VIEW: every distinct-Y neutral ink of the first pass that has two, sorted by Y, then
 * the preview luma 0..255 maps linearly onto [darkest, lightest] between neighbours. */
static void build_lut(unsigned ink) {
    uint8_t li[16], ly[16];
    unsigned n = 0;
    for (unsigned p = 0; p < 4u && n < 2u; ++p) {
        n = 0;
        for (unsigned i = 0; i < 16u; ++i) {
            if (!ink_ok(p, i)) continue;
            unsigned y = ink_y(i), k = n, dup = 0;
            for (unsigned j = 0; j < n; ++j) dup |= ly[j] == y;
            if (dup) continue;
            while (k && ly[k - 1u] > y) { ly[k] = ly[k - 1u]; li[k] = li[k - 1u]; --k; }
            ly[k] = (uint8_t)y; li[k] = (uint8_t)i; ++n;
        }
    }
    if (n < 2u) { /* unreachable when prep found inks; fall back to the two menu inks */
        n = 2; li[0] = (uint8_t)(ink & 15u); li[1] = (uint8_t)((ink >> 8) & 15u); ly[0] = 0; ly[1] = 255;
    }
    for (unsigned l = 0, k = 0; l < 256u; ++l) {
        unsigned t = ly[0] * 255u + l * (unsigned)(ly[n - 1u] - ly[0]);
        while (k + 2u < n && ly[k + 1u] * 255u <= t) ++k;
        unsigned lo = ly[k] * 255u, span = ly[k + 1u] * 255u - lo;
        unsigned frac = ((t - lo) * 16u + span / 2u) / span;
        g_lut[l] = (uint16_t)(li[k] | li[k + 1u] << 4 | frac << 8);
    }
}

unsigned q7_prep_draw(q7_prep_arg *a) {
    g_frame_rows = 0;
    g_frame_view = q7_viewing;
    g_frame_request = a->ui->request;
    if (q8_lab.show) {
        g_paint_gen = q8_lab.render_gen;
        g_paint_rows = 0u;
        return 0x1100u; /* the lab palette: index 0 black, 1 white */
    }
    unsigned ink = q7_visible_inks();
    if (!ink) return 0;
    q7_ui_state *u = a->ui;
    q8_defaults(u);
    if (q7_viewing) {
        if (q8_view_color_visible()) return VIEW_COLOR;
        build_lut(ink);
    } else if (u->cur_tab == TAB_SYS) {
        uintptr_t heap = WORD(APP_HEAP_PTR);
        int ok = !(heap & 3u) && heap >= SL_MM_APP_HEAP_START && heap <= SL_MM_APP_HEAP_END - 0x24u;
        uint32_t hfree = ok ? WORD(heap + 0x20u) : 0u;
        g_disp[0] = hfree; g_disp[1] = hfree >> 10;
        g_disp[2] = a->ctx_fb; g_disp[3] = WORD(SCANOUT);
        g_disp[4] = WORD(GUI_MODE); g_disp[5] = WORD(SHUTTER_STATE);
        g_disp[6] = WORD(LCD_ON); g_disp[7] = WORD(LCD_DISABLED);
        g_disp[8] = WORD(GUI_HALF_HEIGHT); g_disp[9] = a->cap_bits;
        g_disp[10] = a->cmd_count; g_disp[11] = u->last_cmd;
        g_disp[12] = a->tick_count; g_disp[13] = a->draw_count;
    } else if (u->cur_tab == TAB_DEV) {
        g_disp[0] = u->dev_code & 0xFFFFu;
        g_disp[1] = u->dev_prog;
        g_disp[2] = (u->dev_out >> 8) & 0xFFFFu;
        g_disp[3] = u->dev_out & 0xFFu;
        g_disp[4] = u->opts[5] ? 3u : (unsigned)u->opts[6] + 1u;
        g_disp[5] = q8_lab.dir;
        g_disp[6] = q8_lab.out_file;
    }
    return !q7_viewing && q8_theme_visible() ? THEMED : ink;
}

static void present_palette(const q7_paint_arg *a) {
    if (g_frame_rows != PANEL_ROWS || g_frame_view != q7_viewing || q8_lab.show ||
        g_frame_request != a->ui->request) return;
    if (q7_viewing) {
        if (a->ink != VIEW_COLOR && q8_view_palette(1))
            ((q7_ui_state *)a->ui)->menu_dirty = 1;
    } else {
        int changed = q8_view_palette(0);
        if (a->ink != THEMED && q8_theme_begin()) changed = 1;
        if (changed) ((q7_ui_state *)a->ui)->menu_dirty = 1;
    }
}

/* VIEW: q7_thumb at panel rows 2..171, bytes 4..291, each nibble ordered-dithered. */
static void paint_view(volatile uint8_t *dst, unsigned r, unsigned ink) {
    uint8_t bg = (uint8_t)ink, fg = (uint8_t)(ink >> 8);
    if (r == 0 || r == PANEL_ROWS - 1u) {
        fill_bytes(dst, PANEL_BYTES, fg);
        return;
    }
    fill_bytes(dst, PANEL_BYTES, bg);
    dst[0] = fg;
    dst[PANEL_BYTES - 1u] = fg;
    if (r >= 2u && r < 2u + Q7_THUMB_H) {
        unsigned ty = r - 2u, b = BAYER4[ty & 3u];
        if (ink == VIEW_COLOR) {
            for (unsigned tx = 0; tx < Q7_THUMB_W; ++tx) dst[4u + tx] = q8_view_packed[ty][tx];
            return;
        }
        const uint8_t *src = q7_thumb[ty];
        for (unsigned tx = 0; tx < Q7_THUMB_W; ++tx) {
            unsigned e = g_lut[src[tx]], f = e >> 8, x = (tx & 1u) * 8u;
            unsigned hi = (e >> 4) & 15u, lo = e & 15u;
            unsigned p0 = f > ((b >> x) & 15u) ? hi : lo;
            unsigned p1 = f > ((b >> (x + 4u)) & 15u) ? hi : lo;
            dst[4u + tx] = (uint8_t)(p0 << 4 | p1);
        }
    } else if (r >= 175u && r < 182u) {
        unsigned gr = r - 175u;
        uint32_t out = q7_thumb_out;
        volatile uint8_t *p = draw_str(dst + 8, "VIEW S", gr, ink);
        p = draw_hex(p, (out >> 8) & 0xFFFFu, 4, gr, ink);
        p = draw_str(p, "-", gr, ink);
        p = draw_hex(p, out & 0xFFu, 2, gr, ink);
        draw_str(p, "  MENU:BACK", gr, ink);
    }
}

static volatile uint8_t *draw_dec(volatile uint8_t *dst, uint32_t v, unsigned digits,
                                  unsigned row, unsigned ink) {
    char s[11];
    s[digits] = 0;
    for (unsigned i = digits; i-- > 0; v /= 10u) s[i] = (char)('0' + v % 10u);
    return draw_str(dst, s, row, ink);
}

/* Lab: q7_thumb rows are packed palette indices (two screen pixels per byte). */
static void paint_lab(volatile uint8_t *dst, unsigned r, unsigned ink) {
    uint8_t bg = (uint8_t)ink, fg = (uint8_t)(ink >> 8);
    if (r == 0) {
        fill_bytes(dst, PANEL_BYTES, fg);
        return;
    }
    if (r == PANEL_ROWS - 1u) {
        fill_bytes(dst, PANEL_BYTES, fg);
        if (g_paint_gen != 0u && g_paint_gen == q8_lab.render_gen &&
            g_paint_rows == Q7_THUMB_H)
            q8_lab.painted_gen = g_paint_gen;
        g_paint_rows = 0u;
        return;
    }
    fill_bytes(dst, PANEL_BYTES, bg);
    dst[0] = fg;
    dst[PANEL_BYTES - 1u] = fg;
    if (r >= 2u && r < 2u + Q7_THUMB_H) {
        const uint8_t *src = q7_thumb[r - 2u];
        for (unsigned x = 0; x < Q7_THUMB_W; ++x) dst[4u + x] = src[x];
        if (g_paint_gen == q8_lab.render_gen) g_paint_rows++;
    } else if (r >= 175u && r < 182u) {
        unsigned gr = r - 175u, shown = q8_lab.shown;
        unsigned field = q8_lab.field;
        unsigned hi = ((ink & 0xFFu) << 8) | (ink >> 8);
        unsigned stock = shown & Q8_LAB_STOCK_MASK;
        draw_str(dst + 4, stock == Q8_STOCK_CUBE ? "CUBE" : nth_str(VALS_S, stock), gr,
                 field == Q8_LAB_STOCK ? hi : ink);
        draw_str(dst + 54, nth_str("OFF\0BRIDGE\0CROSS\0STUCK", (shown >> Q8_LAB_GLITCH_SHIFT) & 3u), gr,
                 field == Q8_LAB_GLITCH ? hi : ink);
        volatile uint8_t *p = draw_str(dst + 92, "SYNC", gr, field == Q8_LAB_SYNC ? hi : ink);
        draw_dec(p, shown >> Q8_LAB_SYNC_SHIFT, 1, gr, field == Q8_LAB_SYNC ? hi : ink);
        if (q8_lab.selection != shown) draw_str(dst + 123, "--", gr, ink);
        p = draw_dec(dst + 137, q8_lab.dir, 3, gr, ink);
        p = draw_str(p, "-", gr, ink);
        draw_dec(p, q8_lab.file, 4, gr, ink);
        p = draw_str(dst + 206, "MS:", gr, ink);
        p = draw_dec(p, q8_lab.t_first > 99999u ? 99999u : q8_lab.t_first, 5, gr, ink);
        p = draw_str(p, "/", gr, ink);
        draw_dec(p, q8_lab.t_switch > 99999u ? 99999u : q8_lab.t_switch, 5, gr, ink);
    } else if (r >= 183u && r < 190u) {
        draw_str(dst + 4, "INFO:FIELD DIAL:ADJ SET:DEVELOP MENU:EXIT", r - 183u, ink);
        if (q8_lab.latest) draw_str(dst + 250, "NEWEST", r - 183u, ink);
    }
}

static unsigned colors(unsigned bg, unsigned fg) { return bg | (fg << 8); }

static void themed_row(volatile uint8_t *dst, unsigned r, const q7_ui_state *u) {
    fill_bytes(dst, PANEL_BYTES, CHARCOAL);
    unsigned tab = u->cur_tab;
    if (r < 23u) {
        fill_bytes(dst, PANEL_BYTES, PANEL);
        if (r >= 7u && r < 14u) {
            draw_str(dst + 10, "SILVER LANTERN", r - 7u, colors(PANEL, AMBER));
            draw_str(dst + 224, "SETTINGS", r - 7u, colors(PANEL, SILVER));
        }
        if (r == 22u) fill_bytes(dst, PANEL_BYTES, AMBER_DIM);
        return;
    }
    if (r >= 27u && r < 47u) {
        for (unsigned t = 0; t < TAB_COUNT; ++t) {
            unsigned active = t == tab, bg = active ? AMBER_BG : PANEL;
            volatile uint8_t *cell = dst + 6u + t * 72u;
            fill_bytes(cell, 68u, r == 46u && active ? AMBER : bg);
            if (r >= 33u && r < 40u)
                draw_str(cell + 8u, nth_str(TAB_LABELS, t), r - 33u,
                         colors(bg, active ? AMBER : DIM));
        }
        return;
    }
    if (r >= 173u) {
        fill_bytes(dst, PANEL_BYTES, r == 173u ? LINE : PANEL);
        if (r >= 180u && r < 187u)
            draw_str(dst + 10, "DIAL:MOVE   SET:SELECT   INFO:TAB   MENU:EXIT", r - 180u, colors(PANEL, SILVER));
        return;
    }
    if (r < 49u) return;
    unsigned idx = (r - 49u) / 20u, off = (r - 49u) % 20u;
    if (tab < 2u && idx < (tab ? 4u : 6u)) {
        unsigned opt = tab ? idx + 5u : idx == 5u ? 9u : idx;
        unsigned selected = idx == u->cur_row[tab];
        unsigned bg = selected ? SELECTED : PANEL;
        unsigned fg = selected ? AMBER : SILVER;
        fill_bytes(dst + 6, PANEL_BYTES - 12u, bg);
        if (selected) {
            dst[6] = dst[PANEL_BYTES - 7u] = AMBER;
            if (off == 0 || off == 18u) fill_bytes(dst + 6, PANEL_BYTES - 12u, AMBER);
        }
        if (off >= 2u && off < 9u) {
            const char *value;
            if (opt == 9u)
                value = size_label(u);
            else if (!opt && u->opts[0] == Q8_STOCK_CUBE)
                value = "CUBE";
            else
                value = nth_str(VALS_S, OPT_BASE[opt] + u->opts[opt]);
            draw_str(dst + 13, nth_str(OPTION_LABELS, opt), off - 2u, colors(bg, fg));
            draw_str(dst + 220, value, off - 2u, colors(bg, fg));
        } else if (off >= 10u && off < 17u) {
            draw_str(dst + 13, nth_str(OPTION_HELP, opt), off - 10u, colors(bg, DIM));
        }
    } else if (tab == TAB_DEV && idx < 3u) {
        static const char HELP[] =
            "RENDER THE MOST RECENT RAW\0OPEN THE LAST RENDER\0"
            "PREVIEW AND GRADE A PLAYBACK RAW";
        unsigned focus = idx == u->dev_act, bg = focus ? SELECTED : PANEL;
        fill_bytes(dst + 6, PANEL_BYTES - 12u, off == 18u && focus ? AMBER : bg);
        if (off >= 2u && off < 9u)
            draw_str(dst + 13, nth_str(DEV_ACTS, idx), off - 2u, colors(bg, focus ? AMBER : SILVER));
        if (off >= 10u && off < 17u)
            draw_str(dst + 13, nth_str(HELP, idx), off - 10u, colors(bg, DIM));
    } else if (off >= 5u && off < 12u) {
        unsigned gr = off - 5u;
        unsigned ink = colors(CHARCOAL, SILVER);
        if (tab == TAB_SYS) {
            if (idx < 4u) draw_fmt(dst + 12, nth_str(SYS_FMT, idx), g_disp, SYS_VOFF[idx], gr, ink);
            else if (idx < 6u) draw_fmt(dst + 12, nth_str(DIAG_FMT, idx == 4u ? 4u : 3u),
                                        u->sys, idx == 4u ? 12u : 9u, gr, ink);
        } else if (tab == TAB_DEV && idx == 3u) {
            static const char STATUS[] = "READY\0PROCESSING\0SAVED\0DEVELOP FAILED";
            unsigned state = u->dev_state & 3u;
            unsigned color = state == DEV_ERR ? RED : state == DEV_DONE ? GREEN : AMBER;
            volatile uint8_t *p = draw_str(dst + 12, nth_str(STATUS, state), gr, colors(CHARCOAL, color));
            if (state == DEV_BUSY && u->dev_prog) {
                p = draw_str(p, "   ROW ", gr, colors(CHARCOAL, color));
                draw_dec(p, u->dev_prog, 4, gr, colors(CHARCOAL, color));
            } else if (state == DEV_BUSY) {
                draw_str(p, "   READING RAW", gr, colors(CHARCOAL, color));
            }
        } else if (tab == TAB_DEV && idx == 4u) {
            unsigned code = u->dev_code & 0xFFFFu;
            if (code >= Q8_E_NORAW && code <= Q8_E_CUBE)
                draw_str(dst + 12, nth_str(Q8_ERRS, code - Q8_E_NORAW), gr, colors(CHARCOAL, RED));
            else if (code)
                draw_fmt(dst + 12, "ERROR CODE \4", g_disp, 0, gr, colors(CHARCOAL, RED));
            else if (g_disp[6]) {
                volatile uint8_t *p = draw_str(dst + 12, "CANON PLAYBACK  ", gr, ink);
                p = draw_dec(p, g_disp[5], 3, gr, ink);
                p = draw_str(p, "-", gr, ink);
                draw_dec(p, g_disp[6], 4, gr, ink);
            }
        }
    }
}

void q7_paint_row(const q7_paint_arg *a) {
    volatile uint8_t *dst = a->dst;
    unsigned r = a->row, ink = a->ink;
    if (r == PANEL_ROWS) {
        present_palette(a);
        return;
    }
    if (r == g_frame_rows) g_frame_rows++;
    const q7_ui_state *u = a->ui;
    unsigned inv = ((ink & 0xFFu) << 8) | (ink >> 8);
    uint8_t bg = (uint8_t)ink, fg = (uint8_t)(ink >> 8);
    if (q8_lab.show) {
        paint_lab(dst, r, ink);
        return;
    }
    if (q7_viewing) {
        paint_view(dst, r, ink);
        return;
    }
    if (ink == THEMED) {
        themed_row(dst, r, u);
        return;
    }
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
    if (t < 2u && idx < (t ? 4u : 6u)) {
        unsigned oi = (t ? 5u : 0u) + idx, sel = idx == u->cur_row[t];
        unsigned ri = sel ? inv : ink;
        fill_bytes(dst + 4, PANEL_BYTES - 8u, (uint8_t)ri);
        if (off >= 4u && gr < 7u) {
            glyph_row(dst + 8, sel ? '>' : ' ', gr, ri);
            if (!t && idx == 5u) {
                draw_str(dst + 18, "OUTPUT SIZE", gr, ri);
                draw_str(dst + 150, size_label(u), gr, ri);
            } else {
                draw_str(dst + 18, nth_str(LABELS_S, oi), gr, ri);
                unsigned val = u->opts[oi];
                draw_str(dst + 150, oi == 0 && val == Q8_STOCK_CUBE ?
                         "CUBE" : nth_str(VALS_S, OPT_BASE[oi] + val), gr, ri);
            }
        }
    } else if (t == TAB_SYS && idx < 6u && off >= 4u && gr < 7u) {
        if (idx < 4u) draw_fmt(dst + 10, nth_str(SYS_FMT, idx), g_disp, SYS_VOFF[idx], gr, ink);
        else if (idx == 4u) draw_fmt(dst + 10, nth_str(DIAG_FMT, 4u), u->sys, 12u, gr, ink);
        else draw_fmt(dst + 10, nth_str(DIAG_FMT, 3u), u->sys, 9u, gr, ink);
    } else if (t == TAB_DEV) {
        if (idx < 3u) {
            unsigned sel = idx == u->dev_act, ri = sel ? inv : ink;
            fill_bytes(dst + 4, PANEL_BYTES - 8u, (uint8_t)ri);
            if (off >= 4u && gr < 7u) {
                glyph_row(dst + 10, sel ? '>' : ' ', gr, ri);
                draw_str(dst + 22, nth_str(DEV_ACTS, idx), gr, ri);
            }
        } else if (off >= 4u && gr < 7u) {
            unsigned code = u->dev_code & 0xFFFFu;
            if (idx == 3u) {
                volatile uint8_t *p = draw_str(dst + 10, "STATE:", gr, ink);
                p = draw_str(p, nth_str(DEV_STATES, u->dev_state & 3u), gr, ink);
                p = draw_fmt(p, " CODE:\4 ROW:\4 ", g_disp, 0, gr, ink);
                draw_str(p, u->dev_act == Q8_ACT_LAB ? nth_str(PHASES, q8_lab.phase & 7u) : "", gr, ink);
            } else if (idx == 4u && code >= Q8_E_NORAW && code <= Q8_E_CUBE) {
                volatile uint8_t *p = draw_str(dst + 10, nth_str(Q8_ERRS, code - Q8_E_NORAW), gr, ink);
                if ((code <= Q8_E_PHOTO || code == Q8_E_AMBIG) && q8_lab.dir) {
                    p = draw_dec(p + 6, g_disp[5], 3, gr, ink);
                    p = draw_str(p, "-", gr, ink);
                    draw_dec(p, q8_lab.file, 4, gr, ink);
                }
            } else if (idx == 4u && g_disp[6]) {
                volatile uint8_t *p = draw_fmt(dst + 10, "OUT:S\4-\2 DCIM:", g_disp, 2, gr, ink);
                p = draw_dec(p, g_disp[5], 3, gr, ink);
                p = draw_str(p, "-", gr, ink);
                draw_dec(p, g_disp[6], 4, gr, ink);
            } else if (idx == 4u) {
                draw_fmt(dst + 10, "OUT:S\4-\2 FRAMES:\1 KEEP CR2:ON", g_disp, 2, gr, ink);
            } else {
                draw_fmt(dst + 10, nth_str(DIAG_FMT, idx - 5u), u->sys, (idx - 5u) * 3u, gr, ink);
            }
        }
    }
}
