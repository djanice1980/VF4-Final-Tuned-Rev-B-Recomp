/* NVIDIA's upscaler on the renderer's own device: dlss.h, docs/design.md section 121. */
#include "dlss.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifdef _WIN32
#define COBJMACROS
#include <windows.h>

#include <d3d12.h>
#endif

/* ---- NGX's interface, in our own words. Nothing here is copied from NVIDIA's SDK: the names, the orders
 * and the numbers are the interface's published facts, and the functions are found by name in the driver's
 * library at run time. ---- */
typedef unsigned ngx_result;            /* 1: success; 0xBAD0xxxx: a failure */
#define NGX_OK(r) (((r) & 0xFFF00000u) != 0xBAD00000u)
#define NGX_SUPER_SAMPLING 1            /* the feature's number */
#define NGX_API_VERSION 0x15
#define NGX_APP_ID 231313132ull         /* the number NVIDIA's own samples use for a program that has none */
/* the feature's flags as it is made */
#define NGX_MV_LOW_RES 2                /* the vectors are of the drawn picture's size */
#define NGX_DEPTH_INVERTED 8            /* the depth grows toward the eye */
/* PerfQualityValue, which of its models: 0 performance, 1 balanced, 2 quality (dlss_frame's level). The
 * sizes are ours */

/* The parameters are a C++ object with virtual functions and no destructor: its first word points at a
 * table of functions, each taking the object first: eight Set, by the value's type (64-bit unsigned,
 * float, double, unsigned, int, two of DirectX's, void *), the eight Get to match, and a Reset.
 * Where each sits in the table is the compiler's doing that built NGX. The Linux library's (found by
 * trying, in the prototype's notes): the order written. The Windows library's (section 127): each group
 * of eight the other way round, as Microsoft's compiler lays out functions of one name. params_fit()
 * tries the ones used before anything depends on them */
#ifdef _WIN32
enum { SET_F = 6, SET_U = 4, SET_I = 3, SET_P = 0, GET_F = 14, GET_U = 12, GET_I = 11, GET_P = 8 };
#else
enum { SET_F = 1, SET_U = 3, SET_I = 4, SET_P = 7, GET_F = 9, GET_U = 11, GET_I = 12, GET_P = 15 };
#endif
typedef struct ngx_param {
    void **vtbl;
} ngx_param;
static void set_f(ngx_param *p, const char *name, float v)
{
    ((void (*)(ngx_param *, const char *, float))p->vtbl[SET_F])(p, name, v);
}
static void set_u(ngx_param *p, const char *name, unsigned v)
{
    ((void (*)(ngx_param *, const char *, unsigned))p->vtbl[SET_U])(p, name, v);
}
static void set_i(ngx_param *p, const char *name, int v)
{
    ((void (*)(ngx_param *, const char *, int))p->vtbl[SET_I])(p, name, v);
}
static void set_p(ngx_param *p, const char *name, void *v)
{
    ((void (*)(ngx_param *, const char *, void *))p->vtbl[SET_P])(p, name, v);
}
static ngx_result get_i(ngx_param *p, const char *name, int *v)
{
    return ((ngx_result (*)(ngx_param *, const char *, int *))p->vtbl[GET_I])(p, name, v);
}

/* 1 when a value of each kind set under a name of our own comes back by the Get of its kind: the table
 * is laid out as written above. (Each Get writes at most eight bytes: v has them) */
static int params_fit(ngx_param *p)
{
    static int mark;
    union { float f; unsigned u; int i; void *p; unsigned long long all; } v;
    int ok = 1;
    set_f(p, "vf4ft.check.f", 1.25f);
    set_u(p, "vf4ft.check.u", 0x80000001u);
    set_i(p, "vf4ft.check.i", -77);
    set_p(p, "vf4ft.check.p", &mark);
    v.all = 0;
    ok &= NGX_OK(((ngx_result (*)(ngx_param *, const char *, float *))p->vtbl[GET_F])(p, "vf4ft.check.f", &v.f)) && v.f == 1.25f;
    v.all = 0;
    ok &= NGX_OK(((ngx_result (*)(ngx_param *, const char *, unsigned *))p->vtbl[GET_U])(p, "vf4ft.check.u", &v.u)) && v.u == 0x80000001u;
    v.all = 0;
    ok &= NGX_OK(get_i(p, "vf4ft.check.i", &v.i)) && v.i == -77;
    v.all = 0;
    ok &= NGX_OK(((ngx_result (*)(ngx_param *, const char *, void **))p->vtbl[GET_P])(p, "vf4ft.check.p", &v.p)) && v.p == (void *)&mark;
    return ok;
}

