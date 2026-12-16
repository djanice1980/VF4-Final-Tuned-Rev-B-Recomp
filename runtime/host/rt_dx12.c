/* Ray traced light on DirectX 12: see rt.h and docs/design.md sections 75 and 177. Windows only (the
 * Windows game on Windows, or under Proton, where DirectX 12 is vkd3d-proton's).
 *
 * rt_vk.c's twin, with inline ray queries (ray tracing tier 1.1). A frame is one command list: the
 * scene's buffers copied in, four bottom level structures and the top level one built anew, the
 * tracing shader (shaders/rt_light.hlsl) run over the picture, its two results smoothed
 * (shaders/rt_filter.hlsl).
 *
 * On a D3D12 device of its own (start) the results are copied where the processor can read them, and
 * the call waits. On the renderer's own device and queue (start_on; dxshare.h, section 177) they are
 * copied into the renderer's textures, and the call does not wait: whatever the next frame overwrites
 * waits for the frame's fence first (settle).
 *
 * As rt_vk.c, it keeps meshes on the card (rt.h, section 116): a group's structure is built of parts,
 * the group's triangles of the frame and its kept strip records, each from the pools through its own
 * matrix.
 *
 * Every buffer the shaders read or write is a root descriptor, so there are no descriptor
 * heaps. The buffers in the GPU's own memory are made in the common state and left to
 * Direct3D's rule for buffers: the first use in a command list promotes one, a barrier takes it
 * on within the list, and after the list has run it is in the common state again. */
#include "rt.h"
#include "dx_shaders.h"
#include "view.h"
#include "vkshare.h"

#define COBJMACROS
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>

#include <string.h>

static ID3D12Device5 *dev;
static ID3D12CommandQueue *queue;
static ID3D12CommandAllocator *alloc;
static ID3D12GraphicsCommandList4 *list;
static ID3D12Fence *fence;
static HANDLE fence_event;
static UINT64 fence_value;
static ID3D12RootSignature *rs_trace, *rs_filter;
static ID3D12PipelineState *pso_trace, *pso_filter;
/* On the renderer's own device (start_on): the device and the queue are SDL's (held here with a count of
 * our own), and a frame whose results go into the renderer's textures is not waited for */
static int shared;
static int pending;                     /* a frame was sent and has not been waited for */
static double pend_pack, pend_call;     /* that frame's two times by the processor's clock, in ms */
static double chip_last;                /* the chip's steps for the frame waited for last, in ms (0: not known) */
#define FENCE_MS 5000

/* Where a frame's time goes (rt.h's times; rt_vk.c's twin): the call's own parts by the processor's clock;
 * the command list's steps by the graphics chip's timestamps. Sums in ms over t_n frames, apart for the
 * frames the call waited for [0] and those it did not [1]; the first frame after a start is left out */
enum { T_PACK, T_SEND, T_BUILD, T_RAYS, T_FILTER, T_BACK, T_REST, T_PARTS };
#define T_STAMPS 6
static ID3D12QueryHeap *qheap;
static double ts_ns;                    /* one tick of the chip's timestamps in ns (0: it gives none) */
static double t_sum[2][T_PARTS], t_all[2];
static unsigned t_n[2];
static int t_first;

typedef struct dbuf {
    ID3D12Resource *r;
    UINT64 size;
    void *map;
} dbuf;

/* the frame's data: for each kind a staging buffer the processor writes and the GPU's own copy */
enum { B_POS, B_TRI, B_STRIP, B_STATE, B_LIGHTS, B_INST, B_KINDS };
static dbuf stage[B_KINDS], gpu[B_KINDS];
static dbuf arena_stage, arena_gpu;     /* the texel arena: all of it mapped; the ranges that changed are copied */
static struct { Uint32 at, n; } *dirty;
static size_t dirty_n, dirty_cap;
static dbuf consts;                     /* the shaders' constants, mapped */
static dbuf raw_light, raw_refl, raw_depth;     /* the two results before the filter, and the eye rays' lengths */
static dbuf out_gpu[2], out_back[3];    /* the two results, and where the processor reads them (and the eye rays' lengths) */
static dbuf as_store[5], as_scratch[5]; /* the acceleration structures (4 groups and the top), and the builds' memory */
static dbuf stamp_back;                 /* the frame's timestamps, where the processor reads them */
/* Kept meshes (rt.h, section 116): the frame's records of the parts the four groups' structures are built
 * of (the shader's inst[]; a kept record's begins with the matrix its build takes its corners through), the
 * pools (corners, records), and a frame's newly kept triangles on their way there */
static dbuf rec_stage, rec_gpu, kpos_gpu, ktri_gpu, knew_stage[2];
static int kpools;                      /* the pools have their full size */
/* The buffers a frame's command list took out of the common state by a barrier, and the state
 * each is in: the list's end puts them back (settle_states), so that every list finds every buffer in
 * the common state whatever Direct3D's rule for buffers after a list does on its own. */
