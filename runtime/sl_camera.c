/* sl_camera.c -- one simulated EOS 30D camera platform. See sl_camera.h.
 *
 * Host-only: the Canon side (services, menu, shutter, LCD) is SIMULATED; the Silver Lantern
 * runtime and GUI are the real portable components. GPLv2. Part of Silver Lantern.
 */
#include "sl_camera.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---- SIMULATED Canon screen ----
 * No font: the stock side is drawn as blocks, so a screenshot shows which owner has the LCD,
 * where the stock cursor is, and which shutter phase is active without pretending to be
 * Canon's real menu.
 */
#define CAM_BG_R 22
#define CAM_BG_G 24
#define CAM_BG_B 29

static void fb_fill(sl_simpf_t *s, int x0, int y0, int x1, int y1,
                    int r, int g, int b) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= SIM_FB_W) x1 = SIM_FB_W - 1;
    if (y1 >= SIM_FB_H) y1 = SIM_FB_H - 1;
    for (int y = y0; y <= y1; y++) {
        unsigned char *p = &s->fb[((size_t)y * SIM_FB_W + (size_t)x0) * 3];
        for (int x = x0; x <= x1; x++, p += 3) {
            p[0] = (unsigned char)r;
            p[1] = (unsigned char)g;
            p[2] = (unsigned char)b;
        }
    }
}

static void fb_outline(sl_simpf_t *s, int x0, int y0, int x1, int y1, int width,
                       int r, int g, int b) {
    for (int i = 0; i < width; i++) {
        fb_fill(s, x0 + i, y0 + i, x1 - i, y0 + i, r, g, b);
        fb_fill(s, x0 + i, y1 - i, x1 - i, y1 - i, r, g, b);
        fb_fill(s, x0 + i, y0 + i, x0 + i, y1 - i, r, g, b);
        fb_fill(s, x1 - i, y0 + i, x1 - i, y1 - i, r, g, b);
    }
}

static void shutter_lamp(int phase, int *r, int *g, int *b) {
    switch (phase) {
    case SL_GUI_SHUTTER_EXPOSING: *r = 222; *g = 158; *b = 44; break;
    case SL_GUI_SHUTTER_WRITING:  *r = 64;  *g = 132; *b = 214; break;
    default:                      *r = 58;  *g = 166; *b = 86; break;
    }
}

static void stock_render(sl_camera_t *cam) {
    sl_simpf_t *s = cam->sim;
    const sl_gui_platform_t *st = &cam->stock;
    int r, g, b;

    fb_fill(s, 0, 0, SIM_FB_W - 1, SIM_FB_H - 1, CAM_BG_R, CAM_BG_G, CAM_BG_B);
    /* Top plate with an ownership lamp: amber = stock menu, green = shooting. */
    fb_fill(s, 0, 0, SIM_FB_W - 1, 15, 44, 47, 54);
    fb_fill(s, 6, 2, 17, 13, st->menu.open ? 222 : 62, st->menu.open ? 168 : 164,
            st->menu.open ? 52 : 92);

    if (st->menu.open) {
        fb_fill(s, 24, 22, 295, 216, 34, 37, 43);
        for (int i = 0; i < st->menu.item_count && i < 8; i++) {
            int y0 = 30 + i * 22;
            int sel = i == st->menu.cursor;
            int sl_item = i == st->menu.sl_entry_item;
            if (sel)      fb_fill(s, 36, y0, 283, y0 + 15, 204, 160, 58);
            else if (sl_item) fb_fill(s, 36, y0, 283, y0 + 15, 64, 118, 176);
            else          fb_fill(s, 36, y0, 283, y0 + 15, 58, 62, 70);
            if (sel) fb_fill(s, 36, y0, 39, y0 + 15, 240, 240, 236);
            if (sl_item) fb_fill(s, 46, y0 + 4, 53, y0 + 11, 240, 240, 236);
        }
    } else {
        /* Viewfinder: the shooting screen Canon owns when its menu is closed. */
        fb_outline(s, 16, 23, 303, 204, 2, 92, 96, 104);
        fb_outline(s, 112, 76, 207, 163, 2, 120, 124, 132);
        fb_fill(s, 157, 118, 162, 121, 210, 210, 206);
        for (int i = 0; i < (int)cam->captures && i < 10; i++)
            fb_fill(s, 26 + i * 12, 188, 33 + i * 12, 195, 240, 200, 80);
    }

    shutter_lamp((int)st->shutter, &r, &g, &b);
    fb_fill(s, 16, 226, 303, 235, r, g, b);
}