typedef void (*ngx_log_fn)(const char *message, int level, int feature);
typedef struct ngx_common_info {
    struct { const wchar_t *const *path; unsigned length; } paths;      /* folders its models are looked for in */
    void *internal;
    struct { ngx_log_fn callback; int min_level; unsigned char only_callback; } logging;
} ngx_common_info;

/* a picture handed to the feature */
typedef struct ngx_resource {
    union {
        struct {
            VkImageView view;
            VkImage image;
            VkImageSubresourceRange range;
            VkFormat format;
            unsigned width, height;
        } image;
        struct { VkBuffer buffer; unsigned size; } buffer;
    } r;
    int type;                           /* 0: an image view */
    unsigned char written;              /* 1: the feature writes it */
} ngx_resource;

/* ---- state (the thread that draws) ---- */
static SDL_SharedObject *lib;
static ngx_result (*ngx_evaluate)(VkCommandBuffer, const void *, const ngx_param *, void *);
static ngx_result (*ngx_create)(VkDevice, VkCommandBuffer, int, ngx_param *, void **);
static ngx_result (*ngx_release)(void *);
static ngx_result (*ngx_stop)(void);
static int ready, started;      /* started: NGX is up on the device, and has to be stopped before the device goes */
static VkDevice dev;
static VkQueue queue;
static ngx_param *par;
static void *feature;
static Uint32 f_rw, f_rh, f_ow, f_oh;   /* the sizes the feature was made for */
static int f_level;                     /* and the level */
static unsigned stat_frames, stat_made;

#define RING 4
static VkCommandPool pool;
static VkCommandBuffer ring_cmd[RING];
static VkFence ring_fence[RING];
static int ring_sent[RING];
static unsigned ring_at;
/* the chip's clock before and after each frame's upscale (two stamps a ring slot), read when the slot's
 * commands are done: what the upscale itself takes on the chip, for the log */
static VkQueryPool qpool;
static int ring_timed[RING];
static double ts_ms, chip_sum, chip_most;
static unsigned chip_n;

/* the four pictures' views, each for the image it was made for */
static struct { VkImage image; VkImageView view; } views[4];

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
static PFN_vkCreateImageView vkCreateImageView;
static PFN_vkDestroyImageView vkDestroyImageView;
static PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier;
/* (for the time the upscaler's own work takes on the chip; without them it is not told) */
static PFN_vkCreateQueryPool vkCreateQueryPool;
static PFN_vkDestroyQueryPool vkDestroyQueryPool;
static PFN_vkCmdResetQueryPool vkCmdResetQueryPool;
static PFN_vkCmdWriteTimestamp vkCmdWriteTimestamp;
static PFN_vkGetQueryPoolResults vkGetQueryPoolResults;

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

static void on_log(const char *message, int level, int feature_)
{
    (void)message;      /* (NGX says a great deal as it starts; none of it is the game's to repeat) */
    (void)level;
    (void)feature_;
}

/* a path as NGX takes one: wide characters, from UTF-8 */
static void wide(wchar_t *to, size_t cap, const char *from)
{
    size_t n = 0;
    const unsigned char *s = (const unsigned char *)from;
    while (*s && n + 1 < cap) {
        unsigned c = *s++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more)
            c &= 0x3Fu >> more;
        while (more-- && (*s & 0xC0) == 0x80)
            c = c << 6 | (*s++ & 0x3F);
        to[n++] = (wchar_t)c;
    }
    to[n] = 0;
}

int dlss_ready(void)
{
    return ready;
}

/* The driver's NGX library. Linux: by its name, as the system finds libraries. Windows: _nvngx.dll in the
 * folder the driver's own registry entries name (two places; the first is the one NVIDIA's installer and
 * Proton both write). 1 with the name or path to load */
