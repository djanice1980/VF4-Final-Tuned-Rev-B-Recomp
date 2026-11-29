/* Ray traced light on Vulkan: see rt.h and docs/design.md section 74.
 *
 * A Vulkan device of its own on the GPU the renderer draws with (SDL's GPU layer does not hand
 * its own out), with VK_KHR_acceleration_structure and VK_KHR_ray_query. A frame is one command
 * buffer: the scene's buffers copied in, four bottom level structures and the top level one
 * built anew (the scene is in view space, so nothing of it stands still), the tracing shader
 * (shaders/rt_light.comp) run over the picture, its two results smoothed (shaders/rt_filter.comp)
 * and copied where the processor can read them. The call waits for it.
 *
 * Or, where the renderer's own device can be had (start_on; vkshare.h, docs/design.md section 114):
 * all of that on SDL's device and queue, the two results copied into the renderer's own images, and
 * the call does not wait.
 *
 * Vulkan's functions come through SDL's loader (no import library, the same on Windows and
 * Linux); its declarations are Khronos's headers in runtime/vulkan. */
#include "rt.h"
#include "gpu_shaders.h"
#include "view.h"
#include "vkshare.h"

#include <SDL3/SDL_vulkan.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <string.h>

#define INSTANCE_FUNCS(X) \
    X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceProperties2) \
    X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties) X(EnumerateDeviceExtensionProperties) \
    X(GetPhysicalDeviceFeatures2) X(CreateDevice) X(GetDeviceProcAddr)
#define DEVICE_FUNCS(X) \
    X(DestroyDevice) X(GetDeviceQueue) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandBuffer) \
    X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit) X(QueueWaitIdle) X(DeviceWaitIdle) X(CreateBuffer) X(DestroyBuffer) \
    X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(GetBufferDeviceAddress) \
    X(CmdCopyBuffer) X(CmdPipelineBarrier) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) \
    X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateShaderModule) X(DestroyShaderModule) \
    X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateComputePipelines) X(DestroyPipeline) X(CmdBindPipeline) \
    X(CmdBindDescriptorSets) X(CmdDispatch) X(CreateAccelerationStructureKHR) X(DestroyAccelerationStructureKHR) \
    X(GetAccelerationStructureBuildSizesKHR) X(CmdBuildAccelerationStructuresKHR) X(GetAccelerationStructureDeviceAddressKHR) \
    X(CreateQueryPool) X(DestroyQueryPool) X(CmdResetQueryPool) X(CmdWriteTimestamp) X(GetQueryPoolResults) \
    X(CmdCopyBufferToImage) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences)
#define DECLARE(n) static PFN_vk##n vk##n;
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
static PFN_vkCreateInstance vkCreateInstance;
INSTANCE_FUNCS(DECLARE)
DEVICE_FUNCS(DECLARE)

static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static VkCommandPool pool;
static VkCommandBuffer cmd;
static VkPhysicalDeviceMemoryProperties memp;
static VkDeviceSize scratch_align;
static VkDescriptorSetLayout dsl, fdsl;      /* the tracing shader's, the filter's */
static VkDescriptorPool dpool;
static VkDescriptorSet dset, fdset;
static VkPipelineLayout playout, fplayout;
static VkShaderModule module, fmodule;
static VkPipeline pipe, fpipe;
static int loaded;
/* On the renderer's own device (start_on): the instance, the device and the queue are SDL's, and nothing
 * of them is ended here. A frame's commands go to the queue with a fence. Where the results go into the
 * renderer's images the call does not wait for it; whatever the next frame overwrites (the staging
 * buffers, the command buffer, the structures, the descriptor sets) waits for that fence first (settle) */
static int shared;
static VkFence fence;
static int pending;                     /* a frame was sent with the fence and has not been waited for */
static double pend_pack, pend_call;     /* that frame's two times by the processor's clock, in ms */
#ifndef _WIN32
static double chip_last;                /* the chip's steps for the frame waited for last, in ms (0: not known) */
#endif
#define FENCE_NS 5000000000ull

/* Where a frame's time goes (rt.h's times; docs/design.md section 113). The call's own parts by the
 * processor's clock; the command buffer's steps by the graphics chip's timestamps, written after each
 * step is done. Sums in ms over t_n frames, apart for the frames the call waited for [0] and those it
 * did not [1]; the first frame after a start is left out (it holds work done once) */
enum { T_PACK, T_SEND, T_BUILD, T_RAYS, T_FILTER, T_BACK, T_REST, T_PARTS };
#define T_STAMPS 6
static VkQueryPool qpool;
static double ts_ns;                    /* one tick of the chip's timestamps in ns (0: it gives none) */
static double t_sum[2][T_PARTS], t_all[2];
static unsigned t_n[2];
static int t_first;

typedef struct vbuf {
    VkBuffer b;
    VkDeviceMemory m;
    VkDeviceSize size;
    void *map;
    VkDeviceAddress addr;
} vbuf;

#define ADDRESS VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
#define STORAGE VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
#define INPUT VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR

/* the frame's data: for each kind a staging buffer the processor writes and the GPU's own copy */
enum { B_POS, B_TRI, B_STRIP, B_STATE, B_LIGHTS, B_INST, B_KINDS };
static vbuf stage[B_KINDS], gpu[B_KINDS];
static const VkBufferUsageFlags kind_usage[B_KINDS] = { INPUT | ADDRESS, STORAGE, STORAGE, STORAGE, STORAGE, INPUT | ADDRESS };
static vbuf arena_stage, arena_gpu;     /* the texel arena: all of it mapped; the ranges that changed are copied */
static struct { Uint32 at, n; } *dirty;
static size_t dirty_n, dirty_cap;
static vbuf consts;                     /* the shader's constants, mapped */
static vbuf out_gpu[2], out_back[3];    /* the two results, and where the processor reads them (and the eye rays' lengths) */
static vbuf raw_light, raw_refl, raw_depth;     /* the two before the filter, and the eye rays' lengths */
static vbuf as_store[5], as_scratch;    /* the acceleration structures' memory (4 groups and the top), and the builds' */
static VkAccelerationStructureKHR as[5];
/* Kept meshes (rt.h, docs/design.md section 116): the frame's records of the parts the four groups'
 * structures are built of (the shader's inst[]; a kept record's begins with the matrix its build takes its
 * corners through), the pools (corners, records), and a frame's newly kept triangles on their way there */
