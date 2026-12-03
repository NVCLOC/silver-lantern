#include "page.h"
#include "../sl_gui_bitmaps.h"
#include <string.h>

typedef struct {
    uint8_t *pixels;
    unsigned y, cached_row;
    UiEntry entry;
} Line;

/* A list entry spans 32 scanlines. Resolve its strings and capabilities once. */
static const UiEntry *entry(Line *l, const Ui *ui, unsigned row)
{
    if (l->cached_row != row) {
        l->entry = ui_entry(ui, row);
        l->cached_row = row;
    }
    return &l->entry;
}
static const uint32_t *const icons[] = {
    ICON_EMULSION, ICON_FUSION, ICON_EXPOSURE, ICON_LOW_LIGHT, ICON_DEVELOP, ICON_SYSTEM
};
static const char *const subtitles[] = {
    "Film looks & grain", "Multi-frame merge", "Tone & metering",
    "Noise & detail", "Color & tone", "Status & info"
};

/* Fixed-layout primitives. Clip each span and preserve both boundary nibbles. */
static void span(Line *l, int x, int end, unsigned c)
{
    if (x < 0) x = 0;
    if (end > UI_WIDTH) end = UI_WIDTH;
    if (end <= x) return;
    uint8_t *p = l->pixels + x / 2;
    if (x & 1) { *p = (*p & 15) | (c << 4); ++p; ++x; }
    unsigned pairs = (unsigned)(end - x) / 2;
    memset(p, c * 17, pairs);
    if ((end - x) & 1) p[pairs] = (p[pairs] & 240) | c;
}

static void box(Line *l, int x, unsigned y, int width, unsigned height, unsigned color)
{
    if (l->y >= y && l->y - y < height) span(l, x, x + width, color);
}

static void panel(Line *l, int x, unsigned y, int w, unsigned h, bool selected)
{
    if (l->y < y || l->y - y >= h) return;
    span(l, x, x + w, selected ? UI_AMBER : UI_RULE);
    if (l->y != y && l->y != y + h - 1)
        span(l, x + 1, x + w - 1, selected ? UI_FOCUS : UI_PANEL);
}

static void letters(Line *l, int x, unsigned y, const char *s, size_t len,
                    unsigned scale, unsigned color)
{
    if (l->y < y || l->y - y >= 7 * scale) return;
    unsigned row = (l->y - y) / scale;
    for (size_t i = 0; i < len && s[i]; ++i, x += 6 * (int)scale) {
        unsigned ch = (uint8_t)s[i];
        uint8_t bits = FONT_5X7[(ch >= 32 && ch <= 126 ? ch : '?') - 32][row];
        for (unsigned k = 0; k < 5; ++k)
            if (bits & (16u >> k)) span(l, x + k * scale, x + (k + 1) * scale, color);
    }
}

static void label(Line *l, int x, unsigned y, const char *s, unsigned color)
{
    letters(l, x, y, s, UI_WIDTH / 6, 1, color);
}

static void paragraph(Line *l, unsigned y, const char *s)
{
    enum { COLS = 48, LEADING = 11, LINES = 3 };
    if (l->y < y || l->y - y >= LINES * LEADING) return;
    for (unsigned i = 0; i < LINES && *s; ++i, y += LEADING) {
        size_t n = 0;
        while (n < COLS && s[n]) ++n;
        if (s[n] && s[n] != ' ') {
            size_t split = n;
            while (split && s[split] != ' ') --split;
            if (split) n = split;
        }
        if (l->y < y + LEADING) { letters(l, 14, y, s, n, 1, UI_TEXT); return; }
        s += n;
        while (*s == ' ') ++s;
    }
}