/* ---- contract wrapper: the runtime's input and display are arbitrated here ---- */

static sl_contract_version_t cam_version(void *ctx) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.contract_version(c->base.ctx);
}

static void cam_caps(void *ctx, SlCapabilitySet *out) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    c->base.get_capabilities(c->base.ctx, out);
}

static sl_status_t cam_arena_init(void *ctx, SlArena *a, size_t bytes, SlAllocClass cls) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.arena_init(c->base.ctx, a, bytes, cls);
}

static void cam_arena_release(void *ctx, SlArena *a) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    c->base.arena_release(c->base.ctx, a);
}

/* Silver Lantern may not draw while Canon owns the LCD. A refused present is counted, so an
 * integration bug is visible instead of silently painting over the stock screen. */
static sl_status_t cam_display(void *ctx, const SlFrame *f, int x, int y, int w, int h) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    if (sl_gui_coexist_owner(&c->coexist) != SL_GUI_OWNER_SL) {
        c->refused_presents++;
        return SL_OK;
    }
    return c->base.display_present_rect(c->base.ctx, f, x, y, w, h);
}

/* The runtime never polls the simulated Canon controls: sl_camera_input arbitrates them. */
static sl_status_t cam_poll(void *ctx, SlInputEvent *out, uint32_t *out_timestamp_ms) {
    (void)ctx;
    if (!out) return SL_ERR_INVALID_ARG;
    *out = SL_INPUT_NONE;
    if (out_timestamp_ms) *out_timestamp_ms = 0;
    return SL_OK;
}

static sl_file_t cam_file_open(void *ctx, const char *path, SlFileMode mode) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.file_open(c->base.ctx, path, mode);
}

static sl_status_t cam_file_close(void *ctx, sl_file_t fd) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.file_close(c->base.ctx, fd);
}

static sl_status_t cam_file_read(void *ctx, sl_file_t fd, void *buf, size_t len, size_t *n) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.file_read(c->base.ctx, fd, buf, len, n);
}

static sl_status_t cam_file_write(void *ctx, sl_file_t fd, const void *buf, size_t len, size_t *n) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.file_write(c->base.ctx, fd, buf, len, n);
}

static sl_status_t cam_file_read_at(void *ctx, sl_file_t fd, uint64_t off, void *buf,
                                    size_t len, size_t *n) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.file_read_at(c->base.ctx, fd, off, buf, len, n);
}

static sl_status_t cam_file_sync(void *ctx, sl_file_t fd) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.file_sync(c->base.ctx, fd);
}

static sl_status_t cam_file_exists(void *ctx, const char *path) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.file_exists(c->base.ctx, path);
}

static sl_status_t cam_file_remove(void *ctx, const char *path) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    return c->base.file_remove(c->base.ctx, path);
}

static void cam_log(void *ctx, const char *msg) {
    sl_camera_t *c = (sl_camera_t *)ctx;
    c->base.log(c->base.ctx, msg);
}

/* ---- helpers ---- */

static void camera_log(sl_camera_t *cam, const char *fmt, ...) {
    char buf[SL_CAM_LOG_LEN];
    va_list ap;
    if (!cam->sim || !cam->sim->verbose) return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    printf("[SIMULATED camera] %s\n", buf);
}

static int to_coex(SlInputEvent ev, sl_gui_coex_event_t *out) {
    switch (ev) {
    case SL_INPUT_UP:           *out = SL_GUI_COEX_UP;           return 1;
    case SL_INPUT_DOWN:         *out = SL_GUI_COEX_DOWN;         return 1;
    case SL_INPUT_SET:          *out = SL_GUI_COEX_SET;          return 1;
    case SL_INPUT_MENU:         *out = SL_GUI_COEX_MENU;         return 1;
    case SL_INPUT_SHUTTER_HALF: *out = SL_GUI_COEX_SHUTTER_HALF; return 1;
    case SL_INPUT_SHUTTER_FULL: *out = SL_GUI_COEX_SHUTTER_FULL; return 1;
    default:                    return 0;
    }
}