static vbuf rec_stage, rec_gpu, kpos_gpu, ktri_gpu, knew_stage[2];
static int kpools;                      /* the pools have their full size */

static int fail(const char *what, VkResult r)
{
    SDL_SetError("ray tracing (Vulkan): %s failed (%d)", what, (int)r);
    return -1;
}

static void vbuf_free(vbuf *b)
{
    if (b->b)
        vkDestroyBuffer(dev, b->b, NULL);
    if (b->m)
        vkFreeMemory(dev, b->m, NULL);      /* unmaps too */
    SDL_zerop(b);
}

/* a buffer of at least size bytes (kept when it is large enough); host 1: the processor's memory,
 * mapped, to write into; 2: to read from (cached memory: reading the write-combined kind that
 * suits writing is many times slower) */
static int vbuf_room(vbuf *b, VkDeviceSize size, VkBufferUsageFlags usage, int host)
{
    if (b->b && b->size >= size)
        return 0;
    vbuf_free(b);
    VkDeviceSize s = 65536;
    while (s < size)
        s *= 2;
    VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = s, .usage = usage,
                              .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    VkResult r = vkCreateBuffer(dev, &ci, NULL, &b->b);
    if (r != VK_SUCCESS)
        return fail("vkCreateBuffer", r);
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, b->b, &mr);
    VkMemoryPropertyFlags want = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = UINT32_MAX;
    if (host == 2)
        for (uint32_t i = 0; i < memp.memoryTypeCount && type == UINT32_MAX; i++)
            if ((mr.memoryTypeBits >> i & 1) &&
                (memp.memoryTypes[i].propertyFlags & (want | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) == (want | VK_MEMORY_PROPERTY_HOST_CACHED_BIT))
                type = i;
    for (uint32_t i = 0; i < memp.memoryTypeCount && type == UINT32_MAX; i++)
        if ((mr.memoryTypeBits >> i & 1) && (memp.memoryTypes[i].propertyFlags & want) == want)
            type = i;
    if (type == UINT32_MAX)
        return fail("finding memory", VK_ERROR_OUT_OF_DEVICE_MEMORY);
    VkMemoryAllocateFlagsInfo fi = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT };
    VkMemoryAllocateInfo mi = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = usage & ADDRESS ? &fi : NULL,
                                .allocationSize = mr.size, .memoryTypeIndex = type };
    if ((r = vkAllocateMemory(dev, &mi, NULL, &b->m)) != VK_SUCCESS || (r = vkBindBufferMemory(dev, b->b, b->m, 0)) != VK_SUCCESS)
        return fail("buffer memory", r);
    if (host && (r = vkMapMemory(dev, b->m, 0, VK_WHOLE_SIZE, 0, &b->map)) != VK_SUCCESS)
        return fail("vkMapMemory", r);
    if (usage & ADDRESS) {
        VkBufferDeviceAddressInfo a = { .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b->b };
        b->addr = vkGetBufferDeviceAddress(dev, &a);
    }
    b->size = s;
    return 0;
}

/* a frame's times taken into the sums. apart 0: the call waited for the graphics chip, and "the rest"
 * is what of the call is neither the packing nor a step (the command buffer's making, the hand-over,
 * the wait's own delay); 1: it did not, and the rest is the call less the packing */
