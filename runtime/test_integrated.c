/* test_integrated.c -- the EOS 30D adapter, the coexistence policy and the GUI ownership
 * model running together over SIMULATED platform services.
 *
 * The pieces are the real ones: runtime/sl_30d.c over runtime/sl_30d_emu.c services,
 * runtime/sl_coexist.c, gui/sl_gui_coexist.c and gui/sl_gui_display.c, plus the portable
 * runtime and GUI model. A small in-memory file service is grafted onto the capability layer
 * to prove the coexist policy withholds storage even when the layer below could serve it
 * (R-29): no file is opened, written or read in concurrent mode. The graft is labelled
 * SIMULATED and is not a claim that the camera context has storage; persistence over the CF
 * adapter is covered in `test_cf.c` for a sequential context.
 *
 * The display authority is one sl_gui_display_t, shared by the policy and the GUI model
 * (sl_cx_init_with_display + sl_gui_coexist_init_with_display). The tests prove:
 *   W1  one authority: a transition changes it once, duplicate writes are not counted;
 *   W2  asynchronous revocation: a Canon event injected between display rows stops SL
 *       within one row, releases the lock and the session, and never draws after it;
 *   W3  the display gate itself (not the session state) refuses after a bare GUI revoke;
 *   W4  shutter priority: every shutter key passes and returns the screen without
 *       fabricating a capture (capture is a SHOOT_BEGIN notification, K10); steps and
 *       presents stop, entry is BUSY while Canon shoots;
 *   W5  storage is withheld: the grafted filesystem is stripped from the capability set and
 *       every file entry point refuses, including at power-off with a dirty configuration;
 *   W6  repeated sessions leave no growth, and resource accounting returns to zero.
 *
 * Event routing mirrors the real integration: MainCtrl asks sl_cx_filter_key first; the
 * stock handler consumes the event if the policy passes it. JUMP (class 0xA2) goes to
 * sl_cx_jump, which opens and closes SL by itself; a JUMP it passes (Canon's playback) is
 * the stock handler's. No stock menu item is involved in entry.
 * Back-navigation inside SL is delivered as SL_INPUT_MENU, the runtime's existing
 * MENU -> BACK mapping. The 30D adapter never emits MENU (R-17), so that mapping exercises
 * routing and cleanup here, not a physical 30D control.
 *
 * Everything here is [SRC][HOST]; no result is camera evidence. GPLv2, part of Silver
 * Lantern.
 */
#include "sl_30d.h"
#include "sl_30d_emu.h"
#include "sl_coexist.h"
#include "sl_gui_coexist.h"
#include "sl_runtime.h"

#include <stdio.h>
#include <string.h>

static int g_pass, g_fail;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* The GUI is 320x240 and the adapter LCD is 320x240; the runtime's start-up check
 * depends on it. */
typedef char sl_integrated_gui_matches_lcd[
    (SL_GUI_WIDTH == SL_30D_LCD_W && SL_GUI_HEIGHT == SL_30D_LCD_H) ? 1 : -1];

/* ---- minimal in-memory file service (SIMULATED storage for this test only) ---- */

#define MEMFS_MAX_FILES 4
#define MEMFS_NAME_MAX  32
#define MEMFS_FILE_BYTES 8192u

typedef struct {
    char name[MEMFS_NAME_MAX];
    uint8_t data[MEMFS_FILE_BYTES];
    size_t size;
    int used;
} memfs_node_t;

typedef struct {
    memfs_node_t node[MEMFS_MAX_FILES];
    struct { int node; size_t pos; } fd[MEMFS_MAX_FILES];
    unsigned long opens, closes, reads, writes, removes;
    long fail_write_after;          /* < 0 off: simulated media failure */
    unsigned long bytes_written;
} memfs_t;

static void memfs_init(memfs_t *fs) {
    memset(fs, 0, sizeof(*fs));
    fs->fail_write_after = -1;
    for (int i = 0; i < MEMFS_MAX_FILES; i++) fs->fd[i].node = -1;
}

static int memfs_open_files(const memfs_t *fs) {
    int n = 0;
    for (int i = 0; i < MEMFS_MAX_FILES; i++) n += fs->fd[i].node >= 0;
    return n;
}

static memfs_node_t *memfs_find(memfs_t *fs, const char *name) {
    for (int i = 0; i < MEMFS_MAX_FILES; i++)
        if (fs->node[i].used && strcmp(fs->node[i].name, name) == 0) return &fs->node[i];
    return NULL;
}

static memfs_node_t *memfs_create(memfs_t *fs, const char *name) {
    memfs_node_t *n = memfs_find(fs, name);
    if (n) return n;
    for (int i = 0; i < MEMFS_MAX_FILES; i++) {
        if (!fs->node[i].used) {
            n = &fs->node[i];
            memset(n, 0, sizeof(*n));
            snprintf(n->name, sizeof(n->name), "%s", name);
            n->used = 1;
            return n;
        }
    }
    return NULL;
}

