/* sl_simpf.c -- SIMULATED Platform Contract v0.2. See sl_simpf.h. GPLv2. */
#define _POSIX_C_SOURCE 200809L   /* open(O_EXCL)/fdopen: host-only simulator, not the camera */
#include "sl_simpf.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sl_input.h"   /* payload/text: 30D MPU key decode */
#include "sl_menu.h"    /* SL_BTN_* */

#define SIM_PATH_MAX 64

static sl_contract_version_t sim_version(void *ctx) {
    sl_contract_version_t v;
    v.major = SL_CONTRACT_MAJOR;
    v.minor = ((sl_simpf_t *)ctx)->minor;
    return v;
}

static void sim_caps(void *ctx, SlCapabilitySet *out) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    uint32_t size = out->struct_size;
    if (size < sizeof(*out)) return;   /* older struct layout: report nothing */
    memset(out, 0, sizeof(*out));
    out->struct_size = size;
    out->flags = SL_CAP_DISPLAY | SL_CAP_INPUT | SL_CAP_LOGGING;
    out->display_width = SIM_FB_W;
    out->display_height = SIM_FB_H;
    out->display_formats = SL_FMT_RGB888;
    out->display_can_present_partial = 1;
    out->has_live_view = 0;            /* the 30D has none proven; the simulator does not fake it */
    if (s->storage_dir) {
        out->flags |= SL_CAP_FILE_READ | SL_CAP_FILE_WRITE | SL_CAP_FILE_READ_AT |
                      SL_CAP_FILE_SYNC | SL_CAP_FILE_CREATE_EXCL;
        out->has_cf = 1;
        /* One property per bit (SL-030): the simulator confines names to its directory and can
         * create-if-absent atomically; it has no Canon capture path to arbitrate and no proven
         * media durability. */
        out->storage_flags = SL_STORAGE_FS_MOUNTED | SL_STORAGE_NAMESPACE_SAFE |
                             SL_STORAGE_EXCLUSIVE_CREATE;
        out->max_path_bytes = SIM_PATH_MAX;
    }
    out->ram_budget_bytes = s->ram_budget;
    out->ram_budget_largest_block = s->ram_budget;
    out->allocator_mode = s->ram_budget ? SL_ALLOC_STATIC_ARENA : SL_ALLOC_NONE;
    out->input_flags = (1u << SL_INPUT_UP) | (1u << SL_INPUT_DOWN) | (1u << SL_INPUT_LEFT) |
                       (1u << SL_INPUT_RIGHT) | (1u << SL_INPUT_SET) | (1u << SL_INPUT_MENU) |
                       (1u << SL_INPUT_INFO);
    out->flags &= ~s->drop_caps;
}

static void sim_log(void *ctx, const char *msg) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    s->log_lines++;
    if (s->verbose) printf("[SIMULATED platform] %s\n", msg);
}

/* ---- memory: one budget across all live arenas ---- */

static sl_status_t sim_arena_init(void *ctx, SlArena *a, size_t bytes, SlAllocClass cls) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    if (!a || bytes == 0) return SL_ERR_INVALID_ARG;
    memset(a, 0, sizeof(*a));
    if (bytes > s->ram_budget - s->arena_live) return SL_ERR_NOMEM;   /* arena_live <= ram_budget */
    a->base = malloc(bytes);
    if (!a->base) return SL_ERR_NOMEM;
    a->size = bytes;
    a->cls = cls;
    s->arena_live += bytes;
    s->arenas_live++;
    if (s->arena_live > s->arena_peak) s->arena_peak = s->arena_live;
    return SL_OK;
}

static void sim_arena_release(void *ctx, SlArena *a) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    if (!a || !a->base) return;
    free(a->base);
    s->arena_live -= a->size;
    s->arenas_live--;
    memset(a, 0, sizeof(*a));
}

/* ---- display: validate, then copy into the simulated LCD ---- */

static sl_status_t sim_present_rect(void *ctx, const SlFrame *f, int x, int y, int w, int h) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    s->present_calls++;
    if (!f || !f->pixels || f->format != SL_PIXEL_FMT_RGB888 || w <= 0 || h <= 0 ||
        w > f->width || h > f->height || f->stride_bytes < w * 3 ||
        x < 0 || y < 0 || x > SIM_FB_W - w || y > SIM_FB_H - h) {
        s->present_rejects++;
        return f && f->format != SL_PIXEL_FMT_RGB888 ? SL_ERR_UNSUPPORTED : SL_ERR_INVALID_ARG;
    }
    for (int r = 0; r < h; r++)
        memcpy(&s->fb[((size_t)(y + r) * SIM_FB_W + (size_t)x) * 3],
               (const uint8_t *)f->pixels + (size_t)r * (size_t)f->stride_bytes, (size_t)w * 3u);
    return SL_OK;
}

