/* One Vulkan device for the renderer and the ray tracer: vkshare.h, docs/design.md section 114. */
#include "vkshare.h"

#include <SDL3/SDL_vulkan.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <string.h>

#include "vkshim.h"

static vkshim_state *shim;      /* NULL: the pass-through is not in place */
static VkDevice checked;        /* the device vkshare_open's check passed on last (VK_NULL_HANDLE: none) */

int vkshare_load(const char *path, char *why, size_t n)
{
    if (shim)
        return 1;
    if (!SDL_Vulkan_LoadLibrary(path)) {
        SDL_snprintf(why, n, "%s", SDL_GetError());
        return 0;
    }
    /* (SDL holds the library from here on: this second opening gives the same one) */
    SDL_SharedObject *lib = SDL_LoadObject(path);
    vkshim_state *(*get)(void) = lib ? (vkshim_state *(*)(void))SDL_LoadFunction(lib, "vkshim") : NULL;
    vkshim_state *s = get ? get() : NULL;
    if (!s || s->version != VKSHIM_VERSION) {
        SDL_snprintf(why, n, "%s is not this game's pass-through", path);
        return 0;       /* SDL goes on with it as its Vulkan library: it hands every call on */
    }
    shim = s;
    return 1;
}

/* a texture of SDL's with its image in a slot; *on: the Vulkan device it was made on */
static SDL_GPUTexture *watched_texture(SDL_GPUDevice *gpu, const SDL_GPUTextureCreateInfo *ti, int *slot, VkDevice *on)
{
    *slot = -1;
    *on = VK_NULL_HANDLE;
    shim->slot = -1;
    shim->capture = 1;
    SDL_GPUTexture *t = SDL_CreateGPUTexture(gpu, ti);
    int taken = !shim->capture;
    shim->capture = 0;
    if (taken && shim->slot >= 0) {
        if (t) {
            *slot = shim->slot;
            *on = shim->image_device;
        } else {
            shim->watched[shim->slot] = VK_NULL_HANDLE;     /* (SDL has destroyed it already, as a rule) */
        }
    }
    return t;
}

SDL_GPUTexture *vkshare_texture(SDL_GPUDevice *gpu, const SDL_GPUTextureCreateInfo *ti, int *slot)
{
    *slot = -1;
    if (!shim || checked == VK_NULL_HANDLE)
        return SDL_CreateGPUTexture(gpu, ti);
    VkDevice on;
    SDL_GPUTexture *t = watched_texture(gpu, ti, slot, &on);
    if (*slot >= 0 && on != checked) {      /* not foreseen: an image of another device's */
        shim->watched[*slot] = VK_NULL_HANDLE;
        *slot = -1;
    }
    return t;
}

Uint64 vkshare_image(int slot)
{
    if (!shim || slot < 0 || slot >= VKSHIM_WATCH)
        return 0;
    return (Uint64)(uintptr_t)shim->watched[slot];
}

void vkshare_counts(unsigned *moved, unsigned *gone)
{
    *moved = shim ? shim->moved : 0;
    *gone = shim ? shim->gone : 0;
}

/* a - b, count by count */
static vkshim_answers answers_since(vkshim_answers a, vkshim_answers b)
{
    a.ok -= b.ok;
    a.suboptimal -= b.suboptimal;
    a.out_of_date -= b.out_of_date;
    a.other -= b.other;
    return a;
}

static const char *mode_name(uint32_t mode)
{
    return mode == VK_PRESENT_MODE_FIFO_KHR ? "each waits for the screen"
           : mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "none waits"
           : mode == VK_PRESENT_MODE_MAILBOX_KHR ? "the newest at each refresh"
           : mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR ? "each waits for the screen unless late" : "another present mode";
}

int vkshare_window_line(int whole, char *text, size_t n)
{
    static vkshim_window before;
    static int told;
    if (!shim)
        return 0;
    vkshim_window now = shim->window, d = now;
    if (!whole) {
        d.present = answers_since(now.present, before.present);
        d.acquire = answers_since(now.acquire, before.acquire);
        d.made -= before.made;
        d.refused -= before.refused;
        before = now;
        /* nothing to tell: no swapchain made and every answer "done" */
        if (told && !d.made && !d.refused && !d.present.suboptimal && !d.present.out_of_date && !d.present.other &&
            !d.acquire.suboptimal && !d.acquire.out_of_date && !d.acquire.other)
            return 0;
    }
    if (!now.made && !now.refused && !now.present.ok && !now.acquire.ok)
        return 0;       /* no window of Vulkan's in this run */
    told = 1;
    char other_p[48] = "", other_a[48] = "", refused[64] = "", surface[160] = "the driver was not asked about the surface";
    if (d.present.other)
        SDL_snprintf(other_p, sizeof other_p, " (the last: %d)", now.present.other_last);
    if (d.acquire.other)
        SDL_snprintf(other_a, sizeof other_a, " (the last: %d)", now.acquire.other_last);
    if (d.refused)
        SDL_snprintf(refused, sizeof refused, ", %u not made (the last answer: %d)", d.refused, now.refused_last);
    if (now.asked)
        SDL_snprintf(surface, sizeof surface, "the driver says of the surface: %u x %u now, a swapchain from %u x %u to %u x %u",
                     now.now_w, now.now_h, now.min_w, now.min_h, now.max_w, now.max_h);
    SDL_snprintf(text, n,
                 "%s: the driver's answers to presents: %u done, %u suboptimal, %u out of date, %u other%s; to the asking for "
                 "the next picture: %u done, %u suboptimal, %u out of date, %u other%s; %u swapchain%s made%s (the last: "
                 "%u x %u, %u pictures or more, %s, %s); %s",
                 whole ? "in all" : "since the last such line", d.present.ok, d.present.suboptimal, d.present.out_of_date,
                 d.present.other, other_p, d.acquire.ok, d.acquire.suboptimal, d.acquire.out_of_date, d.acquire.other, other_a,
                 d.made, d.made == 1 ? "" : "s", refused, now.w, now.h, now.images, mode_name(now.mode),
                 now.renewed ? "in an older one's place" : "a new one", surface);
    return 1;
}