static sl_file_t memfs_open(void *ctx, const char *name, SlFileMode mode) {
    memfs_t *fs = (memfs_t *)ctx;
    memfs_node_t *n;
    int fd;
    if (!name || !name[0] || strlen(name) >= MEMFS_NAME_MAX) return SL_ERR_INVALID_ARG;
    if (mode == SL_FILE_READ) {
        n = memfs_find(fs, name);
        if (!n) return SL_ERR_NOT_FOUND;
    } else if (mode == SL_FILE_WRITE) {
        n = memfs_create(fs, name);
        if (!n) return SL_ERR_NO_SPACE;
        n->size = 0;
    } else {
        return SL_ERR_UNSUPPORTED;
    }
    for (fd = 0; fd < MEMFS_MAX_FILES && fs->fd[fd].node >= 0; fd++) {}
    if (fd == MEMFS_MAX_FILES) return SL_ERR_BUSY;
    fs->fd[fd].node = (int)(n - fs->node);
    fs->fd[fd].pos = 0;
    fs->opens++;
    return fd;
}

static memfs_node_t *memfs_fd(memfs_t *fs, sl_file_t fd) {
    if (fd < 0 || fd >= MEMFS_MAX_FILES || fs->fd[fd].node < 0) return NULL;
    return &fs->node[fs->fd[fd].node];
}

static sl_status_t memfs_close(void *ctx, sl_file_t fd) {
    memfs_t *fs = (memfs_t *)ctx;
    if (!memfs_fd(fs, fd)) return SL_ERR_INVALID_ARG;
    fs->fd[fd].node = -1;
    fs->closes++;
    return SL_OK;
}

static sl_status_t memfs_read(void *ctx, sl_file_t fd, void *buf, size_t len, size_t *got) {
    memfs_t *fs = (memfs_t *)ctx;
    memfs_node_t *n = memfs_fd(fs, fd);
    size_t avail;
    if (got) *got = 0;
    if (!n || !buf || !got) return SL_ERR_INVALID_ARG;
    fs->reads++;
    avail = n->size - fs->fd[fd].pos;
    if (len > avail) len = avail;
    memcpy(buf, n->data + fs->fd[fd].pos, len);
    fs->fd[fd].pos += len;
    *got = len;
    return SL_OK;
}

static sl_status_t memfs_read_at(void *ctx, sl_file_t fd, uint64_t off, void *buf,
                                 size_t len, size_t *got) {
    memfs_t *fs = (memfs_t *)ctx;
    memfs_node_t *n = memfs_fd(fs, fd);
    size_t at = (size_t)off;
    if (got) *got = 0;
    if (!n || !buf || !got || off > MEMFS_FILE_BYTES) return SL_ERR_INVALID_ARG;
    fs->reads++;
    if (at >= n->size) return SL_OK;
    if (len > n->size - at) len = n->size - at;
    memcpy(buf, n->data + at, len);
    *got = len;
    return SL_OK;
}

static sl_status_t memfs_write(void *ctx, sl_file_t fd, const void *buf, size_t len,
                               size_t *put) {
    memfs_t *fs = (memfs_t *)ctx;
    memfs_node_t *n = memfs_fd(fs, fd);
    size_t room;
    if (put) *put = 0;
    if (!n || !buf || !put) return SL_ERR_INVALID_ARG;
    fs->writes++;
    if (fs->fail_write_after >= 0) {
        long left = fs->fail_write_after - (long)fs->bytes_written;
        if (left <= 0) return SL_ERR_IO;
        if ((size_t)left < len) len = (size_t)left;
    }
    room = MEMFS_FILE_BYTES - fs->fd[fd].pos;
    if (len > room) len = room;
    if (len == 0) return SL_ERR_NO_SPACE;
    memcpy(n->data + fs->fd[fd].pos, buf, len);
    fs->fd[fd].pos += len;
    if (fs->fd[fd].pos > n->size) n->size = fs->fd[fd].pos;
    fs->bytes_written += len;
    *put = len;
    return SL_OK;
}

static sl_status_t memfs_sync(void *ctx, sl_file_t fd) {
    memfs_t *fs = (memfs_t *)ctx;
    return memfs_fd(fs, fd) ? SL_OK : SL_ERR_INVALID_ARG;
}

static sl_status_t memfs_exists(void *ctx, const char *name) {
    memfs_t *fs = (memfs_t *)ctx;
    return memfs_find(fs, name) ? SL_OK : SL_ERR_NOT_FOUND;
}

static sl_status_t memfs_remove(void *ctx, const char *name) {
    memfs_t *fs = (memfs_t *)ctx;
    memfs_node_t *n = memfs_find(fs, name);
    fs->removes++;
    if (!n) return SL_ERR_NOT_FOUND;
    memset(n, 0, sizeof(*n));
    return SL_OK;
}

/* ---- the world: adapter + policy + GUI ownership over one authority ---- */