static struct { dbuf *b; D3D12_RESOURCE_STATES s; } moved[24];
static int nmoved;

static int fail(const char *what, HRESULT hr)
{
    SDL_SetError("ray tracing (DirectX 12): %s failed (%08lx)", what, (unsigned long)hr);
    return -1;
}

static void dbuf_free(dbuf *b)
{
    if (b->r)
        ID3D12Resource_Release(b->r);
    SDL_zerop(b);
}

/* a buffer of at least size bytes (kept when it is large enough). heap: the GPU's own memory
 * (default), the processor's to write (upload: mapped, never read from) or to read (readback:
 * mapped) */
static int dbuf_room(dbuf *b, UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state)
{
    if (b->r && b->size >= size)
        return 0;
    dbuf_free(b);
    UINT64 s = 65536;
    while (s < size)
        s *= 2;
    D3D12_HEAP_PROPERTIES hp;
    SDL_zero(hp);
    hp.Type = heap;
    D3D12_RESOURCE_DESC d;
    SDL_zero(d);
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = s;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags = flags;
    if (heap == D3D12_HEAP_TYPE_UPLOAD)
        state = D3D12_RESOURCE_STATE_GENERIC_READ;
    else if (heap == D3D12_HEAP_TYPE_READBACK)
        state = D3D12_RESOURCE_STATE_COPY_DEST;
    HRESULT hr = ID3D12Device5_CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &d, state, NULL, &IID_ID3D12Resource, (void **)&b->r);
    if (FAILED(hr)) {
        b->r = NULL;
        return fail("making a buffer", hr);
    }
    if (heap != D3D12_HEAP_TYPE_DEFAULT && FAILED(hr = ID3D12Resource_Map(b->r, 0, NULL, &b->map)))
        return fail("mapping a buffer", hr);
    b->size = s;
    return 0;
}

#define VA(b) ID3D12Resource_GetGPUVirtualAddress((b).r)

/* a frame's times taken into the sums (rt_vk.c's took). apart 0: the call waited for the graphics chip, and
 * "the rest" is what of the call is neither the packing nor a step; 1: it did not, and the rest is the call
 * less the packing */