static void home(Line *l, const Ui *ui)
{
    for (unsigned i = 0; i < 6; ++i) {
        int x = 8 + 155 * (i % 2);
        unsigned y = 34 + 58 * (i / 2);
        if (l->y < y || l->y >= y + 52) continue;
        bool on = ui->tile == i;
        panel(l, x, y, 149, 52, on);
        if (l->y >= y + 9 && l->y < y + 33) {
            uint32_t bits = icons[i][l->y - y - 9];
            for (int k = 0; k < 24; ++k)
                if (bits & (0x800000u >> k)) span(l, x + 7 + k, x + 8 + k, on ? UI_AMBER : UI_DIM);
        }
        label(l, x + 36, y + 8, ui_title(i), on ? UI_AMBER : UI_TEXT);
        label(l, x + 36, y + 22, subtitles[i], UI_DIM);
        if (i == 1) label(l, x + 36, y + 36, "Unavailable", UI_WARN);
    }
}

static void page(Line *l, const Ui *ui)
{
    label(l, 10, 34, subtitles[ui->tile], UI_DIM);
    if (l->y < 48 || l->y >= 208) return;
    unsigned slot = (l->y - 48) / 32, y = 48 + 32 * slot;
    unsigned row = ui_first_visible(ui) + slot;
    unsigned count = ui_entries(ui->tile);
    if (count > 5) {
        unsigned first = ui_first_visible(ui);
        unsigned top = 48 + first * 160 / count;
        unsigned bottom = 48 + (first + 5) * 160 / count;
        span(l, 315, 317, l->y >= top && l->y < bottom ? UI_DIM : UI_PANEL);
    }
    if (row >= count) return;
    const UiEntry *e = entry(l, ui, row);
    bool on = row == ui->row;
    panel(l, 8, y, 304, 30, on);
    if (on) label(l, 14, y + 11, ">", UI_AMBER);
    label(l, 26, y + 11, e->label, on ? UI_AMBER : UI_TEXT);
    if (e->value)
        label(l, 302 - (int)strlen(e->value) * 6, y + 11, e->value, e->reason ? UI_WARN : UI_DIM);
}

static void detail(Line *l, const Ui *ui)
{
    const UiEntry *e = entry(l, ui, ui->row);
    letters(l, 12, 36, e->label, 25, 2, UI_TEXT);
    panel(l, 10, 61, 300, 31, e->choices > 0);
    label(l, 18, 73, e->value, e->reason ? UI_WARN : UI_AMBER);
    if (e->choices) label(l, 218, 73, "<  Dial  >", UI_DIM);
    label(l, 14, 105, e->reason ? "UNAVAILABLE" : e->choices ? "RECIPE SETTING" : "INFORMATION",
          e->reason ? UI_WARN : UI_AMBER);
    paragraph(l, 120, e->reason ? e->reason : e->what);
    label(l, 14, 159, e->reason ? "PURPOSE" : "WHEN TO USE", UI_DIM);
    paragraph(l, 174, e->reason ? e->what : e->when);
}

static void job(Line *l, const Ui *ui)
{
    bool failed = ui->job == UI_ERROR, done = ui->job == UI_DONE;
    if (ui->develops_files) {
        label(l, 14, 52, "RAW TO JPEG", UI_DIM);
        letters(l, 14, 75, failed ? "Develop failed" : done ? "JPEG saved" : "Developing RAW",
                24, 2, failed ? UI_WARN : done ? UI_OK : UI_AMBER);
        if (failed) {
            paragraph(l, 112, "Check the selected original and choose a new output name.");
        } else {
            box(l, 16, 160, 288, 3, UI_RULE);
            box(l, 16, 160, ui->completed * 18, 3, UI_AMBER);
        }
        return;
    }
    label(l, 14, 52, "CONTRAST TEST / 16 SAMPLES", UI_DIM);
    letters(l, 14, 75, failed ? "Reference missing" : done ? "Strip ready" : "Processing", 24, 2,
            failed ? UI_WARN : done ? UI_OK : UI_AMBER);
    if (failed) {
        paragraph(l, 112, "Load a 16-sample reference in the simulator, then run the test again.");
        return;
    }
    if (l->y >= 114 && l->y < 150)
        for (unsigned i = 0; i < UI_STEPS; ++i) {
            /* Seven neutral palette entries; the computed strip keeps 8-bit samples. */
            unsigned shade = i < ui->completed ? 9u + (ui->strip[i] * 6u + 127u) / 255u : UI_PANEL;
            span(l, 16 + 18 * i, 33 + 18 * i, shade);
        }
    box(l, 16, 160, 288, 3, UI_RULE);
    box(l, 16, 160, ui->completed * 18, 3, UI_AMBER);
    label(l, 16, 181, done ? "Current contrast applied to test strip." : "Applying the recipe contrast.", UI_TEXT);
}