typedef struct {
    sl_30d_emu_t emu;
    sl_30d_t ad;
    sl_platform_t adpf;
    memfs_t fs;
    sl_platform_t pf;               /* composite passed to the policy */

    sl_gui_platform_t stock;        /* emulated Canon stock/shutter state */
    sl_gui_coexist_t co;            /* GUI ownership model and its authority */
    sl_cx_t cx;                     /* coexistence policy over the composite platform */

    /* display witness: models a Canon task preempting SL between rows */
    int may_draw, bad_draws;
    unsigned long rows;
    unsigned long revoke_at_rows;
    int revoke_kind;                /* 0 none, 1 Canon GUI, 2 shutter full */
    int revoked;
    unsigned long presents_at_revoke;
    int power_rc, grants_at_power, owner_at_power;   /* revoke_kind 3 */
} world_t;

static world_t W;

static sl_status_t w_arena_init(void *c, SlArena *a, size_t n, SlAllocClass k) {
    world_t *w = (world_t *)c;
    return w->adpf.arena_init(w->adpf.ctx, a, n, k);
}
static void w_arena_release(void *c, SlArena *a) {
    world_t *w = (world_t *)c;
    w->adpf.arena_release(w->adpf.ctx, a);
}
static void w_log(void *c, const char *m) {
    world_t *w = (world_t *)c;
    w->adpf.log(w->adpf.ctx, m);
}
static sl_contract_version_t w_version(void *c) {
    world_t *w = (world_t *)c;
    return w->adpf.contract_version(w->adpf.ctx);
}

/* The adapter's capabilities, plus a SIMULATED mounted-filesystem graft. Display, input,
 * memory and everything disabled stay exactly as the adapter reports them. The graft exists
 * to prove the coexist policy strips storage even when the layer below could serve it: in
 * concurrent mode no Canon file/card interlock exists (R-29), so the policy must withhold it
 * (W5). */
static void w_caps(void *c, SlCapabilitySet *out) {
    world_t *w = (world_t *)c;
    w->adpf.get_capabilities(w->adpf.ctx, out);
    if (!out || out->struct_size < sizeof(*out)) return;
    out->flags |= SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_READ_AT | SL_CAP_FILE_SYNC;
    out->storage_flags |= SL_STORAGE_FS_MOUNTED | SL_STORAGE_NAMESPACE_SAFE;
    out->max_path_bytes = MEMFS_NAME_MAX;
}

static sl_status_t w_present(void *c, const SlFrame *f, int x, int y, int pw, int ph) {
    world_t *w = (world_t *)c;
    sl_status_t st;
    if (!w->may_draw) w->bad_draws++;
    st = w->adpf.display_present_rect(w->adpf.ctx, f, x, y, pw, ph);
    if (st != SL_OK) return st;
    w->rows++;
    if (!w->revoked && w->revoke_at_rows && w->rows == w->revoke_at_rows) {
        w->revoked = 1;
        w->presents_at_revoke = w->ad.present_calls;
        w->may_draw = 0;
        if (w->revoke_kind == 1) {
            /* Canon's GUI task preempts SL between two rows: the GUI model and the
             * policy both learn about it. */
            sl_gui_coexist_revoke(&w->co, &w->stock, "Canon dialog");
            sl_cx_notify(&w->cx, SL_CX_EV_CANON_GUI);
        } else if (w->revoke_kind == 2) {
            /* A shutter key interrupts SL mid-frame; photography wins. */
            (void)sl_cx_filter_key(&w->cx, SL_INPUT_SHUTTER_FULL);
            sl_gui_coexist_event(&w->co, &w->stock, SL_GUI_COEX_SHUTTER_FULL);
        } else if (w->revoke_kind == 3) {
            /* The power switch: Canon's 0x5C handler (MainCtrl, priority 21) preempts SL
             * inside sl_rt_step and calls the synchronous power-off. SL's step is
             * suspended here and resumes after the handler returns (SL-015). */
            w->power_rc = sl_cx_power_off(&w->cx);
            w->grants_at_power = w->ad.grants_live;
            w->owner_at_power = sl_gui_display_owner(sl_cx_display(&w->cx));
        }
    }
    return st;
}

static sl_status_t w_poll(void *c, SlInputEvent *out, uint32_t *ts) {
    world_t *w = (world_t *)c;
    return w->adpf.poll_input_event(w->adpf.ctx, out, ts);
}

static sl_file_t w_open(void *c, const char *p, SlFileMode m) {
    world_t *w = (world_t *)c;
    return memfs_open(&w->fs, p, m);
}
static sl_status_t w_close(void *c, sl_file_t f) { return memfs_close(&((world_t *)c)->fs, f); }
static sl_status_t w_read(void *c, sl_file_t f, void *b, size_t n, size_t *r) {
    return memfs_read(&((world_t *)c)->fs, f, b, n, r);
}
static sl_status_t w_write(void *c, sl_file_t f, const void *b, size_t n, size_t *put) {
    return memfs_write(&((world_t *)c)->fs, f, b, n, put);
}
static sl_status_t w_read_at(void *c, sl_file_t f, uint64_t o, void *b, size_t n, size_t *r) {
    return memfs_read_at(&((world_t *)c)->fs, f, o, b, n, r);
}
static sl_status_t w_sync(void *c, sl_file_t f) { return memfs_sync(&((world_t *)c)->fs, f); }
static sl_status_t w_exists(void *c, const char *p) { return memfs_exists(&((world_t *)c)->fs, p); }
static sl_status_t w_remove(void *c, const char *p) { return memfs_remove(&((world_t *)c)->fs, p); }

