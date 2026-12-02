/* sl_gui_render.c - Deterministic 320x240 bounded renderer for Silver Lantern.
 *
 * Portable C port of simulator/render.py. Bounded rectangle rendering:
 * every pixel write is clipped to the framebuffer bounds.
 * No heap allocation. No external font or image assets.
 */
#include "sl_gui.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

/* ---- Palette ---- */
static const sl_gui_color_t C_CHARCOAL   = {28, 30, 34};
static const sl_gui_color_t C_CHARCOAL_2 = {40, 43, 48};
static const sl_gui_color_t C_CHARCOAL_3 = {54, 58, 64};
static const sl_gui_color_t C_CHARCOAL_4 = {72, 77, 85};
static const sl_gui_color_t C_SILVER     = {214, 216, 220};
static const sl_gui_color_t C_SILVER_DIM = {156, 161, 168};
static const sl_gui_color_t C_AMBER      = {212, 160, 72};
static const sl_gui_color_t C_AMBER_DIM  = {132, 98, 46};
/* static const sl_gui_color_t C_AMBER_BG   = {74, 58, 34}; */
static const sl_gui_color_t C_RED_DIM    = {170, 86, 86};
static const sl_gui_color_t C_GREEN_DIM  = {110, 150, 110};
static const sl_gui_color_t C_CYAN_DIM   = {110, 150, 160};

#define ICON_W 24
#define ICON_H 24

