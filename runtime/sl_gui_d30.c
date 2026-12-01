/* sl_gui_d30.c -- normal-operation display adapter for the canonical Silver Lantern GUI.
 * See sl_gui_d30.h for the contract, the evidence and the explicit non-goals.
 *
 * Portable C: no allocation, no file I/O, no printf.  The only external helpers are memset
 * (state clear) and the shared palette/row mapper in sl_30d.c, so one mapping serves both
 * present paths.  GPLv2. Part of Silver Lantern.
 */
#include "sl_gui_d30.h"

#include <string.h>

/* One frame's draw state.  It lives only for the duration of sl_gui_d30_present and holds
 * no pointer that outlives the service's draw callback. */
typedef struct {
    sl_gui_d30_t *d;
    const sl_30d_view_t *v;
    int lost;
} d30_draw_t;

static void d30_log(sl_gui_d30_t *d, const char *msg) {
    if (d && d->svc.log) d->svc.log(d->svc.ctx, msg);
}

static int owner_is_sl(const sl_gui_d30_t *d) {
    return d && d->authority &&
           sl_gui_display_owner(d->authority) == SL_GUI_OWNER_SL;
}

/* Photography first: a capture or a revoked window means Canon owns the screen again.  The
 * authority is the only writer of ownership, and grant() is idempotent. */
static void yield_display(sl_gui_d30_t *d) {
    if (d && d->authority)
        (void)sl_gui_display_grant(d->authority, SL_GUI_OWNER_STOCK);
}

/* The evidenced normal-operation geometry: the 320x240 rear LCD, packed 4bpp, with the
 * window wholly inside the context.  Anything else is an unverified interface, so the frame
 * is refused rather than guessed at. */
static int view_ok(const sl_30d_view_t *v) {
    return v && v->fb &&
           v->stride == SL_30D_LCD_STRIDE &&
           v->width == SL_30D_LCD_W && v->height == SL_30D_LCD_H &&
           v->w > 0 && v->h > 0 &&
           v->w <= v->width && v->h <= v->height &&
           v->x >= 0 && v->y >= 0 &&
           v->x <= v->width - v->w && v->y <= v->height - v->h;
}

/* The one row gate: the closed flag, the authority, Canon's own ownership answer and the
 * capture signal.  Any of them ending the frame sets `lost` and stops all later writes. */
static int row_ok(d30_draw_t *w) {
    if (!w || w->lost) return 0;
    if (w->d->closed || !owner_is_sl(w->d)) { w->lost = 1; return 0; }
    /* Capture before ownership: a shot that starts mid-frame stops the frame before the
     * next row is written, so the row count is exactly the rows drawn. */
    if (w->d->capture_active(w->d->svc.ctx)) { w->lost = 1; return 0; }
    if (!w->d->svc.display_owned(w->d->svc.ctx, w->v->generation)) { w->lost = 1; return 0; }
    return 1;
}

static void d30_fill(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t c) {
    d30_draw_t *w = (d30_draw_t *)ctx;
    const sl_30d_view_t *v;
    int left, right, top, bottom;
    unsigned idx;

    if (!w || w->lost) return;
    v = w->v;

    /* The guest owns the window, never the screen; clip in logical coordinates. */
    left = x0 > v->x ? x0 : v->x;
    right = (x1 < v->x + v->w - 1) ? x1 : v->x + v->w - 1;
    top = y0 > v->y ? y0 : v->y;
    bottom = (y1 < v->y + v->h - 1) ? y1 : v->y + v->h - 1;
    if (left > right || top > bottom) { w->d->clipped_rects++; return; }
    if (left != x0 || right != x1 || top != y0 || bottom != y1) w->d->clipped_rects++;

    idx = sl_30d_nearest_palette(v->palette, c.r, c.g, c.b);
    for (int y = top; y <= bottom; y++) {
        uint8_t *row;
        if (!row_ok(w)) return;
        w->d->rows++;
        row = v->fb + (size_t)y * (size_t)(v->stride >> 1);
        for (int x = left; x <= right; x++) {
            uint8_t *b = row + (size_t)(x >> 1);
            /* Even x is the low nibble, odd x the high nibble (fast fill 0xFF926CB0). */
            if (x & 1) *b = (uint8_t)((*b & 0x0Fu) | (uint8_t)(idx << 4));
            else       *b = (uint8_t)((*b & 0xF0u) | (uint8_t)idx);
        }
    }
}

