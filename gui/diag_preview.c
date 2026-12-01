/* diag_preview.c - host-only preview of the canonical Silver Lantern GUI seen
 * through the display surface evidenced in the EOS 30D volatile diagnostic
 * context.
 *
 * This program reuses gui/sl_gui_model.c and gui/sl_gui_render.c unchanged.
 * It supplies one backend that models only what the 30D flasher GUI has been
 * shown to offer (docs/handover/NATIVE_DISPLAY.md):
 *
 *   - Canon's error-dialog window, 0x230 x 0xC8 = 560 x 200, window-local
 *     coordinates, draw callback clipped to the window [RE][EXEC];
 *   - a guarded bounded rectangle fill (box_fill 0x88BD24) [RE][EMU];
 *   - packed 4bpp pixels, two per byte, even x = low nibble, odd x = high
 *     nibble, row pitch stride>>1 [RE][EMU];
 *   - no RGB888 span primitive. blit_span is left NULL on purpose, so the
 *     canonical renderer takes its documented per-pixel fill_rect fallback
 *     (sl_gui_render.c be_blit_span). Every GUI pixel therefore goes through
 *     the one evidenced primitive.
 *
 * The nibble value is the adapter's luma convention (runtime/sl_30d.c), not a
 * proven 30D palette. The preview shows nibble values as grey; the real colour
 * is unknown (RISK_REGISTER R-26). Pixels the GUI never writes are 0x8, so the
 * unused parts of the 560x200 window are visible.
 *
 * No camera code runs, nothing is deployed, nothing persistent is touched.
 *
 * Usage: diag_preview <output-dir>
 *        diag_preview --check
 */

#include "sl_gui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The only display surface evidenced in the diagnostic context. */
#define DIAG_W 560
#define DIAG_H 200
#define DIAG_ROW_BYTES (DIAG_W / 2)
#define DIAG_BYTES (DIAG_ROW_BYTES * DIAG_H)

#define DIAG_UNTOUCHED 0x88u   /* both nibbles = 8, visibly grey */

typedef struct {
    uint8_t px[DIAG_BYTES];
    unsigned fills;            /* accepted backend calls, for the report */
} diag_surface_t;

static unsigned luma4(sl_gui_color_t c) {
    unsigned y = (77u * c.r + 150u * c.g + 29u * c.b + 128u) >> 8;
    return y >> 4;
}

/* box_fill(win, x, y, w, h, color) with the window's clip rectangle. */
static void diag_fill(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    diag_surface_t *s = (diag_surface_t *)ctx;
    unsigned v;
    int x, y;

    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (x1 < 0 || y1 < 0 || x0 >= DIAG_W || y0 >= DIAG_H) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= DIAG_W) x1 = DIAG_W - 1;
    if (y1 >= DIAG_H) y1 = DIAG_H - 1;

    s->fills++;
    v = luma4(c);
    for (y = y0; y <= y1; y++) {
        uint8_t *row = s->px + (size_t)y * DIAG_ROW_BYTES;
        for (x = x0; x <= x1; x++) {
            uint8_t *b = row + (size_t)(x >> 1);
            if (x & 1) *b = (uint8_t)((*b & 0x0Fu) | (uint8_t)(v << 4));
            else       *b = (uint8_t)((*b & 0xF0u) | (uint8_t)v);
        }
    }
}

static void diag_reset(diag_surface_t *s) {
    memset(s->px, DIAG_UNTOUCHED, sizeof(s->px));
    s->fills = 0;
}

static void diag_render(const sl_gui_app_t *app, diag_surface_t *s) {
    sl_gui_backend_t be;
    be.ctx = s;
    be.fill_rect = diag_fill;
    be.blit_span = NULL;       /* only the evidenced rectangle fill is available */
    sl_gui_render(app, &be);
}

/* Expand packed nibbles to an RGB888 PPM, grey = nibble * 17. */
static int write_ppm(const char *path, const diag_surface_t *s) {
    FILE *f = fopen(path, "wb");
    int x, y;
    uint8_t row[DIAG_W * 3];
    if (!f) return -1;
    if (fprintf(f, "P6\n%d %d\n255\n", DIAG_W, DIAG_H) < 0) { fclose(f); return -1; }
    for (y = 0; y < DIAG_H; y++) {
        const uint8_t *src = s->px + (size_t)y * DIAG_ROW_BYTES;
        for (x = 0; x < DIAG_W; x++) {
            unsigned v = (x & 1) ? (src[x >> 1] >> 4) : (src[x >> 1] & 0x0Fu);
            row[x * 3 + 0] = row[x * 3 + 1] = row[x * 3 + 2] = (uint8_t)(v * 17u);
        }
        if (fwrite(row, 1, sizeof(row), f) != sizeof(row)) { fclose(f); return -1; }
    }
    return fclose(f) == 0 ? 0 : -1;
}