static void line(Line *l, const Ui *ui)
{
    memset(l->pixels, 0, UI_ROW_BYTES);
    if (l->y < 29) {
        span(l, 0, UI_WIDTH, l->y == 28 ? UI_RULE : UI_PANEL);
        letters(l, 9, 7, "SILVER LANTERN", 14, 2, UI_AMBER);
        const char *title = ui->screen == UI_HOME ? "Home" :
                            ui->screen == UI_LIVE_VIEW ? "Live View" : ui_title(ui->tile);
        label(l, 312 - (int)strlen(title) * 6, 11, title, UI_DIM);
    } else if (l->y >= 210) {
        span(l, 0, UI_WIDTH, l->y == 210 ? UI_RULE : UI_PANEL);
        const char *hint = "SET  Return";
        switch (ui->screen) {
        case UI_HOME:
            label(l, 9, 222, "LV unavailable", ui->tile == 6 ? UI_AMBER : UI_DIM);
            if (ui->tile == 6) box(l, 8, 233, 85, 2, UI_AMBER);
            label(l, 152, 222, "Rear dial move   SET open", UI_TEXT);
            return;
        case UI_PAGE: hint = "Rear dial select    SET open    JUMP close"; break;
        case UI_DETAIL:
            if (entry(l, ui, ui->row)->choices) hint = "Rear dial edit    SET save    JUMP discard";
            break;
        case UI_JOB:
            if (ui->job == UI_WORKING) hint = "SET cancel    JUMP close";
            break;
        }
        label(l, 10, 222, hint, UI_TEXT);
    } else {
        switch (ui->screen) {
        case UI_HOME: home(l, ui); break;
        case UI_PAGE: page(l, ui); break;
        case UI_DETAIL: detail(l, ui); break;
        case UI_JOB: job(l, ui); break;
        case UI_LIVE_VIEW:
            letters(l, 14, 52, "Live View", 9, 2, UI_TEXT);
            label(l, 14, 94, "UNAVAILABLE", UI_WARN);
            paragraph(l, 115, "The EOS 30D has no sensor Live View. Use the optical viewfinder to compose.");
            break;
        }
    }
}

unsigned ui_draw(Ui *ui, uint32_t ticket, bool force, uint8_t scratch[UI_ROW_BYTES],
                 UiRowSink sink, void *ctx)
{
    if (!ticket || ticket != ui->ticket || !scratch || !sink) return 0;
    unsigned first = force ? 0 : ui->dirty_first;
    unsigned end = force ? UI_HEIGHT : ui->dirty_end;
    Line l = {.pixels = scratch, .cached_row = UINT32_MAX};
    unsigned count = 0;
    for (l.y = first; l.y < end; ++l.y) {
        if (ticket != ui->ticket) return count;
        line(&l, ui);
        if (!sink(ctx, ticket, l.y, l.pixels)) {
            if (ticket == ui->ticket) { ui->dirty_first = first; ui->dirty_end = end; }
            return count;
        }
        ++count;
    }
    if (ticket == ui->ticket) { ui->dirty_first = UI_HEIGHT; ui->dirty_end = 0; }
    return count;
}
