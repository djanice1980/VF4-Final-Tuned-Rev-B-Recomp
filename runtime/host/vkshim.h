/* What the pass-through in front of the Vulkan loader (vkshim.c) notes of the devices SDL makes, and how the
 * game asks it (vkshare.c): docs/design.md section 114. The game finds vkshim() in the shim's library. */
#ifndef VF4FT_VKSHIM_H
#define VF4FT_VKSHIM_H

#include <vulkan/vulkan_core.h>

#define VKSHIM_VERSION 4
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

/* a call's answers, counted: done, "suboptimal", "out of date", anything else (other_last: the last such) */
typedef struct vkshim_answers {
    unsigned ok, suboptimal, out_of_date, other;
    int other_last;
} vkshim_answers;

typedef struct vkshim_window {
    vkshim_answers present, acquire;    /* vkQueuePresentKHR, vkAcquireNextImageKHR */
    unsigned made, refused;             /* vkCreateSwapchainKHR: swapchains made, and not made */
    int refused_last;                   /* the last answer of one not made */
    uint32_t w, h, images, mode;        /* the last one asked for: its size, its least count of pictures, its present mode */
    int renewed;                        /* and whether it took an older one's place (oldSwapchain) */
    /* the surface as the driver last told it (vkGetPhysicalDeviceSurfaceCapabilitiesKHR): its own size now
     * (0xFFFFFFFF: the swapchain's to choose) and the least and most a swapchain may have */
    unsigned asked;
    uint32_t now_w, now_h, min_w, min_h, max_w, max_h;
} vkshim_window;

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
    /* What the driver answered to the window's calls (docs/design.md section 192): SDL takes "out of date"
     * and "suboptimal" for a present as done and tells nobody, so the log could not say whether pictures
     * that never reached the screen were refused or dropped. Counted here, as the calls go by. */
    vkshim_window window;
} vkshim_state;

#endif
