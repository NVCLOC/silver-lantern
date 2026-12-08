/* sl_gui_diagrams.h - setting help diagrams for gui/sl_gui_render.c.
 * Included into sl_gui_render.c so every ARM/host build keeps single-TU
 * linkage without duplicating diagram tables across Makefiles.
 */
#ifndef SL_GUI_DIAGRAMS_H
#define SL_GUI_DIAGRAMS_H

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

#include "sl_gui_bloom_box.h"


static void diagram_bloom(const sl_gui_backend_t *be, int x, int y) {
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


#endif
