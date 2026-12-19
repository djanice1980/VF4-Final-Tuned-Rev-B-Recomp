/* A pass-through in front of the Vulkan loader (docs/design.md section 114). A library of its own, beside
 * the game: vkshare.c gives its path to SDL as the Vulkan library before any GPU device is made.
 *
 * SDL's GPU layer keeps its Vulkan device to itself: no handle of the device or of a texture's image comes
 * out of it. So the ray tracer had a device of its own, and its results went to the processor's memory and
 * up again into the renderer's textures (section 113: most of a traced frame's time, on a graphics card
 * behind a slow link). With this library between SDL and the loader the two can share one device:
 *   - every call is handed on to the real loader (libvulkan.so.1; vulkan-1.dll on Windows, section 126);
 *   - each device made is noted, with its instance, its graphics chip and its queue;
 *   - a device is made with what ray tracing needs where its chip has it and its maker did not ask for it
 *     already: the Vulkan version raised to 1.2 for the instance, three extensions and three feature records
 *     for the device (SDL's own options would take the names, but hand on only Vulkan's core features);
 *   - the image behind the texture SDL makes next is noted on request, followed when SDL moves the texture
 *     to a new image, and its end is seen (vkshim.h).
 * Nothing else is changed: a program that does not ask (vkshim()) draws as without it. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <stdlib.h>
#include <string.h>

#include "vkshim.h"

/* the system's own: a library opened, a function of it, and a lock */
#ifdef _WIN32
#include <windows.h>
#define EXPORT __declspec(dllexport)
#define REAL_LOADER "vulkan-1.dll"
static SRWLOCK lock = SRWLOCK_INIT;                             /* the tables below and s's */
#define LOCK() AcquireSRWLockExclusive(&lock)
#define UNLOCK() ReleaseSRWLockExclusive(&lock)
static void *os_open(const char *name) { return (void *)LoadLibraryA(name); }
static void *os_sym(void *l, const char *name) { return (void *)(uintptr_t)GetProcAddress((HMODULE)l, name); }
#else
#include <dlfcn.h>
#include <pthread.h>
#define EXPORT __attribute__((visibility("default")))
#define REAL_LOADER "libvulkan.so.1"
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;        /* the tables below and s's */
#define LOCK() pthread_mutex_lock(&lock)
#define UNLOCK() pthread_mutex_unlock(&lock)
static void *os_open(const char *name) { return dlopen(name, RTLD_NOW | RTLD_LOCAL); }
static void *os_sym(void *l, const char *name) { return dlsym(l, name); }
#endif

static void *lib;
static PFN_vkGetInstanceProcAddr real_gipa;
static PFN_vkGetDeviceProcAddr real_gdpa;
static PFN_vkCreateInstance real_create_instance;
static PFN_vkCreateDevice real_create_device;
static PFN_vkEnumeratePhysicalDevices real_enumerate;
static vkshim_state s = { .version = VKSHIM_VERSION, .slot = -1 };

/* which instance listed a graphics chip (the loader's handle of a chip is one instance's) */
#define CHIPS 32
static struct { VkPhysicalDevice pd; VkInstance instance; } chips[CHIPS];
static unsigned chips_next;

static vkshim_device *find(VkDevice dev)
{
    for (int i = 0; i < VKSHIM_DEVICES; i++)
        if (s.devices[i].device == dev)
            return &s.devices[i];
    return NULL;
}

static VkResult VKAPI_CALL shim_create_instance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a, VkInstance *out)
{
    /* Vulkan 1.2 for the instance where its maker asked for less and the loader has it: the ray tracing's
     * extensions need 1.1, and buffer device addresses are 1.2's */
    VkInstanceCreateInfo with = *ci;
    VkApplicationInfo app;
    PFN_vkEnumerateInstanceVersion version = (PFN_vkEnumerateInstanceVersion)real_gipa(NULL, "vkEnumerateInstanceVersion");
    uint32_t have = VK_API_VERSION_1_0;
    if (version)
        version(&have);
    if (have >= VK_API_VERSION_1_2 && (!ci->pApplicationInfo || ci->pApplicationInfo->apiVersion < VK_API_VERSION_1_2)) {
        if (ci->pApplicationInfo)
            app = *ci->pApplicationInfo;
        else
            app = (VkApplicationInfo){ .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO };
        app.apiVersion = VK_API_VERSION_1_2;
        with.pApplicationInfo = &app;
    }
    VkResult r = real_create_instance(&with, a, out);
    if (r != VK_SUCCESS && with.pApplicationInfo == &app)
        r = real_create_instance(ci, a, out);       /* as it was asked for */
    return r;
}

