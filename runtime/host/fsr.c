/* AMD's upscaler on the renderer's own device: fsr.h, docs/design.md section 128. */
#include "fsr.h"

#ifndef _WIN32

int fsr_start(const vkshare_dev *dev, const char *libs, const char *data, char *why, size_t n)
{
    (void)dev;
    (void)libs;
    (void)data;
    SDL_snprintf(why, n, "AMD has no FSR library for the Linux game");
    return 0;
}
int fsr_start_dx(void *device, void *queue, const char *libs, char *why, size_t n)
{
    (void)device;
    (void)queue;
    (void)libs;
    SDL_snprintf(why, n, "AMD has no FSR library for the Linux game");
    return 0;
}
int fsr_ready(void)
{
    return 0;
}
int fsr_frame(Uint64 color, Uint64 depth, Uint64 motion, Uint64 out, Uint32 rw, Uint32 rh, Uint32 ow, Uint32 oh,
              int level, float jx, float jy, float mv_x, float mv_y, int reset, char *why, size_t n)
{
    (void)color; (void)depth; (void)motion; (void)out; (void)rw; (void)rh; (void)ow; (void)oh;
    (void)level; (void)jx; (void)jy; (void)mv_x; (void)mv_y; (void)reset;
    SDL_snprintf(why, n, "AMD has no FSR library for the Linux game");
    return 0;
}
void fsr_float(int on)
{
    (void)on;
}
void fsr_forget(void)
{
}
void fsr_stop(void)
{
}
void fsr_counts(unsigned *frames, unsigned *made)
{
    *frames = *made = 0;
}
void fsr_chip_ms(double *mean, double *most, unsigned *frames)
{
    *mean = *most = 0;
    *frames = 0;
}
const char *fsr_which(void)
{
    return "";
}

#else

#define COBJMACROS
#include <windows.h>

#include <d3d12.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <float.h>
#include <stdbool.h>
#include <string.h>
#include <wchar.h>

/* ---- AMD's interface ("FFX API"), in our own words. Nothing here is copied from AMD's SDK: the names of
 * the five functions, the records' members in their order and the numbers are the interface's published
 * facts, and the functions are found by name in AMD's library at run time. Every record starts with its
 * kind's number and a pointer to a further record. ---- */
typedef struct ffx_head {
    Uint64 type;
    struct ffx_head *next;
} ffx_head;
#define FFX_UPSCALE 0x00010000u         /* the upscaler's records: this and a small number */
#define FFX_VULKAN 0x01000000u          /* the Vulkan side's */
/* the version of the interface these records were written for (4.1.2): major << 22 | minor << 12 | patch */
#define FFX_WRITTEN_FOR ((4u << 22) | (1u << 12) | 2u)

typedef struct ffx_size { Uint32 w, h; } ffx_size;
typedef struct ffx_xy { float x, y; } ffx_xy;
typedef void (*ffx_message)(Uint32 type, const wchar_t *message);

/* to make a context: the upscaler's wishes, then the device, then the version */
typedef struct ffx_make_upscale {
    ffx_head head;                      /* FFX_UPSCALE | 0 */
    Uint32 flags;
    ffx_size most_drawn, most_shown;
    ffx_message message;
} ffx_make_upscale;
#define FFX_DEPTH_INVERTED (1u << 3)    /* the depth grows toward the eye */
#define FFX_DEPTH_INFINITE (1u << 4)    /* and has no far end */
#define FFX_AUTO_EXPOSURE (1u << 5)
#define FFX_COLOR_NOT_LINEAR (1u << 8)  /* the picture holds colors as a screen takes them */
typedef struct ffx_make_vulkan {
    ffx_head head;                      /* FFX_VULKAN | 3 */
    VkDevice device;
    VkPhysicalDevice physical;
    PFN_vkGetDeviceProcAddr gdpa;
} ffx_make_vulkan;
typedef struct ffx_make_dx12 {
    ffx_head head;                      /* 2 (section 173: AMD's library for DirectX 12 knows its device's record by that) */
    ID3D12Device *device;
} ffx_make_dx12;
typedef struct ffx_make_version {
    ffx_head head;                      /* FFX_UPSCALE | 0x0b */
    Uint32 version;
} ffx_make_version;