static void setup(void) {
    sl_30d_services_t svc;
    memset(&W, 0, sizeof(W));
    sl_30d_emu_init(&W.emu);
    memset(&W.ad, 0, sizeof(W.ad));
    svc = sl_30d_emu_services(&W.emu);
    if (sl_30d_init(&W.ad, &svc) != SL_OK) { printf("setup: adapter init failed\n"); return; }
    W.adpf = sl_30d_platform(&W.ad);
    memfs_init(&W.fs);

    W.pf.ctx = &W;
    W.pf.contract_version = w_version;
    W.pf.get_capabilities = w_caps;
    W.pf.arena_init = w_arena_init;
    W.pf.arena_release = w_arena_release;
    W.pf.display_present_rect = w_present;
    W.pf.poll_input_event = w_poll;
    W.pf.file_open = w_open;
    W.pf.file_close = w_close;
    W.pf.file_read = w_read;
    W.pf.file_write = w_write;
    W.pf.file_read_at = w_read_at;
    W.pf.file_sync = w_sync;
    W.pf.file_exists = w_exists;
    W.pf.file_remove = w_remove;
    W.pf.log = w_log;

    sl_gui_platform_init(&W.stock);
    sl_gui_coexist_init(&W.co, &W.stock);
    sl_cx_init_with_display(&W.cx, &W.pf, sl_gui_coexist_display(&W.co));
    sl_30d_bind_display(&W.ad, sl_gui_coexist_display(&W.co));   /* the pixel layer re-checks it */
}

static void teardown(void) {
    if (W.cx.rt.running) sl_rt_shutdown(&W.cx.rt);
    if (W.ad.running) sl_30d_shutdown(&W.ad);
}

/* ---- deterministic event routing: MainCtrl -> policy, then stock/GUI ---- */

static void stock_event(sl_gui_coex_event_t ev) {
    (void)sl_gui_coexist_event(&W.co, &W.stock, ev);
}

static void stock_open_menu(void) {
    if (!W.stock.menu.open) stock_event(SL_GUI_COEX_MENU);
}

/* MainCtrl's JUMP: the policy decides; a JUMP it passes is Canon's own. */
static int jump(void) {
    if (sl_cx_jump(&W.cx, W.stock.playback)) return 1;
    stock_event(SL_GUI_COEX_JUMP);
    return 0;
}

static void enter_sl(void) {
    unsigned inputs = W.stock.menu.input_count;
    CHECK(jump() == 1);                                      /* JUMP opens SL */
    CHECK(sl_cx_state(&W.cx) == SL_CX_FOREGROUND);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_SL);
    CHECK(W.stock.menu.input_count == inputs);              /* Canon saw no key */
    W.may_draw = 1;
}

static void exit_sl(void) {
    W.may_draw = 0;
    CHECK(jump() == 1);                                      /* JUMP closes SL */
}

static void shutter(sl_gui_coex_event_t ev) {
    W.may_draw = 0;
    CHECK(sl_cx_filter_key(&W.cx, ev == SL_GUI_COEX_SHUTTER_FULL
                               ? SL_INPUT_SHUTTER_FULL : SL_INPUT_SHUTTER_HALF) == 0);
    stock_event(ev);
}

static void shoot_end(void) {
    W.stock.shutter = SL_GUI_SHUTTER_IDLE;
    W.stock.shots++;
    sl_cx_notify(&W.cx, SL_CX_EV_SHOOT_END);
}

static void dirty_config(void) {
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_SET) == 1);       /* Emulsion tile */
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_SET) == 1);       /* Profile detail */
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_DOWN) == 1);      /* next profile */
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_MENU) == 1);      /* detail -> tile (BACK) */
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_MENU) == 1);      /* tile -> home (BACK) */
    (void)sl_cx_iterate(&W.cx);
    CHECK(W.cx.rt.cfg_dirty == 1);
}

static int clean(void) {
    return W.ad.grants_live == 0 && W.ad.used == 0 && W.cx.rt.running == 0 &&
           memfs_open_files(&W.fs) == 0 && W.emu.lock_depth == 0 &&
           W.emu.lock_errors == 0 && W.emu.display_begin_calls == W.emu.display_end_calls;
}

/* ---- W1: one authority, one transition ---- */

