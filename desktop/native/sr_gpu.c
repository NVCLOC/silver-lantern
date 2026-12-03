/* sr_gpu.c — desktop bridge adapter for the optional Vulkan SR backend.
 * See sr_gpu.h.  No image processing happens here.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "sr_gpu.h"

#include <stdio.h>
#include <string.h>

#include "sr.h"

#if defined(SL_SR_ENABLE_VULKAN)
#include "sr_vk.h"
#endif

int sr_gpu_parse_backend(const char *name, int *backend) {
    if (!backend) return -1;
    if (!name || !*name || strcmp(name, "auto") == 0) {
        *backend = SL_SR_BACKEND_AUTO;
        return 0;
    }
    if (strcmp(name, "cpu") == 0) {
        *backend = SL_SR_BACKEND_CPU;
        return 0;
    }
    if (strcmp(name, "vulkan") == 0 || strcmp(name, "gpu") == 0) {
        *backend = SL_SR_BACKEND_VULKAN;
        return 0;
    }
    return -1;
}

const char *sr_gpu_backend_name(int backend) {
    switch (backend) {
    case SL_SR_BACKEND_VULKAN: return "vulkan";
    case SL_SR_BACKEND_CPU: return "cpu";
    default: return "auto";
    }
}

static void json_string(FILE *out, const char *s) {
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    fputc('"', out);
    while (*p) {
        switch (*p) {
        case '"': fputs("\\\"", out); break;
        case '\\': fputs("\\\\", out); break;
        case '\b': fputs("\\b", out); break;
        case '\f': fputs("\\f", out); break;
        case '\n': fputs("\\n", out); break;
        case '\r': fputs("\\r", out); break;
        case '\t': fputs("\\t", out); break;
        default:
            if (*p < 0x20) fprintf(out, "\\u%04x", (unsigned)*p);
            else fputc((int)*p, out);
            break;
        }
        p++;
    }
    fputc('"', out);
}

/* Vulkan encodes a version as major<<22 | minor<<12 | patch.  The probe may be
 * built without Vulkan headers, so decode it here rather than including them. */
static void version_string(unsigned v, char *buf, size_t cap) {
    if (v == 0) {
        snprintf(buf, cap, "-");
        return;
    }
    snprintf(buf, cap, "%u.%u.%u", (v >> 22) & 0x3ffu, (v >> 12) & 0x3ffu,
             v & 0xfffu);
}

int sr_gpu_probe_json(FILE *out) {
    if (!out) return -1;
#if defined(SL_SR_ENABLE_VULKAN)
    {
        sr_vk_device devs[16];
        char why[192];
        char version[32];
        int n, i, pass, recommended = -1;

        memset(devs, 0, sizeof(devs));
        why[0] = '\0';
        n = sr_vk_enumerate(devs, (int)(sizeof(devs) / sizeof(devs[0])), why,
                            sizeof(why));
        if (n > (int)(sizeof(devs) / sizeof(devs[0])))
            n = (int)(sizeof(devs) / sizeof(devs[0]));
        if (n < 0) n = 0;

        for (pass = 0; pass < 3 && recommended < 0; pass++) {
            for (i = 0; i < n; i++) {
                const char *t = devs[i].device_type;
                if (!devs[i].supported) continue;
                if ((pass == 0 && strcmp(t, "discrete") == 0) ||
                    (pass == 1 && strcmp(t, "integrated") == 0) ||
                    (pass == 2 && strcmp(t, "discrete") != 0 &&
                     strcmp(t, "integrated") != 0)) {
                    recommended = i;
                    break;
                }
            }
        }

        fputs("{\"compiled\":true,\"available\":", out);
        fputs(n > 0 ? "true" : "false", out);
        fputs(",\"loader_reason\":", out);
        json_string(out, why);
        fputs(",\"recommended_index\":", out);
        if (recommended >= 0) fprintf(out, "%d", devs[recommended].index);
        else fputs("null", out);
        fputs(",\"devices\":[", out);
        for (i = 0; i < n; i++) {
            fputs(i ? ",{" : "{", out);
            fprintf(out, "\"index\":%d,\"name\":", devs[i].index);
            json_string(out, devs[i].name);
            fputs(",\"type\":", out);
            json_string(out, devs[i].device_type);
            fprintf(out, ",\"supported\":%s,\"reason\":",
                    devs[i].supported ? "true" : "false");
            json_string(out, devs[i].reason);
            version_string(devs[i].api_version, version, sizeof(version));
            fputs(",\"api_version\":", out);
            json_string(out, version);
            version_string(devs[i].driver_version, version, sizeof(version));
            fputs(",\"driver_version\":", out);
            json_string(out, version);
            fprintf(out, ",\"heap_bytes\":%llu,\"max_storage_buffer_range\":%u,"
                         "\"compute_queue_families\":%d}",
                    (unsigned long long)devs[i].device_heap_bytes,
                    devs[i].max_storage_buffer_range,
                    devs[i].compute_queue_families);
        }
        fputs("]}", out);
        return ferror(out) ? -1 : 0;
    }
#else
    fputs("{\"compiled\":false,\"available\":false,\"loader_reason\":"
          "\"this build has no Vulkan backend (SL_SR_ENABLE_VULKAN is off)\","
          "\"recommended_index\":null,\"devices\":[]}", out);
    return ferror(out) ? -1 : 0;
#endif
}
