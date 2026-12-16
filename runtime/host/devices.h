/* The PC's GPUs and displays, by name, for the GPU and Display settings
 * (docs/design.md section 51). Shared by the game (runtime/host/main.c)
 * and the launcher (runtime/launcher), which list them in their Picture
 * tabs; names are as settings.txt keeps them (settings_name_clean). */
#ifndef VF4FT_DEVICES_H
#define VF4FT_DEVICES_H

#include <stddef.h>

#include <SDL3/SDL.h>

#include "settings.h"

/* Vulkan's device types (VkPhysicalDeviceType) */
enum { GPU_OTHER, GPU_INTEGRATED, GPU_DISCRETE, GPU_VIRTUAL, GPU_CPU };

#define GPUS_MAX 8
typedef struct gpu_info {
    char name[GPU_NAME_MAX];    /* Vulkan's deviceName */
    int type;                   /* GPU_INTEGRATED, GPU_DISCRETE or GPU_VIRTUAL */
    Uint32 vendor, device;      /* its PCI ids (vendorID, deviceID) */
} gpu_info;

/* The Vulkan GPUs here, in Vulkan's order: their number (at most max), 0
 * when there is no Vulkan or no GPU (*why, n bytes, says why; why may be
 * NULL). It loads the Vulkan library and makes an instance of its own, so
 * it works with any video driver and before a window. GPUs that draw on
 * the processor (llvmpipe, lavapipe: Vulkan's CPU type) are left out, as
 * the Software renderer is that; two of one name are listed once (neither
 * SDL nor Vulkan's loader can choose between them) */
int gpus_list(gpu_info *out, int max, char *why, size_t n);

/* the GPU of that name in list (n of them), or NULL */
const gpu_info *gpus_find(const gpu_info *list, int n, const char *name);

/* The card Windows gives a program that draws through DirectX 12 as the game's renderer asks for
 * one (docs/design.md section 168): its name as DXGI has it (n bytes) and its PCI ids. 1: told;
 * 0: nothing to ask (not a Windows program) or no adapter. It asks the system and opens no device */
int gpus_directx(char *name, size_t n, Uint32 *vendor, Uint32 *device);

/* How DirectX 12 can be given the card g, one of gpus_list's (docs/design.md section 180). DXGI takes no
 * card by name: it has a first card by "high performance" and one by "minimum power", and SDL's renderer
 * opens the one or the other. So g is had where it is one of those two (told by its PCI ids), and under
 * Wine or Proton, whose DirectX is DXVK's, where DXVK lists that card alone when told its name
 * (gpus_directx_for sets that for this program; keep: it stays set, for the device to be opened with
 * GPUS_DX_HIGH, until gpus_directx_filter_off). name (n bytes): the card as DXGI names it, with
 * GPUS_DX_SYSTEM the one the system gives instead ("" none).
 * GPUS_DX_LATER: not a Windows program, nothing to ask; the game asks when it starts (name: g's own). */
enum { GPUS_DX_SYSTEM = -1, GPUS_DX_HIGH, GPUS_DX_LOW, GPUS_DX_FILTER, GPUS_DX_LATER };
int gpus_directx_for(const gpu_info *g, int keep, char *name, size_t n);
void gpus_directx_filter_off(void);

/* How many graphics cards the system has now, counted cheaply (no Vulkan, no device opened: /sys/class/drm's
 * cards on Linux, DXGI's adapters on Windows), to notice one plugged in or out (docs/design.md section 171).
 * -1: cannot say */
int gpus_census(void);

/* Which GPU a display hangs off, and what each GPU is plugged into (docs/design.md section 162):
 * what the system says, where it says it (Linux's files, read through Wine's Z: drive by the
 * Windows game under Wine; Windows' own list of display devices). Each array goes with the list
 * gpus_place was given. A picture drawn on one GPU and shown by another crosses between them */
typedef struct gpu_place {
    int known;                  /* the system was read: 0, nothing here says anything */
    int shows;                  /* the list's GPU that drives the display; -1: not known */
    int external[GPUS_MAX];     /* 1: behind a link that can be unplugged (Thunderbolt, USB4); 0: on
                                 * the board; -1: not known */
    int screens[GPUS_MAX];      /* the screens it drives now; -1: not known */
} gpu_place;

/* d: the display asked about (0: the primary one). SDL's video must be on */
void gpus_place(const gpu_info *list, int n, SDL_DisplayID d, gpu_place *out);

/* SDL's Vulkan renderer on a GPU of our choosing (the launcher: docs/design.md
 * section 53). SDL picks the first GPU that can show the window and takes
 * no name, but it takes an instance, a surface and a GPU made elsewhere:
 * this is them. The instance is made with SDL's Vulkan library and the
 * extensions SDL's renderer asks for; the window's surface is on it; the
 * GPUs are the ones that can draw and show the window (a queue for
 * drawing, one that presents to the surface, VK_KHR_swapchain), in
 * Vulkan's order, without those that draw on the processor (as gpus_list).
 * The renderer does not destroy what it is given: vk_window_close, after
 * SDL_DestroyRenderer. */
typedef struct vk_gpu {
    char name[GPU_NAME_MAX];    /* as gpus_list names it */
    void *physical;             /* VkPhysicalDevice */
    Uint32 graphics, present;   /* the queue families */
} vk_gpu;
typedef struct vk_window {
    void *instance;             /* VkInstance; NULL: not open */
    Uint64 surface;             /* VkSurfaceKHR */
    vk_gpu gpu[GPUS_MAX];
    int n;
} vk_window;

/* 0, or -1 with why (n bytes) saying what failed. Opening it may turn the
 * window into a Vulkan one (SDL_WINDOW_VULKAN): the window must have no
 * renderer then */
int vk_window_open(SDL_Window *win, vk_window *v, char *why, size_t n);
void vk_window_close(vk_window *v);

/* the create properties of SDL's Vulkan renderer on v's GPU i
 * (SDL_CreateRendererWithProperties); destroy them after */
SDL_PropertiesID vk_window_props(const vk_window *v, int i, SDL_Window *win);

/* the GPU that renderer r draws on when it is SDL's Vulkan renderer, as
 * gpus_list names it, in buf (n bytes); NULL when it is another */
const char *vk_renderer_gpu(SDL_Renderer *r, char *buf, size_t n);

#define DISPLAYS_MAX 16
/* The displays SDL lists now, in its order: their number (at most max),
 * each one's name in names and its id in ids (ids may be NULL). A name is
 * SDL_GetDisplayName's ("Display N" when it has none), and a second display
 * of the same name is "NAME (2)" */
int displays_list(char names[][DISPLAY_NAME_MAX], SDL_DisplayID *ids, int max);

/* the display of that name now, or 0 (not connected, or "": Auto) */
SDL_DisplayID displays_find(const char *name);

#define SCREEN_MODES_MAX 96
/* The display modes an exclusive fullscreen can set on display d (0: the primary one), as
 * SDL lists them, the largest first (docs/design.md section 86): their number (at most max),
 * each as the settings write it ("WIDTHxHEIGHT@HZ", settings.h), one of a kind, none under
 * 640 x 480 */
int screen_modes_list(SDL_DisplayID d, char names[][SCREENMODE_MAX], int max);

/* the display mode an exclusive fullscreen on d (0: the primary one) takes for the settings'
 * text: the display's nearest to it; for "" (Auto), for a text that is no mode and for one
 * the display has nothing near, the desktop's own. 0 when SDL cannot say (mode is not set) */
int screen_mode_find(SDL_DisplayID d, const char *text, SDL_DisplayMode *mode);

#endif