#ifdef _WIN32
#define CORE_NAME "_nvngx.dll"
#define MODEL_NAME "nvngx_dlss.dll"
static int core_path(char *out, size_t n)
{
    static const struct { const wchar_t *key, *value; } at[2] = {
        { L"SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore", L"FullPath" },
        { L"SYSTEM\\CurrentControlSet\\Services\\nvlddmkm\\NGXCore", L"NGXPath" } };
    for (int i = 0; i < 2; i++) {
        wchar_t dir[512], file[600];
        DWORD size = sizeof dir - sizeof dir[0];
        if (RegGetValueW(HKEY_LOCAL_MACHINE, at[i].key, at[i].value, RRF_RT_REG_SZ, NULL, dir, &size) != ERROR_SUCCESS || !dir[0])
            continue;
        dir[511] = 0;
        size_t len = wcslen(dir);
        _snwprintf(file, 600, L"%ls%ls_nvngx.dll", dir, dir[len - 1] == L'\\' || dir[len - 1] == L'/' ? L"" : L"\\");
        file[599] = 0;
        if (GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES)
            continue;
        if (WideCharToMultiByte(CP_UTF8, 0, file, -1, out, (int)n, NULL, NULL) > 0)
            return 1;
    }
    return 0;
}
#else
#define CORE_NAME "libnvidia-ngx.so.1"
#define MODEL_NAME "libnvidia-ngx-dlss.so.*"
static int core_path(char *out, size_t n)
{
    SDL_strlcpy(out, CORE_NAME, n);
    return 1;
}
#endif

void dlss_counts(unsigned *frames, unsigned *made)
{
    *frames = stat_frames;
    *made = stat_made;
}

void dlss_chip_ms(double *mean, double *most, unsigned *frames)
{
    *mean = chip_n ? chip_sum / chip_n : 0;
    *most = chip_most;
    *frames = chip_n;
}


/* ---- Section 174: the DirectX 12 renderer's way in (the Windows game). NGX's Direct3D 12 functions from
 * the same library of the driver's, on SDL's device and queue (dxshare.h); the parameters are the same
 * object, a picture is given as its ID3D12Resource by the Set for one. ---- */
#ifdef _WIN32
enum { SET_DX12 = 1 };          /* (the second from the end of the eight Set as written, so the second here) */
static int on_dx;
static ID3D12Device *dx_dev;
static ID3D12CommandQueue *dx_queue;
static ID3D12CommandAllocator *dx_alloc[RING];
static ID3D12GraphicsCommandList *dx_list;
static ID3D12Fence *dx_fence;
static UINT64 dx_value, dx_sent[RING];
static ngx_result (*dx_evaluate)(ID3D12GraphicsCommandList *, const void *, const ngx_param *, void *);
static ngx_result (*dx_create)(ID3D12GraphicsCommandList *, int, ngx_param *, void **);

static void set_dx(ngx_param *p, const char *name, ID3D12Resource *v)
{
    ((void (*)(ngx_param *, const char *, ID3D12Resource *))p->vtbl[SET_DX12])(p, name, v);
}

/* the queue has come as far as value (SDL's commands sent before it too) */
static void dx_wait(UINT64 value)
{
    if (ID3D12Fence_GetCompletedValue(dx_fence) < value)
        ID3D12Fence_SetEventOnCompletion(dx_fence, value, NULL);
}

static void dx_idle(void)
{
    if (SUCCEEDED(ID3D12CommandQueue_Signal(dx_queue, dx_fence, ++dx_value)))
        dx_wait(dx_value);
    SDL_zeroa(dx_sent);
}

