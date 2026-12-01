# Platform Contract — Silver Lantern (v0.1, historical draft)

> **Superseded 2026-11-30 by v0.2.** The canonical specification is
> `docs/handover/PLATFORM_CONTRACT_V2.md`; the single versioned header is
> `runtime/sl_contract.h` (`SL_CONTRACT_MAJOR` = 0, `SL_CONTRACT_MINOR` = 2). Do not add
> interfaces here. The text below is kept as the v0.1 record only (SL-004).

Shared abstraction between the **Platform** workstream (camera-specific, this thread)
and the **Photography** workstream (portable engine). The photography engine depends on
this contract, never on Canon firmware addresses. Changes require coordination; version
the contract and bump on any breaking change.

## Versioning
- `v0.1` — initial draft, 2026-11-30. All interfaces provisional; no camera-side
  implementation exists yet (platform runtime is not functional).
- `v0.2` — current specification, 2026-11-30 (`docs/handover/PLATFORM_CONTRACT_V2.md`,
  header `runtime/sl_contract.h`). Supersedes this draft; the v0.2 additions have no
  camera-side implementation either.

## Capability reporting
Every implementation must report a `CapabilitySet`. Unavailable features (including
genuine Live View) must be reported as unavailable, never silently substituted with
simulated data. Simulated inputs must be explicitly labelled.

## Interfaces (C, portable signatures)

### 1. Frame acquisition
```c
typedef struct { uint8_t *pixels; int width, height, stride; int format; /* 0=YUV422,1=RGB */ } Frame;
int  platform_acquire_frame(Frame *out, int timeout_ms);   /* returns 0 on success */
void platform_release_frame(Frame *f);
int  platform_frame_available(void);                       /* 1 if a real sensor frame exists */
```
Note: on the 30D, full-field continuous readout is **unproven**. `platform_frame_available()` must return 0 until verified.

### 2. Still-image acquisition
```c
int platform_capture_raw(const char *path, int *out_w, int *out_h);  /* writes CR2 to path */
```

### 3. Display presentation
```c
int  platform_display_init(void);
void platform_display_present(const Frame *f);   /* 320x240 preview */
int  platform_display_width(void);
int  platform_display_height(void);
```

### 4. Input events
```c
typedef enum { INPUT_NONE, INPUT_UP, INPUT_DOWN, INPUT_LEFT, INPUT_RIGHT, INPUT_SET, INPUT_MENU, INPUT_INFO } InputEvent;
InputEvent platform_poll_input(void);
```

### 5. Storage operations
```c
int  platform_file_open(const char *path, int mode);   /* mode: 0=read,1=write,2=append */
int  platform_file_write(int fd, const void *buf, int len);
int  platform_file_read(int fd, void *buf, int len);
void platform_file_close(int fd);
int  platform_file_exists(const char *path);
```

### 6. Memory allocation
```c
void *platform_malloc(size_t n);
void  platform_free(void *p);
size_t platform_free_ram(void);   /* bytes available to the extension */
```

### 7. Timing
```c
void platform_msleep(int ms);
uint32_t platform_ticks_ms(void);
```

### 8. Camera exposure information
```c
typedef struct { int iso; int shutter_us; int aperture_x10; int wb_kelvin; } ExposureInfo;
int platform_get_exposure(ExposureInfo *out);
```

### 9. Camera capabilities
```c
typedef struct {
  int has_live_view;          /* 0 until proven on hardware */
  int has_full_field_preview;
  int max_preview_fps;
  int raw_width, raw_height;
  size_t free_ram_bytes;
  int has_cf;
} CapabilitySet;
CapabilitySet platform_get_capabilities(void);
```

### 10. Diagnostics and error reporting
```c
void platform_log(const char *fmt, ...);
void platform_report_error(int code, const char *msg);
```

## Ownership
- Platform workstream: implements all `platform_*` functions against Canon firmware.
- Photography workstream: calls only these functions; provides host-side test doubles.

## Simulated inputs
Host-side test frames must be labelled `SIMULATED` in filenames/logs and never presented as EOS 30D sensor output.