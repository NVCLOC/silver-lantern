/* sl_30d.h -- EOS 30D Platform Contract v0.2 adapter over camera services.
 *
 * The adapter turns the 30D services a real Silver Lantern context can actually reach into
 * the sl_platform_t table in sl_contract.h, and reports everything else as unavailable.
 * It is linked against emulated services (sl_30d_emu.h) for offline tests; the same table
 * is what a camera-side service implementation would provide. Nothing here is camera
 * evidence: this file is [SRC] and its tests are [HOST].
 *
 * What is enabled, and the evidence for each:
 *
 *   display  320x240, RGB888 in, packed 4bpp out, inside Canon's *normal-operation* GUI
 *            draw callback.  The main firmware has the same GUI model as the flasher but
 *            different globals: GUI_CTX pointer *0x5C34, magic *0x5C18, current window
 *            *0x5C58 and GUI task *0x5C5C.  gui_redraw 0xFF9309BC publishes the window and
 *            task, clips to the dirty rectangle, calls win->draw(win, user, x-win.x,
 *            y-win.y, w, h), then clears both globals to 7 and restores the clip
 *            (docs/handover/NATIVE_GUI_NORMAL.md).  Rows are at
 *            buf + (x>>1) + y*(stride>>1), 2 pixels/byte, even x = low nibble, odd x =
 *            high nibble, RMW at edges (real fast fill 0xFF926CB0, tools/verify_native_gui.py).
 *
 *            The nibble is NOT a luma level: it indexes the live 16-entry palette.  Canon
 *            programs it with SetYUVPaletteToDisplayDevice 0xFFA1173C (16 x 4 B {flag,Y,U,V}
 *            at RAM 0x1B908) or SetRGBPaletteToDisplayDevice 0xFFA119B0 (16 x 4 B
 *            {flag,R,G,B} at 0x1B948, converted to YUV).  The adapter therefore asks the
 *            service for the live index -> RGB888 palette each time it draws and maps each
 *            pixel to the nearest entry.  It never invents a palette: the values are
 *            Canon-owned runtime data, not firmware constants.
 *   input    Quick Control Dial (0xAA, hardware) and SET (0xA6, hardware) through
 *            payload/text/sl_input.c, whose dial/SET decoding is hardware-tested
 *            (docs/SL_INPUT.md S6, S11).  Logical UP/DOWN/SET only.  MENU is not sent in
 *            this context (R-17) and BACK is dropped rather than emitted unadvertised.
 *   memory   The adapter grants arenas from the reserve its service supplies and reports
 *            exactly that size.  No probe, no assumption: with no reserve it reports
 *            SL_ALLOC_NONE and 0 bytes.  No reserve exists in normal operation today and
 *            Canon's heap occupancy is unmeasured (docs/MEMORY_ARCHITECTURE.md); the 64 KB
 *            figure used by the emulator is a test reserve, and the runtime's measured
 *            requirement is 305,496 B of arenas for a 3596-sample CR2 job on host (R-24, R-28).
 *
 * What is explicitly disabled (the services may exist; the adapter never calls them):
 *
 *   Live View / frame acquire / still RAW capture / exposure info: unproven on the 30D
 *            (PLATFORM_CONTRACT v0.2 S4.4, PROJECT_STATE.md).  The capability flags stay
 *            clear.  There are no acquire/capture functions in the table at all.
 *   storage  Two contexts, one table.  With no filesystem service (the updater context)
 *            every file call returns SL_ERR_UNSUPPORTED, max_path_bytes is 0, no file
 *            capability is set, and storage_flags says SL_STORAGE_UPDATER_CONTEXT: that
 *            context installs no filesystem, no CF driver and no A: device, and the ROM
 *            FIO path cannot run there (docs/CF_READONLY_ACCESS.md, R-23).  With a
 *            filesystem service and a card, the storage calls are served by sl_fio.h over
 *            the evidenced normal-operation Canon FIO interface (sl_fio.c), scoped to an
 *            SL-only directory, and arbitrated against Canon's capture path by sl_store.h:
 *            a capture signal quiesces the card, writes are queued while Canon records and
 *            drained afterwards (sl_30d_capture_signal).  The runtime then loads profiles
 *            and config and writes JPEGs.  The service is optional, so the same adapter
 *            still models the updater context exactly.  Without a card nothing is mounted
 *            and the file capabilities stay clear.
 *            SL_STORAGE_WRITE_SAFE is a namespace claim (writes stay inside SL's own
 *            directory) plus the simulator-tested arbitration; it is NOT a claim that Canon
 *            shares a card lock with SL (R-29), so the guest policy of
 *            docs/COEXISTENCE_ARCHITECTURE.md still clears every file capability.
 *   seeking, sync, rename: not used by the runtime and not proven here (SL_CAP_FILE_SYNC
 *            stays clear: the evidenced interface has no sync wrapper).
 *
 * Lifecycle and ownership:
 *
 *   sl_30d_init  validates the service table and asks the card service once whether a card
 *                is present.  On failure nothing is retained.
 *   arenas       granted inside the service reserve; every grant is recorded and returned on
 *                arena_release.  sl_30d_shutdown refuses (SL_ERR_BUSY) while a grant is
 *                live, so a caller that forgets to shut the runtime down is told, not
 *                silently forgiven.  The same applies to open file handles: the adapter owns
 *                each one until the caller closes it.
 *   display      one begin/end pair per present.  The view (context bounds, current
 *                window, live palette, generation) is valid only until display_end; the
 *                adapter keeps no pointer to it.  The service reports ownership before
 *                each row (display_owned).  If ownership is lost mid-frame the adapter
 *                stops writing, releases the context and returns SL_ERR_BUSY: it never
 *                keeps drawing into a window Canon has taken back.  Canon's next
 *                gui_redraw repaints the stock window from its own callback, so a partial
 *                SL frame is not left on screen; the adapter does not restore it itself.
 *   sl_30d_shutdown  releases nothing it does not own, is idempotent, and leaves the
 *                adapter inert (a second table from sl_30d_platform keeps returning
 *                SL_ERR_UNSUPPORTED / SL_ERR_INVALID_ARG).  With a mounted filesystem it
 *                first drains the storage arbiter, refusing while Canon owns the card,
 *                while buffered bytes cannot be written, or while a file handle is live.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_30D_H
#define SL_30D_H

#include <stddef.h>
#include <stdint.h>

#include "sl_contract.h"
#include "sl_fio.h"
#include "sl_store.h"
#include "sl_gui_display.h"
#include "sl_30d_pixel.h"   /* packed 4bpp mapping, shared with the GUI display adapter */