static void d30_span(void *ctx, int x, int y, const uint8_t *rgb888, int length) {
    d30_draw_t *w = (d30_draw_t *)ctx;
    const sl_30d_view_t *v;
    int left, right;

    if (!w || w->lost || !rgb888 || length <= 0) return;
    v = w->v;
    if (y < v->y || y >= v->y + v->h) { w->d->clipped_rects++; return; }

    left = x;
    right = x + length - 1;
    if (right < v->x || left > v->x + v->w - 1) { w->d->clipped_rects++; return; }
    if (left < v->x) left = v->x;
    if (right > v->x + v->w - 1) right = v->x + v->w - 1;
    if (left != x || right != x + length - 1) w->d->clipped_rects++;

    if (!row_ok(w)) return;
    w->d->rows++;
    sl_30d_pack_row(v->fb, v->stride, left, y, rgb888 + (size_t)(left - x) * 3u,
                    right - left + 1, v->palette);
}

sl_status_t sl_gui_d30_init(sl_gui_d30_t *d, const sl_30d_services_t *svc,
                            int (*capture_active)(void *ctx),
                            sl_gui_display_t *authority) {
    sl_30d_services_t copy;
    if (!d || !svc || !capture_active || !authority) return SL_ERR_INVALID_ARG;
    /* Fail closed: without the display triple the window cannot be entered or released,
     * and without the capture signal "never draw during a capture" cannot be kept. */
    if (!svc->display_begin || !svc->display_end || !svc->display_owned)
        return SL_ERR_INVALID_ARG;
    /* An uninitialized authority has no single owner; require one before use. */
    if (sl_gui_display_owner(authority) == SL_GUI_OWNER_NONE) return SL_ERR_INVALID_ARG;

    copy = *svc;                     /* `svc` may alias `d`; copy before clearing */
    memset(d, 0, sizeof(*d));
    d->svc = copy;
    d->capture_active = capture_active;
    d->authority = authority;
    return SL_OK;
}

int sl_gui_d30_present(sl_gui_d30_t *d, const sl_gui_app_t *app) {
    sl_30d_view_t v;
    d30_draw_t w;
    sl_gui_backend_t be;
    sl_status_t st;

    if (!d || !app || !d->capture_active || !d->authority ||
        !d->svc.display_begin || !d->svc.display_end || !d->svc.display_owned)
        return SL_GUI_D30_INVALID;

    if (d->closed) { d->refused_closed++; return SL_GUI_D30_NOT_OWNER; }
    if (!owner_is_sl(d)) { d->refused_stock++; return SL_GUI_D30_NOT_OWNER; }

    if (d->capture_active(d->svc.ctx)) {
        yield_display(d);                  /* photography first, always */
        d->refused_capture++;
        return SL_GUI_D30_CAPTURING;
    }

    /* The context is valid only inside Canon's callback; ask every time and keep nothing. */
    memset(&v, 0, sizeof(v));
    st = d->svc.display_begin(d->svc.ctx, &v);
    if (st != SL_OK) {
        d->context_errors++;
        return SL_GUI_D30_INVALID;
    }
    if (!view_ok(&v)) {
        d->svc.display_end(d->svc.ctx, v.generation);
        d->bad_views++;
        d30_log(d, "display view is not the evidenced 320x240 packed 4bpp context");
        return SL_GUI_D30_INVALID;
    }

    memset(&w, 0, sizeof(w));
    w.d = d;
    w.v = &v;
    be.ctx = &w;
    be.fill_rect = d30_fill;
    be.blit_span = d30_span;
    sl_gui_render(app, &be);

    d->svc.display_end(d->svc.ctx, v.generation);
    if (w.lost) {
        yield_display(d);
        d->lost_frames++;
        d30_log(d, "display ended mid-frame; Canon's next redraw owns the screen");
        return SL_GUI_D30_LOST;
    }
    d->frames++;
    return SL_GUI_D30_PRESENTED;
}

void sl_gui_d30_close(sl_gui_d30_t *d, const char *reason) {
    if (!d) return;
    d->closed = 1;
    yield_display(d);
    d->closes++;
    d30_log(d, (reason && reason[0]) ? reason
                                     : "Silver Lantern closed; Canon's next redraw restores it");
}
