/* What the pass-through in front of the Vulkan loader (vkshim.c) notes of the devices SDL makes, and how the
 * game asks it (vkshare.c): docs/design.md section 114. The game finds vkshim() in the shim's library. */
#ifndef VF4FT_VKSHIM_H
#define VF4FT_VKSHIM_H

#include <vulkan/vulkan_core.h>

#define VKSHIM_VERSION 3
#define VKSHIM_DEVICES 8
#define VKSHIM_WATCH 16

typedef struct vkshim_device {
    VkDevice device;                /* VK_NULL_HANDLE: free */
    VkInstance instance;            /* the instance its graphics chip was listed by (VK_NULL_HANDLE: not seen) */
    VkPhysicalDevice physical;
    uint32_t family;                /* its first queue's family */
    VkQueue queue;                  /* and that queue (index 0), once the device's maker asked for it */
    int rays;                       /* made with buffer device addresses, acceleration structures and ray queries on */
    int upscale;                    /* and with what NVIDIA's upscaler asks of a device (docs/design.md section 121) */
} vkshim_device;

typedef struct vkshim_state {
    int version;                    /* VKSHIM_VERSION */
    PFN_vkGetInstanceProcAddr gipa; /* the real loader's two */
    PFN_vkGetDeviceProcAddr gdpa;
    vkshim_device devices[VKSHIM_DEVICES];
    /* Images the game writes into itself, by slot. Set capture to 1 before SDL_CreateGPUTexture: the image of
     * the next vkCreateImage goes into a free slot, capture goes back to 0, and slot says which (-1: none was
     * free), image_device on which device.
     *   - SDL tidies its memory by making a new image for a texture and copying the old one into it
     *     (vkCmdCopyImage): the slot follows to the new image, and moved counts on.
     *   - A watched image is destroyed (SDL freed the texture): the device's queue is waited for first (the
     *     game's own commands may still write into it), the slot is emptied, and gone counts on. */
    int capture, slot;
    VkDevice image_device;
    VkImage watched[VKSHIM_WATCH];
    unsigned moved, gone;
} vkshim_state;

#endif