static void took(double pack, double call, int apart)
{
    Uint64 ts[T_STAMPS];
#ifndef _WIN32
    chip_last = 0;
#endif
    if (qpool && vkGetQueryPoolResults(dev, qpool, 0, T_STAMPS, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return;
#ifndef _WIN32
    if (qpool && ts[T_STAMPS - 1] >= ts[0])
        chip_last = (double)(ts[T_STAMPS - 1] - ts[0]) * ts_ns / 1e6;
#endif
    if (t_first) {
        t_first = 0;
        return;
    }
    double steps = 0;
    if (qpool)
        for (int i = 0; i < T_STAMPS - 1; i++) {
            double ms = ts[i + 1] >= ts[i] ? (double)(ts[i + 1] - ts[i]) * ts_ns / 1e6 : 0;
            t_sum[apart][T_SEND + i] += ms;
            steps += ms;
        }
    double rest = call - pack - (apart ? 0 : steps);
    t_sum[apart][T_PACK] += pack;
    t_sum[apart][T_REST] += rest > 0 ? rest : 0;
    t_all[apart] += call;
    t_n[apart]++;
}

/* the frame sent last and not waited for has run; its times are taken. 0, or -1 */
static int settle(void)
{
    if (!pending)
        return 0;
    VkResult r = vkWaitForFences(dev, 1, &fence, VK_TRUE, FENCE_NS);
    if (r != VK_SUCCESS)
        return fail("waiting for the frame sent last", r);
    pending = 0;
    took(pend_pack, pend_call, 1);
    return 0;
}

#ifndef _WIN32
static void rt_vk_settle(void)
{
    if (dev)
        settle();       /* (a fault is the next trace's to tell) */
}
#endif

static void rt_vk_stop(void)
{
    if (dev) {
        if (!shared)
            vkDeviceWaitIdle(dev);
        else if (pending)
            vkWaitForFences(dev, 1, &fence, VK_TRUE, FENCE_NS);
        for (int i = 0; i < 5; i++) {
            if (as[i])
                vkDestroyAccelerationStructureKHR(dev, as[i], NULL);
            as[i] = VK_NULL_HANDLE;
            vbuf_free(&as_store[i]);
        }
        for (int i = 0; i < B_KINDS; i++) {
            vbuf_free(&stage[i]);
            vbuf_free(&gpu[i]);
        }
        for (int i = 0; i < 2; i++)
            vbuf_free(&out_gpu[i]);
        for (int i = 0; i < 3; i++)
            vbuf_free(&out_back[i]);
        vbuf_free(&raw_light);
        vbuf_free(&raw_refl);
        vbuf_free(&raw_depth);
        vbuf_free(&arena_stage);
        vbuf_free(&arena_gpu);
        vbuf_free(&consts);
        vbuf_free(&as_scratch);
        vbuf_free(&rec_stage);
        vbuf_free(&rec_gpu);
        vbuf_free(&kpos_gpu);
        vbuf_free(&ktri_gpu);
        vbuf_free(&knew_stage[0]);
        vbuf_free(&knew_stage[1]);
        if (pipe) vkDestroyPipeline(dev, pipe, NULL);
        if (fpipe) vkDestroyPipeline(dev, fpipe, NULL);
        if (playout) vkDestroyPipelineLayout(dev, playout, NULL);
        if (fplayout) vkDestroyPipelineLayout(dev, fplayout, NULL);
        if (module) vkDestroyShaderModule(dev, module, NULL);
        if (fmodule) vkDestroyShaderModule(dev, fmodule, NULL);
        if (dpool) vkDestroyDescriptorPool(dev, dpool, NULL);
        if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, NULL);
        if (fdsl) vkDestroyDescriptorSetLayout(dev, fdsl, NULL);
        if (pool) vkDestroyCommandPool(dev, pool, NULL);
        if (qpool) vkDestroyQueryPool(dev, qpool, NULL);
        if (fence) vkDestroyFence(dev, fence, NULL);
        if (!shared)
            vkDestroyDevice(dev, NULL);
    }
    qpool = VK_NULL_HANDLE;
    fence = VK_NULL_HANDLE;
    pending = 0;
    shared = 0;
    if (inst)
        vkDestroyInstance(inst, NULL);
    if (loaded)
        SDL_Vulkan_UnloadLibrary();
    dev = VK_NULL_HANDLE;
    inst = VK_NULL_HANDLE;
    pipe = VK_NULL_HANDLE; playout = VK_NULL_HANDLE; module = VK_NULL_HANDLE; dpool = VK_NULL_HANDLE; dsl = VK_NULL_HANDLE;
    fpipe = VK_NULL_HANDLE; fplayout = VK_NULL_HANDLE; fmodule = VK_NULL_HANDLE; fdsl = VK_NULL_HANDLE;
    pool = VK_NULL_HANDLE;
    dirty_n = 0;
    loaded = 0;
    kpools = 0;
    rt_keep_drop();     /* the pools went with the device */
}

/* What the tracer needs to know of the graphics chip pd. fam: its queue's family (UINT32_MAX: the first
 * that computes is taken); the family is returned */
static uint32_t chip_facts(uint32_t fam)
{
    vkGetPhysicalDeviceMemoryProperties(pd, &memp);
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asp = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
    VkPhysicalDeviceProperties2 p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &asp };
    vkGetPhysicalDeviceProperties2(pd, &p2);
    scratch_align = asp.minAccelerationStructureScratchOffsetAlignment ? asp.minAccelerationStructureScratchOffsetAlignment : 256;
    VkQueueFamilyProperties qf[16];
    uint32_t nqf = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &nqf, qf);
    if (fam == UINT32_MAX) {
        fam = 0;
        for (uint32_t i = 0; i < nqf; i++)
            if (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                fam = i;
                break;
            }
    }
    ts_ns = fam < nqf && qf[fam].timestampValidBits ? (double)p2.properties.limits.timestampPeriod : 0;
    return fam;
}

static int setup(uint32_t fam);

static int rt_vk_start(const char *gpu_name)
{
    if (dev)
        return 0;
    if (!SDL_Vulkan_LoadLibrary(NULL))
        return -1;
    loaded = 1;
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!vkGetInstanceProcAddr || !(vkCreateInstance = (PFN_vkCreateInstance)vkGetInstanceProcAddr(NULL, "vkCreateInstance"))) {
        rt_vk_stop();
        return SDL_SetError("ray tracing (Vulkan): no Vulkan loader"), -1;
    }
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "vf4ft ray tracing", .apiVersion = VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VkResult r = vkCreateInstance(&ici, NULL, &inst);
    if (r != VK_SUCCESS) {
        inst = VK_NULL_HANDLE;
        rt_vk_stop();
        return fail("vkCreateInstance", r);
    }
#define LOAD(n) if (!(vk##n = (PFN_vk##n)vkGetInstanceProcAddr(inst, "vk" #n))) { rt_vk_stop(); return SDL_SetError("ray tracing (Vulkan): no vk" #n), -1; }
    INSTANCE_FUNCS(LOAD)
#undef LOAD
    /* the GPU the renderer draws with, by its name; it must have the two extensions */
    VkPhysicalDevice pds[16];
    uint32_t npd = 16;
    vkEnumeratePhysicalDevices(inst, &npd, pds);
    pd = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < npd && !pd; i++) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(pds[i], &props);
        if (!gpu_name || !gpu_name[0] || !strcmp(props.deviceName, gpu_name))
            pd = pds[i];
    }
    if (!pd) {
        rt_vk_stop();
        return SDL_SetError("ray tracing (Vulkan): no GPU named \"%s\"", gpu_name ? gpu_name : ""), -1;
    }
    static VkExtensionProperties have[512];
    uint32_t nhave = 512;
    vkEnumerateDeviceExtensionProperties(pd, NULL, &nhave, have);
    const char *exts[] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME,
                           VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME };
    for (int e = 0; e < 3; e++) {
        int found = 0;
        for (uint32_t i = 0; i < nhave && !found; i++)
            found = !strcmp(have[i].extensionName, exts[e]);
        if (!found) {
            rt_vk_stop();
            return SDL_SetError("ray tracing (Vulkan): this GPU or its driver has no %s", exts[e]), -1;
        }
    }
    uint32_t fam = chip_facts(UINT32_MAX);
    float prio = 1;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = fam, .queueCount = 1,
                                    .pQueuePriorities = &prio };
    VkPhysicalDeviceVulkan12Features f12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .bufferDeviceAddress = VK_TRUE };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR fas = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
                                                             .pNext = &f12, .accelerationStructure = VK_TRUE };
    VkPhysicalDeviceRayQueryFeaturesKHR frq = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, .pNext = &fas,
                                                .rayQuery = VK_TRUE };
    VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &frq };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f2, .queueCreateInfoCount = 1,
                               .pQueueCreateInfos = &qci, .enabledExtensionCount = 3, .ppEnabledExtensionNames = exts };
    if ((r = vkCreateDevice(pd, &dci, NULL, &dev)) != VK_SUCCESS) {
        dev = VK_NULL_HANDLE;
        rt_vk_stop();
        return fail("vkCreateDevice", r);
    }
