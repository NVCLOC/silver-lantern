/* sl_30d_emu.c -- emulated EOS 30D services.  See sl_30d_emu.h.  Host only.  GPLv2. */
#include "sl_30d_emu.h"

#include <string.h>

static sl_status_t emu_display_begin(void *ctx, sl_30d_view_t *v) {
    sl_30d_emu_t *e = (sl_30d_emu_t *)ctx;
    if (!e || !v) return SL_ERR_INVALID_ARG;
    e->display_begin_calls++;
    if (!e->draw_context) return SL_ERR_BUSY;      /* outside a draw callback */
    if (e->lock_depth != 0) return SL_ERR_BUSY;    /* the GUI lock is not reentrant */
    e->lock_depth = 1;
    if (e->lock_max < e->lock_depth) e->lock_max = e->lock_depth;
    e->rows_owned = 0;
    v->fb = e->fb;
    v->stride = e->stride;
    v->width = e->ctx_w;
    v->height = e->ctx_h;
    v->x = e->win_x;
    v->y = e->win_y;
    v->w = e->win_w;
    v->h = e->win_h;
    memcpy(v->palette, e->palette, sizeof(v->palette));
    v->generation = e->generation;
    return SL_OK;
}

static int emu_display_owned(void *ctx, uint32_t generation) {
    sl_30d_emu_t *e = (sl_30d_emu_t *)ctx;
    if (!e) return 0;
    e->owned_calls++;
    if (!e->draw_context || e->lock_depth != 1 || generation != e->generation) return 0;
    if (e->lose_after_rows >= 0 && e->rows_owned >= e->lose_after_rows) return 0;
    e->rows_owned++;
    e->rows_drawn++;
    return 1;
}

static void emu_display_end(void *ctx, uint32_t generation) {
    sl_30d_emu_t *e = (sl_30d_emu_t *)ctx;
    (void)generation;                              /* the pairing is the service's job */
    if (!e) return;
    e->display_end_calls++;
    if (e->lock_depth == 0) { e->lock_errors++; return; }
    e->lock_depth = 0;
}

static int emu_input_pop(void *ctx, int *code, int *param) {
    sl_30d_emu_t *e = (sl_30d_emu_t *)ctx;
    if (!e || !code || !param || e->key_len == 0) return 0;
    *code = e->keyq[e->key_head][0];
    *param = e->keyq[e->key_head][1];
    e->key_head = (e->key_head + 1) % SL_30D_EMU_KEYQ;
    e->key_len--;
    return 1;
}

static void *emu_reserve_base(void *ctx) {
    return ((sl_30d_emu_t *)ctx)->reserve.bytes;
}

static size_t emu_reserve_size(void *ctx) {
    return ((sl_30d_emu_t *)ctx)->reserve_size;
}

static int emu_card_present(void *ctx) {
    sl_30d_emu_t *e = (sl_30d_emu_t *)ctx;
    e->cf_calls++;
    return e->card ? 1 : 0;
}

static void emu_log(void *ctx, const char *msg) {
    sl_30d_emu_t *e = (sl_30d_emu_t *)ctx;
    e->log_lines++;
    if (e->verbose) printf("[SIMULATED 30D] %s\n", msg);
}

void sl_30d_emu_init(sl_30d_emu_t *e) {
    memset(e, 0, sizeof(*e));
    e->ram_budget = SL_30D_EMU_RESERVE_MAX;   /* documented target, not a measurement */
    e->card = 1;
    e->draw_context = 1;
    e->stride = SL_30D_LCD_STRIDE;
    e->ctx_w = SL_30D_LCD_W;
    e->ctx_h = SL_30D_LCD_H;
    e->win_x = 0;
    e->win_y = 0;
    e->win_w = SL_30D_LCD_W;
    e->win_h = SL_30D_LCD_H;
    e->generation = 1;
    e->lose_after_rows = -1;
    /* A 16-level grey ramp: the adapter's nearest-entry mapping is deterministic and the
     * documented luma bins still line up.  SIMULATED; Canon's real palette is runtime
     * data programmed through the YUV/RGB setters (NATIVE_GUI_NORMAL.md). */
    for (unsigned i = 0; i < SL_30D_PALETTE_ENTRIES; i++) {
        e->palette[i * 3 + 0] = (uint8_t)(i * 17u);
        e->palette[i * 3 + 1] = (uint8_t)(i * 17u);
        e->palette[i * 3 + 2] = (uint8_t)(i * 17u);
    }
    e->reserve_size = e->ram_budget <= sizeof(e->reserve.bytes) ? e->ram_budget : sizeof(e->reserve.bytes);
}

sl_30d_services_t sl_30d_emu_services(sl_30d_emu_t *e) {
    sl_30d_services_t s;
    memset(&s, 0, sizeof(s));
    s.ctx = e;
    s.display_begin = emu_display_begin;
    s.display_end = emu_display_end;
    s.display_owned = emu_display_owned;
    s.input_pop = emu_input_pop;
    s.reserve_base = emu_reserve_base;
    s.reserve_size = emu_reserve_size;
    s.card_present = emu_card_present;
    s.log = emu_log;
    return s;
}

void sl_30d_emu_key(sl_30d_emu_t *e, int code, int param) {
    if (!e) return;
    if (e->key_len == SL_30D_EMU_KEYQ) { e->keys_dropped++; return; }
    e->keyq[(e->key_head + e->key_len) % SL_30D_EMU_KEYQ][0] = code;
    e->keyq[(e->key_head + e->key_len) % SL_30D_EMU_KEYQ][1] = param;
    e->key_len++;
}

void sl_30d_emu_stock_pattern(sl_30d_emu_t *e) {
    if (!e) return;
    for (int y = 0; y < SL_30D_LCD_H; y++) {
        for (int xb = 0; xb < SL_30D_LCD_ROW_BYTES; xb++) {
            size_t o = (size_t)y * SL_30D_LCD_ROW_BYTES + (size_t)xb;
            e->stock[o] = (uint8_t)((xb * 7 + y * 13 + (xb ^ y)) & 0xFF);
        }
    }
    memcpy(e->fb, e->stock, sizeof(e->fb));
}

size_t sl_30d_emu_stock_redraw(sl_30d_emu_t *e) {
    if (!e) return 0;
    memcpy(e->fb, e->stock, sizeof(e->fb));
    return sizeof(e->fb);
}

void sl_30d_emu_take_display(sl_30d_emu_t *e) {
    if (!e) return;
    e->draw_context = 0;
    e->generation++;            /* any in-flight view is no longer current */
}