/* a picture: the image, what it is, and the state it is handed over in and given back in */
typedef struct ffx_picture {
    void *image;
    struct { Uint32 type, format, width, height, depth, mips, flags, usage; } is;
    Uint32 state;
} ffx_picture;
#define FFX_TEXTURE_2D 2
#define FFX_FORMAT_RGBA16F 4
#define FFX_FORMAT_RGBA8 10
#define FFX_FORMAT_R32F 28
#define FFX_USAGE_WRITTEN 2             /* a compute shader writes it */
#define FFX_STATE_WRITTEN 2             /* laid out for that */
#define FFX_STATE_READ 12               /* laid out for a shader to read */

typedef struct ffx_run_upscale {
    ffx_head head;                      /* FFX_UPSCALE | 1 */
    void *commands;
    ffx_picture color, depth, motion, exposure, reactive, composition, output;
    ffx_xy jitter, motion_scale;
    ffx_size drawn, shown;
    bool sharpen;
    float sharpness, frame_ms, pre_exposure;
    bool reset;
    float camera_near, camera_far, camera_fov, to_meters;
    Uint32 flags;
} ffx_run_upscale;
#define FFX_RUN_COLOR_SRGB (1u << 1)

typedef struct ffx_ask_provider {
    ffx_head head;                      /* 6 */
    Uint64 id;
    const char *name;
} ffx_ask_provider;

/* ---- state (the thread that draws) ---- */
static SDL_SharedObject *lib;
static Uint32 (*ffx_create)(void **context, ffx_head *desc, const void *memory);
static Uint32 (*ffx_destroy)(void **context, const void *memory);
static Uint32 (*ffx_query)(void **context, ffx_head *desc);
static Uint32 (*ffx_dispatch)(void **context, const ffx_head *desc);
static int ready;
static VkDevice dev;
static VkPhysicalDevice physical;
static VkQueue queue;
static PFN_vkGetDeviceProcAddr gdpa;
static void *context;
static ffx_make_upscale mk_up;          /* (AMD's library keeps the pointers while the context lives) */
static ffx_make_vulkan mk_vk;
static ffx_make_version mk_ver;
static Uint32 f_rw, f_rh, f_ow, f_oh;   /* the sizes the context was made for */
static unsigned stat_frames, stat_made, said;
static char which[96];

#define RING 4
static VkCommandPool pool;
static VkCommandBuffer ring_cmd[RING];
static VkFence ring_fence[RING];
static int ring_sent[RING], ring_timed[RING];
static unsigned ring_at;
static VkQueryPool qpool;
static double ts_ms, chip_sum, chip_most;
static unsigned chip_n;

/* section 173: the DirectX 12 renderer's (on_dx), on SDL's device and queue: a command list of our own
 * with a ring of the memory its commands lie in, and a fence that says how far the queue has come */
static int on_dx;
static ffx_make_dx12 mk_dx;
static ID3D12Device *dx_dev;
static ID3D12CommandQueue *dx_queue;
static ID3D12CommandAllocator *dx_alloc[RING];
static ID3D12GraphicsCommandList *dx_list;
static ID3D12Fence *dx_fence;
static UINT64 dx_value, dx_sent[RING];

static PFN_vkCreateCommandPool vkCreateCommandPool;
static PFN_vkDestroyCommandPool vkDestroyCommandPool;
static PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers;
static PFN_vkBeginCommandBuffer vkBeginCommandBuffer;
static PFN_vkEndCommandBuffer vkEndCommandBuffer;
static PFN_vkResetCommandBuffer vkResetCommandBuffer;
static PFN_vkCreateFence vkCreateFence;
static PFN_vkDestroyFence vkDestroyFence;
static PFN_vkWaitForFences vkWaitForFences;
static PFN_vkResetFences vkResetFences;
static PFN_vkQueueSubmit vkQueueSubmit;
static PFN_vkQueueWaitIdle vkQueueWaitIdle;
static PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier;
static PFN_vkCreateQueryPool vkCreateQueryPool;
static PFN_vkDestroyQueryPool vkDestroyQueryPool;
static PFN_vkCmdResetQueryPool vkCmdResetQueryPool;
static PFN_vkCmdWriteTimestamp vkCmdWriteTimestamp;
static PFN_vkGetQueryPoolResults vkGetQueryPoolResults;