/* ---- input: simulated physical controls -> logical events ---- */

static sl_status_t sim_poll(void *ctx, SlInputEvent *out, uint32_t *ts) {
    static const SlInputEvent map[] = {
        SL_INPUT_DOWN, SL_INPUT_UP, SL_INPUT_RIGHT, SL_INPUT_LEFT,
        SL_INPUT_SET, SL_INPUT_MENU, SL_INPUT_INFO, SL_INPUT_NONE
    };
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    if (!out) return SL_ERR_INVALID_ARG;
    *out = SL_INPUT_NONE;
    if (ts) *ts = (uint32_t)s->script_pos * 20u;
    if (s->keyq_pos < s->keyq_len) {
        *out = s->keyq[s->keyq_pos++];
        if (s->keyq_pos == s->keyq_len) s->keyq_pos = s->keyq_len = 0;   /* drained: room for new keys */
        return SL_OK;
    }
    if (s->script && s->script_pos < s->script_len) {
        sl_sim_control_t c = s->script[s->script_pos++];
        if ((unsigned)c < sizeof(map) / sizeof(map[0])) *out = map[c];
    }
    return SL_OK;
}

/* ---- storage: flat names in one host directory ---- */

static int sim_path(sl_simpf_t *s, const char *name, char *out) {
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= SIM_PATH_MAX || name[0] == '.') return 0;
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) return 0;
    }
    return snprintf(out, 512, "%s/%s", s->storage_dir, name) < 512;
}

static FILE *sim_fd(sl_simpf_t *s, sl_file_t fd) {
    return (fd >= 0 && fd < SIM_MAX_FILES) ? s->files[fd] : NULL;
}

static sl_file_t sim_open(void *ctx, const char *name, SlFileMode mode) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    char path[512];
    int fd;
    s->file_calls++;
    if (!s->storage_dir) return SL_ERR_UNSUPPORTED;
    if (mode != SL_FILE_READ && mode != SL_FILE_WRITE && mode != SL_FILE_CREATE_EXCL)
        return SL_ERR_UNSUPPORTED;
    if (!sim_path(s, name, path)) return SL_ERR_INVALID_ARG;
    for (fd = 0; fd < SIM_MAX_FILES && s->files[fd]; fd++) {}
    if (fd == SIM_MAX_FILES) return SL_ERR_BUSY;
    if (mode == SL_FILE_CREATE_EXCL) {
        int osfd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);   /* atomic create-if-absent */
        if (osfd < 0) return errno == EEXIST ? SL_ERR_EXISTS : SL_ERR_IO;
        s->files[fd] = fdopen(osfd, "wb");
        if (!s->files[fd]) { close(osfd); remove(path); return SL_ERR_IO; }
        return fd;
    }
    s->files[fd] = fopen(path, mode == SL_FILE_READ ? "rb" : "wb");
    if (!s->files[fd]) return mode == SL_FILE_READ ? SL_ERR_NOT_FOUND : SL_ERR_IO;
    return fd;
}

static sl_status_t sim_close(void *ctx, sl_file_t fd) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    FILE *f = sim_fd(s, fd);
    s->file_calls++;
    if (!f) return SL_ERR_INVALID_ARG;
    s->files[fd] = NULL;
    return fclose(f) == 0 ? SL_OK : SL_ERR_IO;
}

static sl_status_t sim_read(void *ctx, sl_file_t fd, void *buf, size_t len, size_t *got) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    FILE *f = sim_fd(s, fd);
    s->file_calls++;
    if (got) *got = 0;
    if (!f || !buf || !got) return SL_ERR_INVALID_ARG;
    *got = fread(buf, 1, len, f);
    return ferror(f) ? SL_ERR_IO : SL_OK;
}

/* pread semantics: the sequential position is unchanged. */
static sl_status_t sim_read_at(void *ctx, sl_file_t fd, uint64_t off, void *buf, size_t len, size_t *got) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    FILE *f = sim_fd(s, fd);
    long pos;
    s->file_calls++;
    if (got) *got = 0;
    if (!f || !buf || !got || off > (uint64_t)LONG_MAX) return SL_ERR_INVALID_ARG;
    pos = ftell(f);
    if (pos < 0 || fseek(f, (long)off, SEEK_SET) != 0) return SL_ERR_IO;
    *got = fread(buf, 1, len, f);
    if (fseek(f, pos, SEEK_SET) != 0 || ferror(f)) return SL_ERR_IO;   /* restore even after a read error */
    return SL_OK;
}