int dlss_start_dx(void *device, void *queue_, const char *models, const char *data, char *why, size_t n)
{
    why[0] = 0;
    if (ready)
        return 1;
    if (lib)
        return SDL_snprintf(why, n, "it could not be started before"), 0;
    if (!device || !queue_)
        return SDL_snprintf(why, n, "the renderer's device is not known"), 0;
    SDL_setenv_unsafe("__NGX_DISABLE_UPDATER", "1", 0);        /* (as dlss_start) */
    char core[1100];
    if (!core_path(core, sizeof core))
        return SDL_snprintf(why, n, "the graphics driver brings no " CORE_NAME " (no NVIDIA driver with NGX is installed)"), 0;
    lib = SDL_LoadObject(core);
    if (!lib)
        return SDL_snprintf(why, n, "the graphics driver's " CORE_NAME " did not load"), 0;
    ngx_result (*init)(unsigned long long, const wchar_t *, ID3D12Device *, unsigned, const ngx_common_info *) =
        (ngx_result (*)(unsigned long long, const wchar_t *, ID3D12Device *, unsigned, const ngx_common_info *))
            SDL_LoadFunction(lib, "NVSDK_NGX_D3D12_Init_Ext");
    ngx_result (*capability)(ngx_param **) = (ngx_result (*)(ngx_param **))SDL_LoadFunction(lib, "NVSDK_NGX_D3D12_GetCapabilityParameters");
    ngx_result (*allocate)(ngx_param **) = (ngx_result (*)(ngx_param **))SDL_LoadFunction(lib, "NVSDK_NGX_D3D12_AllocateParameters");
    dx_create = (ngx_result (*)(ID3D12GraphicsCommandList *, int, ngx_param *, void **))SDL_LoadFunction(lib, "NVSDK_NGX_D3D12_CreateFeature");
    dx_evaluate = (ngx_result (*)(ID3D12GraphicsCommandList *, const void *, const ngx_param *, void *))
        SDL_LoadFunction(lib, "NVSDK_NGX_D3D12_EvaluateFeature");
    ngx_release = (ngx_result (*)(void *))SDL_LoadFunction(lib, "NVSDK_NGX_D3D12_ReleaseFeature");
    ngx_stop = (ngx_result (*)(void))SDL_LoadFunction(lib, "NVSDK_NGX_D3D12_Shutdown");
    if (!init || !capability || !allocate || !dx_create || !dx_evaluate || !ngx_release || !ngx_stop)
        return SDL_snprintf(why, n, CORE_NAME " lacks a function this was written for"), 0;
    dx_dev = (ID3D12Device *)device;
    dx_queue = (ID3D12CommandQueue *)queue_;
    on_dx = 1;

    static wchar_t data_w[1024], models_w[1024];
    static const wchar_t *model_dirs[1] = { models_w };
    wide(data_w, 1024, data);
    wide(models_w, 1024, models);
    static ngx_common_info common;      /* (NGX keeps the pointer) */
    SDL_zero(common);
    common.paths.path = model_dirs;
    common.paths.length = 1;
    common.logging.callback = on_log;
    common.logging.min_level = 1;
    common.logging.only_callback = 1;
    ngx_result r = init(NGX_APP_ID, data_w, dx_dev, NGX_API_VERSION, &common);
    if (!NGX_OK(r))
        return SDL_snprintf(why, n, "NGX did not start on the Direct3D 12 device (its answer 0x%x)", r), 0;
    started = 1;
    ngx_param *cap = NULL;
    int avail = 0;
    r = capability(&cap);
    if (NGX_OK(r) && cap)
        get_i(cap, "SuperSampling.Available", &avail);
    if (!avail)
        return SDL_snprintf(why, n, "NGX has no Super Resolution: no model of NVIDIA's (" MODEL_NAME ") in %s", models), 0;
    r = allocate(&par);
    if (!NGX_OK(r) || !par)
        return SDL_snprintf(why, n, "NGX gave no parameters (its answer 0x%x)", r), 0;
    if (!params_fit(par)) {
        par = NULL;
        return SDL_snprintf(why, n, "NGX's parameters are not laid out as this was written for"), 0;
    }
    HRESULT hr = S_OK;
    for (int i = 0; i < RING && SUCCEEDED(hr); i++)
        hr = ID3D12Device_CreateCommandAllocator(dx_dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&dx_alloc[i]);
    if (SUCCEEDED(hr))
        hr = ID3D12Device_CreateCommandList(dx_dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, dx_alloc[0], NULL, &IID_ID3D12GraphicsCommandList,
                                            (void **)&dx_list);
    if (SUCCEEDED(hr))
        hr = ID3D12GraphicsCommandList_Close(dx_list);
    if (SUCCEEDED(hr))
        hr = ID3D12Device_CreateFence(dx_dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&dx_fence);
    if (FAILED(hr))
        return SDL_snprintf(why, n, "no command list of our own on the device (Direct3D's answer 0x%08lx)", (unsigned long)hr), 0;
    ready = 1;
    return 1;
}

static void forget_dx(void)
{
    if (!dx_fence)
        return;
    dx_idle();
    if (feature) {
        ngx_release(feature);
        feature = NULL;
    }
}

static void stop_dx(void)
{
    if (started) {
        if (dx_fence)
            forget_dx();
        ngx_stop();
        started = 0;
        par = NULL;
    }
    if (!dx_fence)
        return;
    if (dx_list)
        ID3D12GraphicsCommandList_Release(dx_list);
    for (int i = 0; i < RING; i++)
        if (dx_alloc[i])
            ID3D12CommandAllocator_Release(dx_alloc[i]);
    ID3D12Fence_Release(dx_fence);
    dx_list = NULL;
    dx_fence = NULL;
    SDL_zeroa(dx_alloc);
    ready = 0;
}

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

/* dlss_frame through the DirectX 12 renderer's queue: the pictures are ID3D12Resources, each at rest in
 * "a shader reads it" as SDL keeps it; the output is moved to "a compute shader writes it" and back */