/* what AMD's library has to say (errors and warnings): the first few go to the log */
static void on_message(Uint32 type, const wchar_t *message)
{
    if (said >= 8 || !message)
        return;
    said++;
    char text[400];
    size_t k = 0;
    for (; message[k] && k + 1 < sizeof text; k++)
        text[k] = message[k] < 128 ? (char)message[k] : '?';
    text[k] = 0;
    SDL_Log("fsr: AMD's library says (%s): %s", type ? "a warning" : "an error", text);
}

static void took(unsigned at)
{
    Uint64 ts[2];
    if (!qpool || !ring_timed[at])
        return;
    ring_timed[at] = 0;
    if (vkGetQueryPoolResults(dev, qpool, at * 2, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) != VK_SUCCESS || ts[1] < ts[0])
        return;
    double ms = (double)(ts[1] - ts[0]) * ts_ms;
    chip_sum += ms;
    chip_n++;
    if (ms > chip_most)
        chip_most = ms;
}

int fsr_ready(void)
{
    return ready;
}

void fsr_counts(unsigned *frames, unsigned *made)
{
    *frames = stat_frames;
    *made = stat_made;
}

void fsr_chip_ms(double *mean, double *most, unsigned *frames)
{
    *mean = chip_n ? chip_sum / chip_n : 0;
    *most = chip_most;
    *frames = chip_n;
}

const char *fsr_which(void)
{
    return which;
}

/* the loader, by its whole path; it finds the upscaler's library beside itself */
static int load(const char *libs, const char *file, char *why, size_t n)
{
    char path[1200];
    size_t len = SDL_strlen(libs);
    SDL_snprintf(path, sizeof path, "%s%s%s", libs, len && (libs[len - 1] == '\\' || libs[len - 1] == '/') ? "" : "\\", file);
    lib = SDL_LoadObject(path);
    if (!lib)
        return SDL_snprintf(why, n, "AMD's library did not load (%s in %s)", file, libs), 0;
    ffx_create = (Uint32 (*)(void **, ffx_head *, const void *))SDL_LoadFunction(lib, "ffxCreateContext");
    ffx_destroy = (Uint32 (*)(void **, const void *))SDL_LoadFunction(lib, "ffxDestroyContext");
    ffx_query = (Uint32 (*)(void **, ffx_head *))SDL_LoadFunction(lib, "ffxQuery");
    ffx_dispatch = (Uint32 (*)(void **, const ffx_head *))SDL_LoadFunction(lib, "ffxDispatch");
    if (!ffx_create || !ffx_destroy || !ffx_query || !ffx_dispatch)
        return SDL_snprintf(why, n, "AMD's library lacks a function this was written for"), 0;
    return 1;
}

/* section 173 */
int fsr_start_dx(void *device, void *queue, const char *libs, char *why, size_t n)
{
    why[0] = 0;
    if (ready)
        return 1;
    if (lib)
        return SDL_snprintf(why, n, "it could not be started before"), 0;
    if (!device || !queue)
        return SDL_snprintf(why, n, "the renderer's device is not known"), 0;
    if (!load(libs, "amd_fidelityfx_loader_dx12.dll", why, n))
        return 0;
    dx_dev = (ID3D12Device *)device;
    dx_queue = (ID3D12CommandQueue *)queue;
    HRESULT hr = S_OK;
    for (int i = 0; i < RING && SUCCEEDED(hr); i++)
        hr = ID3D12Device_CreateCommandAllocator(dx_dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&dx_alloc[i]);
    if (SUCCEEDED(hr))
        hr = ID3D12Device_CreateCommandList(dx_dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, dx_alloc[0], NULL, &IID_ID3D12GraphicsCommandList,
                                            (void **)&dx_list);
    if (SUCCEEDED(hr))
        hr = ID3D12GraphicsCommandList_Close(dx_list);      /* (it is made open) */
    if (SUCCEEDED(hr))
        hr = ID3D12Device_CreateFence(dx_dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&dx_fence);
    if (FAILED(hr))
        return SDL_snprintf(why, n, "no command list of our own on the device (Direct3D's answer 0x%08lx)", (unsigned long)hr), 0;
    on_dx = 1;
    ready = 1;
    return 1;
}