/* Rear LCD, packed 4bpp.  GUI_CTX stride is the pixel stride; a row is stride/2 bytes. */
#define SL_30D_LCD_W            320
#define SL_30D_LCD_H            240
#define SL_30D_LCD_STRIDE       SL_30D_LCD_W          /* GUI_CTX +0x04 as observed */
#define SL_30D_LCD_ROW_BYTES    (SL_30D_LCD_STRIDE / 2)
#define SL_30D_LCD_FB_BYTES     (SL_30D_LCD_ROW_BYTES * SL_30D_LCD_H)

/* Bounded decoded-event queue and arena-grant table.  The runtime needs one session arena
 * plus at most one job arena; 8 slots leave room for tests and future callers. */
#define SL_30D_EVENT_QUEUE      32
#define SL_30D_MAX_GRANTS       8
#define SL_30D_KEY_DRAIN_MAX    256 /* MPU messages examined per poll; a liveness bound */

/* One normal-operation GUI draw callback, as the service reports it.  All fields are in
 * the GUI context's coordinate space; the window is the sub-rectangle Canon is repainting.
 * `palette` is the live index -> RGB888 table (Canon's 16-entry YUV/RGB palette); the
 * adapter maps each pixel to the nearest entry and never writes a raw nibble guess. */
typedef struct {
    uint8_t *fb;                    /* GUI_CTX +0x10, valid only during this callback */
    int stride;                     /* GUI_CTX +0x04, pixels per row (row = stride>>1 B) */
    int width, height;              /* GUI_CTX +0x08/+0x0C bounds */
    int x, y, w, h;                 /* current window inside the context */
    uint8_t palette[SL_30D_PALETTE_ENTRIES * 3];
    uint32_t generation;            /* identifies this draw context / window */
} sl_30d_view_t;

/* The camera services the adapter needs.  Each is a real 30D facility the adapter has an
 * evidenced way to use; a service the context lacks is passed as NULL and reported as
 * unavailable, never faked.  Storage is not here: the adapter has no proven file path. */
