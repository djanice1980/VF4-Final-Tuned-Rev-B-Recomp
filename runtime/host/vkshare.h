/* One Vulkan device for the renderer and the ray tracer (docs/design.md section 114).
 *
 * SDL's GPU layer hands out no Vulkan handle, so the tracer had a device of its own and its results went
 * through the processor's memory into the renderer's textures. A pass-through library in front of the
 * Vulkan loader (vkshim.c, a file beside the game) notes SDL's device as SDL makes it, and switches ray
 * tracing on for it where the graphics chip can. This is the game's side of it: the library given to SDL,
 * SDL's device as Vulkan knows it, and textures of SDL's whose image the game may write itself.
 *
 * All of it is a wish. Without the library (a file that is missing), with an SDL that does not behave as
 * the one this was made with (the Linux game runs on the system's), or when the check fails, every call
 * here says no and the game goes on as before: the tracer on its own device.
 *
 * The Linux game's and, since section 126, the Windows game's Vulkan renderer's (vf4ft-vk.dll; a Direct3D
 * 12 device has no part in it). */
#ifndef VF4FT_VKSHARE_H
#define VF4FT_VKSHARE_H

#include <SDL3/SDL.h>

/* Once, after SDL's video is up and before any GPU device is made or Vulkan asked for: the library at path
 * is given to SDL as its Vulkan library. 1 when it is in place; 0 with why (n bytes) when not */
int vkshare_load(const char *path, char *why, size_t n);

/* SDL's device as Vulkan knows it (the handles as pointers: this header pulls in no Vulkan) */
typedef struct vkshare_dev {
    void *instance, *physical, *device, *queue;
    Uint32 family;                      /* the queue's */
    SDL_FunctionPointer gipa, gdpa;     /* the real loader's vkGetInstanceProcAddr and vkGetDeviceProcAddr */
    int rays;                           /* made with ray queries and acceleration structures on */
    int upscale;                        /* made with what NVIDIA's upscaler asks of a device (section 121) */
} vkshare_dev;

/* The Vulkan device behind SDL's device gpu, after a check that it is that one and that the game's own
 * commands reach a texture of SDL's: a small texture is made, written by commands of our own on SDL's
 * queue, and read back through SDL. 1 with *dev filled; 0 with why. The thread that draws (the queue is
 * SDL's, and one thread's) */
int vkshare_open(SDL_GPUDevice *gpu, vkshare_dev *dev, char *why, size_t n);

/* A texture made by SDL on the device vkshare_open checked last, with the image behind it watched: *slot
 * says where (-1: it could not be; the texture is made all the same, and is SDL's alone). While
 * vkshare_image(slot) gives an image (not 0), the game may write that image with commands of its own on
 * the device's queue, leaving it in the layout "a shader reads it". The image is asked for anew before
 * each frame's commands: SDL moves a texture to a new image when it tidies its memory, and the slot
 * follows. Such a texture is given to SDL only to be sampled: never as the target of an upload, a copy or
 * a pass (SDL would take another image for it, unseen), never as the source of a copy.
 * The slot is the texture's until it is released (SDL_ReleaseGPUTexture); not asked about after that */
SDL_GPUTexture *vkshare_texture(SDL_GPUDevice *gpu, const SDL_GPUTextureCreateInfo *ti, int *slot);
Uint64 vkshare_image(int slot);

/* for the log: how often a watched texture was moved to a new image by SDL, and how many were let go */
void vkshare_counts(unsigned *moved, unsigned *gone);

/* For the log (docs/design.md section 192): what the Vulkan driver answered to the window's presents, to
 * the asking for each next picture and to the making of swapchains, which SDL keeps to itself. whole 0:
 * since the last call with 0, and only when a swapchain was made or an answer was not "done" (and once at
 * the start); whole 1: the whole run. 1 with text filled; 0: nothing to tell (no pass-through, no window
 * of Vulkan's, or a quiet stretch) */
int vkshare_window_line(int whole, char *text, size_t n);

#endif