#define LOAD(n) if (!(vk##n = (PFN_vk##n)vkGetDeviceProcAddr(dev, "vk" #n))) { rt_vk_stop(); return SDL_SetError("ray tracing (Vulkan): no vk" #n), -1; }
    vkDestroyDevice = (PFN_vkDestroyDevice)vkGetDeviceProcAddr(dev, "vkDestroyDevice");
    vkDeviceWaitIdle = (PFN_vkDeviceWaitIdle)vkGetDeviceProcAddr(dev, "vkDeviceWaitIdle");
    DEVICE_FUNCS(LOAD)
#undef LOAD
    vkGetDeviceQueue(dev, fam, 0, &queue);
    return setup(fam);
}

#ifndef _WIN32      /* (the Linux game's alone: section 114) */
/* the tracer on the renderer's own device (rt.h; docs/design.md section 114) */
static int rt_vk_start_on(const vkshare_dev *on)
{
    if (dev)
        return 0;
    if (!on || !on->device || !on->queue || !on->instance || !on->gipa || !on->gdpa || !on->rays)
        return SDL_SetError("ray tracing (Vulkan): the renderer's device was not made with ray queries"), -1;
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)on->gipa;
    vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)on->gdpa;
#define LOAD(n) if (!(vk##n = (PFN_vk##n)vkGetInstanceProcAddr((VkInstance)on->instance, "vk" #n))) \
        return SDL_SetError("ray tracing (Vulkan): no vk" #n), -1;
    LOAD(GetPhysicalDeviceProperties2) LOAD(GetPhysicalDeviceMemoryProperties) LOAD(GetPhysicalDeviceQueueFamilyProperties)
#undef LOAD
#define LOAD(n) if (!(vk##n = (PFN_vk##n)vkGetDeviceProcAddr((VkDevice)on->device, "vk" #n))) \
        return SDL_SetError("ray tracing (Vulkan): no vk" #n), -1;
    DEVICE_FUNCS(LOAD)
#undef LOAD
    shared = 1;
    pd = (VkPhysicalDevice)on->physical;
    dev = (VkDevice)on->device;
    queue = (VkQueue)on->queue;
    chip_facts(on->family);
    VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkResult r = vkCreateFence(dev, &fi, NULL, &fence);
    if (r != VK_SUCCESS) {
        fence = VK_NULL_HANDLE;
        rt_vk_stop();
        return fail("vkCreateFence", r);
    }
    return setup(on->family);
}
#endif

/* what the tracer keeps on its device, whoever made it: 0, or -1 with everything ended */
static int setup(uint32_t fam)
{
    VkResult r;
    if (ts_ns > 0) {    /* the steps' times (rt.h's times): without the pool there are none, and nothing else changes */
        VkQueryPoolCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                     .queryCount = T_STAMPS };
        if (vkCreateQueryPool(dev, &qi, NULL, &qpool) != VK_SUCCESS) {
            qpool = VK_NULL_HANDLE;
            ts_ns = 0;
        }
    }
    t_first = 1;
    VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = fam };
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                        .commandBufferCount = 1 };
    if ((r = vkCreateCommandPool(dev, &pci, NULL, &pool)) != VK_SUCCESS)
        goto failed;
    cai.commandPool = pool;
    if ((r = vkAllocateCommandBuffers(dev, &cai, &cmd)) != VK_SUCCESS)
        goto failed;
    /* the tracing shader and what it reads: 0 the top level structure, 1 the constants, 2 to 12 buffers
     * (10 the instances' records, 11 and 12 the kept meshes' pools); the filter: 0 the constants, 1 to 5 buffers */
    VkDescriptorSetLayoutBinding lb[13], flb[6];
    SDL_zeroa(lb);
    SDL_zeroa(flb);
    for (uint32_t i = 0; i < 6; i++) {
        flb[i].binding = i;
        flb[i].descriptorCount = 1;
        flb[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        flb[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    for (uint32_t i = 0; i < 13; i++) {
        lb[i].binding = i;
        lb[i].descriptorCount = 1;
        lb[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        lb[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR
                               : i == 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    VkDescriptorSetLayoutCreateInfo lci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 13, .pBindings = lb };
    VkDescriptorSetLayoutCreateInfo flci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 6, .pBindings = flb };
    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 },
                                   { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16 } };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 3, .pPoolSizes = ps };
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorSetCount = 1 };
    if ((r = vkCreateDescriptorSetLayout(dev, &lci, NULL, &dsl)) != VK_SUCCESS ||
        (r = vkCreateDescriptorSetLayout(dev, &flci, NULL, &fdsl)) != VK_SUCCESS ||
        (r = vkCreateDescriptorPool(dev, &dpi, NULL, &dpool)) != VK_SUCCESS)
        goto failed;
    dai.descriptorPool = dpool;
    dai.pSetLayouts = &dsl;
    if ((r = vkAllocateDescriptorSets(dev, &dai, &dset)) != VK_SUCCESS)
        goto failed;
    dai.pSetLayouts = &fdsl;
    if ((r = vkAllocateDescriptorSets(dev, &dai, &fdset)) != VK_SUCCESS)
        goto failed;
    /* the shader's words, where words may be read (the header has them as bytes) */
    static uint32_t code[(sizeof spv_rt_light_comp + 3) / 4];
    memcpy(code, spv_rt_light_comp, sizeof spv_rt_light_comp);
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof spv_rt_light_comp,
                                     .pCode = code };
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    if ((r = vkCreateShaderModule(dev, &smi, NULL, &module)) != VK_SUCCESS || (r = vkCreatePipelineLayout(dev, &pli, NULL, &playout)) != VK_SUCCESS)
        goto failed;
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = playout };
    cpi.stage = (VkPipelineShaderStageCreateInfo){ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main" };
    if ((r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe)) != VK_SUCCESS)
        goto failed;
    static uint32_t fcode[(sizeof spv_rt_filter_comp + 3) / 4];
    memcpy(fcode, spv_rt_filter_comp, sizeof spv_rt_filter_comp);
    smi.codeSize = sizeof spv_rt_filter_comp;
    smi.pCode = fcode;
    pli.pSetLayouts = &fdsl;
    if ((r = vkCreateShaderModule(dev, &smi, NULL, &fmodule)) != VK_SUCCESS || (r = vkCreatePipelineLayout(dev, &pli, NULL, &fplayout)) != VK_SUCCESS)
        goto failed;
    cpi.layout = fplayout;
    cpi.stage.module = fmodule;
    if ((r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &fpipe)) != VK_SUCCESS)
        goto failed;
    /* the texel arena, whole, and the constants */
    if (vbuf_room(&arena_stage, (VkDeviceSize)VIEW_GPU_ARENA * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1) ||
        vbuf_room(&arena_gpu, (VkDeviceSize)VIEW_GPU_ARENA * 4, STORAGE | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0) ||
        vbuf_room(&consts, sizeof(rt_consts), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, 1) ||
        /* (the pools: small until a mesh is kept, since the shader must have something there) */
        vbuf_room(&kpos_gpu, 65536, STORAGE | INPUT | ADDRESS | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0) ||
        vbuf_room(&ktri_gpu, 65536, STORAGE | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0)) {
        rt_vk_stop();
        return -1;
    }
    kpools = 0;
    rt_keep_drop();     /* (a start anew: what the plan thinks the card has, it has not) */
    return 0;