static VkResult VKAPI_CALL shim_enumerate(VkInstance instance, uint32_t *n, VkPhysicalDevice *list)
{
    VkResult r = real_enumerate(instance, n, list);
    if (r >= 0 && list) {
        LOCK();
        for (uint32_t i = 0; i < *n; i++) {
            unsigned at = CHIPS;
            for (unsigned k = 0; k < CHIPS && at == CHIPS; k++)
                if (chips[k].pd == list[i])
                    at = k;
            if (at == CHIPS)
                at = chips_next++ % CHIPS;
            chips[at].pd = list[i];
            chips[at].instance = instance;
        }
        UNLOCK();
    }
    return r;
}

static VkResult VKAPI_CALL shim_create_image(VkDevice dev, const VkImageCreateInfo *ci, const VkAllocationCallbacks *a, VkImage *out)
{
    PFN_vkCreateImage real = (PFN_vkCreateImage)real_gdpa(dev, "vkCreateImage");
    VkResult r = real(dev, ci, a, out);
    LOCK();
    if (r == VK_SUCCESS && s.capture) {
        s.slot = -1;
        for (int i = 0; i < VKSHIM_WATCH && s.slot < 0; i++)
            if (s.watched[i] == VK_NULL_HANDLE) {
                s.watched[i] = *out;
                s.slot = i;
            }
        s.image_device = dev;
        s.capture = 0;
    }
    UNLOCK();
    return r;
}

static void VKAPI_CALL shim_destroy_image(VkDevice dev, VkImage image, const VkAllocationCallbacks *a)
{
    int watched = 0;
    VkQueue queue = VK_NULL_HANDLE;
    LOCK();
    if (image != VK_NULL_HANDLE)
        for (int i = 0; i < VKSHIM_WATCH; i++)
            if (s.watched[i] == image)
                watched = 1;
    vkshim_device *d = watched ? find(dev) : NULL;
    if (d)
        queue = d->queue;
    UNLOCK();
    if (watched) {
        /* the game's own commands that write into it are not known to SDL, whose count of the image's
         * users let it go: they are waited for (the queue is its caller's here, as for every call of SDL's) */
        PFN_vkQueueWaitIdle wait = (PFN_vkQueueWaitIdle)real_gdpa(dev, "vkQueueWaitIdle");
        if (queue != VK_NULL_HANDLE && wait)
            wait(queue);
        LOCK();
        for (int i = 0; i < VKSHIM_WATCH; i++)
            if (s.watched[i] == image) {
                s.watched[i] = VK_NULL_HANDLE;
                s.gone++;
            }
        UNLOCK();
    }
    ((PFN_vkDestroyImage)real_gdpa(dev, "vkDestroyImage"))(dev, image, a);
}

/* SDL copies a whole image into another in one place only: tidying its memory, where the texture's new image
 * takes the old one's content and place. A watched image as the source: its slot follows */
static void VKAPI_CALL shim_copy_image(VkCommandBuffer cmd, VkImage src, VkImageLayout src_layout, VkImage dst, VkImageLayout dst_layout,
                                       uint32_t n, const VkImageCopy *regions)
{
    /* (the loader's own entry point: it finds the command buffer's device itself) */
    static PFN_vkCmdCopyImage real;
    if (!real)
        real = (PFN_vkCmdCopyImage)os_sym(lib, "vkCmdCopyImage");
    LOCK();
    if (src != VK_NULL_HANDLE)
        for (int i = 0; i < VKSHIM_WATCH; i++)
            if (s.watched[i] == src) {
                s.watched[i] = dst;
                s.moved++;
            }
    UNLOCK();
    real(cmd, src, src_layout, dst, dst_layout, n, regions);
}

