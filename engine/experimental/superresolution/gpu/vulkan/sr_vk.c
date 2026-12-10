/* sr_vk.c — Vulkan compute implementation of the optional SR backend.
 *
 * See sr_vk.h.  The host keeps extraction, noise estimation and sRGB
 * encoding; the device runs the stage-A splat, the stage-B residual and
 * back-projection, and the edge-preserving regulariser.  Everything is
 * submitted per tile with explicit staging copies so transfer cost is
 * measurable rather than hidden in a mapped buffer.
 *
 * GPLv2. Part of Silver Lantern.
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "sr_vk.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "color.h"
#include "vk_loader.h"

#if defined(_WIN32)
#include <windows.h>
#endif

#include "spirv/sr_stage_a_spv.h"
#include "spirv/sr_bp_residual_spv.h"
#include "spirv/sr_bp_accum_spv.h"
#include "spirv/sr_regularize_spv.h"

#define SR_VK_BINDINGS 7
#define SR_VK_FRAME_DESC_BYTES 128

typedef struct {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
} sr_vk_buffer;

typedef struct {
    int inited;
    int device_index;
    char device_name[256];
    char device_type[24];
    VkInstance instance;
    VkPhysicalDevice phys;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties memprops;
    uint32_t queue_family;
    VkDevice dev;
    VkQueue queue;
    VkCommandPool cmd_pool;
    VkCommandBuffer cmd;
    VkDescriptorSetLayout dsl;
    VkDescriptorPool dpool;
    VkDescriptorSet dset;
    VkPipelineLayout playout;
    VkPipeline pipe_stage_a;
    VkPipeline pipe_residual;
    VkPipeline pipe_accum;
    VkPipeline pipe_reg;
    VkFence fence;
    sr_vk_buffer frames;
    void *frames_map;
    sr_vk_buffer lin, conf, res, rw, xbuf, tmp, staging;
    void *staging_map;
    size_t allocated_bytes;
    size_t peak_device_bytes;
    size_t device_heap_bytes;
    unsigned driver_version;
    unsigned api_version;
    unsigned long long transfer_bytes;
    double transfer_seconds;
} sr_vk_ctx;

static sr_vk_ctx g;

/* The budget survives sr_vk_shutdown() so a caller can set it once. */
static size_t s_budget_bytes = 256u * 1024u * 1024u;
static char s_last_error[256];

static int vk_check_limits(const VkPhysicalDeviceProperties *p, int compute_families,
                           char *why, size_t cap);

typedef struct {
    int32_t px0, py0, pw, ph;
    float scale;
    float kernel_sigma;
    float support;
    float inv2s;
    float psf_hr;
    float lambda;
    float relax;
    float edge;
    int32_t frame_index;
    int32_t pad0, pad1;
} sr_vk_pc;

typedef struct {
    float inv0[4];
    float inv1[4];
    float fwd0[4];
    float fwd1[4];
    int32_t rect[4];
    int32_t flags[4];
    int32_t offs[4];
    int32_t pad[4];
} sr_vk_frame_gpu;

static int vk_fail(char *why, size_t cap, const char *fmt, ...) {
    va_list ap;
    if (why && cap) {
        va_start(ap, fmt);
        vsnprintf(why, cap, fmt, ap);
        va_end(ap);
    }
    return 0;
}

static void vk_set_last_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_last_error, sizeof(s_last_error), fmt, ap);
    va_end(ap);
}

static const char *vk_result_hint(VkResult rc) {
    switch (rc) {
    case VK_ERROR_INCOMPATIBLE_DRIVER:
        return " (no compatible Vulkan ICD/driver is installed or discoverable)";
    case VK_ERROR_OUT_OF_HOST_MEMORY:
        return " (out of host memory)";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return " (out of device memory)";
    case VK_ERROR_INITIALIZATION_FAILED:
        return " (driver initialization failed)";
    case VK_ERROR_DEVICE_LOST:
        return " (device lost)";
    default:
        return "";
    }
}

const char *sr_vk_last_error(void) { return s_last_error; }

const char *sr_vk_device_type_name(int t) {
    switch (t) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
    default: return "other";
    }
}