static void took(double pack, double call, int apart)
{
    Uint64 ts[T_STAMPS];
    chip_last = 0;
    if (qheap && stamp_back.map) {
        memcpy(ts, stamp_back.map, sizeof ts);
        if (ts[T_STAMPS - 1] >= ts[0])
            chip_last = (double)(ts[T_STAMPS - 1] - ts[0]) * ts_ns / 1e6;
    }
    if (t_first) {
        t_first = 0;
        return;
    }
    double steps = 0;
    if (qheap && stamp_back.map)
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

/* the frame sent last has run on the graphics chip: 0, or -1 */
static int wait_frame(DWORD ms)
{
    HRESULT hr;
    if (ID3D12Fence_GetCompletedValue(fence) < fence_value) {
        if (FAILED(hr = ID3D12Fence_SetEventOnCompletion(fence, fence_value, fence_event)))
            return fail("waiting for the frame", hr);
        if (WaitForSingleObject(fence_event, ms) != WAIT_OBJECT_0)
            return SDL_SetError("ray tracing (DirectX 12): the GPU did not finish the frame"), -1;
    }
    if (FAILED(hr = ID3D12Device5_GetDeviceRemovedReason(dev)))
        return fail("the device", hr);
    return 0;
}

/* the frame sent last and not waited for has run; its times are taken. 0, or -1 */
static int settle(void)
{
    if (!pending)
        return 0;
    if (wait_frame(FENCE_MS))
        return -1;
    pending = 0;
    took(pend_pack, pend_call, 1);
    return 0;
}

static void rt_dx_settle(void)
{
    if (dev)
        settle();       /* (a fault is the next trace's to tell) */
}

static void rt_dx_stop(void)
{
    /* every frame is waited for; one that was given up on (a GPU that hung) gets a little longer
     * before its buffers go */
    if (fence && fence_event && ID3D12Fence_GetCompletedValue(fence) < fence_value &&
        SUCCEEDED(ID3D12Fence_SetEventOnCompletion(fence, fence_value, fence_event)))
        WaitForSingleObject(fence_event, FENCE_MS);
    nmoved = 0;
    if (dev) {
        dbuf *all[] = { &arena_stage, &arena_gpu, &consts, &raw_light, &raw_refl, &raw_depth, &out_gpu[0], &out_gpu[1],
                        &out_back[0], &out_back[1], &out_back[2], &stamp_back, &rec_stage, &rec_gpu, &kpos_gpu, &ktri_gpu,
                        &knew_stage[0], &knew_stage[1] };
        for (size_t i = 0; i < SDL_arraysize(all); i++)
            dbuf_free(all[i]);
        for (int i = 0; i < B_KINDS; i++) {
            dbuf_free(&stage[i]);
            dbuf_free(&gpu[i]);
        }
        for (int i = 0; i < 5; i++) {
            dbuf_free(&as_store[i]);
            dbuf_free(&as_scratch[i]);
        }
    }
    if (qheap) ID3D12QueryHeap_Release(qheap);
    if (pso_trace) ID3D12PipelineState_Release(pso_trace);
    if (pso_filter) ID3D12PipelineState_Release(pso_filter);
    if (rs_trace) ID3D12RootSignature_Release(rs_trace);
    if (rs_filter) ID3D12RootSignature_Release(rs_filter);
    if (fence) ID3D12Fence_Release(fence);
    if (list) ID3D12GraphicsCommandList4_Release(list);
    if (alloc) ID3D12CommandAllocator_Release(alloc);
    if (queue) ID3D12CommandQueue_Release(queue);       /* (SDL's too: our own count of it) */
    if (dev) ID3D12Device5_Release(dev);
    if (fence_event) CloseHandle(fence_event);
    qheap = NULL;
    pso_trace = pso_filter = NULL;
    rs_trace = rs_filter = NULL;
    fence = NULL;
    list = NULL;
    alloc = NULL;
    queue = NULL;
    dev = NULL;
    fence_event = NULL;
    dirty_n = 0;
    pending = 0;
    shared = 0;
    kpools = 0;
    rt_keep_drop();     /* the pools went with the device */
}

/* a root signature of root descriptors: the constants (b0), nsrv buffers to read (t0 on), nuav to write (u0 on) */
static ID3D12RootSignature *root_signature(int nsrv, int nuav)
{
    D3D12_ROOT_PARAMETER rp[16];
    SDL_zeroa(rp);
    int n = 1 + nsrv + nuav;
    for (int i = 0; i < n; i++) {
        rp[i].ParameterType = i == 0 ? D3D12_ROOT_PARAMETER_TYPE_CBV : i <= nsrv ? D3D12_ROOT_PARAMETER_TYPE_SRV : D3D12_ROOT_PARAMETER_TYPE_UAV;
        rp[i].Descriptor.ShaderRegister = i == 0 ? 0 : i <= nsrv ? (UINT)(i - 1) : (UINT)(i - 1 - nsrv);
        rp[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    }
    D3D12_ROOT_SIGNATURE_DESC d;
    SDL_zero(d);
    d.NumParameters = (UINT)n;
    d.pParameters = rp;
    ID3D10Blob *blob = NULL, *err = NULL;
    ID3D12RootSignature *rs = NULL;
    HRESULT hr = D3D12SerializeRootSignature(&d, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err);
    if (SUCCEEDED(hr))
        hr = ID3D12Device5_CreateRootSignature(dev, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                               &IID_ID3D12RootSignature, (void **)&rs);
    if (blob) ID3D10Blob_Release(blob);
    if (err) ID3D10Blob_Release(err);
    if (FAILED(hr)) {
        fail("a root signature", hr);
        return NULL;
    }
    return rs;
}

static ID3D12PipelineState *compute(ID3D12RootSignature *rs, const unsigned char *code, size_t n)
{
    D3D12_COMPUTE_PIPELINE_STATE_DESC d;
    SDL_zero(d);
    d.pRootSignature = rs;
    d.CS.pShaderBytecode = code;
    d.CS.BytecodeLength = n;
    ID3D12PipelineState *pso = NULL;
    HRESULT hr = ID3D12Device5_CreateComputePipelineState(dev, &d, &IID_ID3D12PipelineState, (void **)&pso);
    if (FAILED(hr)) {
        fail("a shader", hr);
        return NULL;
    }
    return pso;
}

/* does the device trace with ray queries? 0, or -1 with why */
static int has_rays(const char *name)
{
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5;
    SDL_zero(o5);
    ID3D12Device5_CheckFeatureSupport(dev, D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5);
    if (o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
        return SDL_SetError("ray tracing (DirectX 12): %s or its driver has no ray queries (ray tracing tier %d.%d)", name,
                            (int)o5.RaytracingTier / 10, (int)o5.RaytracingTier % 10), -1;
    return 0;
}

/* what the tracer keeps on its device and queue, whoever made them: 0, or -1 with everything ended */
static int setup(void)
{
    HRESULT hr;
    if (FAILED(hr = ID3D12Device5_CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&alloc)) ||
        FAILED(hr = ID3D12Device5_CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, NULL, &IID_ID3D12GraphicsCommandList4,
                                                    (void **)&list)) ||
        FAILED(hr = ID3D12GraphicsCommandList4_Close(list)) ||      /* (a frame opens it anew) */
        FAILED(hr = ID3D12Device5_CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence))) {
        rt_dx_stop();
        return fail("setting up", hr);
    }
    fence_value = 0;
    fence_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!fence_event) {
        rt_dx_stop();
        return SDL_SetError("ray tracing (DirectX 12): no event to wait on"), -1;
    }
    /* the tracing shader: the constants; the top level structure and 8 buffers to read (the last three the
     * parts' records and the kept meshes' pools); 3 to write. The filter: the constants; 3 to read; 2 to write */
    if (!(rs_trace = root_signature(9, 3)) || !(rs_filter = root_signature(3, 2)) ||
        !(pso_trace = compute(rs_trace, dxil_rt_light_hlsl, sizeof dxil_rt_light_hlsl)) ||
        !(pso_filter = compute(rs_filter, dxil_rt_filter_hlsl, sizeof dxil_rt_filter_hlsl)) ||
        dbuf_room(&arena_stage, (UINT64)VIEW_GPU_ARENA * 4, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, 0) ||
        dbuf_room(&arena_gpu, (UINT64)VIEW_GPU_ARENA * 4, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON) ||
        dbuf_room(&consts, 256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, 0) ||
        /* (the pools: small until a mesh is kept, since the shader must have something there) */
        dbuf_room(&kpos_gpu, 65536, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON) ||
        dbuf_room(&ktri_gpu, 65536, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON)) {
        rt_dx_stop();
        return -1;
    }
    /* the steps' times (rt.h's times): without them nothing else changes */
    ts_ns = 0;
    UINT64 freq = 0;
    D3D12_QUERY_HEAP_DESC qd;
    SDL_zero(qd);
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = T_STAMPS;
    if (SUCCEEDED(ID3D12CommandQueue_GetTimestampFrequency(queue, &freq)) && freq &&
        SUCCEEDED(ID3D12Device5_CreateQueryHeap(dev, &qd, &IID_ID3D12QueryHeap, (void **)&qheap)) && qheap &&
        dbuf_room(&stamp_back, T_STAMPS * sizeof(Uint64), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, 0) == 0)
        ts_ns = 1e9 / (double)freq;
    else {
        if (qheap)
            ID3D12QueryHeap_Release(qheap);
        qheap = NULL;
    }
    t_first = 1;
    kpools = 0;
    rt_keep_drop();     /* (a start anew: what the plan thinks the card has, it has not) */
    return 0;
}