static int frame_dx(Uint64 color, Uint64 depth, Uint64 motion, Uint64 out, Uint32 rw, Uint32 rh, Uint32 ow, Uint32 oh,
                    int level, float jx, float jy, float mv_x, float mv_y, int reset, char *why, size_t n)
{
    if (feature && (rw != f_rw || rh != f_rh || ow != f_ow || oh != f_oh || level != f_level))
        forget_dx();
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
    ngx_result r = 1;
    int fresh = 0;
    if (!feature) {
        set_u(par, "CreationNodeMask", 1);
        set_u(par, "VisibilityNodeMask", 1);
        set_u(par, "Width", rw);
        set_u(par, "Height", rh);
        set_u(par, "OutWidth", ow);
        set_u(par, "OutHeight", oh);
        set_i(par, "PerfQualityValue", level);
        set_i(par, "DLSS.Feature.Create.Flags", NGX_MV_LOW_RES | NGX_DEPTH_INVERTED);
        set_i(par, "DLSS.Enable.Output.Subrects", 0);
        r = dx_create(dx_list, NGX_SUPER_SAMPLING, par, &feature);
        if (NGX_OK(r) && feature) {
            f_rw = rw;
            f_rh = rh;
            f_ow = ow;
            f_oh = oh;
            f_level = level;
            stat_made++;
            SDL_Log("dlss: the upscaler made for %u x %u to %u x %u on Direct3D 12, NVIDIA's level %d (%s)", rw, rh, ow, oh, level,
                    level == 2 ? "quality" : level == 1 ? "balanced" : "performance");
            fresh = 1;
        } else {
            feature = NULL;
        }
    }
    if (feature) {
        ID3D12Resource *to = (ID3D12Resource *)(uintptr_t)out;
        dx_state(to, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        set_dx(par, "Color", (ID3D12Resource *)(uintptr_t)color);
        set_dx(par, "Output", to);
        set_dx(par, "Depth", (ID3D12Resource *)(uintptr_t)depth);
        set_dx(par, "MotionVectors", (ID3D12Resource *)(uintptr_t)motion);
        set_f(par, "Jitter.Offset.X", jx);
        set_f(par, "Jitter.Offset.Y", jy);
        set_f(par, "MV.Scale.X", mv_x);
        set_f(par, "MV.Scale.Y", mv_y);
        set_f(par, "Sharpness", 0.0f);
        set_i(par, "Reset", reset || fresh);
        set_u(par, "DLSS.Render.Subrect.Dimensions.Width", rw);
        set_u(par, "DLSS.Render.Subrect.Dimensions.Height", rh);
        set_f(par, "DLSS.Pre.Exposure", 1.0f);
        set_f(par, "DLSS.Exposure.Scale", 1.0f);
        r = dx_evaluate(dx_list, feature, par, NULL);
        dx_state(to, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    }
    hr = ID3D12GraphicsCommandList_Close(dx_list);
    if (SUCCEEDED(hr)) {
        ID3D12CommandList *lists[1] = { (ID3D12CommandList *)dx_list };
        ID3D12CommandQueue_ExecuteCommandLists(dx_queue, 1, lists);
        hr = ID3D12CommandQueue_Signal(dx_queue, dx_fence, ++dx_value);
        if (SUCCEEDED(hr))
            dx_sent[at] = dx_value;
    }
    if (FAILED(hr) || !NGX_OK(r) || !feature) {
        ready = 0;
        if (FAILED(hr))
            SDL_snprintf(why, n, "our own commands did not go to the device (Direct3D's answer 0x%08lx)", (unsigned long)hr);
        else
            SDL_snprintf(why, n, "%s (NGX's answer 0x%x)", feature ? "the upscaler did not run" : "the upscaler was not made", r);
        return 0;
    }
    stat_frames++;
    return 1;
}
#else
int dlss_start_dx(void *device, void *queue_, const char *models, const char *data, char *why, size_t n)
{
    (void)device; (void)queue_; (void)models; (void)data;
    SDL_snprintf(why, n, "not the Windows game");
    return 0;
}
#endif
int dlss_start(const vkshare_dev *on, const char *models, const char *data, char *why, size_t n)
{
    why[0] = 0;
    if (ready)
        return 1;
    if (lib)
        return SDL_snprintf(why, n, "it could not be started before"), 0;      /* (NGX is started once a run) */
    if (!on || !on->device || !on->upscale)
        return SDL_snprintf(why, n, "the renderer's device was not made with what the upscaler asks of one"), 0;
    /* NGX can start a program of the driver's, nvidia-ngx-updater, to fetch newer models over the network.
     * The launcher tells the player that one file is fetched and nothing else (docs/design.md section 122), so
     * that is switched off here, by the variable NGX itself reads: with it NGX says "OTA disabled by
     * environment" and uses the model it is given. Set for this process alone, and not over a value the
     * player set */
    SDL_setenv_unsafe("__NGX_DISABLE_UPDATER", "1", 0);
    char core[1100];
    if (!core_path(core, sizeof core))
        return SDL_snprintf(why, n, "the graphics driver brings no " CORE_NAME " (no NVIDIA driver with NGX is installed)"), 0;
    lib = SDL_LoadObject(core);
    if (!lib)
        return SDL_snprintf(why, n, "the graphics driver's " CORE_NAME " did not load"), 0;
    ngx_result (*init)(unsigned long long, const wchar_t *, VkInstance, VkPhysicalDevice, VkDevice, PFN_vkGetInstanceProcAddr,
                       PFN_vkGetDeviceProcAddr, unsigned, const ngx_common_info *) =
        (ngx_result (*)(unsigned long long, const wchar_t *, VkInstance, VkPhysicalDevice, VkDevice, PFN_vkGetInstanceProcAddr,
                        PFN_vkGetDeviceProcAddr, unsigned, const ngx_common_info *))SDL_LoadFunction(lib, "NVSDK_NGX_VULKAN_Init_Ext2");
    ngx_result (*capability)(ngx_param **) = (ngx_result (*)(ngx_param **))SDL_LoadFunction(lib, "NVSDK_NGX_VULKAN_GetCapabilityParameters");
    ngx_result (*allocate)(ngx_param **) = (ngx_result (*)(ngx_param **))SDL_LoadFunction(lib, "NVSDK_NGX_VULKAN_AllocateParameters");
    ngx_create = (ngx_result (*)(VkDevice, VkCommandBuffer, int, ngx_param *, void **))SDL_LoadFunction(lib, "NVSDK_NGX_VULKAN_CreateFeature1");
    ngx_evaluate = (ngx_result (*)(VkCommandBuffer, const void *, const ngx_param *, void *))SDL_LoadFunction(lib, "NVSDK_NGX_VULKAN_EvaluateFeature");
    ngx_release = (ngx_result (*)(void *))SDL_LoadFunction(lib, "NVSDK_NGX_VULKAN_ReleaseFeature");
    ngx_stop = (ngx_result (*)(void))SDL_LoadFunction(lib, "NVSDK_NGX_VULKAN_Shutdown");
    if (!init || !capability || !allocate || !ngx_create || !ngx_evaluate || !ngx_release || !ngx_stop)
        return SDL_snprintf(why, n, CORE_NAME " lacks a function this was written for"), 0;

    dev = (VkDevice)on->device;
    queue = (VkQueue)on->queue;
    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)on->gdpa;
#define DEV(f) vk##f = (PFN_vk##f)gdpa(dev, "vk" #f)
    DEV(CreateCommandPool); DEV(DestroyCommandPool); DEV(AllocateCommandBuffers); DEV(BeginCommandBuffer); DEV(EndCommandBuffer);
    DEV(ResetCommandBuffer); DEV(CreateFence); DEV(DestroyFence); DEV(WaitForFences); DEV(ResetFences); DEV(QueueSubmit);
    DEV(QueueWaitIdle); DEV(CreateImageView); DEV(DestroyImageView); DEV(CmdPipelineBarrier);
    DEV(CreateQueryPool); DEV(DestroyQueryPool); DEV(CmdResetQueryPool); DEV(CmdWriteTimestamp); DEV(GetQueryPoolResults);
#undef DEV
    if (!vkCreateCommandPool || !vkDestroyCommandPool || !vkAllocateCommandBuffers || !vkBeginCommandBuffer || !vkEndCommandBuffer ||
        !vkResetCommandBuffer || !vkCreateFence || !vkDestroyFence || !vkWaitForFences || !vkResetFences || !vkQueueSubmit ||
        !vkQueueWaitIdle || !vkCreateImageView || !vkDestroyImageView || !vkCmdPipelineBarrier)
        return SDL_snprintf(why, n, "a Vulkan function is missing"), 0;

    static wchar_t data_w[1024], models_w[1024];
    static const wchar_t *model_dirs[1] = { models_w };
    wide(data_w, 1024, data);
    wide(models_w, 1024, models);
    static ngx_common_info common;      /* (NGX keeps the pointer) */
    SDL_zero(common);
    common.paths.path = model_dirs;
    common.paths.length = 1;
    common.logging.callback = on_log;
    common.logging.min_level = 1;
    common.logging.only_callback = 1;
    ngx_result r = init(NGX_APP_ID, data_w, (VkInstance)on->instance, (VkPhysicalDevice)on->physical, dev,
                        (PFN_vkGetInstanceProcAddr)on->gipa, gdpa, NGX_API_VERSION, &common);
    if (!NGX_OK(r))
        return SDL_snprintf(why, n, "NGX did not start (its answer 0x%x)", r), 0;
    started = 1;
    ngx_param *cap = NULL;
    int avail = 0;
    r = capability(&cap);       /* (NGX's own object: not ours to destroy) */
    if (NGX_OK(r) && cap)
        get_i(cap, "SuperSampling.Available", &avail);
    if (!avail)
        return SDL_snprintf(why, n, "NGX has no Super Resolution: no model of NVIDIA's (" MODEL_NAME ") in %s", models), 0;
    r = allocate(&par);
    if (!NGX_OK(r) || !par)
        return SDL_snprintf(why, n, "NGX gave no parameters (its answer 0x%x)", r), 0;
    if (!params_fit(par)) {
        par = NULL;
        return SDL_snprintf(why, n, "NGX's parameters are not laid out as this was written for"), 0;
    }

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
        props((VkPhysicalDevice)on->physical, &pp);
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

void dlss_forget(void)
{
#ifdef _WIN32
    if (on_dx) {
        forget_dx();
        return;
    }
#endif
    if (!dev || !pool)
        return;
    idle();
    if (feature) {
        ngx_release(feature);
        feature = NULL;
    }
    for (int i = 0; i < 4; i++) {
        if (views[i].view)
            vkDestroyImageView(dev, views[i].view, NULL);
        views[i].view = VK_NULL_HANDLE;
        views[i].image = VK_NULL_HANDLE;
    }
}

void dlss_stop(void)
{
#ifdef _WIN32
    if (on_dx) {
        stop_dx();
        return;
    }
#endif
    /* NGX is stopped before its device goes. Left up, the process ended in a crash once the device was
     * destroyed (seen in the game and in the prototype); of its two stops the one that names the device
     * crashed in the prototype, the one without did not */
    if (started) {
        if (dev && pool)
            dlss_forget();
        else if (dev && vkQueueWaitIdle)
            vkQueueWaitIdle(queue);
        ngx_stop();
        started = 0;
        par = NULL;
    }
    if (!dev || !pool)
        return;
    dlss_forget();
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
    /* (NGX is started once a run: a renderer started again draws without) */
}

/* docs/design.md section 184: the color and the picture written are 16-bit float ones (still colors of 0 to 1) */
static VkFormat col_vk = VK_FORMAT_R8G8B8A8_UNORM;
void dlss_float(int on)
{
    col_vk = on ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
}

static VkImageView view_of(int which, Uint64 image, VkFormat format)
{
    VkImage img = (VkImage)(uintptr_t)image;
    if (views[which].view && views[which].image == img)
        return views[which].view;
    if (views[which].view) {
        idle();
        vkDestroyImageView(dev, views[which].view, NULL);
        views[which].view = VK_NULL_HANDLE;
    }
    VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                  .format = format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (vkCreateImageView(dev, &vci, NULL, &views[which].view) != VK_SUCCESS)
        views[which].view = VK_NULL_HANDLE;
    views[which].image = img;
    return views[which].view;
}

static ngx_resource resource(VkImageView view, Uint64 image, VkFormat format, Uint32 w, Uint32 h, int written)
{
    ngx_resource r;
    SDL_zero(r);
    r.r.image.view = view;
    r.r.image.image = (VkImage)(uintptr_t)image;
    r.r.image.range = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    r.r.image.format = format;
    r.r.image.width = w;
    r.r.image.height = h;
    r.written = (unsigned char)written;
    return r;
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

int dlss_frame(Uint64 color, Uint64 depth, Uint64 motion, Uint64 out, Uint32 rw, Uint32 rh, Uint32 ow, Uint32 oh,
               int level, float jx, float jy, float mv_x, float mv_y, int reset, char *why, size_t n)
{
    why[0] = 0;
    if (!ready)
        return SDL_snprintf(why, n, "not started"), 0;
    if (!color || !depth || !motion || !out)
        return SDL_snprintf(why, n, "a picture's image is not known"), 0;     /* (this frame only: SDL moved a texture) */
    level = level < 0 ? 0 : level > 2 ? 2 : level;
#ifdef _WIN32
    if (on_dx)
        return frame_dx(color, depth, motion, out, rw, rh, ow, oh, level, jx, jy, mv_x, mv_y, reset, why, n);
#endif
    if (feature && (rw != f_rw || rh != f_rh || ow != f_ow || oh != f_oh || level != f_level)) {
        idle();
        ngx_release(feature);
        feature = NULL;
    }
    VkImageView vc = view_of(0, color, col_vk), vd = view_of(1, depth, VK_FORMAT_R32_SFLOAT),
                vm = view_of(2, motion, VK_FORMAT_R16G16B16A16_SFLOAT), vo = view_of(3, out, col_vk);
    if (!vc || !vd || !vm || !vo) {
        ready = 0;
        return SDL_snprintf(why, n, "no view of a picture's image"), 0;
    }
    unsigned at = ring_at++ % RING;
    VkCommandBuffer cmd = ring_cmd[at];
    if (ring_sent[at]) {        /* (four frames back: long done) */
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
    ngx_result r = 1;
    int fresh = 0;
    if (qpool)
        vkCmdResetQueryPool(cmd, qpool, at * 2, 2);
    if (!feature) {
        set_u(par, "CreationNodeMask", 1);
        set_u(par, "VisibilityNodeMask", 1);
        set_u(par, "Width", rw);
        set_u(par, "Height", rh);
        set_u(par, "OutWidth", ow);
        set_u(par, "OutHeight", oh);
        set_i(par, "PerfQualityValue", level);
        set_i(par, "DLSS.Feature.Create.Flags", NGX_MV_LOW_RES | NGX_DEPTH_INVERTED);
        set_i(par, "DLSS.Enable.Output.Subrects", 0);
        r = ngx_create(dev, cmd, NGX_SUPER_SAMPLING, par, &feature);
        if (NGX_OK(r) && feature) {
            f_rw = rw;
            f_rh = rh;
            f_ow = ow;
            f_oh = oh;
            f_level = level;
            stat_made++;
            SDL_Log("dlss: the upscaler made for %u x %u to %u x %u, NVIDIA's level %d (%s)", rw, rh, ow, oh, level,
                    level == 2 ? "quality" : level == 1 ? "balanced" : "performance");
            fresh = 1;
        } else {
            feature = NULL;
        }
    }
    static ngx_resource rc, rd, rm, ro;         /* (NGX reads them through the parameters, during the call) */
    if (feature) {
        rc = resource(vc, color, col_vk, rw, rh, 0);
        rd = resource(vd, depth, VK_FORMAT_R32_SFLOAT, rw, rh, 0);
        rm = resource(vm, motion, VK_FORMAT_R16G16B16A16_SFLOAT, rw, rh, 0);
        ro = resource(vo, out, col_vk, ow, oh, 1);
        layout(cmd, out, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        set_p(par, "Color", &rc);
        set_p(par, "Output", &ro);
        set_p(par, "Depth", &rd);
        set_p(par, "MotionVectors", &rm);
        set_f(par, "Jitter.Offset.X", jx);
        set_f(par, "Jitter.Offset.Y", jy);
        set_f(par, "MV.Scale.X", mv_x);
        set_f(par, "MV.Scale.Y", mv_y);
        set_f(par, "Sharpness", 0.0f);
        set_i(par, "Reset", reset || fresh);
        set_u(par, "DLSS.Render.Subrect.Dimensions.Width", rw);
        set_u(par, "DLSS.Render.Subrect.Dimensions.Height", rh);
        set_f(par, "DLSS.Pre.Exposure", 1.0f);
        set_f(par, "DLSS.Exposure.Scale", 1.0f);
        if (qpool && !fresh)
            vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qpool, at * 2);
        r = ngx_evaluate(cmd, feature, par, NULL);
        layout(cmd, out, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (qpool && !fresh) {
            vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qpool, at * 2 + 1);
            ring_timed[at] = 1;
        }
    }
    vr = vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    if (vr == VK_SUCCESS)
        vr = vkQueueSubmit(queue, 1, &si, ring_fence[at]);
    if (vr == VK_SUCCESS)
        ring_sent[at] = 1;
    if (vr != VK_SUCCESS || !NGX_OK(r) || !feature) {
        ready = 0;
        if (vr != VK_SUCCESS)
            SDL_snprintf(why, n, "our own commands did not go to the device (Vulkan's answer %d)", (int)vr);
        else
            SDL_snprintf(why, n, "%s (NGX's answer 0x%x)", feature ? "the upscaler did not run" : "the upscaler was not made", r);
        return 0;
    }
    stat_frames++;
    return 1;
}
