/* platform_host.c — host-side test doubles for platform.h. GPLv2. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "platform_host.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PH_MAX_FILES 64

static FILE *ph_files[PH_MAX_FILES];
static InputEvent ph_q[256];
static int ph_qn = 0, ph_qi = 0;
static ExposureInfo ph_exp = { 100, 1000, 28, 5500 };
static size_t ph_free_ram = 1 << 20;

void platform_host_reset(void) {
    int i;
    for (i = 0; i < PH_MAX_FILES; i++) { if (ph_files[i]) fclose(ph_files[i]); ph_files[i] = NULL; }
    ph_qn = 0; ph_qi = 0;
    ph_exp.iso = 100; ph_exp.shutter_us = 1000; ph_exp.aperture_x10 = 28; ph_exp.wb_kelvin = 5500;
    ph_free_ram = 1 << 20;
}

void platform_host_set_input_queue(const InputEvent *q, int n) {
    if (n > 256) n = 256;
    if (q && n > 0) memcpy(ph_q, q, (size_t)n * sizeof(InputEvent));
    ph_qn = n; ph_qi = 0;
}

void platform_host_set_exposure(const ExposureInfo *e) {
    if (e) ph_exp = *e;
}

void platform_host_set_free_ram(size_t bytes) { ph_free_ram = bytes; }

int platform_acquire_frame(Frame *out, int timeout_ms) { (void)out; (void)timeout_ms; return -1; }
void platform_release_frame(Frame *f) { (void)f; }
int platform_frame_available(void) { return 0; }

int platform_capture_raw(const char *path, int *out_w, int *out_h) {
    (void)path;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    return -1;
}

int platform_display_init(void) { return 0; }
void platform_display_present(const Frame *f) { (void)f; }
int platform_display_width(void) { return 320; }
int platform_display_height(void) { return 240; }

InputEvent platform_poll_input(void) {
    if (ph_qi < ph_qn) return ph_q[ph_qi++];
    return INPUT_NONE;
}

int platform_file_open(const char *path, int mode) {
    const char *m = (mode == 0) ? "rb" : (mode == 1) ? "wb" : "ab";
    FILE *f = fopen(path, m);
    int i;
    if (!f) return -1;
    for (i = 0; i < PH_MAX_FILES; i++) {
        if (!ph_files[i]) { ph_files[i] = f; return i; }
    }
    fclose(f);
    return -1;
}

int platform_file_write(int fd, const void *buf, int len) {
    if (fd < 0 || fd >= PH_MAX_FILES || !ph_files[fd] || !buf || len < 0) return -1;
    return (int)fwrite(buf, 1, (size_t)len, ph_files[fd]);
}

int platform_file_read(int fd, void *buf, int len) {
    if (fd < 0 || fd >= PH_MAX_FILES || !ph_files[fd] || !buf || len < 0) return -1;
    return (int)fread(buf, 1, (size_t)len, ph_files[fd]);
}

void platform_file_close(int fd) {
    if (fd < 0 || fd >= PH_MAX_FILES) return;
    if (ph_files[fd]) { fclose(ph_files[fd]); ph_files[fd] = NULL; }
}

int platform_file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

void *platform_malloc(size_t n) { return malloc(n); }
void  platform_free(void *p) { free(p); }
size_t platform_free_ram(void) { return ph_free_ram; }

void platform_msleep(int ms) { usleep((useconds_t)(ms > 0 ? ms * 1000 : 0)); }

uint32_t platform_ticks_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

int platform_get_exposure(ExposureInfo *out) {
    if (!out) return -1;
    *out = ph_exp;
    return 0;
}

CapabilitySet platform_get_capabilities(void) {
    CapabilitySet c;
    c.has_live_view = 0;
    c.has_full_field_preview = 0;
    c.max_preview_fps = 0;
    c.raw_width = 3504;
    c.raw_height = 2336;
    c.free_ram_bytes = ph_free_ram;
    c.has_cf = 1;
    return c;
}

void platform_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void platform_report_error(int code, const char *msg) {
    fprintf(stderr, "platform error %d: %s\n", code, msg ? msg : "(null)");
}