static void VKAPI_CALL shim_get_queue(VkDevice dev, uint32_t family, uint32_t index, VkQueue *out)
{
    ((PFN_vkGetDeviceQueue)real_gdpa(dev, "vkGetDeviceQueue"))(dev, family, index, out);
    LOCK();
    vkshim_device *d = find(dev);
    if (d && family == d->family && index == 0)
        d->queue = *out;
    UNLOCK();
}

static void VKAPI_CALL shim_destroy_device(VkDevice dev, const VkAllocationCallbacks *a)
{
    PFN_vkDestroyDevice real = (PFN_vkDestroyDevice)real_gdpa(dev, "vkDestroyDevice");
    LOCK();
    vkshim_device *d = find(dev);
    if (d && dev != VK_NULL_HANDLE)
        memset(d, 0, sizeof *d);
    UNLOCK();
    real(dev, a);
}

static int has(const char *const *names, uint32_t n, const char *name)
{
    for (uint32_t i = 0; i < n; i++)
        if (!strcmp(names[i], name))
            return 1;
    return 0;
}

static int chained(const void *chain, VkStructureType type)
{
    for (const VkBaseInStructure *p = chain; p; p = p->pNext)
        if (p->sType == type)
            return 1;
    return 0;
}

/* 1 when the graphics chip has the three extensions and the three features ray tracing needs */
static int chip_traces(VkPhysicalDevice pd)
{
    /* (the loader's own entry points, which go by the chip's handle) */
    PFN_vkEnumerateDeviceExtensionProperties exts =
        (PFN_vkEnumerateDeviceExtensionProperties)os_sym(lib, "vkEnumerateDeviceExtensionProperties");
    PFN_vkGetPhysicalDeviceFeatures2 features = (PFN_vkGetPhysicalDeviceFeatures2)os_sym(lib, "vkGetPhysicalDeviceFeatures2");
    PFN_vkGetPhysicalDeviceProperties props = (PFN_vkGetPhysicalDeviceProperties)os_sym(lib, "vkGetPhysicalDeviceProperties");
    if (!exts || !features || !props)
        return 0;
    VkPhysicalDeviceProperties pp;
    props(pd, &pp);
    if (pp.apiVersion < VK_API_VERSION_1_2)
        return 0;
    uint32_t n = 0;
    if (exts(pd, NULL, &n, NULL) < 0 || !n)
        return 0;
    VkExtensionProperties have[n];
    if (exts(pd, NULL, &n, have) < 0)
        return 0;
    int found = 0;
    for (uint32_t i = 0; i < n; i++)
        found += !strcmp(have[i].extensionName, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) ||
                 !strcmp(have[i].extensionName, VK_KHR_RAY_QUERY_EXTENSION_NAME) ||
                 !strcmp(have[i].extensionName, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    if (found != 3)
        return 0;
    VkPhysicalDeviceBufferDeviceAddressFeatures bda = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
                                                            .pNext = &bda };
    VkPhysicalDeviceRayQueryFeaturesKHR rq = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, .pNext = &as };
    VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &rq };
    features(pd, &f2);
    return bda.bufferDeviceAddress && as.accelerationStructure && rq.rayQuery;
}

/* What NVIDIA's upscaler (DLSS, through the driver's NGX library; docs/design.md section 121) asks of a
 * device beside buffer device addresses, which the ray tracing's list has: three extensions, and Vulkan
 * 1.0's "a shader writes a picture whose format it does not name". 1 when the graphics chip has them all
 * (NVIDIA's chips; no other has the two of NVIDIA's own) */