/* ---- deterministic screens, driven only by the logical events in sl_gui.h ---- */

static void screen_home(sl_gui_app_t *app) {
    sl_gui_init(app);
}

static void screen_tile(sl_gui_app_t *app) {
    sl_gui_init(app);
    sl_gui_handle_event(app, SL_GUI_SET);      /* open Emulsion */
}

static void screen_detail(sl_gui_app_t *app) {
    sl_gui_tile_screen_t *sc;
    sl_gui_init(app);
    sl_gui_handle_event(app, SL_GUI_SET);      /* open Emulsion */
    sc = sl_gui_get_active_screen_mut(app);
    sc->selected = 0;
    sc->scroll = 0;
    sl_gui_handle_event(app, SL_GUI_DOWN);     /* Film Grain */
    sl_gui_handle_event(app, SL_GUI_SET);      /* open its help/detail */
}

/* ---- self-checks (host evidence, with failing controls) ---- */

static int g_pass, g_fail;

#define CHECK(cond, msg) do { \
    if (cond) g_pass++; \
    else { g_fail++; printf("  FAIL: %s\n", msg); } \
} while (0)

static void check_nibbles(void) {
    diag_surface_t s;
    sl_gui_color_t white = {240, 240, 240};

    memset(s.px, 0, sizeof(s.px));
    s.fills = 0;
    diag_fill(&s, 0, 0, 0, 0, white);
    CHECK(s.px[0] == 0x0F, "even x is the low nibble");

    memset(s.px, 0, sizeof(s.px));
    s.fills = 0;
    diag_fill(&s, 1, 0, 1, 0, white);
    CHECK(s.px[0] == 0xF0, "odd x is the high nibble");

    memset(s.px, 0, sizeof(s.px));
    s.fills = 0;
    diag_fill(&s, 2, 1, 3, 1, white);
    CHECK(s.px[DIAG_ROW_BYTES + 1] == 0xFF, "row pitch is stride>>1");
}

static void check_clip(void) {
    diag_surface_t s;
    sl_gui_color_t white = {240, 240, 240};

    diag_reset(&s);
    diag_fill(&s, 0, DIAG_H, DIAG_W - 1, DIAG_H + 4, white);
    CHECK(s.fills == 0, "row 200 is clipped: no primitive call");
    CHECK(s.px[(size_t)(DIAG_H - 1) * DIAG_ROW_BYTES] == DIAG_UNTOUCHED,
          "row 200 leaves row 199 untouched");

    diag_reset(&s);
    diag_fill(&s, DIAG_W, 0, DIAG_W + 3, 3, white);
    CHECK(s.fills == 0, "column 560 is clipped: no primitive call");

    diag_reset(&s);
    diag_fill(&s, DIAG_W - 1, DIAG_H - 1, DIAG_W - 1, DIAG_H - 1, white);
    CHECK(s.fills == 1, "last in-window pixel is accepted");
}