static void test_authority_unit(void) {
    sl_gui_display_t d;
    printf("one display authority\n");
    sl_gui_display_init(&d);
    CHECK(sl_gui_display_owner(&d) == SL_GUI_OWNER_STOCK);
    CHECK(sl_gui_display_changes(&d) == 0);
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_STOCK) == 0);
    CHECK(sl_gui_display_changes(&d) == 0);                  /* duplicate not counted */
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_SL) == 1);
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_SL) == 0);
    CHECK(sl_gui_display_changes(&d) == 1);
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_NONE) == 0);
    CHECK(sl_gui_display_owner(&d) == SL_GUI_OWNER_SL);
    CHECK(sl_gui_display_changes(&d) == 1);
    CHECK(sl_gui_display_grant(&d, SL_GUI_OWNER_STOCK) == 1);
    CHECK(sl_gui_display_changes(&d) == 2);
    CHECK(sl_gui_display_owner(NULL) == SL_GUI_OWNER_NONE);
    CHECK(sl_gui_display_changes(NULL) == 0);
}

/* ---- wiring and capabilities ---- */

static void test_wiring(void) {
    printf("wiring\n");
    setup();
    CHECK(W.ad.running && W.ad.grants_live == 0);
    CHECK(sl_cx_display(&W.cx) == sl_gui_coexist_display(&W.co));   /* one authority */
    CHECK(sl_cx_state(&W.cx) == SL_CX_WAIT_CANON);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);

    {
        SlCapabilitySet c;
        memset(&c, 0, sizeof(c));
        c.struct_size = sizeof(c);
        W.cx.pf.get_capabilities(W.cx.pf.ctx, &c);
        CHECK(c.display_width == 320 && c.display_height == 240);
        CHECK((c.flags & (SL_CAP_DISPLAY | SL_CAP_INPUT)) == (SL_CAP_DISPLAY | SL_CAP_INPUT));
        CHECK((c.flags & (SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_CREATE_EXCL)) == 0);
        CHECK((c.storage_flags & (SL_STORAGE_FS_MOUNTED | SL_STORAGE_NAMESPACE_SAFE |
                                  SL_STORAGE_CAPTURE_ARBITRATED | SL_STORAGE_EXCLUSIVE_CREATE |
                                  SL_STORAGE_DURABLE_SYNC | SL_STORAGE_ATOMIC_RENAME)) == 0);
        CHECK(c.max_path_bytes == 0);
        CHECK(c.ram_budget_bytes == SL_30D_EMU_RESERVE_MAX);
        CHECK(c.has_live_view == 0 && (c.flags & SL_CAP_RAW_CAPTURE) == 0);
    }

    /* Before CANON_READY the policy makes no platform call and opens no session. */
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(!W.cx.rt.running && W.ad.grants_live == 0 && W.emu.display_begin_calls == 0);

    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(!W.cx.rt.running && W.ad.grants_live == 0);
    teardown();
}

/* ---- W5/W6: a normal session opens, draws, consumes a key and cleans up ---- */

static void test_session(void) {
    uint8_t fb[SL_GUI_FB_SIZE];
    int focus;
    printf("normal session\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();

    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.cx.rt.running && W.cx.sessions == 1 && W.cx.rt.frames == 1);
    CHECK(W.ad.grants_live == 1 && W.ad.used == W.cx.rt.session_bytes);
    CHECK(W.emu.display_begin_calls > 0 &&
          W.emu.display_begin_calls == W.emu.display_end_calls);
    CHECK(W.emu.lock_depth == 0 && W.emu.lock_max == 1 && W.bad_draws == 0);

    focus = W.cx.rt.gui->home_focus;
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_DOWN) == 1);
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.cx.rt.gui->home_focus == focus + 1 && W.cx.rt.frames == 2);

    exit_sl();
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(clean());
    CHECK(W.cx.faults == 0 && W.cx.sessions == 1);

    /* The GUI model's render gate reads the same authority and refuses for stock. */
    memset(fb, 0x5A, sizeof(fb));
    CHECK(sl_gui_coexist_render_rgb(&W.co, fb) == 0);
    {
        int changed = 0;
        for (size_t i = 0; i < sizeof(fb); i++) if (fb[i] != 0x5A) { changed = 1; break; }
        CHECK(!changed);
    }
    teardown();
}

/* ---- W2: Canon revokes the display between two rows ---- */

static void test_async_revocation(void) {
    printf("asynchronous display revocation\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    W.revoke_at_rows = 20;
    W.revoke_kind = 1;

    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.revoked == 1 && W.rows == 20);
    CHECK(W.ad.present_calls == 20);                 /* no adapter write after revocation */
    CHECK(W.presents_at_revoke == 20);
    CHECK(W.bad_draws == 0);                        /* nothing reached Canon's screen */
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    CHECK(W.cx.last == SL_ERR_BUSY && W.cx.faults == 1);
    CHECK(W.cx.refused_presents > 0);
    CHECK(W.emu.lock_depth == 0 && W.emu.lock_errors == 0);
    CHECK(W.emu.display_begin_calls == W.emu.display_end_calls);

    /* The session closes on the next pass; no grant, file or lock survives. */
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(clean());
    CHECK(W.fs.writes == 0);                        /* nothing dirty, nothing written */

    /* Recovery: a later entry is allowed and starts a fresh session. */
    enter_sl();
    W.revoke_at_rows = 0;
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.cx.rt.running && W.cx.sessions == 2);
    exit_sl();
    (void)sl_cx_iterate(&W.cx);
    CHECK(clean());
    teardown();
}

