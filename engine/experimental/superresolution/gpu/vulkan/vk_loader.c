/* vk_loader.c — runtime Vulkan loader.  See vk_loader.h.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "vk_loader.h"

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
typedef HMODULE sl_lib;
static sl_lib s_lib;
static sl_lib sl_open(const char *name) { return LoadLibraryA(name); }
static void *sl_sym(sl_lib lib, const char *name) {
    return (void *)GetProcAddress(lib, name);
}
static void sl_close(sl_lib lib) { FreeLibrary(lib); }
#else
#include <dlfcn.h>
typedef void *sl_lib;
static sl_lib s_lib;
static sl_lib sl_open(const char *name) {
    return dlopen(name, RTLD_NOW | RTLD_LOCAL);
}
static void *sl_sym(sl_lib lib, const char *name) { return dlsym(lib, name); }
static void sl_close(sl_lib lib) { dlclose(lib); }
#endif

sl_vk_api sl_vk;

#define SL_VK_LOAD(field)                                                     \
    do {                                                                      \
        sl_vk.field = (PFN_##field)sl_sym(s_lib, #field);                     \
        if (!sl_vk.field) {                                                   \
            snprintf(why, why_cap, "Vulkan loader is missing %s", #field);    \
            sl_vk_unload();                                                   \
            return -1;                                                        \
        }                                                                     \
    } while (0)

int sl_vk_load(char *why, size_t why_cap) {
    if (!why) return -1;
    why[0] = '\0';
    if (s_lib) return 0;
#if defined(_WIN32)
    s_lib = sl_open("vulkan-1.dll");
#else
    s_lib = sl_open("libvulkan.so.1");
#endif
    if (!s_lib) {
        snprintf(why, why_cap, "Vulkan loader is not installed");
        return -1;
    }
    memset(&sl_vk, 0, sizeof(sl_vk));
    SL_VK_LOAD(vkCreateInstance);
    SL_VK_LOAD(vkDestroyInstance);
    SL_VK_LOAD(vkEnumeratePhysicalDevices);
    SL_VK_LOAD(vkGetPhysicalDeviceProperties);
    SL_VK_LOAD(vkGetPhysicalDeviceFeatures);
    SL_VK_LOAD(vkGetPhysicalDeviceQueueFamilyProperties);
    SL_VK_LOAD(vkGetPhysicalDeviceMemoryProperties);
    SL_VK_LOAD(vkEnumerateDeviceExtensionProperties);
    SL_VK_LOAD(vkCreateDevice);
    SL_VK_LOAD(vkDestroyDevice);
    SL_VK_LOAD(vkGetDeviceQueue);
    SL_VK_LOAD(vkDeviceWaitIdle);
    SL_VK_LOAD(vkCreateBuffer);
    SL_VK_LOAD(vkDestroyBuffer);
    SL_VK_LOAD(vkGetBufferMemoryRequirements);
    SL_VK_LOAD(vkAllocateMemory);
    SL_VK_LOAD(vkFreeMemory);
    SL_VK_LOAD(vkBindBufferMemory);
    SL_VK_LOAD(vkMapMemory);
    SL_VK_LOAD(vkUnmapMemory);
    SL_VK_LOAD(vkCreateShaderModule);
    SL_VK_LOAD(vkDestroyShaderModule);
    SL_VK_LOAD(vkCreateDescriptorSetLayout);
    SL_VK_LOAD(vkDestroyDescriptorSetLayout);
    SL_VK_LOAD(vkCreatePipelineLayout);
    SL_VK_LOAD(vkDestroyPipelineLayout);
    SL_VK_LOAD(vkCreateComputePipelines);
    SL_VK_LOAD(vkDestroyPipeline);
    SL_VK_LOAD(vkCreateDescriptorPool);
    SL_VK_LOAD(vkDestroyDescriptorPool);
    SL_VK_LOAD(vkAllocateDescriptorSets);
    SL_VK_LOAD(vkUpdateDescriptorSets);
    SL_VK_LOAD(vkCreateCommandPool);
    SL_VK_LOAD(vkDestroyCommandPool);
    SL_VK_LOAD(vkAllocateCommandBuffers);
    SL_VK_LOAD(vkFreeCommandBuffers);
    SL_VK_LOAD(vkResetCommandBuffer);
    SL_VK_LOAD(vkBeginCommandBuffer);
    SL_VK_LOAD(vkEndCommandBuffer);
    SL_VK_LOAD(vkCmdBindPipeline);
    SL_VK_LOAD(vkCmdBindDescriptorSets);
    SL_VK_LOAD(vkCmdDispatch);
    SL_VK_LOAD(vkCmdPipelineBarrier);
    SL_VK_LOAD(vkCmdCopyBuffer);
    SL_VK_LOAD(vkCmdFillBuffer);
    SL_VK_LOAD(vkCmdPushConstants);
    SL_VK_LOAD(vkQueueSubmit);
    SL_VK_LOAD(vkQueueWaitIdle);
    SL_VK_LOAD(vkCreateFence);
    SL_VK_LOAD(vkDestroyFence);
    SL_VK_LOAD(vkWaitForFences);
    SL_VK_LOAD(vkResetFences);
    return 0;
}

void sl_vk_unload(void) {
    if (s_lib) {
        sl_close(s_lib);
        s_lib = NULL;
    }
    memset(&sl_vk, 0, sizeof(sl_vk));
}

int sl_vk_loaded(void) { return s_lib != NULL; }