/* the queue has come as far as value (SDL's commands sent before it too) */
static void dx_wait(UINT64 value)
{
    if (ID3D12Fence_GetCompletedValue(dx_fence) < value)
        ID3D12Fence_SetEventOnCompletion(dx_fence, value, NULL);    /* (no event: it comes back when the queue is there) */
}

int fsr_start(const vkshare_dev *on, const char *libs, const char *data, char *why, size_t n)
{
    (void)data;
    why[0] = 0;
    if (ready)
        return 1;
    if (lib)
        return SDL_snprintf(why, n, "it could not be started before"), 0;
    if (!on || !on->device || !on->physical || !on->queue || !on->gdpa || !on->gipa)
        return SDL_snprintf(why, n, "the renderer's device is not known"), 0;
    if (!load(libs, "amd_fidelityfx_loader_vk.dll", why, n))
        return 0;

    dev = (VkDevice)on->device;
    physical = (VkPhysicalDevice)on->physical;
    queue = (VkQueue)on->queue;
    gdpa = (PFN_vkGetDeviceProcAddr)on->gdpa;
#define DEV(f) vk##f = (PFN_vk##f)gdpa(dev, "vk" #f)
    DEV(CreateCommandPool); DEV(DestroyCommandPool); DEV(AllocateCommandBuffers); DEV(BeginCommandBuffer); DEV(EndCommandBuffer);
    DEV(ResetCommandBuffer); DEV(CreateFence); DEV(DestroyFence); DEV(WaitForFences); DEV(ResetFences); DEV(QueueSubmit);
    DEV(QueueWaitIdle); DEV(CmdPipelineBarrier);
    DEV(CreateQueryPool); DEV(DestroyQueryPool); DEV(CmdResetQueryPool); DEV(CmdWriteTimestamp); DEV(GetQueryPoolResults);
#undef DEV
    if (!vkCreateCommandPool || !vkDestroyCommandPool || !vkAllocateCommandBuffers || !vkBeginCommandBuffer || !vkEndCommandBuffer ||
        !vkResetCommandBuffer || !vkCreateFence || !vkDestroyFence || !vkWaitForFences || !vkResetFences || !vkQueueSubmit ||
        !vkQueueWaitIdle || !vkCmdPipelineBarrier)
        return SDL_snprintf(why, n, "a Vulkan function is missing"), 0;

    VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = on->family };
    VkResult vr = vkCreateCommandPool(dev, &pci, NULL, &pool);
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = RING };
    if (vr == VK_SUCCESS)
        vr = vkAllocateCommandBuffers(dev, &cai, ring_cmd);
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    for (int i = 0; i < RING && vr == VK_SUCCESS; i++)
        vr = vkCreateFence(dev, &fci, NULL, &ring_fence[i]);
    if (vr != VK_SUCCESS)
        return SDL_snprintf(why, n, "no command buffers of our own on the device (Vulkan's answer %d)", (int)vr), 0;
    /* the chip's clock, where it can be had (it is only for the log) */
    PFN_vkGetPhysicalDeviceProperties props = (PFN_vkGetPhysicalDeviceProperties)
        ((PFN_vkGetInstanceProcAddr)on->gipa)((VkInstance)on->instance, "vkGetPhysicalDeviceProperties");
    if (props && vkCreateQueryPool && vkDestroyQueryPool && vkCmdResetQueryPool && vkCmdWriteTimestamp && vkGetQueryPoolResults) {
        VkPhysicalDeviceProperties pp;
        props(physical, &pp);
        ts_ms = (double)pp.limits.timestampPeriod / 1e6;
        VkQueryPoolCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                      .queryCount = RING * 2 };
        if (ts_ms <= 0 || !pp.limits.timestampComputeAndGraphics || vkCreateQueryPool(dev, &qci, NULL, &qpool) != VK_SUCCESS)
            qpool = VK_NULL_HANDLE;
    }
    ready = 1;
    return 1;
}