/* ---- W3: the owner gate refuses even before the policy reconciles ---- */

static void test_owner_gate(void) {
    static const uint8_t px[3] = { 0, 0, 0 };
    SlFrame f;
    unsigned long presents;
    printf("bare ownership revocation\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.cx.rt.running);

    /* Only the authority changes here: the policy state still says FOREGROUND. */
    CHECK(sl_gui_coexist_revoke(&W.co, &W.stock, "Canon dialog") == SL_GUI_COEX_OK);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    CHECK(W.cx.state == SL_CX_FOREGROUND && sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    W.may_draw = 0;

    /* Keys are Canon's as soon as the authority says so, before any reconcile. */
    {
        unsigned long consumed = W.cx.consumed;
        CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_DOWN) == 0);
        CHECK(W.cx.consumed == consumed);
    }

    presents = W.ad.present_calls;
    f.pixels = (void *)px; f.width = 1; f.height = 1; f.stride_bytes = 3;
    f.format = SL_PIXEL_FMT_RGB888;
    CHECK(W.cx.pf.display_present_rect(W.cx.pf.ctx, &f, 0, 0, 1, 1) == SL_ERR_BUSY);
    CHECK(W.ad.present_calls == presents);           /* the adapter was not called */

    /* The next step reconciles and closes the session without a step error. */
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    CHECK(W.cx.faults == 0);
    CHECK(clean());
    teardown();
}

/* ---- W4/W5: shutter priority ---- */

static void test_shutter_priority(void) {
    unsigned long steps, presents;
    unsigned long consumed;
    printf("shutter priority\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.cx.rt.running);

    /* Policy path alone: Canon reports the start, no stock control is routed through
     * the GUI model, and the policy itself must hand the LCD back. */
    sl_cx_notify(&W.cx, SL_CX_EV_SHOOT_BEGIN);
    CHECK(sl_cx_state(&W.cx) == SL_CX_YIELD && W.cx.shooting);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    shoot_end();
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    (void)sl_cx_iterate(&W.cx);
    CHECK(clean());

    /* Policy-only path: no stock handler is routed, so the policy itself must return the
     * display authority rather than relying on the GUI model to reclaim it. */
    stock_open_menu();
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_SHUTTER_HALF) == 0);
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND && !W.cx.shooting);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(clean());

    /* Now the routed full press: policy first, then the stock handler. A shutter key is not
     * a capture notification (K10): it passes to Canon and returns the screen, but it must
     * not fabricate SHOOT_BEGIN/YIELD. */
    stock_open_menu();
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.cx.rt.running);

    steps = W.cx.rt.steps;
    presents = W.ad.present_calls;
    consumed = W.cx.consumed;
    {
        shutter(SL_GUI_COEX_SHUTTER_FULL);
        CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND && !W.cx.shooting);
        CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
        CHECK(W.stock.shutter == SL_GUI_SHUTTER_EXPOSING);
        CHECK(!W.stock.menu.open);

        CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
        CHECK(W.cx.rt.steps == steps);               /* nothing more is drawn */
        CHECK(W.ad.present_calls == presents);
        CHECK(!W.cx.rt.running);                     /* the session was closed, not held */
    }

    /* Navigation is Canon's once SL has given the screen back. */
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_DOWN) == 0);
    CHECK(W.cx.consumed == consumed);

    /* Entry is refused while the shutter is busy. */
    CHECK(sl_gui_coexist_enter(&W.co, &W.stock) == SL_GUI_COEX_BUSY);

    shoot_end();
    CHECK(!W.cx.shooting);                            /* a key never started a capture */
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);   /* Canon keeps the LCD */
    CHECK(clean());

    /* A half press also returns the screen without claiming a capture. */
    stock_open_menu();
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    shutter(SL_GUI_COEX_SHUTTER_HALF);
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND && !W.cx.shooting);
    CHECK(W.stock.half_pressed == 1);
    CHECK(W.stock.shutter == SL_GUI_SHUTTER_IDLE);
    CHECK(W.stock.menu.open);
    shoot_end();
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    (void)sl_cx_iterate(&W.cx);
    CHECK(clean());
    teardown();
}

/* ---- W2/W4: a shutter key interrupts SL mid-frame ---- */

static void test_async_shutter_revocation(void) {
    unsigned long steps;
    printf("shutter interrupt mid-frame\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    W.revoke_at_rows = 10;
    W.revoke_kind = 2;

    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.revoked == 1 && W.rows == 10);
    CHECK(W.ad.present_calls == 10);
    CHECK(W.bad_draws == 0);
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND && !W.cx.shooting);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    CHECK(W.stock.shutter == SL_GUI_SHUTTER_EXPOSING);
    CHECK(W.emu.lock_depth == 0 && W.emu.lock_errors == 0);

    steps = W.cx.rt.steps;
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(W.cx.rt.steps == steps && !W.cx.rt.running);   /* session closed, no further draw */

    shoot_end();
    (void)sl_cx_iterate(&W.cx);
    CHECK(clean());
    teardown();
}

