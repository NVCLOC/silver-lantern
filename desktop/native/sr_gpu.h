/* sr_gpu.h — desktop bridge adapter for the optional Vulkan SR backend.
 *
 * The bridge and the sequence adapter speak the portable sl_sr_backend enum.
 * This file is the only desktop-side translation layer: it parses
 * auto|cpu|vulkan, renders the capability probe as JSON, and keeps Vulkan
 * headers out of bridge.c and sequence.c.
 *
 * When the bridge is built without SL_SR_ENABLE_VULKAN the same entry points
 * remain available and report the backend as unavailable with a reason.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DESKTOP_SR_GPU_H
#define SL_DESKTOP_SR_GPU_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns 0 and the sl_sr_backend value, or -1 for an unknown name.  NULL or
 * "" means "auto"; "gpu" is accepted as an alias for "vulkan". */
int sr_gpu_parse_backend(const char *name, int *backend);

/* Canonical lower-case name ("auto", "cpu", "vulkan"). */
const char *sr_gpu_backend_name(int backend);

/* Print one JSON object describing the compiled-in backend and every physical
 * Vulkan device.  No trailing newline; the caller writes the protocol line.
 * Returns 0 when the probe was produced (including a normal "unavailable"
 * result), -1 only on an output error. */
int sr_gpu_probe_json(FILE *out);

#ifdef __cplusplus
}
#endif

#endif /* SL_DESKTOP_SR_GPU_H */
