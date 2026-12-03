/* sl_30d_emu.h -- emulated EOS 30D services for the Platform Contract v0.2 adapter.
 *
 * This is the offline body the adapter is tested against: a packed 4bpp LCD with a
 * GUI_CTX-style stride and lock, a draw window that Canon can take back at any row, a live
 * 16-entry palette, an MPU key queue, a static RAM reserve, and a CF card whose presence
 * can be reported without any filesystem existing (R-23).  It models the service boundary
 * documented in sl_30d.h; it is not a camera emulator and no result from it is camera
 * evidence.  Host only (uses printf when verbose).
 *
 * Normal-operation shape:
 *   display_begin   succeeds only inside a draw callback and for the current window
 *   display_owned   re-checked per row; `lose_after_rows` models GuiMainTask preempting
 *                   SL and taking the window back mid-frame
 *   display_end     always releases the lock
 *   stock_redraw    Canon's own gui_redraw of the stock window; restores `stock` over the
 *                   LCD.  Tests use it to prove the guest's pixels do not survive Canon.
 *
 * The card counter (cf_calls) exists to show that the only storage call the adapter makes
 * when no filesystem service is supplied is the single presence probe at init. The emulated
 * card has no file operations by design, because the verified updater context has none; the
 * normal-operation filesystem body is `sl_cf_emu.h`, supplied separately as the adapter's
 * optional `fio` service.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_30D_EMU_H
#define SL_30D_EMU_H

#include <stdio.h>

#include "sl_30d.h"

#define SL_30D_EMU_KEYQ        32
#define SL_30D_EMU_RESERVE_MAX (64u * 1024u)   /* the documented RAM target, unmeasured */

/* Aligned so the reserve base is 8-byte aligned, as the adapter's grant bookkeeping assumes. */
typedef union {
    uint64_t words[SL_30D_EMU_RESERVE_MAX / 8];
    uint8_t bytes[SL_30D_EMU_RESERVE_MAX];
} sl_30d_emu_reserve_t;

typedef struct {
    /* configuration: set after sl_30d_emu_init, before use */
    size_t ram_budget;      /* reserve granted to the adapter; default 64 KB (SIMULATED) */
    int card;               /* 1 = a CF card is in the slot (still no filesystem) */
    int draw_context;       /* 1 = calls arrive inside a Canon GUI draw callback */
    int verbose;            /* print log lines, prefixed SIMULATED */

    /* GUI window and palette: the normal-operation display service (SIMULATED values) */
    int win_x, win_y, win_w, win_h;   /* current draw window; default the whole LCD */
    int ctx_w, ctx_h;                  /* GUI_CTX bounds; default 320x240 */
    uint8_t palette[SL_30D_PALETTE_ENTRIES * 3];  /* live index -> RGB888 */
    uint32_t generation;
    int lose_after_rows;    /* -1 = never; N = ownership is lost after N rows */
    int rows_owned;         /* rows display_owned has granted in this frame */

    /* emulated hardware and counters */
    uint8_t fb[SL_30D_LCD_FB_BYTES];
    uint8_t stock[SL_30D_LCD_FB_BYTES];   /* pristine stock screen for stock_redraw */
    int stride;             /* GUI_CTX +0x04: pixel stride, row = stride/2 bytes */
    int lock_depth, lock_max;
    sl_30d_emu_reserve_t reserve;
    size_t reserve_size;
    int keyq[SL_30D_EMU_KEYQ][2];
    int key_head, key_len, keys_dropped;
    unsigned long display_begin_calls, display_end_calls, lock_errors;
    unsigned long owned_calls, rows_drawn;
    unsigned long cf_calls, log_lines;
} sl_30d_emu_t;

void sl_30d_emu_init(sl_30d_emu_t *e);
sl_30d_services_t sl_30d_emu_services(sl_30d_emu_t *e);
/* Queue one raw MPU key message (code, param), as Canon's dispatcher would deliver it. */
void sl_30d_emu_key(sl_30d_emu_t *e, int code, int param);

/* Canon's next gui_redraw of its stock window: repaint the pristine stock screen over the
 * LCD.  Returns the number of bytes restored. */
size_t sl_30d_emu_stock_redraw(sl_30d_emu_t *e);
/* Fill `stock` and the LCD with a deterministic stock screen (so restoration is visible). */
void sl_30d_emu_stock_pattern(sl_30d_emu_t *e);
/* Canon takes the display back outside a callback (shutter, MENU, playback, power). */
void sl_30d_emu_take_display(sl_30d_emu_t *e);

#endif /* SL_30D_EMU_H */