typedef struct {
    void *ctx;

    /* Enter Canon's GUI draw callback.  Returns SL_ERR_BUSY when the caller is not inside
     * a draw callback or the window is not the current one.  display_end is always paired
     * with a successful begin and releases the GUI lock. */
    sl_status_t (*display_begin)(void *ctx, sl_30d_view_t *view);
    void        (*display_end)(void *ctx, uint32_t generation);
    /* Re-check ownership before each row: 1 while the same callback/window still owns the
     * context, 0 once Canon has taken it back (GuiMainTask preempts SL). */
    int         (*display_owned)(void *ctx, uint32_t generation);

    /* Pop one raw MPU key message (class 0xA0..0xBF).  Returns 1 when a message was
     * popped, 0 when the queue is empty.  The adapter decodes it with sl_input_key(). */
    int (*input_pop)(void *ctx, int *code, int *param);

    /* The static reserve Silver Lantern may grant arenas from.  Both NULL (no reserve) or
     * both set; the adapter never allocates outside it. */
    void   *(*reserve_base)(void *ctx);
    size_t  (*reserve_size)(void *ctx);

    /* Physical CF slot state.  This is the only storage call the adapter makes: it reports
     * has_cf, and says nothing about filesystem or write access (v0.2 S4.2). */
    int (*card_present)(void *ctx);

    /* Optional normal-operation filesystem: the evidenced Canon FIO interface, copied into
     * the adapter at init.  A zeroed table means the context has none (the updater), and
     * storage stays disabled.  With a card present the adapter maps the contract's file
     * calls onto it through sl_fio.h; without a card nothing is mounted and the file
     * capabilities stay clear. */
    sl_fio_services_t fio;

    /* One line of diagnostics; the service labels its own output. */
    void (*log)(void *ctx, const char *msg);
} sl_30d_services_t;

typedef struct {
    size_t off, size;
    int live;
} sl_30d_grant_t;

/* Public so tests can read counters, as sl_simpf_t is.  Fields are owned by sl_30d.c. */
typedef struct {
    /* configuration, read-only after sl_30d_init */
    sl_30d_services_t svc;
    uint8_t *reserve;
    size_t reserve_size;
    int has_cf;
    const sl_gui_display_t *authority;  /* sl_30d_bind_display; NULL = service ownership only */

    /* state */
    int running;
    int has_fs;                    /* 1 = a mounted CF filesystem is being served */
    sl_fio_t fs;                   /* file adapter state when has_fs */
    sl_store_t store;              /* capture arbitration over fs when has_fs */
    sl_30d_grant_t grants[SL_30D_MAX_GRANTS];
    size_t used, high_water;
    int grants_live;
    SlInputEvent eventq[SL_30D_EVENT_QUEUE];
    int ev_head, ev_len;

    /* counters */
    unsigned long present_calls, present_rejects, present_busy;
    unsigned long present_clipped;  /* calls whose pixels were limited to the draw window */
    unsigned long key_messages, events_emitted, events_dropped;
    unsigned long file_calls, unsupported_calls, log_lines;
} sl_30d_t;

/* Prepare the adapter over a service table.  `a` must be zero-initialised before the first
 * call.  Returns SL_ERR_INVALID_ARG for NULL or an incomplete table (display_begin/end,
 * input_pop, card_present and log are required; the reserve pair may be absent, which
 * reports no memory; the filesystem service may be absent, which means storage disabled),
 * SL_ERR_BUSY if already running, or the file adapter's error if the filesystem service is
 * present, a card is in the slot, and sl_fio_init rejects it.  No grant is made here.  The
 * card service is asked once, at init.  Reservations are 8-byte aligned; an unaligned
 * service base is trimmed, never over-reported. */
sl_status_t sl_30d_init(sl_30d_t *a, const sl_30d_services_t *svc);

/* The Platform Contract v0.2 table backed by this adapter.  Before init or after
 * shutdown every function returns SL_ERR_UNSUPPORTED and the capability set is empty. */
sl_platform_t sl_30d_platform(sl_30d_t *a);

/* Bind the shared display authority (gui/sl_gui_display.h, the coexistence policy's). Once
 * bound, a present also requires the authority to name SL, checked after display_begin and
 * before every row, inside Canon's GUI lock. A policy-level revocation (shutter, capture,
 * power-off, Canon key) that lands after the policy's own row check is then refused by the
 * layer that writes the pixels, and Canon's redraw, which needs the GUI lock, always comes
 * after SL's last row (SL-017). Call after sl_30d_init; NULL unbinds. */
void sl_30d_bind_display(sl_30d_t *a, const sl_gui_display_t *d);

/* End the adapter session.  Returns SL_ERR_BUSY, changing nothing, while an arena grant is
 * live (shut the runtime down first) or while the storage arbiter still owns a handle,
 * buffered write or a card Canon is recording. */
sl_status_t sl_30d_shutdown(sl_30d_t *a);

/* Canon's capture path: 1 when a shot starts, 0 when the last image is recorded.  This is the
 * storage arbitration signal (sl_store.h): while it is 1 the adapter makes no card call and
 * SL's writes are queued; clearing it lets the next file call drain them.  O(1) and safe in
 * Canon task context; it is an integration point, not a proven hook (R-32).  Returns 1 when a
 * card call was in flight at the moment of the signal (exclusion could not be guaranteed, and
 * that write handle's close reports SL_ERR_IO); 0 otherwise, including when the adapter is
 * stopped or has no mounted filesystem. */
int sl_30d_capture_signal(sl_30d_t *a, int active);

#endif /* SL_30D_H */
