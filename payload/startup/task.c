/* task.c -- Silver Lantern's normal-startup task.
 *
 * The task is created by the cold-start replay (boot.c) after Canon's usrRoot returns, at
 * priority 30. It runs the same coexistence policy as runtime/sl_coexist.c: in WAIT_CANON it
 * touches no platform service at all. The imaging runtime is linked on the host, not here;
 * sl_rt_* are labelled stubs so the policy's state machine is the real one.
 *
 * No framebuffer writes and no Canon object is waited on. GPLv2. Part of Silver Lantern. */
#include <string.h>
#include "sl_coexist.h"
#include "rom30d.h"

/* Exposed for tools/startup_lifecycle_emu.py, which reads them after one task step. */
sl_cx_t          sl_start_cx;
volatile unsigned sl_start_pf_calls;       /* any platform call counts here */
volatile unsigned sl_start_rt_init_calls;  /* FOREGROUND requested a runtime session */
volatile unsigned sl_start_steps;
volatile int      sl_start_state;
volatile int      sl_start_last_delay;

static sl_contract_version_t pf_version(void *c) {
    (void)c; sl_start_pf_calls++;
    sl_contract_version_t v = {0, 2};
    return v;
}
static void pf_caps(void *c, SlCapabilitySet *o) {
    (void)c; sl_start_pf_calls++;
    memset(o, 0, sizeof(*o));
    o->struct_size = sizeof(*o);
}
static sl_status_t pf_arena_init(void *c, SlArena *a, size_t n, SlAllocClass k) {
    (void)c; (void)a; (void)n; (void)k; sl_start_pf_calls++;
    return SL_ERR_NOMEM;
}
static void pf_arena_release(void *c, SlArena *a) { (void)c; (void)a; sl_start_pf_calls++; }
static sl_status_t pf_present(void *c, const SlFrame *f, int x, int y, int w, int h) {
    (void)c; (void)f; (void)x; (void)y; (void)w; (void)h; sl_start_pf_calls++;
    return SL_ERR_UNSUPPORTED;
}
static sl_status_t pf_poll(void *c, SlInputEvent *o, uint32_t *ts) {
    (void)c; (void)o; (void)ts; sl_start_pf_calls++;
    return SL_ERR_UNSUPPORTED;
}
static sl_file_t pf_open(void *c, const char *p, SlFileMode m) {
    (void)c; (void)p; (void)m; sl_start_pf_calls++;
    return -1;
}
static sl_status_t pf_close(void *c, sl_file_t f) { (void)c; (void)f; sl_start_pf_calls++; return SL_ERR_UNSUPPORTED; }
static sl_status_t pf_read(void *c, sl_file_t f, void *b, size_t n, size_t *r) {
    (void)c; (void)f; (void)b; (void)n; (void)r; sl_start_pf_calls++;
    return SL_ERR_UNSUPPORTED;
}
static sl_status_t pf_write(void *c, sl_file_t f, const void *b, size_t n, size_t *w) {
    (void)c; (void)f; (void)b; (void)n; (void)w; sl_start_pf_calls++;
    return SL_ERR_UNSUPPORTED;
}
static sl_status_t pf_read_at(void *c, sl_file_t f, uint64_t o, void *b, size_t n, size_t *r) {
    (void)c; (void)f; (void)o; (void)b; (void)n; (void)r; sl_start_pf_calls++;
    return SL_ERR_UNSUPPORTED;
}
static sl_status_t pf_sync(void *c, sl_file_t f) { (void)c; (void)f; sl_start_pf_calls++; return SL_ERR_UNSUPPORTED; }
static sl_status_t pf_exists(void *c, const char *p) { (void)c; (void)p; sl_start_pf_calls++; return SL_ERR_NOT_FOUND; }
static sl_status_t pf_remove(void *c, const char *p) { (void)c; (void)p; sl_start_pf_calls++; return SL_ERR_UNSUPPORTED; }
static void pf_log(void *c, const char *m) { (void)c; (void)m; sl_start_pf_calls++; }

/* Deliberately capability-free: the normal context's display, input and storage have not been
 * bound to a 30D adapter yet (R-23, R-24, R-26). */
static const sl_platform_t sl_start_pf = {
    .ctx = 0,
    .contract_version = pf_version,
    .get_capabilities = pf_caps,
    .arena_init = pf_arena_init,
    .arena_release = pf_arena_release,
    .display_present_rect = pf_present,
    .poll_input_event = pf_poll,
    .file_open = pf_open,
    .file_close = pf_close,
    .file_read = pf_read,
    .file_write = pf_write,
    .file_read_at = pf_read_at,
    .file_sync = pf_sync,
    .file_exists = pf_exists,
    .file_remove = pf_remove,
    .log = pf_log,
};

/* Labelled stubs: this payload installs the policy, not the 104 KB imaging runtime. */
sl_status_t sl_rt_init(sl_runtime_t *rt, const sl_platform_t *pf) {
    (void)rt; (void)pf; sl_start_rt_init_calls++;
    return SL_ERR_UNSUPPORTED;
}
sl_status_t sl_rt_step(sl_runtime_t *rt) { (void)rt; return SL_ERR_UNSUPPORTED; }
sl_status_t sl_rt_shutdown(sl_runtime_t *rt) { (void)rt; return SL_OK; }

/* Liveness probe for the no-platform-call check: it must move sl_start_pf_calls by one. */
void sl_start_probe_platform(void) { pf_log(0, "probe"); }

void *memset(void *d, int c, size_t n) {
    unsigned char *p = (unsigned char *)d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}

#define msleep(ms) ((int (*)(int))ROM_msleep)(ms)

void sl_task(void *arg) {
    (void)arg;
    sl_cx_init(&sl_start_cx, &sl_start_pf);
    for (;;) {
        int d = sl_cx_iterate(&sl_start_cx);
        sl_start_state = (int)sl_start_cx.state;
        sl_start_last_delay = d;
        if (d < 0) break;
        sl_start_steps++;
        msleep(d);
    }
    /* No taskDelete address is pinned for this context; stay quiet instead of returning. */
    for (;;) msleep(1000);
}