static int rt_dx_start(const char *gpu_name)
{
    if (dev)
        return 0;
    /* The GPU the renderer draws with, by its name: DXGI's description is as a rule the name
     * Vulkan gives it, on Windows and under Proton. So the GPUs are tried in this order: the one
     * of that very name, those whose name holds the other's or is held by it, then the rest; and
     * the first with ray queries is taken (the traced light comes back through the processor, so
     * another GPU than the renderer's gives the same picture). */
    IDXGIFactory1 *factory = NULL;
    HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory);
    if (FAILED(hr))
        return fail("CreateDXGIFactory1", hr);
    enum { MAXA = 8 };
    IDXGIAdapter1 *ad[MAXA], *a = NULL;
    char names[MAXA][256];
    int rank[MAXA], na = 0;
    for (UINT i = 0; na < MAXA && IDXGIFactory1_EnumAdapters1(factory, i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 desc;
        IDXGIAdapter1_GetDesc1(a, &desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            IDXGIAdapter1_Release(a);
            continue;
        }
        names[na][0] = 0;
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, names[na], sizeof names[na], NULL, NULL);
        names[na][sizeof names[na] - 1] = 0;
        rank[na] = !gpu_name || !names[na][0] ? 2 : !strcmp(names[na], gpu_name) ? 0
                   : strstr(names[na], gpu_name) || strstr(gpu_name, names[na]) ? 1 : 2;
        ad[na++] = a;
    }
    IDXGIFactory1_Release(factory);
    char why[256] = "no GPU";
    for (int r = 0; r < 3 && !dev; r++)
        for (int i = 0; i < na && !dev; i++) {
            if (rank[i] != r)
                continue;
            hr = D3D12CreateDevice((IUnknown *)ad[i], D3D_FEATURE_LEVEL_12_0, &IID_ID3D12Device5, (void **)&dev);
            if (FAILED(hr)) {
                dev = NULL;
                SDL_snprintf(why, sizeof why, "%s: no DirectX 12 with ray tracing (%08lx)", names[i], (unsigned long)hr);
                continue;
            }
            if (has_rays(names[i])) {
                SDL_snprintf(why, sizeof why, "%s", SDL_GetError() + SDL_strlen("ray tracing (DirectX 12): "));
                ID3D12Device5_Release(dev);
                dev = NULL;
                continue;
            }
            if (r)      /* not the renderer's by its name: said, since it may be another GPU */
                SDL_Log("ray tracing (DirectX 12): traced on %s (DirectX lists no GPU named as the renderer's, %s)", names[i],
                        gpu_name ? gpu_name : "which has no name");
        }
    for (int i = 0; i < na; i++)
        IDXGIAdapter1_Release(ad[i]);
    if (!dev)
        return SDL_SetError("ray tracing (DirectX 12): %s", why), -1;
    D3D12_COMMAND_QUEUE_DESC qd;
    SDL_zero(qd);
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(hr = ID3D12Device5_CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&queue))) {
        queue = NULL;
        rt_dx_stop();
        return fail("making a queue", hr);
    }
    shared = 0;
    return setup();
}