/* ---- W2/W5: a step error with the guest still on screen is a fault ---- */

static void test_display_fault(void) {
    printf("display fault releases the display\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.cx.rt.running);

    /* The draw context is gone (Canon's callback ended); the runtime's next redraw fails
     * while the policy still believes it is foreground. */
    W.emu.draw_context = 0;
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_DOWN) == 1);   /* force a redraw */
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    CHECK(W.cx.last == SL_ERR_BUSY && W.cx.faults == 1);

    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(W.ad.grants_live == 0 && W.ad.used == 0 && !W.cx.rt.running);
    CHECK(memfs_open_files(&W.fs) == 0 && W.emu.lock_depth == 0 && W.emu.lock_errors == 0);
    teardown();
}

/* ---- W5: power-off with and without a card write pending ---- */

static void test_power_off(void) {
    unsigned long writes;
    printf("power-off cleanup\n");

    /* Idle power-off: storage is withheld, so nothing is written; everything is released. */
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    dirty_config();
    CHECK(W.cx.rt.cfg_dirty == 1);
    sl_cx_notify(&W.cx, SL_CX_EV_POWER_OFF);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);   /* released at once */
    CHECK(sl_cx_state(&W.cx) != SL_CX_STOPPED);
    CHECK(sl_cx_iterate(&W.cx) == -1);
    CHECK(sl_cx_state(&W.cx) == SL_CX_STOPPED);
    CHECK(W.fs.writes == 0 && memfs_find(&W.fs, "SLCFG.A") == NULL);   /* no card access */
    CHECK(W.cx.storage_refused == 0);                /* nothing even asked below the gate */
    CHECK(clean());
    /* After STOPPED nothing changes. */
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    CHECK(jump() == 0);
    CHECK(sl_cx_state(&W.cx) == SL_CX_STOPPED && sl_cx_iterate(&W.cx) == -1);
    teardown();

    /* Power-off while Canon records: no card write, memory still released. */
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    dirty_config();
    writes = W.fs.writes;
    sl_cx_notify(&W.cx, SL_CX_EV_SHOOT_BEGIN);
    CHECK(W.cx.shooting && W.cx.rt.cfg_dirty == 1);
    sl_cx_notify(&W.cx, SL_CX_EV_POWER_OFF);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    CHECK(sl_cx_iterate(&W.cx) == -1);
    CHECK(sl_cx_state(&W.cx) == SL_CX_STOPPED);
    CHECK(W.fs.writes == writes);                    /* pending change dropped, not half-written */
    CHECK(clean());
    teardown();
}

/* ---- W7: the synchronous power-off owns shutdown, and never frees under a step ----
 * SL-016: the direct sl_cx_power_off path (Canon's 0x5C handler) must return the display
 * to Canon itself, not rely on a later iterate. SL-015: the handler can preempt SL inside
 * sl_rt_step; releasing the session there would free the arena and GUI the suspended step
 * is still using. The session is released by exactly one owner: the handler when SL is
 * outside a step, SL's own task (the next iterate) when the handler preempted a step. */

static void test_power_off_direct(void) {
    printf("synchronous power-off from the foreground\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS && W.cx.rt.running);
    W.may_draw = 0;                                  /* Canon owns the screen from here */
    CHECK(sl_cx_power_off(&W.cx) == 0);              /* no notification, no iterate first */
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    CHECK(W.cx.state == SL_CX_STOPPED);
    CHECK(clean());                                  /* SL was asleep: released at once */
    {   /* nothing SL still holds can draw on Canon's screen */
        SlFrame f = { W.emu.fb, 1, 1, 3, SL_PIXEL_FMT_RGB888 };
        unsigned long calls = W.ad.present_calls;
        CHECK(W.cx.pf.display_present_rect(W.cx.pf.ctx, &f, 0, 0, 1, 1) == SL_ERR_BUSY);
        CHECK(W.ad.present_calls == calls && W.bad_draws == 0);
    }
    CHECK(sl_cx_power_off(&W.cx) == -1 && sl_cx_iterate(&W.cx) == -1);
    CHECK(sl_cx_filter_key(&W.cx, SL_INPUT_DOWN) == 0);   /* every key is Canon's again */
    teardown();
}

static void test_power_off_preempts_step(void) {
    printf("power-off preempting a step (SL-015)\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    W.revoke_at_rows = 20;
    W.revoke_kind = 3;
    /* The suspended step resumes, refuses every later row, and the deferred release runs
     * inside the same iterate (rt_busy hand-over, SL-015); the task then exits. */
    CHECK(sl_cx_iterate(&W.cx) == -1);
    CHECK(W.revoked == 1 && W.power_rc == 0);
    CHECK(W.owner_at_power == SL_GUI_OWNER_STOCK);       /* display back inside the handler */
    CHECK(W.grants_at_power == 1);                       /* not freed under the live step */
    CHECK(W.ad.present_calls == 20 && W.bad_draws == 0); /* no row after the handler */
    CHECK(W.cx.state == SL_CX_STOPPED);
    CHECK(W.emu.lock_depth == 0 && W.emu.display_begin_calls == W.emu.display_end_calls);
    CHECK(clean());                                      /* one owner released it on the way out */
    CHECK(sl_cx_iterate(&W.cx) == -1);                   /* already stopped */
    CHECK(W.fs.writes == 0 && W.fs.opens == 0);
    teardown();
}

/* ---- JUMP in Canon's playback is Canon's image jump; elsewhere it toggles SL ---- */

static void test_playback_jump(void) {
    unsigned long steps;
    printf("playback keeps JUMP\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    W.stock.playback = 1;
    for (int i = 0; i < 4; i++) CHECK(jump() == 0);
    CHECK(W.stock.jumps == 4);                       /* every press reached Canon */
    CHECK(sl_cx_state(&W.cx) == SL_CX_BACKGROUND);
    CHECK(sl_gui_coexist_owner(&W.co) == SL_GUI_OWNER_STOCK);
    steps = W.cx.rt.steps;
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS && W.cx.rt.steps == steps);
    CHECK(W.ad.present_calls == 0 && clean());
    W.stock.playback = 0;                            /* Canon leaves playback */
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS && W.cx.rt.running);
    exit_sl();
    CHECK(W.stock.jumps == 4);                       /* SL's JUMPs never reached Canon */
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS && clean());
    teardown();
}