static const char *const upscale_names[3] = { "VK_NVX_binary_import", "VK_NVX_image_view_handle", VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME };
static int chip_upscales(VkPhysicalDevice pd)
{
    PFN_vkEnumerateDeviceExtensionProperties exts =
        (PFN_vkEnumerateDeviceExtensionProperties)os_sym(lib, "vkEnumerateDeviceExtensionProperties");
    PFN_vkGetPhysicalDeviceFeatures features = (PFN_vkGetPhysicalDeviceFeatures)os_sym(lib, "vkGetPhysicalDeviceFeatures");
    if (!exts || !features)
        return 0;
    uint32_t n = 0;
    if (exts(pd, NULL, &n, NULL) < 0 || !n)
        return 0;
    VkExtensionProperties have[n];
    if (exts(pd, NULL, &n, have) < 0)
        return 0;
    int found = 0;
    for (uint32_t i = 0; i < n; i++)
        for (int k = 0; k < 3; k++)
            found += !strcmp(have[i].extensionName, upscale_names[k]);
    if (found != 3)
        return 0;
    VkPhysicalDeviceFeatures f;
    features(pd, &f);
    return f.shaderStorageImageWriteWithoutFormat != 0;
}

static VkResult VKAPI_CALL shim_create_device(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *a,
                                              VkDevice *out)
{
    /* A device whose maker asked for ray queries itself (the tracer's own device) is made as asked. One
     * that did not, and whose feature list is Vulkan 1.0's alone (SDL's, made without options), gets the
     * three extensions and the three feature records where the chip has them */
    int asked = has(ci->ppEnabledExtensionNames, ci->enabledExtensionCount, VK_KHR_RAY_QUERY_EXTENSION_NAME);
    int plain = !asked && !chained(ci->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) &&
                !chained(ci->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) &&
                !chained(ci->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES);
    int rays = asked, upscale = 0;
    VkResult r = VK_ERROR_FEATURE_NOT_PRESENT;
    if (plain && ci->enabledExtensionCount < 60 && chip_traces(pd)) {
        const char *names[64];
        uint32_t n = 0;
        for (uint32_t i = 0; i < ci->enabledExtensionCount; i++)
            names[n++] = ci->ppEnabledExtensionNames[i];
        static const char *const more[3] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME,
                                             VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME };
        for (int i = 0; i < 3; i++)
            if (!has(names, n, more[i]))
                names[n++] = more[i];
        VkPhysicalDeviceBufferDeviceAddressFeatures bda = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
                                                            .pNext = (void *)ci->pNext, .bufferDeviceAddress = VK_TRUE };
        VkPhysicalDeviceAccelerationStructureFeaturesKHR as = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, .pNext = &bda, .accelerationStructure = VK_TRUE };
        VkPhysicalDeviceRayQueryFeaturesKHR rq = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, .pNext = &as,
                                                   .rayQuery = VK_TRUE };
        VkDeviceCreateInfo with = *ci;
        with.pNext = &rq;
        with.enabledExtensionCount = n;
        with.ppEnabledExtensionNames = names;
        /* and what the upscaler asks, where the chip has it (section 121): first with, then without */
        if (n + 3 <= 64 && chip_upscales(pd)) {
            VkDeviceCreateInfo more_ci = with;
            uint32_t m = n;
            for (int i = 0; i < 3; i++)
                if (!has(names, m, upscale_names[i]))
                    names[m++] = upscale_names[i];
            VkPhysicalDeviceFeatures core;
            memset(&core, 0, sizeof core);
            if (ci->pEnabledFeatures)
                core = *ci->pEnabledFeatures;
            core.shaderStorageImageWriteWithoutFormat = VK_TRUE;
            more_ci.enabledExtensionCount = m;
            more_ci.pEnabledFeatures = &core;
            r = real_create_device(pd, &more_ci, a, out);
            upscale = r == VK_SUCCESS;
        }
        if (r != VK_SUCCESS)
            r = real_create_device(pd, &with, a, out);
        rays = r == VK_SUCCESS;
    }
    if (r != VK_SUCCESS)
        r = real_create_device(pd, ci, a, out);     /* as it was asked for */
    if (r != VK_SUCCESS)
        return r;
    LOCK();
    vkshim_device *d = find(VK_NULL_HANDLE);
    if (d) {
        d->device = *out;
        d->instance = VK_NULL_HANDLE;
        for (unsigned k = 0; k < CHIPS; k++)
            if (chips[k].pd == pd)
                d->instance = chips[k].instance;
        d->physical = pd;
        d->family = ci->queueCreateInfoCount ? ci->pQueueCreateInfos[0].queueFamilyIndex : 0;
        d->queue = VK_NULL_HANDLE;
        d->rays = rays;
        d->upscale = upscale;
    }
    UNLOCK();
    return r;
}