/* rt.h's start_on: on->device and on->queue are the renderer's ID3D12Device and ID3D12CommandQueue
 * (dxshare.h); nothing else of *on is looked at */
static int rt_dx_start_on(const vkshare_dev *on)
{
    if (dev)
        return 0;
    if (!on || !on->device || !on->queue)
        return SDL_SetError("ray tracing (DirectX 12): the renderer's device is not known"), -1;
    HRESULT hr = ID3D12Device_QueryInterface((ID3D12Device *)on->device, &IID_ID3D12Device5, (void **)&dev);
    if (FAILED(hr) || !dev) {
        dev = NULL;
        return SDL_SetError("ray tracing (DirectX 12): the renderer's device has no ray tracing (%08lx)", (unsigned long)hr), -1;
    }
    if (has_rays("the renderer's graphics chip")) {
        ID3D12Device5_Release(dev);
        dev = NULL;
        return -1;
    }
    queue = (ID3D12CommandQueue *)on->queue;
    ID3D12CommandQueue_AddRef(queue);
    shared = 1;
    return setup();
}

static void rt_dx_texels(Uint32 at, Uint32 n, const Uint32 *data)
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

static void barrier_of(ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER rb;
    SDL_zero(rb);
    rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    rb.Transition.pResource = r;
    rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    rb.Transition.StateBefore = before;
    rb.Transition.StateAfter = after;
    ID3D12GraphicsCommandList4_ResourceBarrier(list, 1, &rb);
}

/* the buffer taken from the state its first use in the list gave it (or a barrier before) to another */
static void transition(dbuf *b, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    barrier_of(b->r, before, after);
    int i = 0;
    while (i < nmoved && moved[i].b != b)
        i++;
    if (i == (int)SDL_arraysize(moved))
        return;
    moved[i].b = b;
    moved[i].s = after;
    if (i == nmoved)
        nmoved++;
}

static void settle_states(void)
{
    for (int i = 0; i < nmoved; i++)
        barrier_of(moved[i].b->r, moved[i].s, D3D12_RESOURCE_STATE_COMMON);
    nmoved = 0;
}

/* what was written into the buffer (as an acceleration structure, or by a shader) is done before it is read */
static void written(dbuf *b)
{
    D3D12_RESOURCE_BARRIER rb;
    SDL_zero(rb);
    rb.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    rb.UAV.pResource = b->r;
    ID3D12GraphicsCommandList4_ResourceBarrier(list, 1, &rb);
}

/* an acceleration structure of the frame in slot i, recorded */
static int build(int i, const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS *in)
{
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pre;
    SDL_zero(pre);
    ID3D12Device5_GetRaytracingAccelerationStructurePrebuildInfo(dev, in, &pre);
    if (!pre.ResultDataMaxSizeInBytes)
        return SDL_SetError("ray tracing (DirectX 12): an acceleration structure cannot be built"), -1;
    if (dbuf_room(&as_store[i], pre.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE) ||
        dbuf_room(&as_scratch[i], pre.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                  D3D12_RESOURCE_STATE_COMMON))
        return -1;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd;
    SDL_zero(bd);
    bd.Inputs = *in;
    bd.DestAccelerationStructureData = VA(as_store[i]);
    bd.ScratchAccelerationStructureData = VA(as_scratch[i]);
    ID3D12GraphicsCommandList4_BuildRaytracingAccelerationStructure(list, &bd, 0, NULL);
    written(&as_store[i]);
    return 0;
}

/* a buffer of h rows of row pixels (bytes each) into the whole of a texture w x h of the renderer's, recorded.
 * SDL keeps a texture that is only sampled in "every shader reads it" at rest (section 173), and gets it back so */