/* everything our own commands used is free again */
static void idle(void)
{
    if (!dev)
        return;
    for (int i = 0; i < RING; i++)
        if (ring_sent[i]) {
            vkWaitForFences(dev, 1, &ring_fence[i], VK_TRUE, 5000000000ull);
            ring_sent[i] = 0;
            took((unsigned)i);
        }
}

void fsr_forget(void)
{
    if (on_dx) {
        if (!dx_fence)
            return;
        /* everything sent to the queue so far is done: our own commands and SDL's, which may use its pictures */
        if (SUCCEEDED(ID3D12CommandQueue_Signal(dx_queue, dx_fence, ++dx_value)))
            dx_wait(dx_value);
        SDL_zeroa(dx_sent);
        if (context) {
            ffx_destroy(&context, NULL);
            context = NULL;
        }
        return;
    }
    if (!dev || !pool)
        return;
    idle();
    if (context) {
        vkQueueWaitIdle(queue);     /* (its own pictures may still be in use by SDL's commands' neighbors) */
        ffx_destroy(&context, NULL);
        context = NULL;
    }
}

void fsr_stop(void)
{
    if (on_dx) {
        if (!dx_fence)
            return;
        fsr_forget();
        ID3D12GraphicsCommandList_Release(dx_list);
        for (int i = 0; i < RING; i++)
            if (dx_alloc[i])
                ID3D12CommandAllocator_Release(dx_alloc[i]);
        ID3D12Fence_Release(dx_fence);
        dx_list = NULL;
        dx_fence = NULL;
        SDL_zeroa(dx_alloc);
        ready = 0;
        return;
    }
    if (!dev || !pool)
        return;
    fsr_forget();
    for (int i = 0; i < RING; i++)
        if (ring_fence[i])
            vkDestroyFence(dev, ring_fence[i], NULL);
    if (qpool)
        vkDestroyQueryPool(dev, qpool, NULL);
    qpool = VK_NULL_HANDLE;
    vkDestroyCommandPool(dev, pool, NULL);
    pool = VK_NULL_HANDLE;
    SDL_zeroa(ring_fence);
    SDL_zeroa(ring_cmd);
    ready = 0;
}

/* docs/design.md section 184: the color and the picture written are 16-bit float ones (still colors of 0 to 1) */
static int col_float;
void fsr_float(int on)
{
    col_float = on != 0;
}

static ffx_picture picture(Uint64 image, Uint32 format, Uint32 w, Uint32 h, int written)
{
    ffx_picture p;
    SDL_zero(p);
    p.image = (void *)(uintptr_t)image;
    p.is.type = FFX_TEXTURE_2D;
    p.is.format = format;
    p.is.width = w;
    p.is.height = h;
    p.is.depth = 1;
    p.is.mips = 1;
    p.is.usage = written ? FFX_USAGE_WRITTEN : 0;
    p.state = written ? FFX_STATE_WRITTEN : FFX_STATE_READ;
    return p;
}