#define CHECK_W 32
#define CHECK_H 32

/* the check's pattern written into image by commands of our own on the device's queue, and waited for */
static int write_pattern(const vkshim_device *d, VkImage image, const Uint8 *pixels, char *why, size_t n)
{
    VkDevice dev = d->device;
#define DEV(f) PFN_vk##f vk##f = (PFN_vk##f)shim->gdpa(dev, "vk" #f)
    DEV(CreateCommandPool); DEV(DestroyCommandPool); DEV(AllocateCommandBuffers); DEV(BeginCommandBuffer); DEV(EndCommandBuffer);
    DEV(CreateBuffer); DEV(DestroyBuffer); DEV(GetBufferMemoryRequirements); DEV(AllocateMemory); DEV(FreeMemory); DEV(BindBufferMemory);
    DEV(MapMemory); DEV(CmdPipelineBarrier); DEV(CmdCopyBufferToImage); DEV(QueueSubmit); DEV(QueueWaitIdle);
#undef DEV
    PFN_vkGetPhysicalDeviceMemoryProperties memory =
        (PFN_vkGetPhysicalDeviceMemoryProperties)shim->gipa(d->instance, "vkGetPhysicalDeviceMemoryProperties");
    if (!vkCreateCommandPool || !vkDestroyCommandPool || !vkAllocateCommandBuffers || !vkBeginCommandBuffer || !vkEndCommandBuffer ||
        !vkCreateBuffer || !vkDestroyBuffer || !vkGetBufferMemoryRequirements || !vkAllocateMemory || !vkFreeMemory || !vkBindBufferMemory ||
        !vkMapMemory || !vkCmdPipelineBarrier || !vkCmdCopyBufferToImage || !vkQueueSubmit || !vkQueueWaitIdle || !memory) {
        SDL_snprintf(why, n, "a Vulkan function is missing");
        return 0;
    }
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void *map = NULL;
    VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = d->family };
    VkResult r = vkCreateCommandPool(dev, &pci, NULL, &pool);
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    if (r == VK_SUCCESS)
        r = vkAllocateCommandBuffers(dev, &cai, &cmd);
    VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = CHECK_W * CHECK_H * 4,
                               .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT };
    if (r == VK_SUCCESS)
        r = vkCreateBuffer(dev, &bci, NULL, &buf);
    if (r == VK_SUCCESS) {
        VkMemoryRequirements mr;
        VkPhysicalDeviceMemoryProperties mp;
        vkGetBufferMemoryRequirements(dev, buf, &mr);
        memory(d->physical, &mp);
        uint32_t type = UINT32_MAX;
        const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t i = 0; i < mp.memoryTypeCount && type == UINT32_MAX; i++)
            if ((mr.memoryTypeBits >> i & 1) && (mp.memoryTypes[i].propertyFlags & want) == want)
                type = i;
        VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = type };
        r = type == UINT32_MAX ? VK_ERROR_FEATURE_NOT_PRESENT : vkAllocateMemory(dev, &mai, NULL, &mem);
    }
    if (r == VK_SUCCESS)
        r = vkBindBufferMemory(dev, buf, mem, 0);
    if (r == VK_SUCCESS)
        r = vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &map);
    if (r == VK_SUCCESS) {
        memcpy(map, pixels, CHECK_W * CHECK_H * 4);
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        r = vkBeginCommandBuffer(cmd, &bi);
    }
    if (r == VK_SUCCESS) {
        /* what the picture held is of no interest ("undefined" as the layout it comes from: whatever
         * SDL left it in); it is given back in the layout SDL keeps a texture that is only sampled in */
        VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                   .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .image = image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        VkBufferImageCopy copy = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { CHECK_W, CHECK_H, 1 } };
        vkCmdCopyBufferToImage(cmd, buf, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        r = vkEndCommandBuffer(cmd);
    }
    if (r == VK_SUCCESS) {
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
        r = vkQueueSubmit(d->queue, 1, &si, VK_NULL_HANDLE);
    }
    if (r == VK_SUCCESS)
        r = vkQueueWaitIdle(d->queue);      /* (once, at the start: the buffer and the pool can go at once) */
    if (r != VK_SUCCESS)
        SDL_snprintf(why, n, "our own commands on SDL's device: Vulkan's answer %d", (int)r);
    if (buf)
        vkDestroyBuffer(dev, buf, NULL);
    if (mem)
        vkFreeMemory(dev, mem, NULL);
    if (pool)
        vkDestroyCommandPool(dev, pool, NULL);
    return r == VK_SUCCESS;
}

