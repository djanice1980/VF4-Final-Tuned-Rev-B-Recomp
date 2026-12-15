/* SDL's Direct3D 12 device, its queue and a texture's resource: dxshare.h, docs/design.md section 173.
 * The Windows game's only. */
#include "dxshare.h"

#define COBJMACROS
#include <windows.h>

#include <d3d12.h>
#include <dxgi1_6.h>

typedef HRESULT (STDMETHODCALLTYPE *queue_fn)(ID3D12Device *, const D3D12_COMMAND_QUEUE_DESC *, REFIID, void **);
typedef HRESULT (STDMETHODCALLTYPE *resource_fn)(ID3D12Device *, const D3D12_HEAP_PROPERTIES *, D3D12_HEAP_FLAGS,
                                                 const D3D12_RESOURCE_DESC *, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE *,
                                                 REFIID, void **);

static ID3D12Device *mine;              /* the device made here first (kept for the whole run) */
static queue_fn real_queue;
static resource_fn real_resource;
static int placed, failed;
static volatile LONG expect;            /* the next queue for drawing is SDL's */
static ID3D12Device *sdl_dev;
static ID3D12CommandQueue *sdl_queue;

/* one texture's making is watched at a time, on the thread that asked */
static volatile LONG watching;
static DWORD watch_thread;
static UINT64 watch_w;
static UINT watch_h;
static ID3D12Resource *caught;

#define SLOTS 32
static ID3D12Resource *held[SLOTS];     /* each with a count of our own, so the pointer stays good */

static HRESULT STDMETHODCALLTYPE on_queue(ID3D12Device *d, const D3D12_COMMAND_QUEUE_DESC *desc, REFIID riid, void **out)
{
    HRESULT hr = real_queue(d, desc, riid, out);
    if (SUCCEEDED(hr) && out && *out && desc && desc->Type == D3D12_COMMAND_LIST_TYPE_DIRECT &&
        IsEqualGUID(riid, &IID_ID3D12CommandQueue) && InterlockedCompareExchange(&expect, 0, 1) == 1) {
        sdl_dev = d;
        sdl_queue = (ID3D12CommandQueue *)*out;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE on_resource(ID3D12Device *d, const D3D12_HEAP_PROPERTIES *heap, D3D12_HEAP_FLAGS flags,
                                             const D3D12_RESOURCE_DESC *desc, D3D12_RESOURCE_STATES state,
                                             const D3D12_CLEAR_VALUE *clear, REFIID riid, void **out)
{
    HRESULT hr = real_resource(d, heap, flags, desc, state, clear, riid, out);
    if (SUCCEEDED(hr) && out && *out && watching && GetCurrentThreadId() == watch_thread && d == sdl_dev && desc &&
        desc->Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc->Width == watch_w && desc->Height == watch_h &&
        IsEqualGUID(riid, &IID_ID3D12Resource)) {
        caught = (ID3D12Resource *)*out;
        watching = 0;
    }
    return hr;
}

/* one entry of the device's table of functions, which lies in memory that is read only */
static int put(void **entry, void *fn)
{
    DWORD old, back;
    if (!VirtualProtect(entry, sizeof *entry, PAGE_READWRITE, &old))
        return 0;
    *entry = fn;
    VirtualProtect(entry, sizeof *entry, old, &back);
    return 1;
}

int dxshare_arm(char *why, size_t n)
{
    why[0] = 0;
    if (failed)
        return SDL_snprintf(why, n, "it could not be put in place before"), 0;
    if (!placed) {
        /* the graphics chip as SDL chooses it: the strongest, where Windows can say which that is */
        IDXGIFactory1 *factory = NULL;
        IDXGIFactory6 *six = NULL;
        IDXGIAdapter1 *adapter = NULL;
        HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory);
        if (FAILED(hr))
            return failed = 1, SDL_snprintf(why, n, "no list of graphics chips (Windows' answer 0x%08lx)", (unsigned long)hr), 0;
        if (SUCCEEDED(IDXGIFactory1_QueryInterface(factory, &IID_IDXGIFactory6, (void **)&six))) {
            hr = IDXGIFactory6_EnumAdapterByGpuPreference(six, 0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, &IID_IDXGIAdapter1, (void **)&adapter);
            IDXGIFactory6_Release(six);
        } else
            hr = IDXGIFactory1_EnumAdapters1(factory, 0, &adapter);
        if (SUCCEEDED(hr))
            hr = D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&mine);
        if (adapter)
            IDXGIAdapter1_Release(adapter);
        IDXGIFactory1_Release(factory);
        if (FAILED(hr) || !mine)
            return failed = 1, mine = NULL, SDL_snprintf(why, n, "no Direct3D 12 device of our own (Windows' answer 0x%08lx)", (unsigned long)hr), 0;
        ID3D12DeviceVtbl *table = (ID3D12DeviceVtbl *)mine->lpVtbl;
        real_queue = (queue_fn)table->CreateCommandQueue;
        real_resource = (resource_fn)table->CreateCommittedResource;
        if (!put((void **)&table->CreateCommandQueue, (void *)on_queue) ||
            !put((void **)&table->CreateCommittedResource, (void *)on_resource)) {
            /* (one of the two may be in place: it passes everything on, and nothing is taken without the other) */
            failed = 1;
            return SDL_snprintf(why, n, "the device's table of functions could not be written (Windows' error %lu)", (unsigned long)GetLastError()), 0;
        }
        placed = 1;
    }
    sdl_dev = NULL;
    sdl_queue = NULL;
    InterlockedExchange(&expect, 1);
    return 1;
}

int dxshare_open(void **device, void **queue, char *why, size_t n)
{
    *device = *queue = NULL;
    why[0] = 0;
    if (!placed)
        return SDL_snprintf(why, n, "the watch on Direct3D 12 is not in place"), 0;
    if (!sdl_queue || !sdl_dev)
        return SDL_snprintf(why, n, "SDL made no queue that was seen"), 0;
    if (sdl_dev != mine)
        SDL_Log("dxshare: SDL's device is not the one made first (two devices on one program): its own is used");
    *device = sdl_dev;
    *queue = sdl_queue;
    return 1;
}

/* a slot whose texture SDL has let go (only our own count is left) is free again */
static void sweep(int but)
{
    for (int i = 0; i < SLOTS; i++)
        if (held[i] && i != but) {
            ID3D12Resource_AddRef(held[i]);
            if (ID3D12Resource_Release(held[i]) == 1) {
                ID3D12Resource_Release(held[i]);
                held[i] = NULL;
            }
        }
}

SDL_GPUTexture *dxshare_texture(SDL_GPUDevice *gpu, const SDL_GPUTextureCreateInfo *ti, int *slot)
{
    *slot = -1;
    if (!placed || !sdl_dev)
        return SDL_CreateGPUTexture(gpu, ti);
    sweep(-1);
    caught = NULL;
    watch_thread = GetCurrentThreadId();
    watch_w = ti->width;
    watch_h = ti->height;
    watching = 1;
    SDL_GPUTexture *t = SDL_CreateGPUTexture(gpu, ti);
    watching = 0;
    if (t && caught)
        for (int i = 0; i < SLOTS; i++)
            if (!held[i]) {
                ID3D12Resource_AddRef(caught);
                held[i] = caught;
                *slot = i;
                break;
            }
    caught = NULL;
    return t;
}

Uint64 dxshare_image(int slot)
{
    if (slot < 0 || slot >= SLOTS)
        return 0;
    sweep(slot);
    return (Uint64)(uintptr_t)held[slot];
}