static sl_status_t sim_write(void *ctx, sl_file_t fd, const void *buf, size_t len, size_t *put) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    FILE *f = sim_fd(s, fd);
    size_t allow = len;
    s->file_calls++;
    if (put) *put = 0;
    if (!f || !buf || !put) return SL_ERR_INVALID_ARG;
    if (s->fail_write_after >= 0) {   /* simulated power loss / media failure */
        long room = s->fail_write_after - s->bytes_written;
        if (room <= 0) return SL_ERR_IO;
        if ((size_t)room < allow) allow = (size_t)room;
    }
    *put = fwrite(buf, 1, allow, f);
    s->bytes_written += (long)*put;
    if (ferror(f)) return SL_ERR_IO;
    return SL_OK;
}

static sl_status_t sim_sync(void *ctx, sl_file_t fd) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    FILE *f = sim_fd(s, fd);
    s->file_calls++;
    if (!f) return SL_ERR_INVALID_ARG;
    return fflush(f) == 0 ? SL_OK : SL_ERR_IO;
}

static sl_status_t sim_exists(void *ctx, const char *name) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    char path[512];
    FILE *f;
    s->file_calls++;
    if (!s->storage_dir) return SL_ERR_UNSUPPORTED;
    if (!sim_path(s, name, path)) return SL_ERR_INVALID_ARG;
    f = fopen(path, "rb");
    if (!f) return SL_ERR_NOT_FOUND;
    fclose(f);
    return SL_OK;
}

static sl_status_t sim_remove(void *ctx, const char *name) {
    sl_simpf_t *s = (sl_simpf_t *)ctx;
    char path[512];
    s->file_calls++;
    if (!s->storage_dir) return SL_ERR_UNSUPPORTED;
    if (!sim_path(s, name, path)) return SL_ERR_INVALID_ARG;
    if (remove(path) == 0) return SL_OK;
    return errno == ENOENT ? SL_ERR_NOT_FOUND : SL_ERR_IO;
}

/* ---- public ---- */

void sl_simpf_init(sl_simpf_t *s) {
    memset(s, 0, sizeof(*s));
    s->ram_budget = 64u * 1024u;   /* PLATFORM_RESOURCE_BUDGET.md heap target; unmeasured on camera */
    s->minor = SL_CONTRACT_MINOR;
    s->fail_write_after = -1;
}

sl_platform_t sl_simpf_platform(sl_simpf_t *s) {
    sl_platform_t p;
    p.ctx = s;
    p.contract_version = sim_version;
    p.get_capabilities = sim_caps;
    p.arena_init = sim_arena_init;
    p.arena_release = sim_arena_release;
    p.display_present_rect = sim_present_rect;
    p.poll_input_event = sim_poll;
    p.file_open = sim_open;
    p.file_close = sim_close;
    p.file_read = sim_read;
    p.file_write = sim_write;
    p.file_read_at = sim_read_at;
    p.file_sync = sim_sync;
    p.file_exists = sim_exists;
    p.file_remove = sim_remove;
    p.log = sim_log;
    return p;
}

int sl_simpf_open_files(const sl_simpf_t *s) {
    int n = 0;
    for (int i = 0; i < SIM_MAX_FILES; i++) n += s->files[i] != NULL;
    return n;
}

/* sl_input_key reports through the global sl_input_event callback, so the target is global. */
static sl_simpf_t *key_target;

void sl_input_event(int btn) {
    static const SlInputEvent map[] = {
        [SL_BTN_UP] = SL_INPUT_UP, [SL_BTN_DOWN] = SL_INPUT_DOWN,
        [SL_BTN_SET] = SL_INPUT_SET, [SL_BTN_BACK] = SL_INPUT_MENU,
    };
    if (key_target && btn >= 0 && btn < (int)(sizeof(map) / sizeof(map[0])) && key_target->keyq_len < SIM_KEYQ)
        key_target->keyq[key_target->keyq_len++] = map[btn];
}

void sl_simpf_key(sl_simpf_t *s, int code, int param) {
    key_target = s;
    sl_input_key(code, param);
    key_target = NULL;
}

int sl_simpf_write_ppm(const sl_simpf_t *s, const char *host_path) {
    FILE *f = fopen(host_path, "wb");
    int ok;
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", SIM_FB_W, SIM_FB_H);
    ok = fwrite(s->fb, 1, sizeof(s->fb), f) == sizeof(s->fb);
    return (fclose(f) == 0 && ok) ? 0 : -1;
}
