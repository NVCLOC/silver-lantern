/* sl_30d_emu.c -- emulated EOS 30D services.  See sl_30d_emu.h.  Host only.  GPLv2. */
#include "sl_30d_emu.h"

#include <string.h>

static sl_status_t emu_display_begin(void *ctx, uint8_t **fb, int *stride) {
    sl_30d_emu_t *e = (sl_30d_emu_t *)ctx;
    if (!e || !fb || !stride) return SL_ERR_INVALID_ARG;
    e->display_begin_calls++;
    if (!e->draw_context) return SL_ERR_BUSY;      /* outside a draw callback */
    if (e->lock_depth != 0) return SL_ERR_BUSY;    /* the GUI lock is not reentrant */
    e->lock_depth = 1;
    if (e->lock_max < e->lock_depth) e->lock_max = e->lock_depth;
    *fb = e->fb;
    *stride = e->stride;
    return SL_OK;
}

static void emu_display_end(void *ctx) {
    sl_30d_emu_t *e = (sl_30d_emu_t *)ctx;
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
    e->reserve_size = e->ram_budget <= sizeof(e->reserve.bytes) ? e->ram_budget : sizeof(e->reserve.bytes);
}

sl_30d_services_t sl_30d_emu_services(sl_30d_emu_t *e) {
    sl_30d_services_t s;
    memset(&s, 0, sizeof(s));
    s.ctx = e;
    s.display_begin = emu_display_begin;
    s.display_end = emu_display_end;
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
