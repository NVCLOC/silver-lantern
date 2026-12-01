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
 *   display  320x240, RGB888 in, packed 4bpp out.  The flasher GUI_CTX has width/height,
 *            a stride field, a buffer base and a lock (docs/handover/NATIVE_DISPLAY.md
 *            S6.1).  The fast fill path addresses rows at buf + (x>>1) + y*(stride>>1)
 *            and writes nibbles, 2 pixels per byte, RMW at odd edges (S6.2).  So the
 *            adapter converts each RGB888 pixel to a 4-bit luma nibble.  That nibble ->
 *            visible-colour mapping is NOT proven (S6.3, S10); it is a documented
 *            adapter convention, not a 30D colour claim.
 *   input    Quick Control Dial (0xAA, hardware) and SET (0xA6, hardware) through
 *            payload/text/sl_input.c, whose dial/SET decoding is hardware-tested
 *            (docs/SL_INPUT.md S6, S11).  Logical UP/DOWN/SET only.  MENU is not sent in
 *            this context (R-17) and BACK is dropped rather than emitted unadvertised.
 *   memory   The adapter grants arenas from the reserve its service supplies and reports
 *            exactly that size.  No probe, no assumption: with no reserve it reports
 *            SL_ALLOC_NONE and 0 bytes.  The 64 KB figure used by the emulator is the
 *            documented target, not a measurement (docs/PLATFORM_RESOURCE_BUDGET.md,
 *            R-24).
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

/* The camera services the adapter needs.  Each is a real 30D facility the adapter has an
 * evidenced way to use; a service the context lacks is passed as NULL and reported as
 * unavailable, never faked.  Storage is not here: the adapter has no proven file path. */
typedef struct {
    void *ctx;

    /* Canon GUI draw context (GUI_CTX).  Only valid inside a draw callback/task; outside
     * it, return SL_ERR_BUSY.  *fb is the buffer base (GUI_CTX +0x10) and *stride the
     * stride field (+0x04).  display_end is always paired with a successful begin. */
    sl_status_t (*display_begin)(void *ctx, uint8_t **fb, int *stride);
    void        (*display_end)(void *ctx);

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

/* End the adapter session.  Returns SL_ERR_BUSY, changing nothing, while an arena grant is
 * live (shut the runtime down first) or while the storage arbiter still owns a handle,
 * buffered write or a card Canon is recording. */
sl_status_t sl_30d_shutdown(sl_30d_t *a);

/* Canon's capture path: 1 when a shot starts, 0 when the last image is recorded.  This is the
 * storage arbitration signal (sl_store.h): while it is 1 the adapter makes no card call and
 * SL's writes are queued; clearing it lets the next file call drain them.  O(1) and safe in
 * Canon task context; it is an integration point, not a proven hook (R-30).  No-op when the
 * adapter is stopped or has no mounted filesystem. */
void sl_30d_capture_signal(sl_30d_t *a, int active);

#endif /* SL_30D_H */
