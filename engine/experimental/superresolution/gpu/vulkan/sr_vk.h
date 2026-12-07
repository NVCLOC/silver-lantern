/* sr_vk.h — optional Vulkan compute backend for the experimental
 * multi-frame super-resolution engine.
 *
 * This is GPU-specific code and lives outside engine/src.  It is compiled
 * only into desktop host tools that ask for it (SL_SR_ENABLE_VULKAN); the
 * embedded engine never sees a Vulkan type.  The backend accelerates the two
 * expensive reconstruction stages — the stage-A non-uniform splat and the
 * stage-B iterative back-projection — plus the edge-preserving
 * regularisation.  Source extraction, noise estimation and sRGB encoding stay
 * on the host so the numerical contract is unchanged.
 *
 * The entry point is deliberately tile-shaped: sr.c extracts one tile's
 * low-resolution supports and hands them here, and the backend returns the
 * encoded tile.  Anything unsupported (no loader, no ICD, no compute queue,
 * missing limits, allocation failure) is refused with a reason, and the
 * caller keeps its CPU path.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_SR_VK_H
#define SL_SR_VK_H

#include <stddef.h>
#include <stdint.h>

#include "sr.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int active;
    int x0, y0, bw, bh;         /* extracted low-resolution rectangle */
    const float *lin;           /* bw*bh*3 linear RGB, gain applied */
    const float *conf;          /* bw*bh confidence, or NULL */
    double ia, ib, itx;         /* reference -> frame inverse */
    double ic, id, ity;
    double fa, fb, ftx;         /* frame -> reference */
    double fc, fd, fty;
    float noise_w;              /* 1 / sigma^2 */
} sr_vk_frame_job;

typedef struct {
    int tx, ty, tw, th;         /* central output tile */
    int px0, py0, pw, ph;       /* padded high-resolution region */
    int nframes;
    int iterations;
    double scale;
    float kernel_sigma;         /* high-resolution pixels */
    float psf_sigma;            /* low-resolution pixels */
    float lambda;
    float relax;
    float edge;                 /* regularisation edge threshold */
    sr_vk_frame_job frames[SL_SR_MAX_FRAMES];
} sr_vk_job;

typedef struct {
    /* Source samples supplied to the tile.  The CPU path counts samples whose
     * forward projection reaches the padded tile; the GPU path reports the
     * extracted rectangle without re-running that projection on the host. */
    unsigned long long samples;
    unsigned char used[SL_SR_MAX_FRAMES];
} sr_vk_result;

/* One physical device as reported by sr_vk_enumerate().  No Vulkan type
 * appears here, so the desktop bridge can render capabilities without
 * including Vulkan headers. */
typedef struct {
    int index;                  /* Vulkan physical-device index */
    char name[256];
    const char *device_type;    /* "discrete", "integrated", "virtual", "cpu", "other" */
    unsigned api_version;       /* VkPhysicalDeviceProperties::apiVersion */
    unsigned driver_version;    /* VkPhysicalDeviceProperties::driverVersion */
    size_t device_heap_bytes;   /* sum of device-local heaps, 0 if unknown */
    unsigned max_storage_buffer_range;
    int compute_queue_families; /* queue families with compute */
    int supported;              /* meets this backend's limits */
    char reason[192];           /* why unsupported, or empty */
} sr_vk_device;

typedef struct {
    size_t peak_device_bytes;   /* peak backend device allocations */
    size_t device_heap_bytes;   /* device-local heap size, 0 if unknown */
    size_t budget_bytes;        /* enforced allocation cap for this context */
    const char *device_name;
    const char *device_type;    /* "discrete", "integrated", ... or NULL */
    unsigned driver_version;
    unsigned api_version;
    unsigned long long transfer_bytes;
    double transfer_seconds;    /* measured host-side staging copies */
} sr_vk_counters;

/* True when this build contains the Vulkan backend.  Runtime support is
 * checked by sr_vk_init. */
int sr_vk_available(void);

/* Enumerate physical devices without creating one.  This is the capability
 * probe: it loads the runtime, creates a temporary instance, and reports each
 * device (including why an unusable one fails the backend limits).  Returns
 * the number of devices found, or -1 when the loader/ICD/instance is
 * unavailable (with a reason).  `out` may be NULL to count only. */
int sr_vk_enumerate(sr_vk_device *out, int cap, char *why, size_t why_cap);

const char *sr_vk_device_type_name(int vk_device_type);

/* Per-context device-allocation budget in bytes; 0 restores the backend
 * default (256 MiB).  A tile whose allocations would exceed the budget is
 * refused with a reason and completed by the CPU caller. */
void sr_vk_set_budget(size_t bytes);

/* Why the last sr_vk_process_tile() failed, or an empty string. */
const char *sr_vk_last_error(void);

/* Initialize (or reuse) the backend for a physical device.  device_index < 0
 * prefers a discrete GPU, then an integrated one.  On failure returns 0 and
 * writes a human-readable reason.  A previous successful context is kept when
 * the request matches it. */
int sr_vk_init(int device_index, char *why, size_t why_cap);

const char *sr_vk_device_name(void);

/* Reconstruct and encode one tile.  Returns 0 on success, -1 if the backend
 * refused or failed this tile (the caller should continue on the CPU). */
int sr_vk_process_tile(const sr_vk_job *job, uint8_t *tile_rgb,
                       sr_vk_result *result);

void sr_vk_get_counters(sr_vk_counters *out);

void sr_vk_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* SL_SR_VK_H */