/* ---- the window's calls, counted (docs/design.md section 192) ----
 * Handed on untouched, each to the loader's own entry point (which finds the device by the handle it is
 * given, as for vkCmdCopyImage above); only the answer is noted. */
static void answer(vkshim_answers *a, VkResult r)
{
    LOCK();
    if (r == VK_SUCCESS)
        a->ok++;
    else if (r == VK_SUBOPTIMAL_KHR)
        a->suboptimal++;
    else if (r == VK_ERROR_OUT_OF_DATE_KHR)
        a->out_of_date++;
    else {
        a->other++;
        a->other_last = (int)r;
    }
    UNLOCK();
}

static VkResult VKAPI_CALL shim_present(VkQueue queue, const VkPresentInfoKHR *info)
{
    static PFN_vkQueuePresentKHR real;
    if (!real)
        real = (PFN_vkQueuePresentKHR)os_sym(lib, "vkQueuePresentKHR");
    VkResult r = real(queue, info);
    answer(&s.window.present, r);
    return r;
}

static VkResult VKAPI_CALL shim_acquire(VkDevice dev, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence,
                                        uint32_t *index)
{
    static PFN_vkAcquireNextImageKHR real;
    if (!real)
        real = (PFN_vkAcquireNextImageKHR)os_sym(lib, "vkAcquireNextImageKHR");
    VkResult r = real(dev, swapchain, timeout, semaphore, fence, index);
    answer(&s.window.acquire, r);
    return r;
}

static VkResult VKAPI_CALL shim_create_swapchain(VkDevice dev, const VkSwapchainCreateInfoKHR *ci, const VkAllocationCallbacks *a,
                                                 VkSwapchainKHR *out)
{
    static PFN_vkCreateSwapchainKHR real;
    if (!real)
        real = (PFN_vkCreateSwapchainKHR)os_sym(lib, "vkCreateSwapchainKHR");
    VkResult r = real(dev, ci, a, out);
    LOCK();
    s.window.w = ci->imageExtent.width;
    s.window.h = ci->imageExtent.height;
    s.window.images = ci->minImageCount;
    s.window.mode = (uint32_t)ci->presentMode;
    s.window.renewed = ci->oldSwapchain != VK_NULL_HANDLE;
    if (r == VK_SUCCESS)
        s.window.made++;
    else {
        s.window.refused++;
        s.window.refused_last = (int)r;
    }
    UNLOCK();
    return r;
}

static VkResult VKAPI_CALL shim_surface(VkPhysicalDevice pd, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR *caps)
{
    static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR real;
    if (!real)
        real = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)os_sym(lib, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    VkResult r = real(pd, surface, caps);
    if (r == VK_SUCCESS) {
        LOCK();
        s.window.asked++;
        s.window.now_w = caps->currentExtent.width;
        s.window.now_h = caps->currentExtent.height;
        s.window.min_w = caps->minImageExtent.width;
        s.window.min_h = caps->minImageExtent.height;
        s.window.max_w = caps->maxImageExtent.width;
        s.window.max_h = caps->maxImageExtent.height;
        UNLOCK();
    }
    return r;
}

/* one of the three device calls above by its name, where the loader has its own entry point for it */
static PFN_vkVoidFunction window_call(const char *name)
{
    if (!strcmp(name, "vkQueuePresentKHR") && os_sym(lib, name)) return (PFN_vkVoidFunction)shim_present;
    if (!strcmp(name, "vkAcquireNextImageKHR") && os_sym(lib, name)) return (PFN_vkVoidFunction)shim_acquire;
    if (!strcmp(name, "vkCreateSwapchainKHR") && os_sym(lib, name)) return (PFN_vkVoidFunction)shim_create_swapchain;
    return NULL;
}