static void to_texture(ID3D12Resource *tex, dbuf *from, DXGI_FORMAT format, UINT bytes, UINT w, UINT h, UINT row)
{
    barrier_of(tex, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dst, src;
    SDL_zero(dst);
    SDL_zero(src);
    dst.pResource = tex;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;
    src.pResource = from->r;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Offset = 0;
    src.PlacedFootprint.Footprint.Format = format;
    src.PlacedFootprint.Footprint.Width = w;
    src.PlacedFootprint.Footprint.Height = h;
    src.PlacedFootprint.Footprint.Depth = 1;
    src.PlacedFootprint.Footprint.RowPitch = row * bytes;
    ID3D12GraphicsCommandList4_CopyTextureRegion(list, &dst, 0, 0, 0, &src, NULL);
    barrier_of(tex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
}

/* the pools at their full size (they are small until a record is kept); 0, or -1 */
static int kept_room(void)
{
    if (kpools)
        return 0;
    if (dbuf_room(&kpos_gpu, (UINT64)RT_KEEP_TRIS * 36, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON) ||
        dbuf_room(&ktri_gpu, (UINT64)RT_KEEP_TRIS * sizeof(rt_mtri), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE,
                  D3D12_RESOURCE_STATE_COMMON))
        return -1;
    kpools = 1;
    return 0;
}

/* rt.h's trace (into NULL) and trace_into (into: the three textures; the third 0: not wanted) */
static int run(const view_gpu_frame *f, int w, int h, const rt_quality *q, const Uint32 **light, const Uint32 **refl,
               const float **reach, const Uint64 *into)
{
    if (!dev)
        return SDL_SetError("ray tracing (DirectX 12): not started"), -1;
    if (into && !shared)
        return SDL_SetError("ray tracing (DirectX 12): not on the renderer's device"), -1;
    if (settle())
        return -1;
    int lengths = into ? into[2] != 0 : reach != NULL;  /* the eye rays' lengths are wanted */
    Uint64 c0 = SDL_GetTicksNS();
#define STAMP(i) do { if (qheap) ID3D12GraphicsCommandList4_EndQuery(list, qheap, D3D12_QUERY_TYPE_TIMESTAMP, i); } while (0)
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
    /* the command list anew (whatever a frame that failed left in it goes) */
    HRESULT hr;
    nmoved = 0;
    if (FAILED(hr = ID3D12CommandAllocator_Reset(alloc)) || FAILED(hr = ID3D12GraphicsCommandList4_Reset(list, alloc, NULL)))
        return fail("opening the command list", hr);
#define FAILED_FRAME(r) return ID3D12GraphicsCommandList4_Close(list), (r)
    size_t bytes[B_KINDS] = { (size_t)sc.ntri * 36, (size_t)sc.ntri * sizeof(rt_tri), (size_t)f->nrt_strips * sizeof *f->rt_strips,
                              (size_t)f->nst * sizeof *f->st, (size_t)f->nlights * sizeof(float),
                              4 * sizeof(D3D12_RAYTRACING_INSTANCE_DESC) };
    if (dbuf_room(&rec_stage, (4 + (UINT64)nk) * sizeof(rt_inst) + 64, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, 0) ||
        dbuf_room(&rec_gpu, (4 + (UINT64)nk) * sizeof(rt_inst) + 64, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE,
                  D3D12_RESOURCE_STATE_COMMON) ||
        (new_tris && (dbuf_room(&knew_stage[0], (UINT64)new_tris * 36, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, 0) ||
                      dbuf_room(&knew_stage[1], (UINT64)new_tris * sizeof(rt_mtri), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, 0))))
        FAILED_FRAME(-1);
    for (int k = 0; k < B_KINDS; k++)
        if (dbuf_room(&stage[k], bytes[k] + 64, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, 0) ||
            dbuf_room(&gpu[k], bytes[k] + 64, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON))
            FAILED_FRAME(-1);
    /* A row of the five pictures: the picture's width, or, where they go into textures, the next 64 pixels
     * up from it: Direct3D copies rows into a texture from places 256 bytes apart */
    UINT row = into ? ((UINT)w + 63u) & ~63u : (UINT)w;
    UINT64 pixels = (UINT64)row * (UINT64)h * 4;
    dbuf *uav[5] = { &raw_light, &raw_refl, &raw_depth, &out_gpu[0], &out_gpu[1] };
    /* (section 156) the lengths: two floats a pixel (the eye ray's, and how far a mirrored point lies) */
    for (int i = 0; i < 5; i++)
        if (dbuf_room(uav[i], i == 2 ? 2 * pixels : pixels, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON))
            FAILED_FRAME(-1);
    for (int i = 0; !into && i < (lengths ? 3 : 2); i++)
        if (dbuf_room(&out_back[i], i == 2 ? 2 * pixels : pixels, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, 0))
            FAILED_FRAME(-1);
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
    /* (the shader finds a hit's part by its group's first; and the rows' length) */
    rt_consts cu = sc.consts;
    for (int g = 0; g < 4; g++)
        cu.base[g] = (Sint32)gfirst[g];
    cu.counts[2] = (Sint32)row;
    memcpy(consts.map, &cu, sizeof cu);
    Uint64 c1 = SDL_GetTicksNS();

    STAMP(0);
    /* the frame's data and the texels that changed */
    for (int k = 0; k < B_KINDS - 1; k++)
        if (bytes[k]) {
            ID3D12GraphicsCommandList4_CopyBufferRegion(list, gpu[k].r, 0, stage[k].r, 0, bytes[k]);
            transition(&gpu[k], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
    for (size_t i = 0; i < dirty_n; i++)
        ID3D12GraphicsCommandList4_CopyBufferRegion(list, arena_gpu.r, (UINT64)dirty[i].at * 4, arena_stage.r, (UINT64)dirty[i].at * 4,
                                                    (UINT64)dirty[i].n * 4);
    if (dirty_n)
        transition(&arena_gpu, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    dirty_n = 0;
    if (nrec) {
        ID3D12GraphicsCommandList4_CopyBufferRegion(list, rec_gpu.r, 0, rec_stage.r, 0, (UINT64)nrec * sizeof(rt_inst));
        transition(&rec_gpu, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    if (new_tris) {     /* the newly kept records' triangles, to their places in the pools */
        ID3D12GraphicsCommandList4_CopyBufferRegion(list, kpos_gpu.r, (UINT64)pl.new_first * 36, knew_stage[0].r, 0, (UINT64)new_tris * 36);
        transition(&kpos_gpu, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        ID3D12GraphicsCommandList4_CopyBufferRegion(list, ktri_gpu.r, (UINT64)pl.new_first * sizeof(rt_mtri), knew_stage[1].r, 0,
                                                    (UINT64)new_tris * sizeof(rt_mtri));
        transition(&ktri_gpu, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    STAMP(1);
    /* the four groups' structures: each of its parts, the frame's own triangles as they were sent and a kept
     * record's from the pool through its matrix; and the one over them */
    static D3D12_RAYTRACING_GEOMETRY_DESC geos[RT_KEEP_RECS + 4];
    D3D12_RAYTRACING_INSTANCE_DESC *insts = stage[B_INST].map, one;
    UINT ninst = 0;
    for (int g = 0; g < 4; g++) {
        if (!gn[g])
            continue;
        for (Uint32 k = 0; k < gn[g]; k++) {
            Uint32 at = gfirst[g] + k;
            Sint32 kept = part_of[at];
            D3D12_RAYTRACING_GEOMETRY_DESC *geo = &geos[k];
            SDL_zerop(geo);
            geo->Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
            geo->Flags = g & 1 ? D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
            geo->Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
            geo->Triangles.VertexBuffer.StrideInBytes = 12;
            if (kept < 0) {
                geo->Triangles.VertexCount = sc.count[g] * 3;
                geo->Triangles.VertexBuffer.StartAddress = VA(gpu[B_POS]) + (UINT64)sc.base[g] * 36;
            } else {
                geo->Triangles.VertexCount = pl.uses[kept].ntri * 3;
                geo->Triangles.VertexBuffer.StartAddress = VA(kpos_gpu) + (UINT64)pl.insts[kept].base * 36;
                geo->Triangles.Transform3x4 = VA(rec_gpu) + (UINT64)at * sizeof(rt_inst);
            }
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in;
        SDL_zero(in);
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        in.NumDescs = gn[g];
        in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        in.pGeometryDescs = geos;
        if (build(g, &in))
            FAILED_FRAME(-1);
        SDL_zero(one);
        one.Transform[0][0] = one.Transform[1][1] = one.Transform[2][2] = 1;
        one.InstanceID = (UINT)g;
        one.InstanceMask = g < 2 ? 1 : 2;
        one.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
        one.AccelerationStructure = VA(as_store[g]);
        insts[ninst++] = one;       /* written whole: the staging buffer is not read */
    }
    ID3D12GraphicsCommandList4_CopyBufferRegion(list, gpu[B_INST].r, 0, stage[B_INST].r, 0, (UINT64)ninst * sizeof one);
    transition(&gpu[B_INST], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tin;
    SDL_zero(tin);
    tin.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    tin.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
    tin.NumDescs = ninst;
    tin.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    tin.InstanceDescs = VA(gpu[B_INST]);
    if (build(4, &tin))
        FAILED_FRAME(-1);
    STAMP(2);
    /* the tracing shader over the picture */
    ID3D12GraphicsCommandList4_SetComputeRootSignature(list, rs_trace);
    ID3D12GraphicsCommandList4_SetPipelineState(list, pso_trace);
    ID3D12GraphicsCommandList4_SetComputeRootConstantBufferView(list, 0, VA(consts));
    ID3D12GraphicsCommandList4_SetComputeRootShaderResourceView(list, 1, VA(as_store[4]));
    dbuf *srv[8] = { &gpu[B_TRI], &gpu[B_STRIP], &gpu[B_STATE], &gpu[B_LIGHTS], &arena_gpu, &rec_gpu, &kpos_gpu, &ktri_gpu };
    for (int i = 0; i < 8; i++)
        ID3D12GraphicsCommandList4_SetComputeRootShaderResourceView(list, (UINT)(2 + i), VA(*srv[i]));
    for (int i = 0; i < 3; i++)
        ID3D12GraphicsCommandList4_SetComputeRootUnorderedAccessView(list, (UINT)(10 + i), VA(*uav[i]));
    ID3D12GraphicsCommandList4_Dispatch(list, (UINT)(w + 7) / 8, (UINT)(h + 7) / 8, 1);
    for (int i = 0; i < 3; i++)
        transition(uav[i], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    STAMP(3);
    /* the two smoothed */
    ID3D12GraphicsCommandList4_SetComputeRootSignature(list, rs_filter);
    ID3D12GraphicsCommandList4_SetPipelineState(list, pso_filter);
    ID3D12GraphicsCommandList4_SetComputeRootConstantBufferView(list, 0, VA(consts));
    ID3D12GraphicsCommandList4_SetComputeRootShaderResourceView(list, 1, VA(raw_light));
    ID3D12GraphicsCommandList4_SetComputeRootShaderResourceView(list, 2, VA(raw_depth));
    ID3D12GraphicsCommandList4_SetComputeRootShaderResourceView(list, 3, VA(raw_refl));
    ID3D12GraphicsCommandList4_SetComputeRootUnorderedAccessView(list, 4, VA(out_gpu[0]));
    ID3D12GraphicsCommandList4_SetComputeRootUnorderedAccessView(list, 5, VA(out_gpu[1]));
    ID3D12GraphicsCommandList4_Dispatch(list, (UINT)(w + 7) / 8, (UINT)(h + 7) / 8, 1);
    for (int i = 0; i < 2; i++)
        transition(&out_gpu[i], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (lengths)
        transition(&raw_depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
    STAMP(4);
    if (into) {
        /* the results into the renderer's own textures, which its commands (sent to this queue after ours) sample */
        static const DXGI_FORMAT formats[3] = { DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R32G32_FLOAT };
        dbuf *from[3] = { &out_gpu[0], &out_gpu[1], &raw_depth };
        for (int i = 0; i < 3; i++)
            if (into[i])
                to_texture((ID3D12Resource *)(uintptr_t)into[i], from[i], formats[i], i == 2 ? 8 : 4, (UINT)w, (UINT)h, row);
    } else {
        for (int i = 0; i < 2; i++)
            ID3D12GraphicsCommandList4_CopyBufferRegion(list, out_back[i].r, 0, out_gpu[i].r, 0, pixels);
        if (lengths)
            ID3D12GraphicsCommandList4_CopyBufferRegion(list, out_back[2].r, 0, raw_depth.r, 0, 2 * pixels);
    }
    STAMP(5);
#undef STAMP
#undef FAILED_FRAME
    if (qheap)
        ID3D12GraphicsCommandList4_ResolveQueryData(list, qheap, D3D12_QUERY_TYPE_TIMESTAMP, 0, T_STAMPS, stamp_back.r, 0);
    settle_states();
    if (FAILED(hr = ID3D12GraphicsCommandList4_Close(list)))
        return fail("closing the command list", hr);
    ID3D12CommandList *l[1] = { (ID3D12CommandList *)list };
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, l);
    if (FAILED(hr = ID3D12CommandQueue_Signal(queue, fence, ++fence_value)))
        return fail("running the frame", hr);
    double pack = (double)(c1 - c0) / 1e6;
    if (into) {
        pending = 1;
        pend_pack = pack;
        pend_call = (double)(SDL_GetTicksNS() - c0) / 1e6;
        return 0;       /* not waited for: settle, before the next frame's data */
    }
    if (wait_frame(10000))
        return -1;
    took(pack, (double)(SDL_GetTicksNS() - c0) / 1e6, 0);
    *light = out_back[0].map;
    *refl = out_back[1].map;
    if (reach)
        *reach = out_back[2].map;
    return 0;
}

static int rt_dx_trace(const view_gpu_frame *f, int w, int h, const rt_quality *q, const Uint32 **light, const Uint32 **refl,
                       const float **reach)
{
    return run(f, w, h, q, light, refl, reach, NULL);
}

static int rt_dx_trace_into(const view_gpu_frame *f, int w, int h, const rt_quality *q, Uint64 light, Uint64 refl, Uint64 reach,
                            double *chip_ms)
{
    const Uint64 into[3] = { light, refl, reach };
    *chip_ms = 0;
    if (!light || !refl)
        return SDL_SetError("ray tracing (DirectX 12): no texture for the results"), -1;
    /* (the frame before has been waited for by now, here or in settle, and its times taken) */
    int r = run(f, w, h, q, NULL, NULL, NULL, into);
    *chip_ms = chip_last;
    chip_last = 0;
    return r;
}

static void rt_dx_times(char *buf, size_t n)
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

const rt_backend rt_directx = { "DirectX 12", 1, rt_dx_start, rt_dx_stop, rt_dx_texels, rt_dx_trace, rt_dx_times, rt_dx_start_on,
                                rt_dx_trace_into, rt_dx_settle };