/* A completed capture is written by the SIMULATED Canon firmware, not through the runtime's
 * contract: it is a camera-side card write, labelled in the demo's storage directory. */
static void stock_write_shot(sl_camera_t *cam) {
    char path[512];
    int n;
    if (!cam->sim->storage_dir) return;
    n = snprintf(path, sizeof(path), "%s/SIMULATED_SHOT_%04d.PPM",
                 cam->sim->storage_dir, cam->stock.shots);
    if (n < 0 || n >= (int)sizeof(path)) return;
    if (sl_simpf_write_ppm(cam->sim, path) == 0)
        camera_log(cam, "SIMULATED CF write SIMULATED_SHOT_%04d.PPM", cam->stock.shots);
    else
        camera_log(cam, "SIMULATED CF write failed");
}

static void stock_advance(sl_camera_t *cam) {
    if (cam->stock.shutter == SL_GUI_SHUTTER_EXPOSING) {
        if (cam->phase_left > 0) cam->phase_left--;
        if (cam->phase_left <= 0) {
            cam->stock.shutter = SL_GUI_SHUTTER_WRITING;
            cam->phase_left = SL_CAM_WRITE_STEPS;
            cam->redraw_stock = 1;
            camera_log(cam, "SIMULATED exposure complete; writing image");
        }
    } else if (cam->stock.shutter == SL_GUI_SHUTTER_WRITING) {
        if (cam->phase_left > 0) cam->phase_left--;
        if (cam->phase_left <= 0) {
            cam->stock.shutter = SL_GUI_SHUTTER_IDLE;
            cam->stock.shots++;
            cam->captures++;
            cam->redraw_stock = 1;
            camera_log(cam, "SIMULATED image %d recorded; shutter idle", cam->stock.shots);
            stock_write_shot(cam);
        }
    }
}

/* ---- API ---- */

sl_status_t sl_camera_start(sl_camera_t *cam, sl_simpf_t *sim) {
    sl_status_t st;
    if (!cam || !sim) return SL_ERR_INVALID_ARG;
    memset(cam, 0, sizeof(*cam));
    cam->sim = sim;
    cam->base = sl_simpf_platform(sim);
    cam->pf = cam->base;
    cam->pf.ctx = cam;
    cam->pf.contract_version = cam_version;
    cam->pf.get_capabilities = cam_caps;
    cam->pf.arena_init = cam_arena_init;
    cam->pf.arena_release = cam_arena_release;
    cam->pf.display_present_rect = cam_display;
    cam->pf.poll_input_event = cam_poll;
    cam->pf.file_open = cam_file_open;
    cam->pf.file_close = cam_file_close;
    cam->pf.file_read = cam_file_read;
    cam->pf.file_write = cam_file_write;
    cam->pf.file_read_at = cam_file_read_at;
    cam->pf.file_sync = cam_file_sync;
    cam->pf.file_exists = cam_file_exists;
    cam->pf.file_remove = cam_file_remove;
    cam->pf.log = cam_log;

    sl_gui_platform_init(&cam->stock);
    sl_gui_coexist_init(&cam->coexist, &cam->stock);
    st = sl_rt_init_gui(&cam->rt, &cam->pf, &cam->coexist.app);
    if (st != SL_OK) {
        camera_log(cam, "runtime did not start (%d)", (int)st);
        return st;
    }
    cam->running = 1;
    cam->redraw_stock = 1;
    camera_log(cam, "started: SIMULATED Canon 30D body, stock menu owns the LCD");
    return SL_OK;
}