failed:
    rt_vk_stop();
    return fail("setting up", r);
}

static void rt_vk_texels(Uint32 at, Uint32 n, const Uint32 *data)
{
    if (!dev || (size_t)at + n > VIEW_GPU_ARENA || !n)
        return;
    if (pending)
        settle();       /* (the frame sent last reads the staging arena; the renderer has settled before, as a rule) */
    memcpy((Uint32 *)arena_stage.map + at, data, (size_t)n * 4);
    if (dirty_n == dirty_cap) {
        size_t c = dirty_cap ? dirty_cap * 2 : 64;
        void *p = SDL_realloc(dirty, c * sizeof *dirty);
        if (!p)
            return;
        dirty = p;
        dirty_cap = c;
    }
    dirty[dirty_n].at = at;
    dirty[dirty_n++].n = n;
}

/* everything written before is done before anything after reads it */
static void barrier(void)
{
    VkMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                          .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                          .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT |
                                           VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR };
    VkPipelineStageFlags stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                  VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    vkCmdPipelineBarrier(cmd, stages, stages, 0, 1, &b, 0, NULL, 0, NULL);
}

/* an acceleration structure of the frame in slot i (the last frame's there goes), recorded: n geometries,
 * geom[k] with prims[k] of what it is made of */
static int build(int i, const VkAccelerationStructureGeometryKHR *geom, const uint32_t *prims, uint32_t n,
                 VkAccelerationStructureTypeKHR type, VkDeviceAddress *addr)
{
    static VkAccelerationStructureBuildRangeInfoKHR ranges[RT_KEEP_RECS + 8];
    VkAccelerationStructureBuildGeometryInfoKHR bi = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
                                                       .type = type,
                                                       .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
                                                       .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
                                                       .geometryCount = n, .pGeometries = geom };
    VkAccelerationStructureBuildSizesInfoKHR sz = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    if (n > RT_KEEP_RECS + 8)
        return SDL_SetError("ray tracing (Vulkan): a structure of %u parts", n), -1;
    vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, prims, &sz);
    if (as[i])
        vkDestroyAccelerationStructureKHR(dev, as[i], NULL);
    as[i] = VK_NULL_HANDLE;
    if (vbuf_room(&as_store[i], sz.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | ADDRESS, 0))
        return -1;
    VkAccelerationStructureCreateInfoKHR ci = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                                                .buffer = as_store[i].b, .size = sz.accelerationStructureSize, .type = type };
    VkResult r = vkCreateAccelerationStructureKHR(dev, &ci, NULL, &as[i]);
    if (r != VK_SUCCESS)
        return fail("vkCreateAccelerationStructureKHR", r);
    bi.dstAccelerationStructure = as[i];
    /* each build its own part of the scratch memory: they are in one command buffer */
    static const VkDeviceSize part = 16u << 20;
    if (sz.buildScratchSize + scratch_align > part)
        return SDL_SetError("ray tracing (Vulkan): a build needs %llu bytes to work in", (unsigned long long)sz.buildScratchSize), -1;
    VkDeviceAddress a = as_scratch.addr + (VkDeviceAddress)i * part;
    bi.scratchData.deviceAddress = (a + scratch_align - 1) / scratch_align * scratch_align;
    for (uint32_t k = 0; k < n; k++)
        ranges[k] = (VkAccelerationStructureBuildRangeInfoKHR){ .primitiveCount = prims[k] };
    const VkAccelerationStructureBuildRangeInfoKHR *pr = ranges;
    vkCmdBuildAccelerationStructuresKHR(cmd, 1, &bi, &pr);
    VkAccelerationStructureDeviceAddressInfoKHR ai = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
                                                       .accelerationStructure = as[i] };
    *addr = vkGetAccelerationStructureDeviceAddressKHR(dev, &ai);
    return 0;
}

/* a buffer of w x h words into the whole of an image of the renderer's, recorded. What the image held is
 * of no interest ("undefined" as the layout it comes from: whatever SDL left it in); it is given back in
 * the layout SDL keeps a texture that is only sampled in */