int vkshare_open(SDL_GPUDevice *gpu, vkshare_dev *dev, char *why, size_t n)
{
    SDL_zerop(dev);
    checked = VK_NULL_HANDLE;
    why[0] = 0;
    if (!shim) {
        SDL_snprintf(why, n, "the pass-through is not in place");
        return 0;
    }
    /* a texture of SDL's, to learn which Vulkan device is this one's and to try a write on */
    SDL_GPUTextureCreateInfo ti;
    SDL_zero(ti);
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = CHECK_W;
    ti.height = CHECK_H;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    int slot;
    VkDevice on;
    SDL_GPUTexture *tex = watched_texture(gpu, &ti, &slot, &on);
    VkImage image = slot >= 0 ? shim->watched[slot] : VK_NULL_HANDLE;
    vkshim_device d;
    SDL_zero(d);
    for (int i = 0; slot >= 0 && i < VKSHIM_DEVICES; i++)
        if (shim->devices[i].device != VK_NULL_HANDLE && shim->devices[i].device == on)
            d = shim->devices[i];
    int ok = 0;
    if (!tex) {
        SDL_snprintf(why, n, "SDL made no texture: %s", SDL_GetError());
    } else if (slot < 0) {
        SDL_snprintf(why, n, "the image of a texture SDL made was not seen");
    } else if (!d.device || !d.queue || !d.instance) {
        SDL_snprintf(why, n, "SDL's device was not seen being made");
    } else {
        static Uint8 pixels[CHECK_W * CHECK_H * 4];
        for (int y = 0; y < CHECK_H; y++)
            for (int x = 0; x < CHECK_W; x++) {
                Uint8 *p = pixels + (y * CHECK_W + x) * 4;
                p[0] = (Uint8)(x * 8 + 1);
                p[1] = (Uint8)(y * 8 + 3);
                p[2] = (Uint8)((x ^ y) * 5 + 7);
                p[3] = 255;
            }
        SDL_GPUTransferBufferCreateInfo tbi;
        SDL_zero(tbi);
        tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        tbi.size = sizeof pixels;
        SDL_GPUTransferBuffer *tb = SDL_CreateGPUTransferBuffer(gpu, &tbi);
        if (!tb)
            SDL_snprintf(why, n, "no transfer buffer of SDL's: %s", SDL_GetError());
        SDL_GPUCommandBuffer *cb = tb && write_pattern(&d, image, pixels, why, n) ? SDL_AcquireGPUCommandBuffer(gpu) : NULL;
        if (cb) {
            SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
            SDL_GPUTextureRegion src;
            SDL_zero(src);
            src.texture = tex;
            src.w = CHECK_W;
            src.h = CHECK_H;
            src.d = 1;
            SDL_GPUTextureTransferInfo dst;
            SDL_zero(dst);
            dst.transfer_buffer = tb;
            SDL_DownloadFromGPUTexture(cp, &src, &dst);
            SDL_EndGPUCopyPass(cp);
            SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
            if (fence && SDL_WaitForGPUFences(gpu, true, &fence, 1)) {
                const Uint8 *got = SDL_MapGPUTransferBuffer(gpu, tb, false);
                ok = got && !memcmp(got, pixels, sizeof pixels) && shim->watched[slot] == image;
                if (got)
                    SDL_UnmapGPUTransferBuffer(gpu, tb);
                if (!ok)
                    SDL_snprintf(why, n, "SDL did not read back from its texture what our own commands wrote into it");
            } else {
                SDL_snprintf(why, n, "SDL's read of its texture did not end: %s", SDL_GetError());
            }
            if (fence)
                SDL_ReleaseGPUFence(gpu, fence);
        } else if (tb && !why[0]) {
            SDL_snprintf(why, n, "no command buffer of SDL's: %s", SDL_GetError());
        }
        if (tb)
            SDL_ReleaseGPUTransferBuffer(gpu, tb);
    }
    if (tex)
        SDL_ReleaseGPUTexture(gpu, tex);    /* (its slot empties when SDL destroys the image) */
    if (!ok)
        return 0;
    dev->instance = (void *)d.instance;
    dev->physical = (void *)d.physical;
    dev->device = (void *)d.device;
    dev->queue = (void *)d.queue;
    dev->family = d.family;
    dev->gipa = (SDL_FunctionPointer)shim->gipa;
    dev->gdpa = (SDL_FunctionPointer)shim->gdpa;
    dev->rays = d.rays;
    dev->upscale = d.upscale;
    checked = d.device;
    return 1;
}
