/* platform.h — portable abstraction contract (Silver Lantern v0.1).
 *
 * Photography code depends on these signatures only; never on Canon firmware
 * addresses. The platform workstream implements them against the camera; this
 * workstream provides host-side test doubles (platform_host).
 *
 * Naming exception: the contract types (Frame, InputEvent, ExposureInfo, ...) predate the
 * sl_*_t convention and keep their PascalCase names; renaming them is not worth the churn.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_PLATFORM_H
#define SL_PLATFORM_H

#include <stdint.h>
#include <stddef.h>

typedef struct { uint8_t *pixels; int width, height, stride; int format; /* 0=YUV422,1=RGB */ } Frame;

int  platform_acquire_frame(Frame *out, int timeout_ms);
void platform_release_frame(Frame *f);
int  platform_frame_available(void);
int  platform_capture_raw(const char *path, int *out_w, int *out_h);

int  platform_display_init(void);
void platform_display_present(const Frame *f);
int  platform_display_width(void);
int  platform_display_height(void);

typedef enum { INPUT_NONE, INPUT_UP, INPUT_DOWN, INPUT_LEFT, INPUT_RIGHT, INPUT_SET, INPUT_MENU, INPUT_INFO } InputEvent;
InputEvent platform_poll_input(void);

int  platform_file_open(const char *path, int mode);   /* 0=read,1=write,2=append */
int  platform_file_write(int fd, const void *buf, int len);
int  platform_file_read(int fd, void *buf, int len);
void platform_file_close(int fd);
int  platform_file_exists(const char *path);

void *platform_malloc(size_t n);
void  platform_free(void *p);
size_t platform_free_ram(void);

void     platform_msleep(int ms);
uint32_t platform_ticks_ms(void);

typedef struct { int iso; int shutter_us; int aperture_x10; int wb_kelvin; } ExposureInfo;
int platform_get_exposure(ExposureInfo *out);

typedef struct {
    int has_live_view;
    int has_full_field_preview;
    int max_preview_fps;
    int raw_width, raw_height;
    size_t free_ram_bytes;
    int has_cf;
} CapabilitySet;
CapabilitySet platform_get_capabilities(void);

void platform_log(const char *fmt, ...);
void platform_report_error(int code, const char *msg);

#endif /* SL_PLATFORM_H */