static void to_image(VkImage image, VkBuffer from, uint32_t w, uint32_t h)
{
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                               .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy c = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { w, h, 1 } };
    vkCmdCopyBufferToImage(cmd, from, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

/* the pools at their full size (they are small until a record is kept); 0, or -1 */
static int kept_room(void)
{
    if (kpools)
        return 0;
    if (vbuf_room(&kpos_gpu, (VkDeviceSize)RT_KEEP_TRIS * 36, STORAGE | INPUT | ADDRESS | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0) ||
        vbuf_room(&ktri_gpu, (VkDeviceSize)RT_KEEP_TRIS * sizeof(rt_mtri), STORAGE | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0))
        return -1;
    kpools = 1;
    return 0;
}

/* rt.h's trace (into NULL) and trace_into (into: the three images; the third 0: not wanted) */
static int run(const view_gpu_frame *f, int w, int h, const rt_quality *q, const Uint32 **light, const Uint32 **refl,
               const float **reach, const Uint64 *into)
{
    if (!dev)
        return SDL_SetError("ray tracing (Vulkan): not started"), -1;
    if (into && !shared)
        return SDL_SetError("ray tracing (Vulkan): not on the renderer's device"), -1;
    if (settle())
        return -1;
    int lengths = into ? into[2] != 0 : reach != NULL;  /* the eye rays' lengths are wanted */
    Uint64 c0 = SDL_GetTicksNS();
#define STAMP(i) do { if (qpool) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, i); } while (0)
    /* A frame that comes with its strip records alone (section 116): which of them are kept, and the
     * triangles of the rest, which go on as a frame's triangles ever did. The frame before has been waited
     * for: nothing on the card is in use */
    rt_plan pl;
    view_gpu_frame planned;
    SDL_zero(pl);
    if (!f->rt_tris && f->rt_jobs && f->nrt_strips) {
        if (rt_keep_plan(f, &pl) || ((pl.new_ntri || pl.ninst) && kept_room()))
            return -1;
        planned = *f;
        planned.rt_tris = pl.flat;
        planned.nrt_tris = pl.nflat;
        f = &planned;
    }
    Uint32 nk = pl.ninst, new_tris = pl.new_ntri;
    rt_scene sc;
    rt_scene_count(f, &sc);
    if (!sc.ntri && !nk)
        return 1;       /* nothing for the rays in this frame (rt.h): no fault */
    size_t bytes[B_KINDS] = { (size_t)sc.ntri * 36, (size_t)sc.ntri * sizeof(rt_tri), (size_t)f->nrt_strips * sizeof *f->rt_strips,
                              (size_t)f->nst * sizeof *f->st, (size_t)f->nlights * sizeof(float),
                              4 * sizeof(VkAccelerationStructureInstanceKHR) };
    if (vbuf_room(&rec_stage, (4 + (VkDeviceSize)nk) * sizeof(rt_inst) + 64, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1) ||
        vbuf_room(&rec_gpu, (4 + (VkDeviceSize)nk) * sizeof(rt_inst) + 64, STORAGE | INPUT | ADDRESS | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0) ||
        (new_tris && (vbuf_room(&knew_stage[0], (VkDeviceSize)new_tris * 36, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1) ||
                      vbuf_room(&knew_stage[1], (VkDeviceSize)new_tris * sizeof(rt_mtri), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1))))
        return -1;
    for (int k = 0; k < B_KINDS; k++)
        if (vbuf_room(&stage[k], bytes[k] + 64, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1) ||
            vbuf_room(&gpu[k], bytes[k] + 64, kind_usage[k] | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0))
            return -1;
    VkDeviceSize pixels = (VkDeviceSize)w * (VkDeviceSize)h * 4;
    for (int i = 0; i < 2; i++)
        if (vbuf_room(&out_gpu[i], pixels, STORAGE | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0) ||
            (!into && vbuf_room(&out_back[i], pixels, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 2)))
            return -1;
    if (vbuf_room(&as_scratch, 5u * (16u << 20), STORAGE | ADDRESS, 0) || vbuf_room(&raw_light, pixels, STORAGE, 0) ||
        vbuf_room(&raw_refl, pixels, STORAGE, 0) || vbuf_room(&raw_depth, pixels, STORAGE | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0) ||
        (!into && lengths && vbuf_room(&out_back[2], pixels, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 2)))
        return -1;
    rt_scene_fill(f, &sc, stage[B_TRI].map, stage[B_POS].map, w, h, VIEW_GPU_ARENA, q, pl.pts, pl.npts);
    /* The parts the four groups' structures are built of, one after the other: a group's own triangles of the
     * frame (if it has any), then its kept records. part_of: for each the kept record it is (-1: the frame's
     * triangles); the records themselves go into memory that is slow to read */
    static Sint32 part_of[RT_KEEP_RECS + 4];
    rt_inst *rec = rec_stage.map;
    Uint32 gfirst[4], gn[4], nrec = 0;
    for (Uint32 g = 0; g < 4; g++) {
        gfirst[g] = nrec;
        if (sc.count[g]) {
            memset(&rec[nrec], 0, sizeof *rec);
            rec[nrec].base = sc.base[g];
            part_of[nrec++] = -1;
        }
        for (Uint32 k = 0; k < nk; k++)
            if (pl.uses[k].group == g) {
                rec[nrec] = pl.insts[k];
                part_of[nrec++] = (Sint32)k;
            }
        gn[g] = nrec - gfirst[g];
    }
    if (new_tris) {     /* (one after the other in the pools, so one piece of each) */
        memcpy(knew_stage[0].map, pl.kpos + (size_t)pl.new_first * 9, (size_t)new_tris * 36);
        memcpy(knew_stage[1].map, pl.ktri + pl.new_first, (size_t)new_tris * sizeof(rt_mtri));
    }
    memcpy(stage[B_STRIP].map, f->rt_strips, bytes[B_STRIP]);
    memcpy(stage[B_STATE].map, f->st, bytes[B_STATE]);
    memcpy(stage[B_LIGHTS].map, f->lights, bytes[B_LIGHTS]);
    /* (the shader finds a hit's part by its group's first: where the DirectX tracer has a group's first triangle) */
    rt_consts cu = sc.consts;
    for (int g = 0; g < 4; g++)
        cu.base[g] = (Sint32)gfirst[g];
    memcpy(consts.map, &cu, sizeof cu);
    Uint64 c1 = SDL_GetTicksNS();

    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    VkResult r;
    if ((r = vkResetCommandBuffer(cmd, 0)) != VK_SUCCESS || (r = vkBeginCommandBuffer(cmd, &bi)) != VK_SUCCESS)
        return fail("starting the command buffer", r);
    if (qpool)
        vkCmdResetQueryPool(cmd, qpool, 0, T_STAMPS);
    STAMP(0);
    /* the frame's data and the texels that changed */
    for (int k = 0; k < B_KINDS - 1; k++)
        if (bytes[k]) {
            VkBufferCopy c = { 0, 0, bytes[k] };
            vkCmdCopyBuffer(cmd, stage[k].b, gpu[k].b, 1, &c);
        }
    for (size_t i = 0; i < dirty_n; i++) {
        VkBufferCopy c = { (VkDeviceSize)dirty[i].at * 4, (VkDeviceSize)dirty[i].at * 4, (VkDeviceSize)dirty[i].n * 4 };
        vkCmdCopyBuffer(cmd, arena_stage.b, arena_gpu.b, 1, &c);
    }
    dirty_n = 0;
    if (nrec) {
        VkBufferCopy c = { 0, 0, nrec * sizeof(rt_inst) };
        vkCmdCopyBuffer(cmd, rec_stage.b, rec_gpu.b, 1, &c);
    }
    if (new_tris) {     /* the newly kept records' triangles, to their places in the pools */
        VkBufferCopy c = { 0, (VkDeviceSize)pl.new_first * 36, (VkDeviceSize)new_tris * 36 };
        vkCmdCopyBuffer(cmd, knew_stage[0].b, kpos_gpu.b, 1, &c);
        VkBufferCopy d = { 0, (VkDeviceSize)pl.new_first * sizeof(rt_mtri), (VkDeviceSize)new_tris * sizeof(rt_mtri) };
        vkCmdCopyBuffer(cmd, knew_stage[1].b, ktri_gpu.b, 1, &d);
    }
    barrier();
    STAMP(1);
    /* the four groups' structures: each of its parts, the frame's own triangles as they were sent and a kept
     * record's from the pool through its matrix */
    static VkAccelerationStructureGeometryKHR geos[RT_KEEP_RECS + 4];
    static uint32_t prims[RT_KEEP_RECS + 4];
    VkAccelerationStructureInstanceKHR *insts = stage[B_INST].map;
    uint32_t ninst = 0;
    memset(insts, 0, 4 * sizeof *insts);
    for (int g = 0; g < 4; g++) {
        if (!gn[g])
            continue;
        for (Uint32 k = 0; k < gn[g]; k++) {
            Uint32 at = gfirst[g] + k;
            Sint32 kept = part_of[at];
            geos[k] = (VkAccelerationStructureGeometryKHR){
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
                .flags = g & 1 ? VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR : VK_GEOMETRY_OPAQUE_BIT_KHR };
            if (kept < 0) {
                geos[k].geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){
                    .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                    .vertexData.deviceAddress = gpu[B_POS].addr + (VkDeviceAddress)sc.base[g] * 36, .vertexStride = 12,
                    .maxVertex = sc.count[g] * 3 - 1, .indexType = VK_INDEX_TYPE_NONE_KHR };
                prims[k] = sc.count[g];
            } else {
                geos[k].geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){
                    .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                    .vertexData.deviceAddress = kpos_gpu.addr + (VkDeviceAddress)pl.insts[kept].base * 36, .vertexStride = 12,
                    .maxVertex = pl.uses[kept].ntri * 3 - 1, .indexType = VK_INDEX_TYPE_NONE_KHR,
                    .transformData.deviceAddress = rec_gpu.addr + (VkDeviceAddress)at * sizeof(rt_inst) };
                prims[k] = pl.uses[kept].ntri;
            }
        }
        VkAccelerationStructureInstanceKHR *in = &insts[ninst++];
        if (build(g, geos, prims, gn[g], VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, &in->accelerationStructureReference))
            return -1;
        in->transform.matrix[0][0] = in->transform.matrix[1][1] = in->transform.matrix[2][2] = 1;
        in->instanceCustomIndex = (uint32_t)g;
        in->mask = g < 2 ? 1 : 2;
        in->flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    }
    VkBufferCopy ic = { 0, 0, 4 * sizeof *insts };
    vkCmdCopyBuffer(cmd, stage[B_INST].b, gpu[B_INST].b, 1, &ic);
    barrier();
    VkAccelerationStructureGeometryKHR tgeo = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                                                .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR };
    tgeo.geometry.instances = (VkAccelerationStructureGeometryInstancesDataKHR){
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, .data.deviceAddress = gpu[B_INST].addr };
    VkDeviceAddress top;
    if (build(4, &tgeo, &ninst, 1, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, &top))
        return -1;
    barrier();
    STAMP(2);
    /* the shader over the picture */
    VkWriteDescriptorSetAccelerationStructureKHR was = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
                                                         .accelerationStructureCount = 1, .pAccelerationStructures = &as[4] };
    const vbuf *bufs[13] = { NULL, &consts, &gpu[B_TRI], &gpu[B_STRIP], &gpu[B_STATE], &gpu[B_LIGHTS], &arena_gpu, &raw_light, &raw_refl,
                             &raw_depth, &rec_gpu, &kpos_gpu, &ktri_gpu };
    VkDescriptorBufferInfo binfo[13];
    VkWriteDescriptorSet wr[13];
    SDL_zeroa(wr);
    for (uint32_t i = 0; i < 13; i++) {
        wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[i].dstSet = dset;
        wr[i].dstBinding = i;
        wr[i].descriptorCount = 1;
        wr[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR
                               : i == 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if (i == 0)
            wr[i].pNext = &was;
        else {
            binfo[i] = (VkDescriptorBufferInfo){ bufs[i]->b, 0, VK_WHOLE_SIZE };
            wr[i].pBufferInfo = &binfo[i];
        }
    }
    vkUpdateDescriptorSets(dev, 13, wr, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &dset, 0, NULL);
    vkCmdDispatch(cmd, (uint32_t)(w + 7) / 8, (uint32_t)(h + 7) / 8, 1);
    barrier();
    STAMP(3);
    /* the two smoothed */
    const vbuf *fbufs[6] = { &consts, &raw_light, &raw_depth, &out_gpu[0], &raw_refl, &out_gpu[1] };
    VkDescriptorBufferInfo finfo[6];
    VkWriteDescriptorSet fwr[6];
    SDL_zeroa(fwr);
    for (uint32_t i = 0; i < 6; i++) {
        finfo[i] = (VkDescriptorBufferInfo){ fbufs[i]->b, 0, VK_WHOLE_SIZE };
        fwr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        fwr[i].dstSet = fdset;
        fwr[i].dstBinding = i;
        fwr[i].descriptorCount = 1;
        fwr[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        fwr[i].pBufferInfo = &finfo[i];
    }
    vkUpdateDescriptorSets(dev, 6, fwr, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fpipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fplayout, 0, 1, &fdset, 0, NULL);
    vkCmdDispatch(cmd, (uint32_t)(w + 7) / 8, (uint32_t)(h + 7) / 8, 1);
    barrier();
    STAMP(4);
    if (into) {
        /* the results into the renderer's own images, which its commands (sent to this queue after ours) sample */
        const VkBuffer from[3] = { out_gpu[0].b, out_gpu[1].b, raw_depth.b };
        for (int i = 0; i < 3; i++)
            if (into[i])
                to_image((VkImage)(uintptr_t)into[i], from[i], (uint32_t)w, (uint32_t)h);
    } else {
        for (int i = 0; i < 2; i++) {
            VkBufferCopy c = { 0, 0, pixels };
            vkCmdCopyBuffer(cmd, out_gpu[i].b, out_back[i].b, 1, &c);
        }
        if (lengths) {
            VkBufferCopy c = { 0, 0, pixels };
            vkCmdCopyBuffer(cmd, raw_depth.b, out_back[2].b, 1, &c);
        }
    }
    STAMP(5);
#undef STAMP
    if ((r = vkEndCommandBuffer(cmd)) != VK_SUCCESS)
        return fail("vkEndCommandBuffer", r);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    double pack = (double)(c1 - c0) / 1e6;
    if (shared) {
        if ((r = vkResetFences(dev, 1, &fence)) != VK_SUCCESS || (r = vkQueueSubmit(queue, 1, &si, fence)) != VK_SUCCESS)
            return fail("sending the frame", r);
        pending = 1;
        pend_pack = pack;
        pend_call = (double)(SDL_GetTicksNS() - c0) / 1e6;
        if (into)
            return 0;       /* not waited for: settle, before the next frame's data */
        if ((r = vkWaitForFences(dev, 1, &fence, VK_TRUE, FENCE_NS)) != VK_SUCCESS)
            return fail("running the frame", r);
        pending = 0;
    } else if ((r = vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE)) != VK_SUCCESS || (r = vkQueueWaitIdle(queue)) != VK_SUCCESS) {
        return fail("running the frame", r);
    }
    took(pack, (double)(SDL_GetTicksNS() - c0) / 1e6, 0);
    *light = out_back[0].map;
    *refl = out_back[1].map;
    if (reach)
        *reach = out_back[2].map;
    return 0;
}

