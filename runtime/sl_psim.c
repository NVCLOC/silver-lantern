/* sl_psim.c -- see sl_psim.h. Host only. GPLv2. Part of Silver Lantern. */
#include "sl_psim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sl_input.h"   /* payload/text: 30D MPU key decode */
#include "sl_menu.h"    /* SL_BTN_* */

static void fill_rect(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t c)
{
    sl_psim_t *s = (sl_psim_t *)ctx;
    int x, y;

    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++) {
            uint8_t *p = s->fb + ((size_t)y * SL_GUI_WIDTH + x) * 3;
            p[0] = c.r; p[1] = c.g; p[2] = c.b;
        }
}

static void blit_span(void *ctx, int x, int y, const uint8_t *rgb, int n)
{
    sl_psim_t *s = (sl_psim_t *)ctx;

    memcpy(s->fb + ((size_t)y * SL_GUI_WIDTH + x) * 3, rgb, (size_t)n * 3);
}

static void *sim_alloc(void *ctx, size_t n)
{
    sl_psim_t *s = (sl_psim_t *)ctx;
    void *p;

    if (s->fail_alloc) {
        s->fail_alloc = 0;
        return NULL;
    }
    p = malloc(n);
    s->allocs_live += p != NULL;
    return p;
}

static void sim_release(void *ctx, void *p)
{
    sl_psim_t *s = (sl_psim_t *)ctx;

    if (!p) {
        s->misuse++;
        return;
    }
    s->allocs_live--;
    free(p);
}

static int display_open(void *ctx, sl_gui_backend_t *out)
{
    sl_psim_t *s = (sl_psim_t *)ctx;

    if (s->display_opened)
        s->misuse++;
    if (s->fail_display_open)
        return s->fail_display_open;
    s->display_opened = 1;
    out->ctx = s;
    out->fill_rect = fill_rect;
    out->blit_span = blit_span;
    return SL_OK;
}

static int display_present(void *ctx)
{
    sl_psim_t *s = (sl_psim_t *)ctx;

    if (!s->display_opened) {
        s->misuse++;
        return SL_ERR_INVALID_ARG;
    }
    s->presents++;
    return s->presents == s->fail_present_at ? SL_ERR_IO : SL_OK;
}

static void display_close(void *ctx)
{
    sl_psim_t *s = (sl_psim_t *)ctx;

    s->misuse += !s->display_opened;
    s->display_opened = 0;
}

static int input_open(void *ctx)
{
    sl_psim_t *s = (sl_psim_t *)ctx;

    if (s->input_opened)
        s->misuse++;
    if (s->fail_input_open)
        return s->fail_input_open;
    s->input_opened = 1;
    return SL_OK;
}

static InputEvent input_poll(void *ctx)
{
    sl_psim_t *s = (sl_psim_t *)ctx;
    InputEvent ev;

    if (!s->input_opened) {
        s->misuse++;
        return INPUT_NONE;
    }
    if (!s->q_count)
        return INPUT_NONE;
    ev = s->queue[s->q_head];
    s->q_head = (s->q_head + 1) % SL_PSIM_QUEUE;
    s->q_count--;
    return ev;
}

static void input_close(void *ctx)
{
    sl_psim_t *s = (sl_psim_t *)ctx;

    s->misuse += !s->input_opened;
    s->input_opened = 0;
}

/* SL-owned names only: one path component of [A-Za-z0-9._-], not starting with '.'. */
static int storage_path(void *ctx, const char *name, char *out, size_t cap)
{
    sl_psim_t *s = (sl_psim_t *)ctx;
    const char *c;
    int n;

    if (!s->root)
        return SL_ERR_UNSUPPORTED;
    if (!name || !name[0] || name[0] == '.')
        return SL_ERR_INVALID_ARG;
    for (c = name; *c; c++)
        if (!(*c == '.' || *c == '_' || *c == '-' || (*c >= '0' && *c <= '9') ||
              (*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z')))
            return SL_ERR_INVALID_ARG;
    n = snprintf(out, cap, "%s/%s", s->root, name);
    return n < 0 || (size_t)n >= cap ? SL_ERR_INVALID_ARG : SL_OK;
}

static void sim_log(void *ctx, const char *msg)
{
    sl_psim_t *s = (sl_psim_t *)ctx;

    s->logs++;
    snprintf(s->last_log, sizeof s->last_log, "%s", msg);
    if (getenv("SL_PSIM_VERBOSE"))
        fprintf(stderr, "[psim] %s\n", msg);
}

void sl_psim_init(sl_psim_t *s, sl_platform_adapter_t *pf)
{
    memset(s, 0, sizeof *s);
    memset(pf, 0, sizeof *pf);
    pf->ctx = s;
    pf->contract_major = SL_CONTRACT_MAJOR;
    pf->contract_minor = SL_CONTRACT_MINOR;
    pf->caps = SL_CAP_DISPLAY | SL_CAP_INPUT;
    pf->alloc = sim_alloc;
    pf->release = sim_release;
    pf->display_open = display_open;
    pf->display_present = display_present;
    pf->display_close = display_close;
    pf->input_open = input_open;
    pf->input_poll = input_poll;
    pf->input_close = input_close;
    pf->storage_path = storage_path;
    pf->log = sim_log;
}

int sl_psim_push(sl_psim_t *s, InputEvent ev)
{
    if (s->q_count == SL_PSIM_QUEUE)
        return -1;
    s->queue[(s->q_head + s->q_count) % SL_PSIM_QUEUE] = ev;
    s->q_count++;
    return 0;
}

/* sl_input_key reports through the global sl_input_event callback, so the target is global. */
static sl_psim_t *key_target;

void sl_input_event(int btn)
{
    static const InputEvent map[] = {
        [SL_BTN_UP] = INPUT_UP, [SL_BTN_DOWN] = INPUT_DOWN,
        [SL_BTN_SET] = INPUT_SET, [SL_BTN_BACK] = INPUT_MENU,
    };

    if (key_target && btn >= 0 && btn < (int)(sizeof map / sizeof map[0]))
        sl_psim_push(key_target, map[btn]);
}

void sl_psim_key(sl_psim_t *s, int code, int param)
{
    key_target = s;
    sl_input_key(code, param);
    key_target = NULL;
}