static void layout(VkCommandBuffer cmd, Uint64 image, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                               .srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                               .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = (VkImage)(uintptr_t)image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

/* what one frame asks of the upscaler; commands: where its commands go (a Vulkan command buffer or a
 * Direct3D 12 command list) */
static void wishes(ffx_run_upscale *run, void *commands, Uint64 color, Uint64 depth, Uint64 motion, Uint64 out,
                   Uint32 rw, Uint32 rh, Uint32 ow, Uint32 oh, float jx, float jy, float mv_x, float mv_y, int reset)
{
    SDL_zerop(run);
    run->head.type = FFX_UPSCALE | 1;
    run->commands = commands;
    run->color = picture(color, (col_float ? FFX_FORMAT_RGBA16F : FFX_FORMAT_RGBA8), rw, rh, 0);
    run->depth = picture(depth, FFX_FORMAT_R32F, rw, rh, 0);
    run->motion = picture(motion, FFX_FORMAT_RGBA16F, rw, rh, 0);
    run->output = picture(out, (col_float ? FFX_FORMAT_RGBA16F : FFX_FORMAT_RGBA8), ow, oh, 1);
    run->jitter = (ffx_xy){ jx, jy };
    run->motion_scale = (ffx_xy){ mv_x, mv_y };
    run->drawn = (ffx_size){ rw, rh };
    run->shown = (ffx_size){ ow, oh };
    run->sharpen = false;
    run->frame_ms = 1000.0f / 60.0f;    /* the game's own pace */
    run->pre_exposure = 1.0f;
    run->reset = reset;
    /* the renderer's depth is 0.05 over the distance (gpu_render.c, MO_DEPTH_NEAR), in the game's own
     * units; the game tells no angle of view: a middling one */
    run->camera_near = 0.05f;
    run->camera_far = FLT_MAX;
    run->camera_fov = 0.87f;
    run->to_meters = 1.0f;
    run->flags = FFX_RUN_COLOR_SRGB;
}

/* section 173: the upscaler's picture between "a shader reads it" (how SDL keeps it at rest) and "a
 * compute shader writes it" */
static void dx_state(ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b;
    SDL_zero(b);
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    ID3D12GraphicsCommandList_ResourceBarrier(dx_list, 1, &b);
}

/* section 173: one frame through the DirectX 12 renderer's queue. SDL has sent what it drew (its commands
 * are on the queue already); ours follow them there, and SDL's next come after ours */
static int frame_dx(Uint64 color, Uint64 depth, Uint64 motion, Uint64 out, Uint32 rw, Uint32 rh, Uint32 ow, Uint32 oh,
                    float jx, float jy, float mv_x, float mv_y, int reset, char *why, size_t n)
{
    unsigned at = ring_at++ % RING;
    if (dx_sent[at])
        dx_wait(dx_sent[at]);
    dx_sent[at] = 0;
    HRESULT hr = ID3D12CommandAllocator_Reset(dx_alloc[at]);
    if (SUCCEEDED(hr))
        hr = ID3D12GraphicsCommandList_Reset(dx_list, dx_alloc[at], NULL);
    if (FAILED(hr)) {
        ready = 0;
        return SDL_snprintf(why, n, "the command list of our own did not open (Direct3D's answer 0x%08lx)", (unsigned long)hr), 0;
    }
    static ffx_run_upscale run;
    wishes(&run, dx_list, color, depth, motion, out, rw, rh, ow, oh, jx, jy, mv_x, mv_y, reset);
    ID3D12Resource *to = (ID3D12Resource *)(uintptr_t)out;
    dx_state(to, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    Uint32 r = ffx_dispatch(&context, &run.head);
    dx_state(to, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    hr = ID3D12GraphicsCommandList_Close(dx_list);
    if (SUCCEEDED(hr)) {
        ID3D12CommandList *lists[1] = { (ID3D12CommandList *)dx_list };
        ID3D12CommandQueue_ExecuteCommandLists(dx_queue, 1, lists);
        hr = ID3D12CommandQueue_Signal(dx_queue, dx_fence, ++dx_value);
        if (SUCCEEDED(hr))
            dx_sent[at] = dx_value;
    }
    if (FAILED(hr) || r != 0) {
        ready = 0;
        if (FAILED(hr))
            SDL_snprintf(why, n, "our own commands did not go to the device (Direct3D's answer 0x%08lx)", (unsigned long)hr);
        else
            SDL_snprintf(why, n, "the upscaler did not run (AMD's library's answer %u)", r);
        return 0;
    }
    stat_frames++;
    return 1;
}

int fsr_frame(Uint64 color, Uint64 depth, Uint64 motion, Uint64 out, Uint32 rw, Uint32 rh, Uint32 ow, Uint32 oh,
              int level, float jx, float jy, float mv_x, float mv_y, int reset, char *why, size_t n)
{
    (void)level;
    why[0] = 0;
    if (!ready)
        return SDL_snprintf(why, n, "not started"), 0;
    if (!color || !depth || !motion || !out)
        return SDL_snprintf(why, n, "a picture's image is not known"), 0;
    if (context && (rw != f_rw || rh != f_rh || ow != f_ow || oh != f_oh))
        fsr_forget();
    int fresh = 0;
    if (!context) {
        SDL_zero(mk_up);
        SDL_zero(mk_vk);
        SDL_zero(mk_ver);
        mk_up.head.type = FFX_UPSCALE | 0;
        mk_up.head.next = on_dx ? &mk_dx.head : &mk_vk.head;
        SDL_zero(mk_dx);
        mk_dx.head.type = 2;
        mk_dx.head.next = &mk_ver.head;
        mk_dx.device = dx_dev;
        /* the depth is the renderer's "near over the distance": 1 at the nearest, toward 0 without end; the
         * picture's colors are a screen's; the game has no exposure to tell */
        mk_up.flags = FFX_DEPTH_INVERTED | FFX_DEPTH_INFINITE | FFX_AUTO_EXPOSURE | FFX_COLOR_NOT_LINEAR;
        mk_up.most_drawn = (ffx_size){ rw, rh };
        mk_up.most_shown = (ffx_size){ ow, oh };
        mk_up.message = on_message;
        mk_vk.head.type = FFX_VULKAN | 3;
        mk_vk.head.next = &mk_ver.head;
        mk_vk.device = dev;
        mk_vk.physical = physical;
        mk_vk.gdpa = gdpa;
        mk_ver.head.type = FFX_UPSCALE | 0x0b;
        mk_ver.version = FFX_WRITTEN_FOR;
        Uint32 r = ffx_create(&context, &mk_up.head, NULL);
        if (r != 0 || !context) {
            context = NULL;
            ready = 0;
            return SDL_snprintf(why, n, "AMD's library made no upscaler for this graphics chip (its answer %u)", r), 0;
        }
        f_rw = rw;
        f_rh = rh;
        f_ow = ow;
        f_oh = oh;
        stat_made++;
        fresh = 1;
        ffx_ask_provider ask;
        SDL_zero(ask);
        ask.head.type = 6;
        if (ffx_query(&context, &ask.head) == 0 && ask.name)
            SDL_snprintf(which, sizeof which, "FSR %s", ask.name);
        else
            SDL_snprintf(which, sizeof which, "FSR, version not told");
        SDL_Log("fsr: the upscaler made for %u x %u to %u x %u: %s", rw, rh, ow, oh, which);
    }
    if (on_dx)
        return frame_dx(color, depth, motion, out, rw, rh, ow, oh, jx, jy, mv_x, mv_y, reset || fresh, why, n);
    unsigned at = ring_at++ % RING;
    VkCommandBuffer cmd = ring_cmd[at];
    if (ring_sent[at]) {
        vkWaitForFences(dev, 1, &ring_fence[at], VK_TRUE, 5000000000ull);
        ring_sent[at] = 0;
        took(at);
    }
    vkResetFences(dev, 1, &ring_fence[at]);
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    VkResult vr = vkBeginCommandBuffer(cmd, &bi);
    if (vr != VK_SUCCESS) {
        ready = 0;
        return SDL_snprintf(why, n, "a command buffer of our own did not open (Vulkan's answer %d)", (int)vr), 0;
    }
    if (qpool) {
        vkCmdResetQueryPool(cmd, qpool, at * 2, 2);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qpool, at * 2);
    }
    static ffx_run_upscale run;
    wishes(&run, cmd, color, depth, motion, out, rw, rh, ow, oh, jx, jy, mv_x, mv_y, reset || fresh);
    layout(cmd, out, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    Uint32 r = ffx_dispatch(&context, &run.head);
    layout(cmd, out, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (qpool) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qpool, at * 2 + 1);
        ring_timed[at] = !fresh;
    }
    vr = vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    if (vr == VK_SUCCESS)
        vr = vkQueueSubmit(queue, 1, &si, ring_fence[at]);
    if (vr == VK_SUCCESS)
        ring_sent[at] = 1;
    if (vr != VK_SUCCESS || r != 0) {
        ready = 0;
        if (vr != VK_SUCCESS)
            SDL_snprintf(why, n, "our own commands did not go to the device (Vulkan's answer %d)", (int)vr);
        else
            SDL_snprintf(why, n, "the upscaler did not run (AMD's library's answer %u)", r);
        return 0;
    }
    stat_frames++;
    return 1;
}

#endif