/* ---- 5x7 font, ASCII 32..126 ---- */
static const uint8_t FONT_5X7[95][7] = {
    /* 32 ' ' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    /* 33 '!' */ {0x04,0x04,0x04,0x04,0x04,0x00,0x04},
    /* 34 '"' */ {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00},
    /* 35 '#' */ {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00},
    /* 36 '$' */ {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04},
    /* 37 '%' */ {0x18,0x19,0x02,0x04,0x08,0x13,0x03},
    /* 38 '&' */ {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D},
    /* 39 '\''*/ {0x06,0x04,0x08,0x00,0x00,0x00,0x00},
    /* 40 '(' */ {0x02,0x04,0x08,0x08,0x08,0x04,0x02},
    /* 41 ')' */ {0x08,0x04,0x02,0x02,0x02,0x04,0x08},
    /* 42 '*' */ {0x00,0x04,0x15,0x0E,0x15,0x04,0x00},
    /* 43 '+' */ {0x00,0x04,0x04,0x1F,0x04,0x04,0x00},
    /* 44 ',' */ {0x00,0x00,0x00,0x00,0x06,0x04,0x08},
    /* 45 '-' */ {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
    /* 46 '.' */ {0x00,0x00,0x00,0x00,0x00,0x06,0x06},
    /* 47 '/' */ {0x01,0x01,0x02,0x04,0x08,0x10,0x10},
    /* 48 '0' */ {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
    /* 49 '1' */ {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    /* 50 '2' */ {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
    /* 51 '3' */ {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    /* 52 '4' */ {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
    /* 53 '5' */ {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    /* 54 '6' */ {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
    /* 55 '7' */ {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    /* 56 '8' */ {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    /* 57 '9' */ {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    /* 58 ':' */ {0x00,0x06,0x06,0x00,0x06,0x06,0x00},
    /* 59 ';' */ {0x00,0x06,0x06,0x00,0x06,0x04,0x08},
    /* 60 '<' */ {0x02,0x04,0x08,0x10,0x08,0x04,0x02},
    /* 61 '=' */ {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00},
    /* 62 '>' */ {0x08,0x04,0x02,0x01,0x02,0x04,0x08},
    /* 63 '?' */ {0x0E,0x11,0x01,0x02,0x04,0x00,0x04},
    /* 64 '@' */ {0x0E,0x11,0x01,0x0D,0x15,0x15,0x0E},
    /* 65 'A' */ {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    /* 66 'B' */ {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    /* 67 'C' */ {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    /* 68 'D' */ {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    /* 69 'E' */ {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    /* 70 'F' */ {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    /* 71 'G' */ {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    /* 72 'H' */ {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    /* 73 'I' */ {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    /* 74 'J' */ {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    /* 75 'K' */ {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    /* 76 'L' */ {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    /* 77 'M' */ {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    /* 78 'N' */ {0x11,0x11,0x19,0x15,0x13,0x11,0x11},
    /* 79 'O' */ {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    /* 80 'P' */ {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    /* 81 'Q' */ {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    /* 82 'R' */ {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    /* 83 'S' */ {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    /* 84 'T' */ {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    /* 85 'U' */ {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    /* 86 'V' */ {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    /* 87 'W' */ {0x11,0x11,0x11,0x15,0x15,0x15,0x0A},
    /* 88 'X' */ {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    /* 89 'Y' */ {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    /* 90 'Z' */ {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
    /* 91 '[' */ {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E},
    /* 92 '\\'*/ {0x10,0x10,0x08,0x04,0x02,0x01,0x01},
    /* 93 ']' */ {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E},
    /* 94 '^' */ {0x04,0x0A,0x11,0x00,0x00,0x00,0x00},
    /* 95 '_' */ {0x00,0x00,0x00,0x00,0x00,0x00,0x1F},
    /* 96 '`' */ {0x08,0x04,0x02,0x00,0x00,0x00,0x00},
    /* 97 'a' */ {0x00,0x00,0x0E,0x01,0x0F,0x11,0x0F},
    /* 98 'b' */ {0x10,0x10,0x16,0x19,0x11,0x11,0x1E},
    /* 99 'c' */ {0x00,0x00,0x0E,0x10,0x10,0x11,0x0E},
    /*100 'd' */ {0x01,0x01,0x0D,0x13,0x11,0x11,0x0F},
    /*101 'e' */ {0x00,0x00,0x0E,0x11,0x1F,0x10,0x0E},
    /*102 'f' */ {0x06,0x09,0x08,0x1C,0x08,0x08,0x08},
    /*103 'g' */ {0x00,0x0F,0x11,0x11,0x0F,0x01,0x0E},
    /*104 'h' */ {0x10,0x10,0x16,0x19,0x11,0x11,0x11},
    /*105 'i' */ {0x04,0x00,0x0C,0x04,0x04,0x04,0x0E},
    /*106 'j' */ {0x02,0x00,0x06,0x02,0x02,0x12,0x0C},
    /*107 'k' */ {0x10,0x10,0x12,0x14,0x18,0x14,0x12},
    /*108 'l' */ {0x0C,0x04,0x04,0x04,0x04,0x04,0x0E},
    /*109 'm' */ {0x00,0x00,0x1A,0x15,0x15,0x11,0x11},
    /*110 'n' */ {0x00,0x00,0x16,0x19,0x11,0x11,0x11},
    /*111 'o' */ {0x00,0x00,0x0E,0x11,0x11,0x11,0x0E},
    /*112 'p' */ {0x00,0x00,0x1E,0x11,0x1E,0x10,0x10},
    /*113 'q' */ {0x00,0x00,0x0D,0x13,0x0F,0x01,0x01},
    /*114 'r' */ {0x00,0x00,0x16,0x19,0x10,0x10,0x10},
    /*115 's' */ {0x00,0x00,0x0F,0x10,0x0E,0x01,0x1E},
    /*116 't' */ {0x08,0x08,0x1C,0x08,0x08,0x09,0x06},
    /*117 'u' */ {0x00,0x00,0x11,0x11,0x11,0x13,0x0D},
    /*118 'v' */ {0x00,0x00,0x11,0x11,0x11,0x0A,0x04},
    /*119 'w' */ {0x00,0x00,0x11,0x11,0x15,0x15,0x0A},
    /*120 'x' */ {0x00,0x00,0x11,0x0A,0x04,0x0A,0x11},
    /*121 'y' */ {0x00,0x00,0x11,0x11,0x0F,0x01,0x0E},
    /*122 'z' */ {0x00,0x00,0x1F,0x02,0x04,0x08,0x1F},
    /*123 '{' */ {0x02,0x04,0x04,0x08,0x04,0x04,0x02},
    /*124 '|' */ {0x04,0x04,0x04,0x04,0x04,0x04,0x04},
    /*125 '}' */ {0x08,0x04,0x04,0x02,0x04,0x04,0x08},
    /*126 '~' */ {0x00,0x08,0x15,0x02,0x00,0x00,0x00},
};

/* ---- Icons 24x24, 24-bit rows MSB left ---- */
static const uint32_t ICON_EMULSION[24] = {
    0x000000,0x000000,0x3FFFF0,0x240090,0x240090,0x27FF90,0x240090,0x240090,
    0x240090,0x240090,0x27FF90,0x240090,0x240090,0x240090,0x240090,0x27FF90,
    0x240090,0x240090,0x3FFFF0,0x000000,0x000000,0x000000,0x000000,0x000000
};
static const uint32_t ICON_FUSION[24] = {
    0x000000,0x000000,0x03FFC0,0x020040,0x020040,0x0FFF20,0x080120,0x080120,
    0x3FFCA0,0x2004C0,0x200400,0x200400,0x200400,0x200400,0x200400,0x3FFC00,
    0x000000,0x000000,0x000000,0x000000,0x000000,0x000000,0x000000,0x000000
};
static const uint32_t ICON_EXPOSURE[24] = {
    0x000000,0x003000,0x01FE00,0x07FF80,0x0FCFC0,0x1F03E0,0x3E01F0,0x3C30F0,
    0x787878,0x70FC38,0x70FC38,0x707838,0x783078,0x3C00F0,0x3E01F0,0x1F03E0,
    0x0FCFC0,0x07FF80,0x01FE00,0x003000,0x000000,0x000000,0x000000,0x000000
};
static const uint32_t ICON_LOW_LIGHT[24] = {
    0x000000,0x000E00,0x003C00,0x00F000,0x03E100,0x07C380,0x078100,0x0F8000,
    0x0F8020,0x0F8070,0x0F8020,0x0F8000,0x078000,0x07C020,0x03E070,0x00F020,
    0x003C00,0x000E00,0x000000,0x100000,0x380000,0x100000,0x000000,0x000000
};
static const uint32_t ICON_DEVELOP[24] = {
    0x000000,0x000000,0x0C0030,0x0C0030,0x3FFFFC,0x0C0030,0x0C0030,0x000000,
    0x0C1830,0x0C1830,0x3FFFFC,0x0C1830,0x0C1830,0x000000,0x0C0030,0x0C0030,
    0x3FFFFC,0x0C00F0,0x0C00F0,0x000000,0x000000,0x000000,0x000000,0x000000
};
static const uint32_t ICON_SYSTEM[24] = {
    0x000000,0x007800,0x007800,0x03FF00,0x03FF00,0x0F03C0,0x1C00E0,0x387870,
    0x38FC70,0xFE79FC,0xFE01FC,0xFE01FC,0xFE79FC,0x38FC70,0x387870,0x1C00E0,
    0x0F03C0,0x03FF00,0x03FF00,0x007800,0x007800,0x000000,0x000000,0x000000
};

static const uint32_t *icon_for_tile(const char *id) {
    if (!id) return NULL;
    if (strcmp(id, "emulsion") == 0) return ICON_EMULSION;
    if (strcmp(id, "fusion") == 0) return ICON_FUSION;
    if (strcmp(id, "exposure") == 0) return ICON_EXPOSURE;
    if (strcmp(id, "low_light") == 0) return ICON_LOW_LIGHT;
    if (strcmp(id, "develop") == 0) return ICON_DEVELOP;
    if (strcmp(id, "system") == 0) return ICON_SYSTEM;
    return NULL;
}


/* ---- bounded drawing primitives (backend callbacks, no framebuffer required) ---- */
static void be_fill_rect(const sl_gui_backend_t *be, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    if (!be || !be->fill_rect) return;
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (x1 < 0 || y1 < 0 || x0 >= SL_GUI_WIDTH || y0 >= SL_GUI_HEIGHT) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= SL_GUI_WIDTH) x1 = SL_GUI_WIDTH - 1;
    if (y1 >= SL_GUI_HEIGHT) y1 = SL_GUI_HEIGHT - 1;
    be->fill_rect(be->ctx, x0, y0, x1, y1, c);
}

static inline void be_put_px(const sl_gui_backend_t *be, int x, int y, sl_gui_color_t c) {
    if ((unsigned)x >= (unsigned)SL_GUI_WIDTH || (unsigned)y >= (unsigned)SL_GUI_HEIGHT) return;
    if (be && be->fill_rect) be->fill_rect(be->ctx, x, y, x, y, c);
}

static void be_hline(const sl_gui_backend_t *be, int x0, int x1, int y, sl_gui_color_t c) {
    be_fill_rect(be, x0, y, x1, y, c);
}

static void be_vline(const sl_gui_backend_t *be, int x, int y0, int y1, sl_gui_color_t c) {
    be_fill_rect(be, x, y0, x, y1, c);
}

static void be_rect_outline(const sl_gui_backend_t *be, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    be_hline(be, x0, x1, y0, c);
    be_hline(be, x0, x1, y1, c);
    be_vline(be, x0, y0, y1, c);
    be_vline(be, x1, y0, y1, c);
}

/* Bresenham line - matches PIL's inclusive line drawing reasonably */
static void be_draw_line(const sl_gui_backend_t *be, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        be_put_px(be, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        {
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
}

/* Filled ellipse matching PIL's ellipse([x0,y0,x1,y1]) semantics */
#if defined(__GNUC__)
__attribute__((unused))
#endif
static void be_fill_ellipse(const sl_gui_backend_t *be, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    double rx, ry, cx, cy;
    int y;
    if (x0 > x1) { int t=x0; x0=x1; x1=t; }
    if (y0 > y1) { int t=y0; y0=y1; y1=t; }
    rx = (x1 - x0) / 2.0;
    ry = (y1 - y0) / 2.0;
    cx = (x0 + x1) / 2.0;
    cy = (y0 + y1) / 2.0;
    if (rx <= 0.0 || ry <= 0.0) { be_fill_rect(be, x0, y0, x1, y1, c); return; }
    for (y = y0; y <= y1; y++) {
        double dy = (y - cy) / ry;
        double d = 1.0 - dy * dy;
        int xa, xb;
        if (d < 0.0) continue;
        {
            double dx = rx * sqrt(d);
            xa = (int)floor(cx - dx + 1e-9);
            xb = (int)ceil(cx + dx - 1e-9);
            if (xa < x0) xa = x0;
            if (xb > x1) xb = x1;
            if (xa <= xb) be_hline(be, xa, xb, y, c);
        }
    }
}

static void be_blit_span(const sl_gui_backend_t *be, int x, int y, const uint8_t *rgb888, int length) {
    int skip;
    if (!be || !rgb888 || length <= 0) return;
    if (y < 0 || y >= SL_GUI_HEIGHT) return;
    if (x >= SL_GUI_WIDTH || x + length <= 0) return;
    skip = 0;
    if (x < 0) { skip = -x; x = 0; length -= skip; }
    if (x + length > SL_GUI_WIDTH) length = SL_GUI_WIDTH - x;
    if (length <= 0) return;
    if (be->blit_span) {
        be->blit_span(be->ctx, x, y, rgb888 + skip * 3, length);
    } else {
        /* Fallback: emit as 1x1 rects (always correct, slower). */
        int i;
        for (i = 0; i < length; i++) {
            const uint8_t *p = rgb888 + (skip + i) * 3;
            sl_gui_color_t c = {p[0], p[1], p[2]};
            be->fill_rect(be->ctx, x + i, y, x + i, y, c);
        }
    }
}

static const uint8_t *glyph_for(char ch) {
    unsigned int c = (unsigned char)ch;
    if (c < 32 || c > 126) return FONT_5X7['?' - 32];
    return FONT_5X7[c - 32];
}

void sl_gui_render_r78_panel_row(int y, uint8_t row[SL_GUI_R78_PANEL_WIDTH],
                                 uint8_t background, uint8_t foreground) {
    const char *text;
    int font_row, scale = 1, x = 8;
    for (int i = 0; i < SL_GUI_R78_PANEL_WIDTH; ++i) row[i] = background;

    if (y == 0 || y == SL_GUI_R78_PANEL_HEIGHT - 1) {
        for (int i = 0; i < SL_GUI_R78_PANEL_WIDTH; ++i) row[i] = foreground;
        return;
    }
    row[0] = row[SL_GUI_R78_PANEL_WIDTH - 1] = foreground;
    if (y >= 5 && y < 19) {
        text = "Silver Lantern";
        font_row = (y - 5) / 2;
        scale = 2;
    } else if (y >= 23 && y < 30) {
        text = "Stock photography";
        font_row = y - 23;
    } else if (y >= 35 && y < 42) {
        text = "JUMP   Close";
        font_row = y - 35;
    } else {
        return;
    }
    for (; *text; ++text, x += 6 * scale) {
        unsigned bits = glyph_for(*text)[font_row];
        for (int col = 0; col < 5; ++col) {
            if (bits & (16u >> col)) {
                for (int i = 0; i < scale; ++i) row[x + col * scale + i] = foreground;
            }
        }
    }
}

static int text_width_px(const char *text, int scale, int spacing) {
    int n = 0;
    if (!text) return 0;
    while (text[n]) n++;
    if (n == 0) return 0;
    return n * (5 * scale + spacing * scale) - spacing * scale;
}

static int draw_text(const sl_gui_backend_t *be, int x, int y, const char *text,
                     sl_gui_color_t color, int scale, int spacing) {
    int advance = (5 + spacing) * scale;
    int cx = x;
    const char *p;
    if (!text) return x;
    for (p = text; *p; p++) {
        const uint8_t *g = glyph_for(*p);
        int row, col;
        for (row = 0; row < 7; row++) {
            uint8_t bits = g[row];
            for (col = 0; col < 5; col++) {
                if (bits & (1 << (4 - col))) {
                    be_fill_rect(be, cx + col * scale, y + row * scale,
                                 cx + col * scale + scale - 1, y + row * scale + scale - 1, color);
                }
            }
        }
        cx += advance;
    }
    return cx;
}

static void draw_icon(const sl_gui_backend_t *be, int x, int y, const uint32_t *rows24, sl_gui_color_t color) {
    int row, col;
    if (!rows24) return;
    for (row = 0; row < ICON_H; row++) {
        uint32_t bits = rows24[row];
        for (col = 0; col < ICON_W; col++) {
            if (bits & (1u << (ICON_W - 1 - col))) be_put_px(be, x + col, y + row, color);
        }
    }
}

/* ---- text helpers ---- */
static void clamp_text(const char *in, int max_px, int scale, int spacing, char *out, size_t out_sz) {
    int len, i;
    if (!out || out_sz == 0) return;
    if (!in) { out[0] = '\0'; return; }
    if (text_width_px(in, scale, spacing) <= max_px) {
        if (out != in) snprintf(out, out_sz, "%s", in);
        return;
    }
    out[0] = '\0';
    len = (int)strlen(in);
    for (i = len; i >= 0; i--) {
        char tmp[96];
        int n = i;
        if (n > (int)sizeof(tmp) - 4) n = (int)sizeof(tmp) - 4;
        memcpy(tmp, in, (size_t)n);
        tmp[n] = '.'; tmp[n+1] = '.'; tmp[n+2] = '.'; tmp[n+3] = '\0';
        if (text_width_px(tmp, scale, spacing) <= max_px) {
            snprintf(out, out_sz, "%s", tmp);
            return;
        }
    }
    snprintf(out, out_sz, "...");
}

/* wrap_text: returns number of lines, writes into lines[][line_cap] */
#define WRAP_MAX_LINES 8
#define WRAP_LINE_CAP  64
static int wrap_text_lines(const char *text, int max_px, int scale, int spacing,
                           char lines[WRAP_MAX_LINES][WRAP_LINE_CAP]) {
    char buf[256];
    int nlines = 0;
    int i = 0;
    if (!text || !text[0]) { lines[0][0]=0; return 1; }
    snprintf(buf, sizeof(buf), "%s", text);
    for (i = 0; buf[i]; i++) if (buf[i] == '\n' || buf[i] == '\r' || buf[i] == '\t') buf[i] = ' ';
    lines[0][0] = '\0';
    i = 0;
    while (buf[i] && nlines < WRAP_MAX_LINES) {
        char word[64];
        int wlen = 0;
        char trial[WRAP_LINE_CAP * 2];
        while (buf[i] == ' ') i++;
        if (!buf[i]) break;
        while (buf[i] && buf[i] != ' ' && wlen < (int)sizeof(word) - 1) word[wlen++] = buf[i++];
        word[wlen] = '\0';
        if (lines[nlines][0] == '\0') snprintf(trial, sizeof(trial), "%s", word);
        else snprintf(trial, sizeof(trial), "%s %s", lines[nlines], word);
        if (text_width_px(trial, scale, spacing) <= max_px) {
            snprintf(lines[nlines], WRAP_LINE_CAP, "%.63s", trial);
        } else {
            if (lines[nlines][0] != '\0') {
                nlines++;
                if (nlines >= WRAP_MAX_LINES) break;
                lines[nlines][0] = '\0';
            }
            if (text_width_px(word, scale, spacing) > max_px) {
                clamp_text(word, max_px, scale, spacing, lines[nlines], WRAP_LINE_CAP);
                nlines++;
                if (nlines < WRAP_MAX_LINES) lines[nlines][0] = '\0';
            } else {
                snprintf(lines[nlines], WRAP_LINE_CAP, "%s", word);
            }
        }
    }
    if (nlines < WRAP_MAX_LINES && lines[nlines][0] != '\0') nlines++;
    if (nlines == 0) { lines[0][0]=0; nlines = 1; }
    return nlines;
}


/* ---- layout helpers ---- */
static int streq(const char *a, const char *b) { return a && b && strcmp(a,b)==0; }

static void to_upper_buf(const char *in, char *out, size_t out_sz) {
    size_t i;
    if (!out || out_sz == 0) return;
    if (!in) { out[0]='\0'; return; }
    for (i = 0; in[i] && i + 1 < out_sz; i++) {
        char c = in[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        out[i] = c;
    }
    out[i] = '\0';
}

static void draw_badge(const sl_gui_backend_t *be, int x, int y, const char *text, sl_gui_color_t color) {
    int tw = text_width_px(text, 1, 1);
    be_rect_outline(be, x - 2, y - 2, x + tw + 2, y + 9, color);
    draw_text(be, x, y, text, color, 1, 1);
}

static const char *footer_hint(const sl_gui_app_t *app) {
    const sl_gui_item_t *item;
    if (app->screen == SL_GUI_SCREEN_HOME) return "SET:Open  UP/DOWN:Move";
    if (app->screen == SL_GUI_SCREEN_TILE) return "SET:Help  BACK:Home";
    if (app->screen == SL_GUI_SCREEN_DETAIL) {
        item = sl_gui_get_detail_item(app);
        if (item && !sl_gui_item_is_available(app, item)) return "BACK:Return  Unavailable";
        if (item && item->kind == SL_GUI_ITEM_INFO) return "BACK:Return";
        if (item && item->kind == SL_GUI_ITEM_ACTION) return "SET:Run  BACK:Return";
        return "UP/DN:Adj  SET:Cycle  BACK";
    }
    return app->status;
}

static void draw_header(const sl_gui_backend_t *be, const sl_gui_app_t *app) {
    char label[64];
    int tw;
    be_fill_rect(be, 0, 0, SL_GUI_WIDTH - 1, 28, C_CHARCOAL_2);
    be_hline(be, 0, SL_GUI_WIDTH - 1, 28, C_AMBER_DIM);
    draw_text(be, 8, 7, "SILVER LANTERN", C_AMBER, 2, 1);
    snprintf(label, sizeof(label), "HOME");
    if (app->screen == SL_GUI_SCREEN_TILE) {
        const sl_gui_tile_screen_t *sc = sl_gui_get_active_screen(app);
        to_upper_buf(sc ? sc->title : "HOME", label, sizeof(label));
    } else if (app->screen == SL_GUI_SCREEN_DETAIL) {
        snprintf(label, sizeof(label), "DETAIL");
    }
    tw = text_width_px(label, 1, 1);
    draw_text(be, SL_GUI_WIDTH - 8 - tw, 11, label, C_SILVER_DIM, 1, 1);
}

static void draw_footer(const sl_gui_backend_t *be, const sl_gui_app_t *app) {
    int y0 = SL_GUI_HEIGHT - 30;
    int focused = sl_gui_is_live_view_focused(app);
    int lv_supported = app->live_view.supported;
    sl_gui_color_t box_fill = focused ? C_CHARCOAL_3 : C_CHARCOAL_2;
    sl_gui_color_t box_outline = focused ? C_AMBER : (lv_supported ? C_AMBER_DIM : C_CHARCOAL_4);
    sl_gui_color_t text_color = (focused || lv_supported) ? C_AMBER : C_SILVER_DIM;
    const char *msg = lv_supported ? "Live View" : "LV unavailable";
    char hint_buf[128];
    const char *hint;
    int left_boundary, max_status_px, tw;

    be_hline(be, 0, SL_GUI_WIDTH - 1, y0, C_CHARCOAL_3);
    be_fill_rect(be, 0, y0 + 1, SL_GUI_WIDTH - 1, SL_GUI_HEIGHT - 1, C_CHARCOAL_2);

    be_fill_rect(be, 6, y0 + 5, 24, y0 + 25, box_fill);
    be_rect_outline(be, 6, y0 + 5, 24, y0 + 25, box_outline);
    if (focused) be_rect_outline(be, 5, y0 + 4, 25, y0 + 26, C_AMBER);
    draw_text(be, 10, y0 + 11, "LV", text_color, 1, 1);
    draw_text(be, 28, y0 + 11, msg, text_color, 1, 1);

    hint = footer_hint(app);
    left_boundary = 28 + text_width_px(msg, 1, 1) + 8;
    max_status_px = SL_GUI_WIDTH - 8 - left_boundary;
    if (max_status_px < 40) max_status_px = 40;
    clamp_text(hint, max_status_px, 1, 1, hint_buf, sizeof(hint_buf));
    tw = text_width_px(hint_buf, 1, 1);
    draw_text(be, SL_GUI_WIDTH - 8 - tw, y0 + 11, hint_buf, C_SILVER_DIM, 1, 1);
}

static void draw_home(const sl_gui_backend_t *be, const sl_gui_app_t *app) {
    int margin_x = 8, margin_y = 34, gap = 6, cols = 2;
    int tile_w = (SL_GUI_WIDTH - margin_x * 2 - gap) / cols;
    int tile_h = 52;
    int i;
    for (i = 0; i < app->tile_count; i++) {
        int row = i / cols;
        int col = i % cols;
        int x0 = margin_x + col * (tile_w + gap);
        int y0 = margin_y + row * (tile_h + gap);
        int x1 = x0 + tile_w - 1;
        int y1 = y0 + tile_h - 1;
        int selected = (i == app->home_index) && !sl_gui_is_live_view_focused(app);
        sl_gui_color_t fill = selected ? C_CHARCOAL_3 : C_CHARCOAL_2;
        sl_gui_color_t outline = selected ? C_AMBER : C_CHARCOAL_3;
        const uint32_t *icon = icon_for_tile(app->tiles[i].id);
        int icon_x = x0 + 6;
        int icon_y = y0 + 6;
        sl_gui_color_t icon_color = selected ? C_AMBER : C_SILVER_DIM;
        int text_x = icon_x + ICON_W + 6;
        sl_gui_color_t label_color = selected ? C_AMBER : C_SILVER;
        char label[32], desc[64];
        to_upper_buf(app->tiles[i].label, label, sizeof(label));
        be_fill_rect(be, x0, y0, x1, y1, fill);
        be_rect_outline(be, x0, y0, x1, y1, outline);
        if (selected) be_rect_outline(be, x0 - 1, y0 - 1, x1 + 1, y1 + 1, C_AMBER_DIM);
        if (icon) draw_icon(be, icon_x, icon_y, icon, icon_color);
        draw_text(be, text_x, y0 + 7, label, label_color, 1, 1);
        clamp_text(app->tiles[i].description, x1 - text_x - 4, 1, 1, desc, sizeof(desc));
        draw_text(be, text_x, y0 + 19, desc, C_SILVER_DIM, 1, 1);
        if (streq(app->tiles[i].id, "fusion") && !app->capabilities[SL_GUI_CAP_FUSION]) {
            draw_badge(be, text_x, y0 + 32, "GATED", C_RED_DIM);
        } else {
            draw_badge(be, text_x, y0 + 32, "HOST", C_CYAN_DIM);
        }
        if (selected) draw_text(be, x1 - 10, y0 + 6, ">", C_AMBER, 1, 1);
    }
}


static void draw_tile_screen(const sl_gui_backend_t *be, const sl_gui_app_t *app) {
    const sl_gui_tile_screen_t *sc = sl_gui_get_active_screen(app);
    const sl_gui_tile_t *tile = (app->active_tile >= 0 && app->active_tile < app->tile_count) ? &app->tiles[app->active_tile] : NULL;
    int y = 58, row_h = 28, i;
    int visible_start, visible_end;
    char buf[160];
    if (!sc) { draw_text(be, 12, 40, "No screen", C_RED_DIM, 1, 1); return; }

    to_upper_buf(sc->title, buf, sizeof(buf));
    draw_text(be, 10, 34, buf, C_SILVER, 1, 1);
    if (tile) {
        clamp_text(tile->description, SL_GUI_WIDTH - 20, 1, 1, buf, sizeof(buf));
        draw_text(be, 10, 44, buf, C_SILVER_DIM, 1, 1);
    }
    be_hline(be, 10, SL_GUI_WIDTH - 10, 54, C_CHARCOAL_3);

    /* clamp scroll/selected (mirror model clamp) */
    {
        int max_visible = SL_GUI_VISIBLE_SETTINGS;
        int sel = sc->selected;
        int scr = sc->scroll;
        if (sc->item_count <= 0) { sel = 0; scr = 0; }
        else {
            if (sel < 0) sel = 0;
            if (sel >= sc->item_count) sel = sc->item_count - 1;
            if (sel < scr) scr = sel;
            if (sel >= scr + max_visible) scr = sel - max_visible + 1;
            { int ms = sc->item_count - max_visible; if (ms < 0) ms = 0; if (scr < 0) scr = 0; if (scr > ms) scr = ms; }
        }
        visible_start = scr;
        ((sl_gui_tile_screen_t*)sc)->scroll = scr;
        ((sl_gui_tile_screen_t*)sc)->selected = sel;
    }
    visible_end = visible_start + SL_GUI_VISIBLE_SETTINGS;
    if (visible_end > sc->item_count) visible_end = sc->item_count;

    for (i = visible_start; i < visible_end; i++) {
        const sl_gui_item_t *item = &sc->items[i];
        int selected = (i == sc->selected);
        int available = sl_gui_item_is_available(app, item);
        int x0 = 8, y0r = y, x1r = SL_GUI_WIDTH - 9, y1r = y + row_h - 2;
        sl_gui_color_t fill = selected ? C_CHARCOAL_3 : C_CHARCOAL_2;
        sl_gui_color_t outline = selected ? C_AMBER : C_CHARCOAL_3;
        sl_gui_color_t label_color = selected ? C_AMBER : (available ? C_SILVER : C_SILVER_DIM);
        sl_gui_color_t value_color = (selected && available) ? C_AMBER : (available ? C_SILVER_DIM : C_RED_DIM);
        char label[128], val[64], note[128], vbuf[64];
        int vw;
        const char *note_src;

        be_fill_rect(be, x0, y0r, x1r, y1r, fill);
        be_rect_outline(be, x0, y0r, x1r, y1r, outline);
        if (selected) be_rect_outline(be, x0 - 1, y0r - 1, x1r + 1, y1r + 1, C_AMBER_DIM);

        snprintf(label, sizeof(label), "%s %s", selected ? ">" : " ", item->label);
        clamp_text(label, 168, 1, 1, buf, sizeof(buf));
        draw_text(be, x0 + 4, y0r + 4, buf, label_color, 1, 1);

        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        clamp_text(vbuf, 108, 1, 1, val, sizeof(val));
        vw = text_width_px(val, 1, 1);
        draw_text(be, x1r - 6 - vw, y0r + 4, val, value_color, 1, 1);

        note_src = !available ? sl_gui_item_unavailable_reason(app, item) : item->description;
        clamp_text(note_src ? note_src : "", SL_GUI_WIDTH - 36, 1, 1, note, sizeof(note));
        draw_text(be, x0 + 14, y0r + 15, note, !available ? C_RED_DIM : C_SILVER_DIM, 1, 1);
        y += row_h;
    }

    if (sc->scroll > 0) draw_text(be, SL_GUI_WIDTH - 18, 56, "^", C_AMBER, 1, 1);
    if (sc->scroll + SL_GUI_VISIBLE_SETTINGS < sc->item_count)
        draw_text(be, SL_GUI_WIDTH - 18, 58 + SL_GUI_VISIBLE_SETTINGS * row_h - 12, "v", C_AMBER, 1, 1);
}

/* ---- diagrams ---- */
static int has_diagram_key(const char *key) {
    return streq(key,"grain")||streq(key,"halation")||streq(key,"bloom")||streq(key,"multi_frame")||
           streq(key,"zebra")||streq(key,"ev_comp")||streq(key,"tone_curve")||streq(key,"alignment")||
           streq(key,"super_resolution");
}
static int diagram_h_for(const char *key) {
    if (streq(key,"grain")) return 30;
    if (streq(key,"halation")) return 27;
    if (streq(key,"bloom")) return 27;
    if (streq(key,"multi_frame")) return 30;
    if (streq(key,"zebra")) return 27;
    if (streq(key,"ev_comp")) return 30;
    if (streq(key,"tone_curve")) return 33;
    if (streq(key,"alignment")) return 23;
    if (streq(key,"super_resolution")) return 27;
    return 30;
}

/* PRNG matching Python: seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF */
static unsigned int lcg_next(unsigned int *seed) {
    *seed = (*seed * 1103515245u + 12345u) & 0x7FFFFFFFu;
    return *seed;
}

static void diagram_grain(const sl_gui_backend_t *be, int x, int y) {
    static const char *labels[3] = {"Off","Low","High"};
    static const int density[3] = {0,5,14};
    int i;
    draw_text(be, x, y, "DIAGRAM: Film Grain", C_AMBER_DIM, 1, 1);
    y += 10;
    for (i = 0; i < 3; i++) {
        int bx = x + i * 52;
        unsigned int seed = 1234u + (unsigned int)i * 777u;
        int n;
        be_rect_outline(be, bx, y, bx + 40, y + 24, C_SILVER_DIM);
        draw_text(be, bx + 2, y + 27, labels[i], C_SILVER_DIM, 1, 1);
        for (n = 0; n < density[i]; n++) {
            int dx = 2 + (int)(lcg_next(&seed) % 36u);
            int dy = 2 + (int)(lcg_next(&seed) % 20u);
            be_put_px(be, bx + dx, y + dy, i > 0 ? C_SILVER : C_SILVER_DIM);
        }
    }
}

static void diagram_halation(const sl_gui_backend_t *be, int x, int y) {
    int i;
    sl_gui_color_t dark = {20,20,22};
    sl_gui_color_t bright = {230,230,220};
    draw_text(be, x, y, "DIAGRAM: Halation", C_AMBER_DIM, 1, 1);
    y += 10;
    be_fill_rect(be, x, y, x + 60, y + 24, dark);
    be_rect_outline(be, x, y, x + 60, y + 24, C_SILVER_DIM);
    be_fill_rect(be, x + 30, y + 2, x + 58, y + 22, bright);
    for (i = 0; i < 3; i++) {
        sl_gui_color_t c = {(uint8_t)(160 - i*30), (uint8_t)(50 - i*10), (uint8_t)(50 - i*10)};
        be_vline(be, x + 29 - i, y + 2, y + 22, c);
    }
    draw_text(be, x + 64, y + 2, "Bright edge", C_SILVER_DIM, 1, 1);
    draw_text(be, x + 64, y + 12, "Red glow", C_RED_DIM, 1, 1);
}

static void diagram_bloom(const sl_gui_backend_t *be, int x, int y) {
static const uint8_t BLOOM_BOX[4575] = {
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,156,161,168,156,161,168,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,156,161,168,156,161,168,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,156,161,168,
156,161,168,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
156,161,168,156,161,168,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,156,161,168,156,161,168,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,156,161,168,156,161,168,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,230,230,230,230,230,230,230,230,230,
230,230,230,230,230,230,230,230,230,230,230,230,
230,230,230,230,230,230,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,156,161,168,
156,161,168,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,230,230,230,
230,230,230,230,230,230,215,215,215,200,200,200,
200,200,200,200,200,200,200,200,200,200,200,200,
200,200,200,200,200,200,215,215,215,230,230,230,
230,230,230,230,230,230,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
156,161,168,156,161,168,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,230,230,230,
230,230,230,200,200,200,200,200,200,200,200,200,
170,170,170,170,170,170,170,170,170,170,170,170,
170,170,170,170,170,170,170,170,170,200,200,200,
200,200,200,200,200,200,230,230,230,230,230,230,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,156,161,168,156,161,168,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,230,230,230,
215,215,215,200,200,200,200,200,200,170,170,170,
170,170,170,155,155,155,140,140,140,140,140,140,
140,140,140,140,140,140,140,140,140,155,155,155,
170,170,170,170,170,170,200,200,200,200,200,200,
215,215,215,230,230,230,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,156,161,168,156,161,168,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,230,230,230,
215,215,215,200,200,200,185,185,185,170,170,170,
170,170,170,155,155,155,140,140,140,125,125,125,
110,110,110,110,110,110,110,110,110,125,125,125,
140,140,140,155,155,155,170,170,170,170,170,170,
185,185,185,200,200,200,215,215,215,230,230,230,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,156,161,168,
156,161,168,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
230,230,230,215,215,215,200,200,200,185,185,185,
170,170,170,155,155,155,140,140,140,125,125,125,
110,110,110,95,95,95,95,95,95,95,95,95,
110,110,110,125,125,125,140,140,140,155,155,155,
170,170,170,185,185,185,200,200,200,215,215,215,
230,230,230,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
156,161,168,156,161,168,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,230,230,230,215,215,215,200,200,200,
185,185,185,170,170,170,170,170,170,155,155,155,
140,140,140,125,125,125,110,110,110,110,110,110,
110,110,110,125,125,125,140,140,140,155,155,155,
170,170,170,170,170,170,185,185,185,200,200,200,
215,215,215,230,230,230,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,156,161,168,156,161,168,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,230,230,230,
215,215,215,200,200,200,200,200,200,170,170,170,
170,170,170,155,155,155,140,140,140,140,140,140,
140,140,140,140,140,140,140,140,140,155,155,155,
170,170,170,170,170,170,200,200,200,200,200,200,
215,215,215,230,230,230,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,156,161,168,156,161,168,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,230,230,230,230,230,230,200,200,200,
200,200,200,200,200,200,170,170,170,170,170,170,
170,170,170,170,170,170,170,170,170,170,170,170,
170,170,170,200,200,200,200,200,200,200,200,200,
230,230,230,230,230,230,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,156,161,168,
156,161,168,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,230,230,230,
230,230,230,230,230,230,215,215,215,200,200,200,
200,200,200,200,200,200,200,200,200,200,200,200,
200,200,200,200,200,200,215,215,215,230,230,230,
230,230,230,230,230,230,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
156,161,168,156,161,168,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,230,230,230,
230,230,230,230,230,230,230,230,230,230,230,230,
230,230,230,230,230,230,230,230,230,230,230,230,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,156,161,168,156,161,168,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,156,161,168,156,161,168,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,156,161,168,
156,161,168,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
156,161,168,156,161,168,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,156,161,168,156,161,168,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,156,161,168,156,161,168,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,20,20,22,
20,20,22,20,20,22,20,20,22,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,156,161,168,156,161,168,156,161,168,
156,161,168,
};
    int by;
    draw_text(be, x, y, "DIAGRAM: Highlight Bloom", C_AMBER_DIM, 1, 1);
    y += 10;
    for (by = 0; by < 25; by++) {
        be_blit_span(be, x, y + by, &BLOOM_BOX[by * 61 * 3], 61);
    }
    draw_text(be, x + 64, y + 2, "Soft spread", C_SILVER_DIM, 1, 1);
    draw_text(be, x + 64, y + 12, "around highlights", C_SILVER_DIM, 1, 1);
}

static void diagram_multi_frame(const sl_gui_backend_t *be, int x, int y) {
    int i;
    draw_text(be, x, y, "DIAGRAM: Multi-Frame Merge", C_AMBER_DIM, 1, 1);
    y += 10;
    for (i = 0; i < 3; i++) {
        int bx = x + i * 18;
        unsigned int seed = 42u + (unsigned int)i * 31u;
        int n, count = 18 - i * 5;
        be_rect_outline(be, bx, y, bx + 14, y + 20, C_SILVER_DIM);
        for (n = 0; n < count; n++) {
            int dx = 1 + (int)(lcg_next(&seed) % 12u);
            int dy = 1 + (int)(lcg_next(&seed) % 18u);
            be_put_px(be, bx + dx, y + dy, C_SILVER_DIM);
        }
    }
    draw_text(be, x + 58, y + 7, "->", C_AMBER, 1, 1);
    be_rect_outline(be, x + 74, y, x + 94, y + 20, C_AMBER);
    draw_text(be, x + 98, y + 2, "Less noise", C_SILVER_DIM, 1, 1);
    draw_text(be, x + 98, y + 12, "More detail", C_SILVER_DIM, 1, 1);
}

static void diagram_zebra(const sl_gui_backend_t *be, int x, int y) {
    int sx;
    sl_gui_color_t bg = {50,50,55};
    sl_gui_color_t bright = {210,210,210};
    sl_gui_color_t stripe = {40,40,40};
    draw_text(be, x, y, "DIAGRAM: Zebras", C_AMBER_DIM, 1, 1);
    y += 10;
    be_fill_rect(be, x, y, x + 60, y + 24, bg);
    be_rect_outline(be, x, y, x + 60, y + 24, C_SILVER_DIM);
    be_fill_rect(be, x + 30, y + 2, x + 58, y + 22, bright);
    for (sx = x + 30; sx < x + 58; sx += 4) be_vline(be, sx, y + 2, y + 22, stripe);
    draw_text(be, x + 64, y + 2, "Striped = clipping", C_SILVER_DIM, 1, 1);
    draw_text(be, x + 64, y + 12, "warning only", C_SILVER_DIM, 1, 1);
}

static void diagram_ev(const sl_gui_backend_t *be, int x, int y) {
    static const char *labs[3] = {"-1","0","+1"};
    static const int vals[3] = {70,130,190};
    int i;
    draw_text(be, x, y, "DIAGRAM: EV Comp", C_AMBER_DIM, 1, 1);
    y += 10;
    for (i = 0; i < 3; i++) {
        int bx = x + i * 44;
        sl_gui_color_t c = {(uint8_t)vals[i],(uint8_t)vals[i],(uint8_t)vals[i]};
        be_fill_rect(be, bx, y, bx + 36, y + 24, c);
        be_rect_outline(be, bx, y, bx + 36, y + 24, C_SILVER_DIM);
        draw_text(be, bx + 10, y + 27, labs[i], C_SILVER_DIM, 1, 1);
    }
}

static void diagram_tone_curve(const sl_gui_backend_t *be, int x, int y) {
    int bx, by, bw, bh, i;
    static const int pts[6][2] = {{0,28},{8,24},{18,16},{30,8},{40,4},{46,3}};
    draw_text(be, x, y, "DIAGRAM: Tone Curve", C_AMBER_DIM, 1, 1);
    y += 10;
    bx = x; by = y; bw = 48; bh = 30;
    be_rect_outline(be, bx, by, bx + bw, by + bh, C_SILVER_DIM);
    be_draw_line(be, bx + 2, by + bh - 2, bx + bw - 2, by + 2, C_CHARCOAL_4);
    for (i = 0; i < 5; i++) {
        be_draw_line(be, bx+2+pts[i][0], by+pts[i][1], bx+2+pts[i+1][0], by+pts[i+1][1], C_AMBER);
    }
    draw_text(be, bx + bw + 6, y + 2, "Maps input", C_SILVER_DIM, 1, 1);
    draw_text(be, bx + bw + 6, y + 12, "to output tone", C_SILVER_DIM, 1, 1);
}

static void diagram_alignment(const sl_gui_backend_t *be, int x, int y) {
    draw_text(be, x, y, "DIAGRAM: Frame Alignment", C_AMBER_DIM, 1, 1);
    y += 10;
    be_rect_outline(be, x, y, x + 28, y + 20, C_SILVER_DIM);
    be_rect_outline(be, x + 4, y + 4, x + 16, y + 16, C_SILVER);
    be_rect_outline(be, x + 32, y, x + 60, y + 20, C_SILVER_DIM);
    be_rect_outline(be, x + 38, y + 2, x + 50, y + 14, C_SILVER);
    draw_text(be, x + 64, y + 2, "Misaligned", C_SILVER_DIM, 1, 1);
    draw_text(be, x + 64, y + 12, "frames -> align", C_SILVER_DIM, 1, 1);
}

static void diagram_super_res(const sl_gui_backend_t *be, int x, int y) {
    int ry, rx;
    draw_text(be, x, y, "DIAGRAM: Super Resolution", C_AMBER_DIM, 1, 1);
    y += 10;
    be_rect_outline(be, x, y, x + 24, y + 24, C_SILVER_DIM);
    for (ry = 0; ry < 24; ry += 6) {
        for (rx = 0; rx < 24; rx += 6) {
            int v = 90 + (rx * 7 + ry * 3) % 80;
            sl_gui_color_t c = {(uint8_t)v,(uint8_t)v,(uint8_t)v};
            be_fill_rect(be, x + rx, y + ry, x + rx + 5, y + ry + 5, c);
        }
    }
    draw_text(be, x + 28, y + 9, "->", C_AMBER, 1, 1);
    be_rect_outline(be, x + 44, y, x + 68, y + 24, C_AMBER);
    for (ry = 0; ry < 24; ry += 3) {
        for (rx = 0; rx < 24; rx += 3) {
            int v = 100 + (rx * 9 + ry * 5) % 90;
            sl_gui_color_t c = {(uint8_t)v,(uint8_t)v,(uint8_t)v};
            be_fill_rect(be, x + 44 + rx, y + ry, x + 44 + rx + 2, y + ry + 2, c);
        }
    }
    draw_text(be, x + 72, y + 2, "More detail", C_SILVER_DIM, 1, 1);
    draw_text(be, x + 72, y + 12, "from frames", C_SILVER_DIM, 1, 1);
}

static void draw_setting_diagram(const sl_gui_backend_t *be, const sl_gui_item_t *item, int y_top, int y_bottom) {
    int x = 10;
    if (y_bottom - y_top < 20) return;
    if (streq(item->key, "grain")) diagram_grain(be, x, y_top);
    else if (streq(item->key, "halation")) diagram_halation(be, x, y_top);
    else if (streq(item->key, "bloom")) diagram_bloom(be, x, y_top);
    else if (streq(item->key, "multi_frame")) diagram_multi_frame(be, x, y_top);
    else if (streq(item->key, "zebra")) diagram_zebra(be, x, y_top);
    else if (streq(item->key, "ev_comp")) diagram_ev(be, x, y_top);
    else if (streq(item->key, "tone_curve")) diagram_tone_curve(be, x, y_top);
    else if (streq(item->key, "alignment")) diagram_alignment(be, x, y_top);
    else if (streq(item->key, "super_resolution")) diagram_super_res(be, x, y_top);
}


typedef struct { const char *label; const char *text; sl_gui_color_t color; sl_gui_color_t lcolor; int required; } detail_section_t;

static int section_height(const char *text, int max_w, int line_h) {
    char lines[WRAP_MAX_LINES][WRAP_LINE_CAP];
    int n;
    if (!text || !text[0]) return 0;
    n = wrap_text_lines(text, max_w, 1, 1, lines);
    return line_h + n * line_h + 2;
}

static int total_h_sections(const detail_section_t *secs, const uint8_t *drop, int nsec,
                             int max_w, int line_h, int gap) {
    int i, total = 0;
    for (i = 0; i < nsec; i++) {
        if (drop[i]) continue;
        if (!secs[i].text || !secs[i].text[0]) continue;
        total += section_height(secs[i].text, max_w, line_h) - 2 + gap;
    }
    return total;
}

static void draw_detail_screen(const sl_gui_backend_t *be, const sl_gui_app_t *app) {
    const sl_gui_tile_screen_t *sc = sl_gui_get_active_screen(app);
    const sl_gui_item_t *item = sl_gui_get_detail_item(app);
    int available, badge_x, y, max_w, line_h, footer_top, bottom_limit;
    char buf[96], vbuf[64];
    detail_section_t sections[6];
    uint8_t drop[6];
    int nsec = 0;
    int has_diag, diag_h, available_h, gap, i;

    if (!sc || !item) { draw_text(be, 12, 40, "No detail", C_RED_DIM, 1, 1); return; }
    available = sl_gui_item_is_available(app, item);

    to_upper_buf(item->label, buf, sizeof(buf));
    clamp_text(buf, SL_GUI_WIDTH - 20, 1, 1, buf, sizeof(buf));
    draw_text(be, 10, 34, buf, C_SILVER, 1, 1);
    sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
    clamp_text(vbuf, 120, 1, 1, buf, sizeof(buf));
    draw_text(be, SL_GUI_WIDTH - 10 - text_width_px(buf,1,1), 34, buf, available ? C_AMBER : C_RED_DIM, 1, 1);
    be_hline(be, 10, SL_GUI_WIDTH - 10, 45, C_CHARCOAL_3);

    badge_x = 10;
    if (available) {
        const char *b = item->host_only ? "HOST-ONLY" : "AVAILABLE";
        sl_gui_color_t bc = item->host_only ? C_CYAN_DIM : C_GREEN_DIM;
        draw_badge(be, badge_x, 50, b, bc);
        badge_x += text_width_px(b, 1, 1) + 10;
    } else {
        draw_badge(be, badge_x, 50, "UNAVAILABLE", C_RED_DIM);
        badge_x += text_width_px("UNAVAILABLE", 1, 1) + 10;
    }
    if (item->kind == SL_GUI_ITEM_CHOICE || item->kind == SL_GUI_ITEM_TOGGLE) draw_badge(be, badge_x, 50, "ADJUSTABLE", C_SILVER_DIM);
    else if (item->kind == SL_GUI_ITEM_ACTION) draw_badge(be, badge_x, 50, "ACTION", C_SILVER_DIM);
    else draw_badge(be, badge_x, 50, "INFO", C_SILVER_DIM);

    y = 66; max_w = SL_GUI_WIDTH - 20; line_h = 9;
    footer_top = SL_GUI_HEIGHT - 30; bottom_limit = footer_top - 2;
    has_diag = has_diagram_key(item->key);
    diag_h = has_diag ? diagram_h_for(item->key) : 0;

    sections[nsec++] = (detail_section_t){"WHAT", item->help.what, C_SILVER, C_AMBER_DIM, 1};
    sections[nsec++] = (detail_section_t){"WHEN", item->help.when, C_SILVER_DIM, C_AMBER_DIM, 0};
    sections[nsec++] = (detail_section_t){"AFFECTS", item->help.affects, C_SILVER_DIM, C_AMBER_DIM, 0};
    sections[nsec++] = (detail_section_t){"TRADEOFFS", item->help.tradeoffs, C_SILVER_DIM, C_AMBER_DIM, 0};
    if (!available) {
        const char *reason = sl_gui_item_unavailable_reason(app, item);
        if (!reason || !reason[0]) reason = item->help.unavailable;
        sections[nsec++] = (detail_section_t){"WHY UNAVAILABLE", reason, C_RED_DIM, C_RED_DIM, 1};
    } else if (item->help.unavailable && item->help.unavailable[0]) {
        sections[nsec++] = (detail_section_t){"NOTE", item->help.unavailable, C_SILVER_DIM, C_AMBER_DIM, 1};
    }

    available_h = bottom_limit - y;
    gap = 2;
    for (i = 0; i < 6; i++) drop[i] = 0;

    {
        int gaps[2] = {2,1};
        int gi;
        for (gi = 0; gi < 2; gi++) {
            static const char *drop_order[3] = {"WHEN","AFFECTS","TRADEOFFS"};
            int di;
            gap = gaps[gi];
            for (i = 0; i < nsec; i++) drop[i] = 0;
            for (di = 0; di < 3; di++) {
                int j;
                if (total_h_sections(sections, drop, nsec, max_w, line_h, gap) + diag_h <= available_h) break;
                for (j = 0; j < nsec; j++) {
                    if (!drop[j] && !sections[j].required && streq(sections[j].label, drop_order[di])) {
                        drop[j] = 1;
                        break;
                    }
                }
            }
            if (total_h_sections(sections, drop, nsec, max_w, line_h, gap) + diag_h <= available_h) break;
        }
        if (total_h_sections(sections, drop, nsec, max_w, line_h, gap) + diag_h > available_h) {
            for (i = 0; i < nsec; i++) {
                if (!sections[i].required && !streq(sections[i].label, "WHAT")) drop[i] = 1;
            }
        }
    }

    for (i = 0; i < nsec; i++) {
        char lines[WRAP_MAX_LINES][WRAP_LINE_CAP];
        int nlines, li, needed, remaining, max_lines;
        const detail_section_t *sec = &sections[i];
        if (drop[i] || !sec->text || !sec->text[0]) continue;
        nlines = wrap_text_lines(sec->text, max_w, 1, 1, lines);
        needed = line_h + nlines * line_h + gap;
        if (!sec->required && y + needed > bottom_limit - (has_diag ? diag_h : 0)) {
            remaining = bottom_limit - (has_diag ? diag_h : 0) - y - line_h - line_h;
            if (remaining < line_h) continue;
            max_lines = remaining / line_h;
            if (max_lines < 1) max_lines = 1;
            if (max_lines > nlines) max_lines = nlines;
            draw_text(be, 10, y, sec->label, sec->lcolor, 1, 1); y += line_h;
            for (li = 0; li < max_lines - 1 && li < nlines; li++) {
                if (y + line_h > bottom_limit) break;
                draw_text(be, 10, y, lines[li], sec->color, 1, 1); y += line_h;
            }
            if (y + line_h <= bottom_limit) { draw_text(be, 10, y, "...", C_SILVER_DIM, 1, 1); y += line_h; }
            y += gap;
            continue;
        }
        if (y + line_h > bottom_limit) continue;
        draw_text(be, 10, y, sec->label, sec->lcolor, 1, 1); y += line_h;
        for (li = 0; li < nlines; li++) {
            if (y + line_h > bottom_limit && !sec->required) {
                draw_text(be, 10, y, "...", C_SILVER_DIM, 1, 1); y += line_h; y += gap;
                goto after_sections;
            }
            if (y + line_h > bottom_limit + line_h) break;
            draw_text(be, 10, y, lines[li], sec->color, 1, 1); y += line_h;
        }
        y += gap;
    }
after_sections:
    if (has_diag) {
        int diagram_y = y;
        int max_diagram_y = bottom_limit - diag_h;
        if (diagram_y > max_diagram_y) diagram_y = max_diagram_y;
        if (diagram_y < 66) diagram_y = 66;
        if (diagram_y + diag_h <= bottom_limit) draw_setting_diagram(be, item, diagram_y, bottom_limit);
    }
}


/* ---- RGB888 host backend (preserved) ---- */
typedef struct {
    uint8_t *rgb;
    int width;
    int height;
} sl_gui_rgb888_ctx_t;

static void rgb888_fill_rect(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    sl_gui_rgb888_ctx_t *rc = (sl_gui_rgb888_ctx_t *)ctx;
    int x, y;
    if (!rc || !rc->rgb) return;
    for (y = y0; y <= y1; y++) {
        uint8_t *row = rc->rgb + (y * rc->width + x0) * 3;
        for (x = x0; x <= x1; x++) {
            *row++ = c.r; *row++ = c.g; *row++ = c.b;
        }
    }
}

static void rgb888_blit_span(void *ctx, int x, int y, const uint8_t *rgb888, int length) {
    sl_gui_rgb888_ctx_t *rc = (sl_gui_rgb888_ctx_t *)ctx;
    if (!rc || !rc->rgb || !rgb888 || length <= 0) return;
    memcpy(rc->rgb + (y * rc->width + x) * 3, rgb888, (size_t)length * 3u);
}

static void sl_gui_rgb888_backend_init(sl_gui_backend_t *be, sl_gui_rgb888_ctx_t *rc, uint8_t *rgb) {
    rc->rgb = rgb;
    rc->width = SL_GUI_WIDTH;
    rc->height = SL_GUI_HEIGHT;
    be->ctx = rc;
    be->fill_rect = rgb888_fill_rect;
    be->blit_span = rgb888_blit_span;
}

/* ---- public API ---- */
void sl_gui_render(const sl_gui_app_t *app, const sl_gui_backend_t *backend) {
    if (!app || !backend || !backend->fill_rect) return;
    /* clear background */
    be_fill_rect(backend, 0, 0, SL_GUI_WIDTH - 1, SL_GUI_HEIGHT - 1, C_CHARCOAL);
    draw_header(backend, app);
    if (app->screen == SL_GUI_SCREEN_HOME) draw_home(backend, app);
    else if (app->screen == SL_GUI_SCREEN_TILE) draw_tile_screen(backend, app);
    else if (app->screen == SL_GUI_SCREEN_DETAIL) draw_detail_screen(backend, app);
    draw_footer(backend, app);
}

void sl_gui_render_rgb(const sl_gui_app_t *app, uint8_t *rgb) {
    sl_gui_backend_t be;
    sl_gui_rgb888_ctx_t rc;
    if (!app || !rgb) return;
    sl_gui_rgb888_backend_init(&be, &rc, rgb);
    sl_gui_render(app, &be);
}

int sl_gui_write_ppm(const char *path, const uint8_t *rgb, int width, int height) {
    FILE *f;
    size_t n;
    if (!path || !rgb || width <= 0 || height <= 0) return -1;
    f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", width, height);
    n = (size_t)width * (size_t)height * 3u;
    if (fwrite(rgb, 1, n, f) != n) { fclose(f); return -1; }
    if (fclose(f) != 0) return -1;
    return 0;
}

int sl_gui_render_ppm(const sl_gui_app_t *app, const char *path) {
    uint8_t *fb;
    int rc;
    if (!app || !path) return -1;
    fb = (uint8_t *)malloc(SL_GUI_FB_SIZE);
    if (!fb) return -1;
    sl_gui_render_rgb(app, fb);
    rc = sl_gui_write_ppm(path, fb, SL_GUI_WIDTH, SL_GUI_HEIGHT);
    free(fb);
    return rc;
}

sl_gui_memory_report_t sl_gui_memory_report(void) {
    sl_gui_memory_report_t r;
    r.sizeof_app = sizeof(sl_gui_app_t);
    r.sizeof_tile_screen = sizeof(sl_gui_tile_screen_t);
    r.sizeof_item = sizeof(sl_gui_item_t);
    r.framebuffer_rgb888 = (size_t)SL_GUI_FB_SIZE;
    r.framebuffer_rgb565 = (size_t)SL_GUI_WIDTH * SL_GUI_HEIGHT * 2u;
    r.font_bytes = sizeof(FONT_5X7);
    r.icon_bytes = sizeof(ICON_EMULSION) + sizeof(ICON_FUSION) + sizeof(ICON_EXPOSURE) +
                   sizeof(ICON_LOW_LIGHT) + sizeof(ICON_DEVELOP) + sizeof(ICON_SYSTEM);
    /* Scratch: render uses backend callbacks; no full framebuffer required.
     * ARM armv5te -O2 -fstack-usage worst measured own frames (gui/Makefile cross):
     *   draw_detail_screen 920, draw_tile_screen 680, section_height 520,
     *   wrap_text_lines 488, sl_gui_render 312.
     * Worst measured call chain:
     *   render(312)+detail(920)+total_h_sections(24)+section_height(520)+wrap(488)=2264 B.
     * Host-only sl_gui_render_ppm heap-allocates the RGB888 framebuffer. */
    r.render_scratch_bytes = 2304u;
    r.render_state_bytes = r.font_bytes + r.icon_bytes;
    return r;
}