static void check_render_only(void) {
    sl_gui_app_t app;
    diag_surface_t a, b;
    uint8_t *rgb;
    int x, y, ok_unused = 1, ok_same = 1;

    screen_home(&app);
    diag_reset(&a);
    diag_render(&app, &a);
    CHECK(a.fills > 3000, "render used the per-pixel fill fallback (>3000 calls)");
    CHECK(a.px[0] != DIAG_UNTOUCHED, "render wrote the top-left pixel");

    for (y = 0; y < DIAG_H && ok_unused; y++) {
        const uint8_t *row = a.px + (size_t)y * DIAG_ROW_BYTES;
        for (x = SL_GUI_WIDTH; x < DIAG_W; x++)
            if (row[x >> 1] != DIAG_UNTOUCHED) { ok_unused = 0; break; }
    }
    CHECK(ok_unused, "columns 320..559 are never written by the 320x240 GUI");

    /* The diagnostic surface must equal the canonical RGB render, quantised to
     * the adapter's luma nibble, for the part that fits. This isolates the two
     * differences: 4bpp luma and window clipping. */
    rgb = (uint8_t *)malloc(SL_GUI_FB_SIZE);
    CHECK(rgb != NULL, "host reference framebuffer allocated");
    if (rgb) {
        sl_gui_render_rgb(&app, rgb);
        for (y = 0; y < DIAG_H && ok_same; y++) {
            const uint8_t *row = a.px + (size_t)y * DIAG_ROW_BYTES;
            for (x = 0; x < SL_GUI_WIDTH; x++) {
                sl_gui_color_t c;
                unsigned want, got;
                c.r = rgb[((size_t)y * SL_GUI_WIDTH + (size_t)x) * 3 + 0];
                c.g = rgb[((size_t)y * SL_GUI_WIDTH + (size_t)x) * 3 + 1];
                c.b = rgb[((size_t)y * SL_GUI_WIDTH + (size_t)x) * 3 + 2];
                want = luma4(c);
                got = (x & 1) ? (row[x >> 1] >> 4) : (row[x >> 1] & 0x0Fu);
                if (want != got) { ok_same = 0; break; }
            }
        }
        CHECK(ok_same, "diagnostic surface == canonical render, luma-quantised");
        free(rgb);
    }

    diag_reset(&b);
    diag_render(&app, &b);
    CHECK(memcmp(a.px, b.px, sizeof(a.px)) == 0, "render is deterministic");
}

static void check_back_gap(void) {
    sl_gui_app_t app;
    int i;

    /* Without BACK (MENU is not delivered in this context), the canonical
     * state machine cannot return to Home from a tile or detail screen. */
    screen_tile(&app);
    for (i = 0; i < 64; i++) {
        sl_gui_event_t ev = (i & 1) ? SL_GUI_UP : SL_GUI_DOWN;
        if ((i % 5) == 0) ev = SL_GUI_SET;
        sl_gui_handle_event(&app, ev);
    }
    CHECK(app.screen != SL_GUI_SCREEN_HOME, "UP/DOWN/SET cannot leave a tile");

    screen_detail(&app);
    for (i = 0; i < 64; i++) {
        sl_gui_event_t ev = (i & 1) ? SL_GUI_UP : SL_GUI_DOWN;
        if ((i % 5) == 0) ev = SL_GUI_SET;
        sl_gui_handle_event(&app, ev);
    }
    CHECK(app.screen != SL_GUI_SCREEN_HOME, "UP/DOWN/SET cannot leave detail");

    /* Control: BACK does return, so the gap is the missing event, not a stuck model. */
    screen_tile(&app);
    sl_gui_handle_event(&app, SL_GUI_BACK);
    CHECK(app.screen == SL_GUI_SCREEN_HOME, "BACK returns from a tile (control)");
}

static int run_checks(void) {
    sl_gui_memory_report_t m = sl_gui_memory_report();

    printf("gui diagnostic preview checks\n");
    printf("  sizeof(sl_gui_app_t)=%lu (host pointers)\n", (unsigned long)sizeof(sl_gui_app_t));
    printf("  framebuffer_rgb888=%lu framebuffer_rgb565=%lu\n",
           (unsigned long)m.framebuffer_rgb888, (unsigned long)m.framebuffer_rgb565);
    printf("  font=%lu icons=%lu scratch=%lu\n",
           (unsigned long)m.font_bytes, (unsigned long)m.icon_bytes,
           (unsigned long)m.render_scratch_bytes);
    printf("  diagnostic surface=%d bytes packed 4bpp (%dx%d)\n",
           DIAG_BYTES, DIAG_W, DIAG_H);

    check_nibbles();
    check_clip();
    check_render_only();
    check_back_gap();

    printf("== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

static int write_screens(const char *dir) {
    static const char *names[] = {
        "00_home_diag.ppm",
        "01_emulsion_tile_diag.ppm",
        "02_emulsion_grain_detail_diag.ppm"
    };
    sl_gui_app_t app;
    diag_surface_t s;
    char path[1024];
    int i;

    for (i = 0; i < 3; i++) {
        if (i == 0) screen_home(&app);
        else if (i == 1) screen_tile(&app);
        else screen_detail(&app);
        diag_reset(&s);
        diag_render(&app, &s);
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        if (write_ppm(path, &s) != 0) {
            fprintf(stderr, "cannot write %s\n", path);
            return 1;
        }
        printf("  %s: %u fill calls\n", names[i], s.fills);
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--check") == 0) return run_checks();
    if (argc == 2) return write_screens(argv[1]);
    fprintf(stderr, "usage: %s <output-dir> | --check\n", argv[0]);
    return 2;
}