sl_status_t sl_camera_input(sl_camera_t *cam, SlInputEvent ev) {
    sl_gui_coex_event_t ce;
    sl_gui_owner_t before, after;
    sl_gui_shutter_phase_t phase_before;
    if (!cam || !cam->running) return SL_ERR_INVALID_ARG;
    if (ev == SL_INPUT_NONE) return SL_OK;
    if (!to_coex(ev, &ce)) return SL_OK;   /* no role in either owner (INFO, dials, ...) */

    cam->inputs++;
    phase_before = cam->stock.shutter;
    before = sl_gui_coexist_owner(&cam->coexist);
    after = before;

    if (before == SL_GUI_OWNER_SL) {
        switch (ev) {
        case SL_INPUT_UP:
        case SL_INPUT_DOWN:
        case SL_INPUT_SET:
            sl_gui_coexist_event(&cam->coexist, &cam->stock, ce);
            sl_rt_sync_gui(&cam->rt);
            break;
        case SL_INPUT_MENU:
        case SL_INPUT_SHUTTER_HALF:
        case SL_INPUT_SHUTTER_FULL:
            sl_gui_coexist_event(&cam->coexist, &cam->stock, ce);
            after = sl_gui_coexist_owner(&cam->coexist);
            cam->redraw_stock = 1;
            camera_log(cam, "Canon reclaimed the LCD: %s", cam->coexist.status);
            break;
        default:
            return SL_OK;
        }
    } else {
        sl_gui_coexist_event(&cam->coexist, &cam->stock, ce);
        after = sl_gui_coexist_owner(&cam->coexist);
        if (after == SL_GUI_OWNER_SL) {
            sl_rt_sync_gui(&cam->rt);
            camera_log(cam, "Silver Lantern menu entered (%d); Canon menu remembered",
                       cam->coexist.entries);
        } else {
            cam->redraw_stock = 1;
        }
    }

    if (phase_before == SL_GUI_SHUTTER_IDLE && cam->stock.shutter == SL_GUI_SHUTTER_EXPOSING) {
        cam->phase_left = SL_CAM_EXPOSE_STEPS;
        cam->redraw_stock = 1;
        camera_log(cam, "SIMULATED shutter open (exposing)");
    }
    return SL_OK;
}

sl_status_t sl_camera_guest_back(sl_camera_t *cam) {
    if (!cam || !cam->running) return SL_ERR_INVALID_ARG;
    if (sl_gui_coexist_owner(&cam->coexist) != SL_GUI_OWNER_SL) return SL_OK;
    sl_gui_coexist_event(&cam->coexist, &cam->stock, SL_GUI_COEX_BACK);
    if (sl_gui_coexist_owner(&cam->coexist) != SL_GUI_OWNER_SL) {
        cam->redraw_stock = 1;
        camera_log(cam, "Silver Lantern menu closed at Home; Canon menu still open");
    } else {
        sl_rt_sync_gui(&cam->rt);
    }
    return SL_OK;
}

sl_status_t sl_camera_step(sl_camera_t *cam) {
    int n = 0;
    sl_status_t st;
    if (!cam || !cam->running) return SL_ERR_INVALID_ARG;

    while (n < SL_CAM_INPUTS_PER_STEP &&
           (cam->sim->keyq_pos < cam->sim->keyq_len ||
            cam->sim->script_pos < cam->sim->script_len)) {
        SlInputEvent ev = SL_INPUT_NONE;
        st = cam->base.poll_input_event(cam->base.ctx, &ev, NULL);
        if (st != SL_OK) return st;
        if (ev != SL_INPUT_NONE) {
            st = sl_camera_input(cam, ev);
            if (st != SL_OK) return st;
        }
        n++;
    }

    stock_advance(cam);

    if (sl_gui_coexist_owner(&cam->coexist) == SL_GUI_OWNER_SL)
        return sl_rt_step(&cam->rt);   /* renders the shared GUI through cam_display */

    if (cam->redraw_stock) {
        stock_render(cam);
        cam->redraw_stock = 0;
        cam->stock_frames++;
    }
    return SL_OK;
}

sl_status_t sl_camera_shutdown(sl_camera_t *cam) {
    sl_status_t st;
    if (!cam || !cam->running) return SL_OK;
    if (sl_gui_coexist_owner(&cam->coexist) == SL_GUI_OWNER_SL)
        (void)sl_gui_coexist_exit(&cam->coexist, &cam->stock, "Power off");
    st = sl_rt_shutdown(&cam->rt);
    cam->running = 0;
    cam->redraw_stock = 0;
    camera_log(cam, "power off: runtime stopped, save %d", (int)st);
    return st;
}