static int rt_vk_trace(const view_gpu_frame *f, int w, int h, const rt_quality *q, const Uint32 **light, const Uint32 **refl,
                       const float **reach)
{
    return run(f, w, h, q, light, refl, reach, NULL);
}

#ifndef _WIN32
static int rt_vk_trace_into(const view_gpu_frame *f, int w, int h, const rt_quality *q, Uint64 light, Uint64 refl, Uint64 reach,
                            double *chip_ms)
{
    const Uint64 into[3] = { light, refl, reach };
    *chip_ms = 0;
    if (!light || !refl)
        return SDL_SetError("ray tracing (Vulkan): no image for the results"), -1;
    /* (the frame before has been waited for by now, here or in settle, and its times taken) */
    int r = run(f, w, h, q, NULL, NULL, NULL, into);
    *chip_ms = chip_last;
    chip_last = 0;
    return r;
}
#endif

static void rt_vk_times(char *buf, size_t n)
{
    buf[0] = 0;
    if (!t_n[0] && !t_n[1])
        return;
    if (t_n[1]) {       /* on the renderer's device: the call does not hold the graphics chip's steps */
        const double *s = t_sum[1];
        double k = 1.0 / t_n[1];
        char more[96] = "";
        if (t_n[0])
            SDL_snprintf(more, sizeof more, "; %u more frames went through the processor's memory", t_n[0]);
        if (ts_ns > 0)
            SDL_snprintf(buf, n, "of %.2f ms in the tracer's call: packing the scene %.2f, the rest %.2f; on the graphics chip "
                         "after the call: sending it the scene %.2f, the ray structures %.2f, the rays %.2f, the filter %.2f, "
                         "the results into the renderer's textures %.2f (%u frames%s)", t_all[1] * k, s[T_PACK] * k, s[T_REST] * k,
                         s[T_SEND] * k, s[T_BUILD] * k, s[T_RAYS] * k, s[T_FILTER] * k, s[T_BACK] * k, t_n[1], more);
        else
            SDL_snprintf(buf, n, "of %.2f ms in the tracer's call: packing the scene %.2f (this graphics chip gives no "
                         "times for its own steps; %u frames%s)", t_all[1] * k, s[T_PACK] * k, t_n[1], more);
        return;
    }
    const double *s = t_sum[0];
    double k = 1.0 / t_n[0];
    if (ts_ns > 0)
        SDL_snprintf(buf, n, "of %.2f ms in the tracer's call: packing the scene %.2f, sending it to the graphics chip "
                     "%.2f, the ray structures %.2f, the rays %.2f, the filter %.2f, the results back to the "
                     "processor's memory %.2f, the rest %.2f (%u frames)", t_all[0] * k, s[T_PACK] * k,
                     s[T_SEND] * k, s[T_BUILD] * k, s[T_RAYS] * k, s[T_FILTER] * k, s[T_BACK] * k, s[T_REST] * k, t_n[0]);
    else
        SDL_snprintf(buf, n, "of %.2f ms in the tracer's call: packing the scene %.2f (this graphics chip gives no "
                     "times for the rest; %u frames)", t_all[0] * k, s[T_PACK] * k, t_n[0]);
}

#ifdef _WIN32
/* (the Windows game traces on a device of the tracer's own, and is to: section 114) */
const rt_backend rt_vulkan = { "Vulkan", 1, rt_vk_start, rt_vk_stop, rt_vk_texels, rt_vk_trace, rt_vk_times, NULL, NULL, NULL };
#else
const rt_backend rt_vulkan = { "Vulkan", 1, rt_vk_start, rt_vk_stop, rt_vk_texels, rt_vk_trace, rt_vk_times, rt_vk_start_on,
                               rt_vk_trace_into, rt_vk_settle };
#endif