/* ---- W6: repeated sessions ---- */

static void test_repeated_sessions(void) {
    unsigned changes0, session_bytes = 0;
    printf("repeated sessions\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    changes0 = sl_gui_display_changes(sl_gui_coexist_display(&W.co));

    for (int i = 0; i < 64; i++) {
        enter_sl();
        CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
        CHECK(W.cx.rt.running && W.cx.sessions == (unsigned long)(i + 1));
        if (i == 0) session_bytes = W.cx.rt.session_bytes;
        CHECK(W.cx.rt.session_bytes == session_bytes);
        CHECK(W.ad.grants_live == 1 && W.ad.used == session_bytes);
        CHECK(W.emu.lock_depth == 0 && W.emu.display_begin_calls == W.emu.display_end_calls);
        dirty_config();
        exit_sl();
        CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
        CHECK(clean());
        CHECK(W.cx.faults == 0);
    }

    CHECK(W.cx.sessions == 64 && W.co.forced_exits == 0);
    /* Exactly one authority write per real transition: enter and exit, no duplicates. */
    CHECK(sl_gui_display_changes(sl_gui_coexist_display(&W.co)) == changes0 + 2u * 64u);
    CHECK(W.emu.cf_calls == 1);                      /* the card was probed once, at init */
    CHECK(W.ad.running && W.ad.grants_live == 0 && W.ad.used == 0);
    CHECK(W.ad.high_water == session_bytes && session_bytes > 0 &&
          session_bytes <= SL_30D_EMU_RESERVE_MAX);
    CHECK(W.emu.lock_max == 1 && W.emu.lock_errors == 0);
    CHECK(W.fs.writes == 0 && memfs_open_files(&W.fs) == 0);
    CHECK(memfs_find(&W.fs, "SLCFG.A") == NULL && memfs_find(&W.fs, "SLCFG.B") == NULL);
    teardown();
}

/* ---- configuration is not persisted in concurrent mode (storage withheld, R-29) ---- */

static void test_config_round_trip(void) {
    printf("configuration withheld in concurrent mode\n");
    setup();
    sl_cx_notify(&W.cx, SL_CX_EV_CANON_READY);
    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    dirty_config();
    CHECK(W.cx.rt.cfg.profile_index == 1);
    exit_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_IDLE_PERIOD_MS);
    CHECK(clean());
    CHECK(W.fs.writes == 0);
    CHECK(memfs_find(&W.fs, "SLCFG.A") == NULL);

    enter_sl();
    CHECK(sl_cx_iterate(&W.cx) == SL_CX_FG_PERIOD_MS);
    CHECK(W.cx.rt.cfg.profile_index == 0);           /* defaults: nothing was loaded back */
    CHECK(W.fs.opens == 0);                          /* the policy never let it open a file */
    exit_sl();
    (void)sl_cx_iterate(&W.cx);
    CHECK(clean());
    teardown();
}

int main(void) {
    printf("SIMULATED 30D services + in-memory storage; host-only, not camera evidence\n");
    test_authority_unit();
    test_wiring();
    test_session();
    test_async_revocation();
    test_owner_gate();
    test_shutter_priority();
    test_async_shutter_revocation();
    test_display_fault();
    test_power_off();
    test_power_off_direct();
    test_power_off_preempts_step();
    test_config_round_trip();
    test_playback_jump();
    test_repeated_sessions();
    printf("test_integrated: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
