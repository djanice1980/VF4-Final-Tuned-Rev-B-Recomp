/* SDL's Direct3D 12 device, its queue and a texture's resource, for the game's own commands (docs/design.md
 * section 173).
 *
 * vkshare.h's twin for the Windows game's DirectX 12 renderer. SDL's GPU layer hands out no Direct3D
 * handle, so the game makes a device of its own first, on the graphics chip SDL will choose, and puts two
 * of that device's functions behind functions of its own: the one that makes a command queue and the one
 * that makes a texture's memory. Direct3D 12 keeps one device per graphics chip in a program, so SDL's
 * device is that same one, and what SDL makes on it passes through here.
 *
 * All of it is a wish, as vkshare.h's: where a step fails every call says no and the game is as it was.
 * Nothing here is SDL's code; it only watches what SDL asks of Direct3D. */
#ifndef VF4FT_DXSHARE_H
#define VF4FT_DXSHARE_H

#include <SDL3/SDL.h>

#ifdef _WIN32

/* Before SDL makes its Direct3D 12 device (each time): the next queue for drawing made on the device is
 * taken for SDL's. 1 when the watch is in place; 0 with why */
int dxshare_arm(char *why, size_t n);

/* After SDL made its device: that device and its queue (an ID3D12Device and an ID3D12CommandQueue, as
 * pointers: this header pulls in no Direct3D). 1 with both; 0 with why */
int dxshare_open(void **device, void **queue, char *why, size_t n);

/* vkshare_texture's twin: a texture made by SDL with the resource behind it noted (*slot; -1 where it
 * could not be: the texture is made all the same). The game may use the resource in commands of its own
 * on the queue, between two of SDL's command buffers, and leaves it in the state SDL keeps it in at rest.
 * Such a texture is never given to SDL with "cycle" set. Not asked about after the texture is released */
SDL_GPUTexture *dxshare_texture(SDL_GPUDevice *gpu, const SDL_GPUTextureCreateInfo *ti, int *slot);
Uint64 dxshare_image(int slot);

#else

static inline int dxshare_arm(char *why, size_t n)
{
    SDL_snprintf(why, n, "not the Windows game");
    return 0;
}
static inline int dxshare_open(void **device, void **queue, char *why, size_t n)
{
    *device = *queue = NULL;
    SDL_snprintf(why, n, "not the Windows game");
    return 0;
}
static inline SDL_GPUTexture *dxshare_texture(SDL_GPUDevice *gpu, const SDL_GPUTextureCreateInfo *ti, int *slot)
{
    *slot = -1;
    return SDL_CreateGPUTexture(gpu, ti);
}
static inline Uint64 dxshare_image(int slot)
{
    (void)slot;
    return 0;
}

#endif

#endif