static PFN_vkVoidFunction VKAPI_CALL shim_gdpa(VkDevice dev, const char *name)
{
    PFN_vkVoidFunction real = real_gdpa(dev, name);
    if (!real)
        return NULL;
    PFN_vkVoidFunction counted = window_call(name);
    if (counted)
        return counted;
    if (!strcmp(name, "vkCreateImage")) return (PFN_vkVoidFunction)shim_create_image;
    if (!strcmp(name, "vkDestroyImage")) return (PFN_vkVoidFunction)shim_destroy_image;
    if (!strcmp(name, "vkCmdCopyImage")) return (PFN_vkVoidFunction)shim_copy_image;
    if (!strcmp(name, "vkGetDeviceQueue")) return (PFN_vkVoidFunction)shim_get_queue;
    if (!strcmp(name, "vkDestroyDevice")) return (PFN_vkVoidFunction)shim_destroy_device;
    return real;
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name)
{
    LOCK();
    if (!lib) {
        /* the real loader: the one SDL would have taken (its hint SDL_VULKAN_LIBRARY, as an environment
         * variable, names another than the system's) */
        const char *named = getenv("SDL_VULKAN_LIBRARY");
        lib = os_open(named && named[0] ? named : REAL_LOADER);
        real_gipa = lib ? (PFN_vkGetInstanceProcAddr)os_sym(lib, "vkGetInstanceProcAddr") : NULL;
        real_gdpa = lib ? (PFN_vkGetDeviceProcAddr)os_sym(lib, "vkGetDeviceProcAddr") : NULL;
        if (!real_gipa || !real_gdpa || !os_sym(lib, "vkCmdCopyImage"))
            real_gipa = NULL;
        else
            real_create_instance = (PFN_vkCreateInstance)real_gipa(NULL, "vkCreateInstance");
        s.gipa = real_gipa;
        s.gdpa = real_gdpa;
    }
    UNLOCK();
    if (!real_gipa || !real_create_instance)
        return NULL;
    if (!strcmp(name, "vkCreateInstance")) return (PFN_vkVoidFunction)shim_create_instance;
    if (!strcmp(name, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)vkGetInstanceProcAddr;
    PFN_vkVoidFunction real = real_gipa(instance, name);
    if (!real)
        return NULL;
    /* (the loader's functions of these three names do not differ from instance to instance) */
    if (!strcmp(name, "vkCreateDevice")) {
        real_create_device = (PFN_vkCreateDevice)real;
        return (PFN_vkVoidFunction)shim_create_device;
    }
    if (!strcmp(name, "vkEnumeratePhysicalDevices")) {
        real_enumerate = (PFN_vkEnumeratePhysicalDevices)real;
        return (PFN_vkVoidFunction)shim_enumerate;
    }
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)shim_gdpa;
    /* a device's functions asked of the instance: the ones that must be seen; the others go to the loader's
     * own (the game and SDL ask the device for theirs) */
    if (!strcmp(name, "vkDestroyDevice")) return (PFN_vkVoidFunction)shim_destroy_device;
    if (!strcmp(name, "vkGetDeviceQueue")) return (PFN_vkVoidFunction)shim_get_queue;
    if (!strcmp(name, "vkCreateImage")) return (PFN_vkVoidFunction)shim_create_image;
    if (!strcmp(name, "vkDestroyImage")) return (PFN_vkVoidFunction)shim_destroy_image;
    if (!strcmp(name, "vkCmdCopyImage")) return (PFN_vkVoidFunction)shim_copy_image;
    /* the window's calls (section 192), asked of the instance by SDL (the surface) or by anyone */
    if (!strcmp(name, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") && os_sym(lib, name)) return (PFN_vkVoidFunction)shim_surface;
    PFN_vkVoidFunction counted = window_call(name);
    if (counted)
        return counted;
    return real;
}

EXPORT vkshim_state *vkshim(void)
{
    return &s;
}