static double vk_now(void) {
#if defined(_WIN32)
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

static void vk_destroy_buffer(sr_vk_buffer *b) {
    if (b == &g.staging && g.staging_map && g.dev) {
        sl_vk.vkUnmapMemory(g.dev, g.staging.mem);
        g.staging_map = NULL;
    }
    if (b->buf && g.dev) sl_vk.vkDestroyBuffer(g.dev, b->buf, NULL);
    if (b->mem && g.dev) sl_vk.vkFreeMemory(g.dev, b->mem, NULL);
    if (b->size <= g.allocated_bytes) g.allocated_bytes -= (size_t)b->size;
    else {
        fprintf(stderr, "sr_vk: device accounting underflow (%zu < %zu); resetting\n",
                g.allocated_bytes, (size_t)b->size);
        g.allocated_bytes = 0;
    }
    memset(b, 0, sizeof(*b));
}

static int vk_memory_type(uint32_t bits, VkMemoryPropertyFlags want,
                          VkMemoryPropertyFlags avoid, uint32_t *out) {
    uint32_t i;
    for (i = 0; i < g.memprops.memoryTypeCount; i++) {
        if (!(bits & (1u << i))) continue;
        {
            VkMemoryPropertyFlags f = g.memprops.memoryTypes[i].propertyFlags;
            if ((f & want) == want && (f & avoid) == 0) {
                *out = i;
                return 0;
            }
        }
    }
    return -1;
}

/* host != 0 selects a coherent host-visible staging allocation, otherwise a
 * device-local storage allocation. */
static int vk_create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, int host,
                            sr_vk_buffer *b, char *why, size_t cap) {
    VkBufferCreateInfo bi;
    VkMemoryRequirements req;
    VkMemoryAllocateInfo ai;
    uint32_t type;
    VkMemoryPropertyFlags want = host ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VkMemoryPropertyFlags avoid = host ? 0 : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    int rc;
    if (size < 4) size = 4;
    memset(b, 0, sizeof(*b));
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    rc = sl_vk.vkCreateBuffer(g.dev, &bi, NULL, &b->buf);
    if (rc != VK_SUCCESS) return vk_fail(why, cap, "vkCreateBuffer failed (%d)", rc);
    sl_vk.vkGetBufferMemoryRequirements(g.dev, b->buf, &req);
    if (g.allocated_bytes + (size_t)req.size > s_budget_bytes) {
        vk_destroy_buffer(b);
        return vk_fail(why, cap,
                       "GPU memory budget is %zu bytes; this tile needs %zu bytes "
                       "(projected peak %zu bytes); raise the VRAM budget "
                       "(sl_sr_opts.vram_budget; desktop --vram-budget-mb) or the CPU backend",
                       s_budget_bytes, (size_t)req.size,
                       (g.allocated_bytes + (size_t)req.size));
    }
    if (g.device_heap_bytes &&
        g.allocated_bytes + (size_t)req.size > g.device_heap_bytes) {
        vk_destroy_buffer(b);
        return vk_fail(why, cap,
                       "device-local heap is %zu bytes; this tile would reach "
                       "%zu bytes; use the CPU backend",
                       g.device_heap_bytes,
                       (g.allocated_bytes + (size_t)req.size));
    }
    if (host &&
        vk_memory_type(req.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                           VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                       0, &type) == 0) {
        /* Cached coherent host memory is much faster for the staging copies
         * than a write-combined BAR on a discrete GPU. */
    } else if (vk_memory_type(req.memoryTypeBits, want, avoid, &type) != 0) {
        /* A discrete/limited heap may have no pure device-local type. */
        if (vk_memory_type(req.memoryTypeBits,
                           host ? want : (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
                           0, &type) != 0) {
            vk_destroy_buffer(b);
            return vk_fail(why, cap, "no suitable Vulkan memory type");
        }
    }
    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    rc = sl_vk.vkAllocateMemory(g.dev, &ai, NULL, &b->mem);
    if (rc != VK_SUCCESS) {
        vk_destroy_buffer(b);
        return vk_fail(why, cap, "vkAllocateMemory failed (%d) for %llu bytes",
                       rc, (unsigned long long)req.size);
    }
    rc = sl_vk.vkBindBufferMemory(g.dev, b->buf, b->mem, 0);
    if (rc != VK_SUCCESS) {
        vk_destroy_buffer(b);
        return vk_fail(why, cap, "vkBindBufferMemory failed (%d)", rc);
    }
    b->size = req.size;
    g.allocated_bytes += (size_t)req.size;
    if (g.allocated_bytes > g.peak_device_bytes)
        g.peak_device_bytes = g.allocated_bytes;
    return 1;
}

static int vk_ensure_buffer(sr_vk_buffer *b, VkDeviceSize need,
                            VkBufferUsageFlags usage, int host, char *why,
                            size_t cap) {
    if (b->buf && b->size >= need) return 1;
    vk_destroy_buffer(b);
    return vk_create_buffer(need, usage, host, b, why, cap);
}

static void vk_cleanup(void) {
    if (g.dev) sl_vk.vkDeviceWaitIdle(g.dev);
    if (g.frames_map && g.frames.mem)
        sl_vk.vkUnmapMemory(g.dev, g.frames.mem);
    g.frames_map = NULL;
    vk_destroy_buffer(&g.frames);
    vk_destroy_buffer(&g.lin);
    vk_destroy_buffer(&g.conf);
    vk_destroy_buffer(&g.res);
    vk_destroy_buffer(&g.rw);
    vk_destroy_buffer(&g.xbuf);
    vk_destroy_buffer(&g.tmp);
    vk_destroy_buffer(&g.staging);
    if (g.dev) {
        if (g.fence) sl_vk.vkDestroyFence(g.dev, g.fence, NULL);
        if (g.pipe_stage_a) sl_vk.vkDestroyPipeline(g.dev, g.pipe_stage_a, NULL);
        if (g.pipe_residual) sl_vk.vkDestroyPipeline(g.dev, g.pipe_residual, NULL);
        if (g.pipe_accum) sl_vk.vkDestroyPipeline(g.dev, g.pipe_accum, NULL);
        if (g.pipe_reg) sl_vk.vkDestroyPipeline(g.dev, g.pipe_reg, NULL);
        if (g.playout) sl_vk.vkDestroyPipelineLayout(g.dev, g.playout, NULL);
        if (g.dpool) sl_vk.vkDestroyDescriptorPool(g.dev, g.dpool, NULL);
        if (g.dsl) sl_vk.vkDestroyDescriptorSetLayout(g.dev, g.dsl, NULL);
        if (g.cmd_pool) sl_vk.vkDestroyCommandPool(g.dev, g.cmd_pool, NULL);
        sl_vk.vkDestroyDevice(g.dev, NULL);
    }
    if (g.instance) sl_vk.vkDestroyInstance(g.instance, NULL);
    memset(&g, 0, sizeof(g));
}

static int vk_create_pipeline(VkShaderModule module, VkPipeline *out,
                              char *why, size_t cap) {
    VkComputePipelineCreateInfo ci;
    VkPipelineShaderStageCreateInfo st;
    VkResult rc;
    memset(&st, 0, sizeof(st));
    st.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    st.module = module;
    st.pName = "main";
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    ci.stage = st;
    ci.layout = g.playout;
    rc = sl_vk.vkCreateComputePipelines(g.dev, VK_NULL_HANDLE, 1, &ci, NULL, out);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkCreateComputePipelines failed (%d)", rc);
    return 1;
}

static VkShaderModule vk_module(const uint32_t *code, uint32_t words) {
    VkShaderModuleCreateInfo ci;
    VkShaderModule m = VK_NULL_HANDLE;
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = (size_t)words * sizeof(uint32_t);
    ci.pCode = code;
    if (sl_vk.vkCreateShaderModule(g.dev, &ci, NULL, &m) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    return m;
}

static int vk_init_device(int device_index, char *why, size_t cap) {
    VkApplicationInfo ai;
    VkInstanceCreateInfo ici;
    VkPhysicalDevice *devs = NULL;
    uint32_t ndev = 0, i, chosen = 0;
    int found = 0;
    VkPhysicalDevice chosen_dev = VK_NULL_HANDLE;
    VkQueueFamilyProperties *qprops = NULL;
    uint32_t nq = 0, qfam = 0;
    int have_queue = 0;
    VkDeviceQueueCreateInfo qci;
    VkDeviceCreateInfo dci;
    float priority = 1.0f;
    VkCommandPoolCreateInfo cpi;
    VkCommandBufferAllocateInfo cbi;
    VkDescriptorSetLayoutBinding bind[SR_VK_BINDINGS];
    VkDescriptorSetLayoutCreateInfo dslci;
    VkDescriptorPoolSize psize;
    VkDescriptorPoolCreateInfo dpci;
    VkDescriptorSetAllocateInfo dsai;
    VkPushConstantRange pcrange;
    VkPipelineLayoutCreateInfo plci;
    VkFenceCreateInfo fci;
    VkShaderModule mod;
    VkResult rc;

    if (sl_vk_load(why, cap) != 0) return 0;

    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    ai.pApplicationName = "Silver Lantern SR";
    ai.applicationVersion = 1;
    ai.pEngineName = "silver-lantern";
    ai.engineVersion = 1;
    ai.apiVersion = VK_API_VERSION_1_0;
    memset(&ici, 0, sizeof(ici));
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &ai;
    rc = sl_vk.vkCreateInstance(&ici, NULL, &g.instance);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkCreateInstance failed (%d)%s", rc,
                       vk_result_hint(rc));

    rc = sl_vk.vkEnumeratePhysicalDevices(g.instance, &ndev, NULL);
    if (rc != VK_SUCCESS || ndev == 0)
        return vk_fail(why, cap, "no Vulkan physical devices");
    devs = (VkPhysicalDevice *)malloc((size_t)ndev * sizeof(*devs));
    if (!devs) return vk_fail(why, cap, "out of memory enumerating devices");
    rc = sl_vk.vkEnumeratePhysicalDevices(g.instance, &ndev, devs);
    if (rc != VK_SUCCESS) {
        free(devs);
        return vk_fail(why, cap, "vkEnumeratePhysicalDevices failed (%d)", rc);
    }

    if (device_index >= 0) {
        if ((uint32_t)device_index >= ndev) {
            free(devs);
            return vk_fail(why, cap,
                           "requested Vulkan device %d does not exist (%u found)",
                           device_index, ndev);
        }
        chosen = (uint32_t)device_index;
        chosen_dev = devs[chosen];
        found = 1;
    } else {
        int pass;
        for (pass = 0; pass < 3 && !found; pass++) {
            for (i = 0; i < ndev; i++) {
                VkPhysicalDeviceProperties p;
                sl_vk.vkGetPhysicalDeviceProperties(devs[i], &p);
                if ((pass == 0 && p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) ||
                    (pass == 1 && p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) ||
                    (pass == 2 && p.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
                     p.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)) {
                    chosen = i;
                    chosen_dev = devs[i];
                    found = 1;
                    break;
                }
            }
        }
    }
    free(devs);
    if (!found) return vk_fail(why, cap, "no usable Vulkan physical device");
    g.phys = chosen_dev;
    g.device_index = (int)chosen;
    sl_vk.vkGetPhysicalDeviceProperties(g.phys, &g.props);
    snprintf(g.device_name, sizeof(g.device_name), "%s", g.props.deviceName);
    snprintf(g.device_type, sizeof(g.device_type), "%s",
             sr_vk_device_type_name((int)g.props.deviceType));
    g.driver_version = g.props.driverVersion;
    g.api_version = g.props.apiVersion;

    {
        VkQueueFamilyProperties *qp = NULL;
        uint32_t nn = 0, q;
        int compute_families = 0;
        sl_vk.vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &nn, NULL);
        if (nn) {
            qp = (VkQueueFamilyProperties *)malloc((size_t)nn * sizeof(*qp));
            if (!qp) return vk_fail(why, cap, "out of memory enumerating queues");
            sl_vk.vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &nn, qp);
            for (q = 0; q < nn; q++)
                if (qp[q].queueFlags & VK_QUEUE_COMPUTE_BIT) compute_families++;
            free(qp);
        }
        if (!vk_check_limits(&g.props, compute_families, why, cap)) return 0;
    }

    sl_vk.vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &nq, NULL);
    if (nq == 0) return vk_fail(why, cap, "%s: no queue families", g.device_name);
    qprops = (VkQueueFamilyProperties *)malloc((size_t)nq * sizeof(*qprops));
    if (!qprops) return vk_fail(why, cap, "out of memory enumerating queues");
    sl_vk.vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &nq, qprops);
    for (i = 0; i < nq; i++) {
        if (qprops[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
            qfam = i;
            have_queue = 1;
            break;
        }
    }
    free(qprops);
    if (!have_queue)
        return vk_fail(why, cap, "%s: no compute queue", g.device_name);
    g.queue_family = qfam;

    memset(&qci, 0, sizeof(qci));
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = qfam;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    memset(&dci, 0, sizeof(dci));
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    rc = sl_vk.vkCreateDevice(g.phys, &dci, NULL, &g.dev);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkCreateDevice failed (%d)", rc);
    sl_vk.vkGetDeviceQueue(g.dev, qfam, 0, &g.queue);
    sl_vk.vkGetPhysicalDeviceMemoryProperties(g.phys, &g.memprops);
    for (i = 0; i < g.memprops.memoryHeapCount; i++) {
        if (g.memprops.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
            g.device_heap_bytes += (size_t)g.memprops.memoryHeaps[i].size;
    }

    memset(&cpi, 0, sizeof(cpi));
    cpi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = qfam;
    rc = sl_vk.vkCreateCommandPool(g.dev, &cpi, NULL, &g.cmd_pool);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkCreateCommandPool failed (%d)", rc);
    memset(&cbi, 0, sizeof(cbi));
    cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbi.commandPool = g.cmd_pool;
    cbi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbi.commandBufferCount = 1;
    rc = sl_vk.vkAllocateCommandBuffers(g.dev, &cbi, &g.cmd);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkAllocateCommandBuffers failed (%d)", rc);

    memset(bind, 0, sizeof(bind));
    for (i = 0; i < SR_VK_BINDINGS; i++) {
        bind[i].binding = i;
        bind[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bind[i].descriptorCount = 1;
        bind[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    memset(&dslci, 0, sizeof(dslci));
    dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dslci.bindingCount = SR_VK_BINDINGS;
    dslci.pBindings = bind;
    rc = sl_vk.vkCreateDescriptorSetLayout(g.dev, &dslci, NULL, &g.dsl);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkCreateDescriptorSetLayout failed (%d)", rc);

    memset(&psize, 0, sizeof(psize));
    psize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    psize.descriptorCount = SR_VK_BINDINGS;
    memset(&dpci, 0, sizeof(dpci));
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 1;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &psize;
    rc = sl_vk.vkCreateDescriptorPool(g.dev, &dpci, NULL, &g.dpool);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkCreateDescriptorPool failed (%d)", rc);
    memset(&dsai, 0, sizeof(dsai));
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = g.dpool;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &g.dsl;
    rc = sl_vk.vkAllocateDescriptorSets(g.dev, &dsai, &g.dset);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkAllocateDescriptorSets failed (%d)", rc);

    memset(&pcrange, 0, sizeof(pcrange));
    pcrange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pcrange.offset = 0;
    pcrange.size = sizeof(sr_vk_pc);
    memset(&plci, 0, sizeof(plci));
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &g.dsl;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcrange;
    rc = sl_vk.vkCreatePipelineLayout(g.dev, &plci, NULL, &g.playout);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkCreatePipelineLayout failed (%d)", rc);

    mod = vk_module(sr_stage_a_spv, sr_stage_a_spv_len);
    if (!mod) return vk_fail(why, cap, "stage_a shader module failed");
    if (!vk_create_pipeline(mod, &g.pipe_stage_a, why, cap)) {
        sl_vk.vkDestroyShaderModule(g.dev, mod, NULL);
        return 0;
    }
    sl_vk.vkDestroyShaderModule(g.dev, mod, NULL);
    mod = vk_module(sr_bp_residual_spv, sr_bp_residual_spv_len);
    if (!mod) return vk_fail(why, cap, "bp_residual shader module failed");
    if (!vk_create_pipeline(mod, &g.pipe_residual, why, cap)) {
        sl_vk.vkDestroyShaderModule(g.dev, mod, NULL);
        return 0;
    }
    sl_vk.vkDestroyShaderModule(g.dev, mod, NULL);
    mod = vk_module(sr_bp_accum_spv, sr_bp_accum_spv_len);
    if (!mod) return vk_fail(why, cap, "bp_accum shader module failed");
    if (!vk_create_pipeline(mod, &g.pipe_accum, why, cap)) {
        sl_vk.vkDestroyShaderModule(g.dev, mod, NULL);
        return 0;
    }
    sl_vk.vkDestroyShaderModule(g.dev, mod, NULL);
    mod = vk_module(sr_regularize_spv, sr_regularize_spv_len);
    if (!mod) return vk_fail(why, cap, "regularize shader module failed");
    if (!vk_create_pipeline(mod, &g.pipe_reg, why, cap)) {
        sl_vk.vkDestroyShaderModule(g.dev, mod, NULL);
        return 0;
    }
    sl_vk.vkDestroyShaderModule(g.dev, mod, NULL);

    memset(&fci, 0, sizeof(fci));
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    rc = sl_vk.vkCreateFence(g.dev, &fci, NULL, &g.fence);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "vkCreateFence failed (%d)", rc);

    if (!vk_ensure_buffer(&g.frames,
                          (VkDeviceSize)SL_SR_MAX_FRAMES * SR_VK_FRAME_DESC_BYTES,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 1, why, cap))
        return 0;
    rc = sl_vk.vkMapMemory(g.dev, g.frames.mem, 0, VK_WHOLE_SIZE, 0, &g.frames_map);
    if (rc != VK_SUCCESS)
        return vk_fail(why, cap, "mapping the frame descriptor buffer failed (%d)", rc);

    g.inited = 1;
    return 1;
}

int sr_vk_init(int device_index, char *why, size_t why_cap) {
    if (g.inited) {
        if (device_index < 0 || device_index == g.device_index) return 1;
        sr_vk_shutdown();
    }
    s_last_error[0] = '\0';
    if (!vk_init_device(device_index, why, why_cap)) {
        vk_cleanup();
        return 0;
    }
    return 1;
}

void sr_vk_get_counters(sr_vk_counters *out) {
    if (!out) return;
    out->peak_device_bytes = g.peak_device_bytes;
    out->device_heap_bytes = g.device_heap_bytes;
    out->budget_bytes = s_budget_bytes;
    out->device_name = g.inited ? g.device_name : NULL;
    out->device_type = g.inited ? g.device_type : NULL;
    out->driver_version = g.driver_version;
    out->api_version = g.api_version;
    out->transfer_bytes = g.transfer_bytes;
    out->transfer_seconds = g.transfer_seconds;
}

void sr_vk_shutdown(void) { vk_cleanup(); }

/* The limits this backend needs for a tile.  Kept in one place so runtime
 * initialization and the capability probe cannot disagree. */
static int vk_check_limits(const VkPhysicalDeviceProperties *p, int compute_families,
                           char *why, size_t cap) {
    if (compute_families <= 0)
        return vk_fail(why, cap, "%s: no compute queue", p->deviceName);
    if (p->limits.maxStorageBufferRange < 8u * 1024u * 1024u)
        return vk_fail(why, cap,
                       "%s: maxStorageBufferRange %u is below the 8 MiB tile requirement",
                       p->deviceName, p->limits.maxStorageBufferRange);
    if (p->limits.maxComputeWorkGroupInvocations < 64 ||
        p->limits.maxComputeWorkGroupSize[0] < 8 ||
        p->limits.maxComputeWorkGroupSize[1] < 8 ||
        p->limits.maxComputeWorkGroupCount[0] < 1024 ||
        p->limits.maxComputeWorkGroupCount[1] < 1024 ||
        p->limits.maxComputeWorkGroupCount[2] < 64)
        return vk_fail(why, cap, "%s: compute workgroup limits are too small",
                       p->deviceName);
    return 1;
}

int sr_vk_enumerate(sr_vk_device *out, int cap, char *why, size_t why_cap) {
    VkApplicationInfo ai;
    VkInstanceCreateInfo ici;
    VkInstance inst = g.instance;
    VkPhysicalDevice *devs = NULL;
    uint32_t ndev = 0, i;
    VkResult rc;
    int temporary = 0;

    if (why && why_cap) why[0] = '\0';
    if (out && cap > 0) memset(out, 0, (size_t)cap * sizeof(out[0]));
    if (sl_vk_load(why, why_cap) != 0) return -1;

    if (!inst) {
        memset(&ai, 0, sizeof(ai));
        ai.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        ai.pApplicationName = "Silver Lantern SR probe";
        ai.applicationVersion = 1;
        ai.pEngineName = "silver-lantern";
        ai.engineVersion = 1;
        ai.apiVersion = VK_API_VERSION_1_0;
        memset(&ici, 0, sizeof(ici));
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &ai;
        rc = sl_vk.vkCreateInstance(&ici, NULL, &inst);
        if (rc != VK_SUCCESS) {
            vk_fail(why, why_cap, "vkCreateInstance failed (%d)%s", rc,
                    vk_result_hint(rc));
            return -1;
        }
        temporary = 1;
    }

    rc = sl_vk.vkEnumeratePhysicalDevices(inst, &ndev, NULL);
    if (rc != VK_SUCCESS || ndev == 0) {
        if (temporary) sl_vk.vkDestroyInstance(inst, NULL);
        if (rc != VK_SUCCESS)
            vk_fail(why, why_cap, "vkEnumeratePhysicalDevices failed (%d)", rc);
        else
            vk_fail(why, why_cap, "no Vulkan physical devices");
        return rc != VK_SUCCESS ? -1 : 0;
    }
    devs = (VkPhysicalDevice *)malloc((size_t)ndev * sizeof(*devs));
    if (!devs) {
        if (temporary) sl_vk.vkDestroyInstance(inst, NULL);
        vk_fail(why, why_cap, "out of memory enumerating devices");
        return -1;
    }
    rc = sl_vk.vkEnumeratePhysicalDevices(inst, &ndev, devs);
    if (rc != VK_SUCCESS) {
        free(devs);
        if (temporary) sl_vk.vkDestroyInstance(inst, NULL);
        vk_fail(why, why_cap, "vkEnumeratePhysicalDevices failed (%d)", rc);
        return -1;
    }

    for (i = 0; i < ndev; i++) {
        VkPhysicalDeviceProperties p;
        VkPhysicalDeviceMemoryProperties mp;
        VkQueueFamilyProperties *qprops = NULL;
        uint32_t nq = 0, q;
        int compute_families = 0;
        sr_vk_device *d;
        if (i >= (uint32_t)cap || !out) continue;
        d = &out[i];
        sl_vk.vkGetPhysicalDeviceProperties(devs[i], &p);
        sl_vk.vkGetPhysicalDeviceMemoryProperties(devs[i], &mp);
        sl_vk.vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, NULL);
        if (nq) {
            qprops = (VkQueueFamilyProperties *)malloc((size_t)nq * sizeof(*qprops));
            if (qprops) {
                sl_vk.vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, qprops);
                for (q = 0; q < nq; q++)
                    if (qprops[q].queueFlags & VK_QUEUE_COMPUTE_BIT) compute_families++;
                free(qprops);
            } else {
                nq = 0;
            }
        }
        d->index = (int)i;
        snprintf(d->name, sizeof(d->name), "%s", p.deviceName);
        d->device_type = sr_vk_device_type_name((int)p.deviceType);
        d->api_version = p.apiVersion;
        d->driver_version = p.driverVersion;
        d->max_storage_buffer_range = p.limits.maxStorageBufferRange;
        d->compute_queue_families = compute_families;
        for (q = 0; q < mp.memoryHeapCount; q++)
            if (mp.memoryHeaps[q].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                d->device_heap_bytes += (size_t)mp.memoryHeaps[q].size;
        d->supported = vk_check_limits(&p, compute_families, d->reason, sizeof(d->reason));
        if (!d->supported && !d->reason[0])
            snprintf(d->reason, sizeof(d->reason), "unsupported device");
    }
    free(devs);
    if (temporary) sl_vk.vkDestroyInstance(inst, NULL);
    return (int)ndev;
}

void sr_vk_set_budget(size_t bytes) {
    s_budget_bytes = bytes ? bytes : 256u * 1024u * 1024u;
}

static void vk_barrier(VkCommandBuffer cmd) {
    VkMemoryBarrier mb;
    memset(&mb, 0, sizeof(mb));
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    sl_vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                               VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb,
                               0, NULL, 0, NULL);
}

static int vk_dispatch(VkCommandBuffer cmd, VkPipeline pipe, uint32_t gx,
                       uint32_t gy, uint32_t gz) {
    if (gx == 0 || gy == 0 || gz == 0) return 1;
    if (gx > g.props.limits.maxComputeWorkGroupCount[0] ||
        gy > g.props.limits.maxComputeWorkGroupCount[1] ||
        gz > g.props.limits.maxComputeWorkGroupCount[2])
        return -1;
    sl_vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    sl_vk.vkCmdDispatch(cmd, gx, gy, gz);
    vk_barrier(cmd);
    return 0;
}

static uint32_t vk_groups(int n) { return (uint32_t)((n + 7) / 8); }

static int vk_write_descriptor(uint32_t binding, const sr_vk_buffer *b,
                               VkDeviceSize range) {
    VkDescriptorBufferInfo info;
    VkWriteDescriptorSet w;
    if (range < 4) range = 4;
    if (range > b->size) range = b->size;
    memset(&info, 0, sizeof(info));
    info.buffer = b->buf;
    info.offset = 0;
    info.range = range;
    memset(&w, 0, sizeof(w));
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = g.dset;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &info;
    sl_vk.vkUpdateDescriptorSets(g.dev, 1, &w, 0, NULL);
    return 0;
}

int sr_vk_process_tile(const sr_vk_job *job, uint8_t *tile_rgb,
                       sr_vk_result *result) {
    sr_vk_frame_gpu desc[SL_SR_MAX_FRAMES];
    size_t lin_total = 0, conf_total = 0, res_total = 0, rw_total = 0;
    int offsets_lin[SL_SR_MAX_FRAMES], offsets_conf[SL_SR_MAX_FRAMES];
    int offsets_res[SL_SR_MAX_FRAMES], offsets_rw[SL_SR_MAX_FRAMES];
    int k, max_bw = 0, max_bh = 0;
    VkDeviceSize lin_bytes, conf_bytes, res_bytes, rw_bytes, x_bytes;
    VkDeviceSize stage_bytes;
    char why[256];
    sr_vk_pc pc;
    float support, inv2s;
    double t0;
    void *map = NULL;
    int iter;
    VkResult rc;

#define TILE_FAIL(...) do { vk_set_last_error(__VA_ARGS__); return -1; } while (0)
    s_last_error[0] = '\0';
    why[0] = '\0';
    if (!g.inited || !job || !tile_rgb)
        TILE_FAIL("Vulkan backend is not initialized");
    if (job->nframes < 1 || job->nframes > SL_SR_MAX_FRAMES)
        TILE_FAIL("frame count %d is outside 1..%d", job->nframes, SL_SR_MAX_FRAMES);
    if (job->pw <= 0 || job->ph <= 0 || job->tw <= 0 || job->th <= 0)
        TILE_FAIL("invalid tile geometry");
    if (job->scale <= 0.0) TILE_FAIL("invalid reconstruction scale");

    memset(desc, 0, sizeof(desc));
    support = 2.5f * job->kernel_sigma;
    inv2s = 1.0f / (2.0f * job->kernel_sigma * job->kernel_sigma);

    /* Assign packed device offsets and build the GPU frame table. */
    for (k = 0; k < job->nframes; k++) {
        const sr_vk_frame_job *f = &job->frames[k];
        double frob;
        sr_vk_frame_gpu *d = &desc[k];
        /* Channel arrays are indexed in floats; single-channel arrays in
         * pixels.  Keep the units explicit: the shader adds ci*3 to the RGB
         * offsets and ci to the mask/weight offsets. */
        offsets_lin[k] = (int)(lin_total * 3);
        offsets_conf[k] = (int)conf_total;
        offsets_res[k] = (int)(res_total * 3);
        offsets_rw[k] = (int)rw_total;
        if (!f->active || f->bw <= 0 || f->bh <= 0) continue;
        if (f->bw > max_bw) max_bw = f->bw;
        if (f->bh > max_bh) max_bh = f->bh;
        frob = sqrt(f->ia * f->ia + f->ib * f->ib +
                    f->ic * f->ic + f->id * f->id);
        d->inv0[0] = (float)f->ia;
        d->inv0[1] = (float)f->ib;
        d->inv0[2] = (float)f->itx;
        /* + half a pixel diagonal (sqrt(2)/2, rounded up): sample centres sit
         * at +0.5 on both axes, so the candidate window must cover that offset */
        d->inv0[3] = (float)((double)support / job->scale * frob + 0.708);
        d->inv1[0] = (float)f->ic;
        d->inv1[1] = (float)f->id;
        d->inv1[2] = (float)f->ity;
        d->inv1[3] = f->noise_w;
        d->fwd0[0] = (float)f->fa;
        d->fwd0[1] = (float)f->fb;
        d->fwd0[2] = (float)f->ftx;
        d->fwd1[0] = (float)f->fc;
        d->fwd1[1] = (float)f->fd;
        d->fwd1[2] = (float)f->fty;
        d->rect[0] = f->x0;
        d->rect[1] = f->y0;
        d->rect[2] = f->bw;
        d->rect[3] = f->bh;
        d->flags[0] = 1;
        d->flags[1] = f->conf ? 1 : 0;
        d->flags[2] = offsets_lin[k];
        d->flags[3] = offsets_conf[k];
        d->offs[0] = offsets_res[k];
        d->offs[1] = offsets_rw[k];
        lin_total += (size_t)f->bw * (size_t)f->bh;
        conf_total += (size_t)f->bw * (size_t)f->bh;
        res_total += (size_t)f->bw * (size_t)f->bh;
        rw_total += (size_t)f->bw * (size_t)f->bh;
    }

    lin_bytes = (VkDeviceSize)lin_total * 3 * sizeof(float);
    conf_bytes = (VkDeviceSize)conf_total * sizeof(float);
    res_bytes = (VkDeviceSize)res_total * 3 * sizeof(float);
    rw_bytes = (VkDeviceSize)rw_total * sizeof(float);
    x_bytes = (VkDeviceSize)job->pw * (VkDeviceSize)job->ph * 3 * sizeof(float);
    stage_bytes = lin_bytes + conf_bytes;
    if (stage_bytes < x_bytes) stage_bytes = x_bytes;

    if ((VkDeviceSize)g.props.limits.maxStorageBufferRange < lin_bytes ||
        (VkDeviceSize)g.props.limits.maxStorageBufferRange < res_bytes ||
        (VkDeviceSize)g.props.limits.maxStorageBufferRange < x_bytes)
        TILE_FAIL("%s: maxStorageBufferRange %u is below this tile's %.1f MiB buffer",
                  g.device_name, g.props.limits.maxStorageBufferRange,
                  (double)(lin_bytes > res_bytes
                               ? (lin_bytes > x_bytes ? lin_bytes : x_bytes)
                               : (res_bytes > x_bytes ? res_bytes : x_bytes)) /
                      (1024.0 * 1024.0));

    {
        size_t projected = g.allocated_bytes;
        projected += lin_bytes > g.lin.size ? (size_t)lin_bytes - g.lin.size : 0;
        projected += conf_bytes > g.conf.size ? (size_t)conf_bytes - g.conf.size : 0;
        projected += res_bytes > g.res.size ? (size_t)res_bytes - g.res.size : 0;
        projected += rw_bytes > g.rw.size ? (size_t)rw_bytes - g.rw.size : 0;
        projected += x_bytes > g.xbuf.size ? (size_t)x_bytes - g.xbuf.size : 0;
        projected += x_bytes > g.tmp.size ? (size_t)x_bytes - g.tmp.size : 0;
        projected += stage_bytes > g.staging.size ? (size_t)stage_bytes - g.staging.size : 0;
        if (projected > s_budget_bytes)
            TILE_FAIL("GPU memory budget is %zu bytes; this tile's projected peak "
                      "is %zu bytes (output tile %dx%d); raise the VRAM budget "
                      "(sl_sr_opts.vram_budget; desktop --vram-budget-mb) or the CPU backend",
                      s_budget_bytes, projected, job->tw, job->th);
    }

    if (!vk_ensure_buffer(&g.lin, lin_bytes,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, why, sizeof(why)) ||
        !vk_ensure_buffer(&g.conf, conf_bytes,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, why, sizeof(why)) ||
        !vk_ensure_buffer(&g.res, res_bytes,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, why, sizeof(why)) ||
        !vk_ensure_buffer(&g.rw, rw_bytes,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, why, sizeof(why)) ||
        !vk_ensure_buffer(&g.xbuf, x_bytes,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0, why, sizeof(why)) ||
        !vk_ensure_buffer(&g.tmp, x_bytes,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, why, sizeof(why)) ||
        !vk_ensure_buffer(&g.staging, stage_bytes,
                          VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT, 1, why, sizeof(why))) {
        TILE_FAIL("%s", why[0] ? why : "Vulkan buffer allocation failed");
    }
    if (!g.staging_map) {
        rc = sl_vk.vkMapMemory(g.dev, g.staging.mem, 0, VK_WHOLE_SIZE, 0,
                               &g.staging_map);
        if (rc != VK_SUCCESS)
            TILE_FAIL("mapping the staging buffer failed (%d)", rc);
    }
    if (!g.frames.buf || !g.frames_map)
        TILE_FAIL("the frame descriptor buffer is unavailable");
    if ((VkDeviceSize)job->nframes * SR_VK_FRAME_DESC_BYTES > g.frames.size)
        TILE_FAIL("frame descriptor table is too small for %d frames", job->nframes);

    /* Descriptor ranges follow this tile's packed data. */
    vk_write_descriptor(0, &g.frames,
                        (VkDeviceSize)job->nframes * SR_VK_FRAME_DESC_BYTES);
    vk_write_descriptor(1, &g.lin, lin_bytes);
    vk_write_descriptor(2, &g.conf, conf_bytes);
    vk_write_descriptor(3, &g.res, res_bytes);
    vk_write_descriptor(4, &g.rw, rw_bytes);
    vk_write_descriptor(5, &g.xbuf, x_bytes);
    vk_write_descriptor(6, &g.tmp, x_bytes);

    memcpy(g.frames_map, desc, (size_t)job->nframes * sizeof(desc[0]));

    /* Upload this tile's linear supports and confidence masks. */
    t0 = vk_now();
    map = g.staging_map;
    if (!map) TILE_FAIL("the staging buffer is not mapped");
    for (k = 0; k < job->nframes; k++) {
        const sr_vk_frame_job *f = &job->frames[k];
        if (!f->active) continue;
        if (f->lin)
            memcpy((uint8_t *)map + (size_t)offsets_lin[k] * sizeof(float),
                   f->lin, (size_t)f->bw * f->bh * 3 * sizeof(float));
        if (f->conf)
            memcpy((uint8_t *)map + lin_bytes +
                       (size_t)offsets_conf[k] * sizeof(float),
                   f->conf, (size_t)f->bw * f->bh * sizeof(float));
    }
    g.transfer_seconds += vk_now() - t0;
    g.transfer_bytes += (unsigned long long)(lin_bytes + conf_bytes);

    rc = sl_vk.vkResetCommandBuffer(g.cmd, 0);
    if (rc != VK_SUCCESS) TILE_FAIL("vkResetCommandBuffer failed (%d)", rc);
    {
        VkCommandBufferBeginInfo bi;
        memset(&bi, 0, sizeof(bi));
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        rc = sl_vk.vkBeginCommandBuffer(g.cmd, &bi);
        if (rc != VK_SUCCESS) TILE_FAIL("vkBeginCommandBuffer failed (%d)", rc);
    }

    {
        VkBufferCopy cp;
        memset(&cp, 0, sizeof(cp));
        cp.srcOffset = 0;
        cp.dstOffset = 0;
        cp.size = lin_bytes;
        sl_vk.vkCmdCopyBuffer(g.cmd, g.staging.buf, g.lin.buf, 1, &cp);
        if (conf_bytes > 0) {
            cp.srcOffset = lin_bytes;
            cp.size = conf_bytes;
            sl_vk.vkCmdCopyBuffer(g.cmd, g.staging.buf, g.conf.buf, 1, &cp);
        }
        vk_barrier(g.cmd);
    }

    memset(&pc, 0, sizeof(pc));
    pc.px0 = job->px0;
    pc.py0 = job->py0;
    pc.pw = job->pw;
    pc.ph = job->ph;
    pc.scale = (float)job->scale;
    pc.kernel_sigma = job->kernel_sigma;
    pc.support = support;
    pc.inv2s = inv2s;
    pc.psf_hr = job->psf_sigma * (float)job->scale;
    pc.lambda = job->lambda;
    pc.relax = job->relax;
    pc.edge = job->edge;
    sl_vk.vkCmdBindDescriptorSets(g.cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                  g.playout, 0, 1, &g.dset, 0, NULL);
    sl_vk.vkCmdPushConstants(g.cmd, g.playout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                             sizeof(pc), &pc);

    if (vk_dispatch(g.cmd, g.pipe_stage_a, vk_groups(job->pw),
                    vk_groups(job->ph), 1) != 0) {
        sl_vk.vkEndCommandBuffer(g.cmd);
        TILE_FAIL("stage-A dispatch exceeds the device workgroup limits");
    }

    for (iter = 0; iter < job->iterations; iter++) {
        sl_vk.vkCmdFillBuffer(g.cmd, g.res.buf, 0, res_bytes, 0);
        sl_vk.vkCmdFillBuffer(g.cmd, g.rw.buf, 0, rw_bytes, 0);
        vk_barrier(g.cmd);
        if (vk_dispatch(g.cmd, g.pipe_residual, vk_groups(max_bw),
                        vk_groups(max_bh), (uint32_t)job->nframes) != 0) {
            sl_vk.vkEndCommandBuffer(g.cmd);
            TILE_FAIL("back-projection residual dispatch exceeds the device workgroup limits");
        }
        if (vk_dispatch(g.cmd, g.pipe_accum, vk_groups(job->pw),
                        vk_groups(job->ph), 1) != 0) {
            sl_vk.vkEndCommandBuffer(g.cmd);
            TILE_FAIL("back-projection accumulation dispatch exceeds the device workgroup limits");
        }
        if (job->lambda > 0.0f) {
            VkBufferCopy cp;
            memset(&cp, 0, sizeof(cp));
            cp.size = x_bytes;
            sl_vk.vkCmdCopyBuffer(g.cmd, g.xbuf.buf, g.tmp.buf, 1, &cp);
            vk_barrier(g.cmd);
            if (vk_dispatch(g.cmd, g.pipe_reg, vk_groups(job->pw),
                            vk_groups(job->ph), 1) != 0) {
                sl_vk.vkEndCommandBuffer(g.cmd);
                TILE_FAIL("regularisation dispatch exceeds the device workgroup limits");
            }
        }
    }

    {
        VkBufferCopy cp;
        memset(&cp, 0, sizeof(cp));
        cp.size = x_bytes;
        sl_vk.vkCmdCopyBuffer(g.cmd, g.xbuf.buf, g.staging.buf, 1, &cp);
        vk_barrier(g.cmd);
    }
    rc = sl_vk.vkEndCommandBuffer(g.cmd);
    if (rc != VK_SUCCESS) TILE_FAIL("vkEndCommandBuffer failed (%d)", rc);

    {
        VkSubmitInfo si;
        memset(&si, 0, sizeof(si));
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &g.cmd;
        sl_vk.vkResetFences(g.dev, 1, &g.fence);
        rc = sl_vk.vkQueueSubmit(g.queue, 1, &si, g.fence);
        if (rc != VK_SUCCESS) TILE_FAIL("vkQueueSubmit failed (%d)", rc);
        rc = sl_vk.vkWaitForFences(g.dev, 1, &g.fence, VK_TRUE, UINT64_MAX);
        if (rc != VK_SUCCESS) TILE_FAIL("waiting for the GPU tile failed (%d)", rc);
    }

    /* Download the reconstructed linear tile and encode it exactly as sr.c. */
    t0 = vk_now();
    map = g.staging_map;
    {
        const float *src = (const float *)map;
        int py, px, ch;
        for (py = 0; py < job->th; py++) {
            for (px = 0; px < job->tw; px++) {
                size_t si = ((size_t)(job->ty + py - job->py0) *
                                 (size_t)job->pw +
                             (size_t)(job->tx + px - job->px0)) * 3;
                size_t di = ((size_t)py * (size_t)job->tw + (size_t)px) * 3;
                for (ch = 0; ch < 3; ch++) {
                    float v = src[si + ch];
                    if (v < 0.0f) v = 0.0f;
                    if (v > 1.0f) v = 1.0f;
                    tile_rgb[di + ch] = sl_linear_to_srgb8(
                        (fx_t)(v * (float)FX_ONE + 0.5f));
                }
            }
        }
    }
    g.transfer_seconds += vk_now() - t0;
    g.transfer_bytes += (unsigned long long)x_bytes;

    if (result) {
        unsigned long long samples = 0;
        memset(result, 0, sizeof(*result));
        for (k = 0; k < job->nframes; k++) {
            const sr_vk_frame_job *f = &job->frames[k];
            if (!f->active) continue;
            result->used[k] = 1;
            /* The CPU counts the source samples whose forward projection
             * reaches the padded tile.  The extracted rectangle is already
             * that region plus a small fringe, so report the supplied samples
             * here rather than re-running the projection loop on the host
             * inside the timed path. */
            samples += (unsigned long long)f->bw * (unsigned long long)f->bh;
        }
        result->samples = samples;
    }
#undef TILE_FAIL
    return 0;
}
