/* The PC's GPUs and displays: see devices.h. */
#include "devices.h"

#include <string.h>

#include <SDL3/SDL_vulkan.h>

/* ---- the GPUs: Vulkan's own list ----
 * Only the few Vulkan calls and the start of the structures they use, so
 * that no Vulkan headers are needed: an instance with no layers asked for
 * and no extensions, its physical devices, and each one's properties (the
 * fields up to deviceName, which are the same on every system). */

#if defined(_WIN32)
#define VKAPI __stdcall
#else
#define VKAPI
#endif

typedef struct vk_app_info {
    int sType;                  /* VK_STRUCTURE_TYPE_APPLICATION_INFO (0) */
    const void *pNext;
    const char *pApplicationName;
    Uint32 applicationVersion;
    const char *pEngineName;
    Uint32 engineVersion;
    Uint32 apiVersion;
} vk_app_info;

typedef struct vk_instance_info {
    int sType;                  /* VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO (1) */
    const void *pNext;
    Uint32 flags;
    const vk_app_info *pApplicationInfo;
    Uint32 enabledLayerCount;
    const char *const *ppEnabledLayerNames;
    Uint32 enabledExtensionCount;
    const char *const *ppEnabledExtensionNames;
} vk_instance_info;

/* VkPhysicalDeviceProperties as far as deviceName; the whole is 824 bytes */
typedef struct vk_props_head {
    Uint32 apiVersion, driverVersion, vendorID, deviceID;
    Sint32 deviceType;
    char deviceName[256];
} vk_props_head;

typedef void (VKAPI *vk_void_fn)(void);
typedef vk_void_fn (VKAPI *vk_get_proc_fn)(void *instance, const char *name);
typedef Sint32 (VKAPI *vk_create_instance_fn)(const vk_instance_info *info, const void *alloc, void **instance);
typedef void (VKAPI *vk_destroy_instance_fn)(void *instance, const void *alloc);
typedef Sint32 (VKAPI *vk_enum_devices_fn)(void *instance, Uint32 *count, void **devices);
typedef void (VKAPI *vk_device_props_fn)(void *device, void *props);

static void say(char *why, size_t n, const char *fmt, const char *arg)
{
    if (why && n)
        SDL_snprintf(why, n, fmt, arg);
}

int gpus_list(gpu_info *out, int max, char *why, size_t n)
{
    say(why, n, "%s", "");
    const char *lib = SDL_GetHint(SDL_HINT_VULKAN_LIBRARY);
#if defined(_WIN32)
    if (!lib)
        lib = "vulkan-1.dll";
#else
    if (!lib)
        lib = "libvulkan.so.1";
#endif
    SDL_SharedObject *so = SDL_LoadObject(lib);
    if (!so) {
        say(why, n, "no Vulkan library (%s)", lib);
        return 0;
    }
    int count = 0;
    void *inst = NULL;
    vk_get_proc_fn get = (vk_get_proc_fn)SDL_LoadFunction(so, "vkGetInstanceProcAddr");
    vk_create_instance_fn create = get ? (vk_create_instance_fn)get(NULL, "vkCreateInstance") : NULL;
    vk_app_info app = { 0, NULL, "vf4ft", 1, "vf4ft", 1, 1u << 22 };    /* Vulkan 1.0 */
    vk_instance_info ii = { 1, NULL, 0, &app, 0, NULL, 0, NULL };
    Sint32 r = create ? create(&ii, NULL, &inst) : -1;
    if (!create || r != 0 || !inst) {
        say(why, n, "%s", create ? "Vulkan cannot start (no driver for it)" : "not a Vulkan library");
        SDL_UnloadObject(so);
        return 0;
    }
    vk_destroy_instance_fn destroy = (vk_destroy_instance_fn)get(inst, "vkDestroyInstance");
    vk_enum_devices_fn enumerate = (vk_enum_devices_fn)get(inst, "vkEnumeratePhysicalDevices");
    vk_device_props_fn props = (vk_device_props_fn)get(inst, "vkGetPhysicalDeviceProperties");
    void *dev[16];
    Uint32 nd = SDL_arraysize(dev);
    r = enumerate && props ? enumerate(inst, &nd, dev) : -1;
    if (r < 0)          /* VK_INCOMPLETE (5): the first 16 */
        nd = 0;
    for (Uint32 i = 0; i < nd && count < max; i++) {
        union {
            vk_props_head h;
            Uint64 room[512];   /* 4 KB, past the structure's end */
        } p;
        SDL_zero(p);
        props(dev[i], &p);
        if (p.h.deviceType != GPU_INTEGRATED && p.h.deviceType != GPU_DISCRETE && p.h.deviceType != GPU_VIRTUAL)
            continue;
        p.h.deviceName[sizeof p.h.deviceName - 1] = 0;
        gpu_info g;
        settings_name_clean(g.name, sizeof g.name, p.h.deviceName);
        g.type = p.h.deviceType;
        g.vendor = p.h.vendorID;
        g.device = p.h.deviceID;
        if (!g.name[0] || gpus_find(out, count, g.name))
            continue;
        out[count++] = g;
    }
    if (!count)
        say(why, n, "%s", nd ? "Vulkan lists no GPU (only ones that draw on the processor)" : "Vulkan lists no GPU");
    if (destroy)
        destroy(inst, NULL);
    SDL_UnloadObject(so);
    return count;
}

const gpu_info *gpus_find(const gpu_info *list, int n, const char *name)
{
    for (int i = 0; i < n && name && name[0]; i++)
        if (!SDL_strcasecmp(list[i].name, name))
            return &list[i];
    return NULL;
}

/* ---- SDL's Vulkan renderer on a GPU of our choosing (devices.h) ----
 * More of Vulkan, the same way: the calls to list the GPUs that can show a
 * window. VkQueueFamilyProperties and VkExtensionProperties are whole here
 * (24 and 260 bytes on every system). */

typedef struct vk_queue_family {
    Uint32 queueFlags;          /* VK_QUEUE_GRAPHICS_BIT: 1 */
    Uint32 queueCount, timestampValidBits;
    Uint32 granularity[3];
} vk_queue_family;

typedef struct vk_extension {
    char extensionName[256];
    Uint32 specVersion;
} vk_extension;

typedef Sint32 (VKAPI *vk_enum_instance_ext_fn)(const char *layer, Uint32 *count, vk_extension *out);
typedef void (VKAPI *vk_queue_families_fn)(void *device, Uint32 *count, vk_queue_family *out);
typedef Sint32 (VKAPI *vk_surface_support_fn)(void *device, Uint32 family, VkSurfaceKHR surface, Uint32 *supported);
typedef Sint32 (VKAPI *vk_enum_device_ext_fn)(void *device, const char *layer, Uint32 *count, vk_extension *out);

static int has_extension(const vk_extension *e, Uint32 n, const char *name)
{
    for (Uint32 i = 0; i < n; i++)
        if (!SDL_strcmp(e[i].extensionName, name))
            return 1;
    return 0;
}

int vk_window_open(SDL_Window *win, vk_window *v, char *why, size_t n)
{
    SDL_zerop(v);
    say(why, n, "%s", "");
    if (!SDL_Vulkan_LoadLibrary(NULL)) {
        say(why, n, "Vulkan cannot start (%s)", SDL_GetError());
        return -1;
    }
    vk_get_proc_fn get = (vk_get_proc_fn)SDL_Vulkan_GetVkGetInstanceProcAddr();
    Uint32 nsdl = 0;
    const char *const *sdl_ext = SDL_Vulkan_GetInstanceExtensions(&nsdl);
    vk_create_instance_fn create = get ? (vk_create_instance_fn)get(NULL, "vkCreateInstance") : NULL;
    vk_enum_instance_ext_fn inst_ext = get ? (vk_enum_instance_ext_fn)get(NULL, "vkEnumerateInstanceExtensionProperties")
                                           : NULL;
    if (!create || !inst_ext || !sdl_ext) {
        say(why, n, "%s", "not a Vulkan library");
        SDL_Vulkan_UnloadLibrary();
        return -1;
    }
    /* SDL's extensions, and VK_KHR_get_physical_device_properties2 when
     * there is one: SDL's renderer looks for it (as it would on an instance
     * of its own) and turns on the device's YCbCr ones with it */
    const char *ext[24];
    Uint32 next = 0;
    for (Uint32 i = 0; i < nsdl && next < SDL_arraysize(ext) - 1; i++)
        ext[next++] = sdl_ext[i];
    static const char props2[] = "VK_KHR_get_physical_device_properties2";
    Uint32 nav = 0;
    vk_extension *av = NULL;
    if (inst_ext(NULL, &nav, NULL) == 0 && nav && (av = SDL_calloc(nav, sizeof *av)) && inst_ext(NULL, &nav, av) >= 0 &&
        has_extension(av, nav, props2))
        ext[next++] = props2;
    SDL_free(av);
    vk_app_info app = { 0, NULL, "vf4ft", 1, "vf4ft", 1, 1u << 22 };    /* Vulkan 1.0, as SDL's own */
    vk_instance_info ii = { 1, NULL, 0, &app, 0, NULL, next, ext };
    void *inst = NULL;
    if (create(&ii, NULL, &inst) != 0 || !inst) {
        say(why, n, "%s", "Vulkan cannot start (no driver for it)");
        SDL_Vulkan_UnloadLibrary();
        return -1;
    }
    v->instance = inst;
    VkSurfaceKHR surface = 0;
    if (!SDL_Vulkan_CreateSurface(win, (VkInstance)inst, NULL, &surface)) {
        say(why, n, "no Vulkan surface for the window (%s)", SDL_GetError());
        vk_window_close(v);
        return -1;
    }
    SDL_COMPILE_TIME_ASSERT(surface_fits, sizeof surface <= sizeof v->surface);
    SDL_memcpy(&v->surface, &surface, sizeof surface);
    vk_enum_devices_fn enumerate = (vk_enum_devices_fn)get(inst, "vkEnumeratePhysicalDevices");
    vk_device_props_fn props = (vk_device_props_fn)get(inst, "vkGetPhysicalDeviceProperties");
    vk_queue_families_fn families = (vk_queue_families_fn)get(inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    vk_surface_support_fn support = (vk_surface_support_fn)get(inst, "vkGetPhysicalDeviceSurfaceSupportKHR");
    vk_enum_device_ext_fn dev_ext = (vk_enum_device_ext_fn)get(inst, "vkEnumerateDeviceExtensionProperties");
    void *dev[16];
    Uint32 nd = SDL_arraysize(dev);
    if (!enumerate || !props || !families || !support || !dev_ext || enumerate(inst, &nd, dev) < 0)
        nd = 0;
    int cpu = 0;
    for (Uint32 i = 0; i < nd && v->n < GPUS_MAX; i++) {
        union {
            vk_props_head h;
            Uint64 room[512];
        } p;
        SDL_zero(p);
        props(dev[i], &p);
        if (p.h.deviceType != GPU_INTEGRATED && p.h.deviceType != GPU_DISCRETE && p.h.deviceType != GPU_VIRTUAL) {
            cpu++;
            continue;
        }
        vk_queue_family qf[16];
        Uint32 nq = SDL_arraysize(qf), graphics = ~0u, present = ~0u;
        families(dev[i], &nq, qf);
        for (Uint32 q = 0; q < nq; q++) {   /* as SDL's own choice: one that does both if there is one */
            Uint32 can = 0;
            if (!qf[q].queueCount)
                continue;
            if (qf[q].queueFlags & 1)
                graphics = q;
            if (support(dev[i], q, surface, &can) == 0 && can) {
                present = q;
                if (qf[q].queueFlags & 1)
                    break;
            }
        }
        Uint32 ne = 0;
        vk_extension *de = NULL;
        int swapchain = graphics != ~0u && present != ~0u && dev_ext(dev[i], NULL, &ne, NULL) == 0 && ne &&
                        (de = SDL_calloc(ne, sizeof *de)) && dev_ext(dev[i], NULL, &ne, de) >= 0 &&
                        has_extension(de, ne, "VK_KHR_swapchain");
        SDL_free(de);
        if (!swapchain)
            continue;
        vk_gpu *g = &v->gpu[v->n++];
        p.h.deviceName[sizeof p.h.deviceName - 1] = 0;
        settings_name_clean(g->name, sizeof g->name, p.h.deviceName);
        g->physical = dev[i];
        g->graphics = graphics;
        g->present = present;
    }
    if (!v->n)
        say(why, n, "%s", !nd ? "Vulkan lists no GPU" : cpu == (int)nd ? "Vulkan lists no GPU (only ones that draw on the processor)"
                                                                     : "no GPU can show the window with Vulkan");
    return 0;
}

void vk_window_close(vk_window *v)
{
    if (!v->instance)
        return;
    VkSurfaceKHR surface = 0;
    SDL_memcpy(&surface, &v->surface, sizeof surface);
    if (surface)
        SDL_Vulkan_DestroySurface((VkInstance)v->instance, surface, NULL);
    vk_get_proc_fn get = (vk_get_proc_fn)SDL_Vulkan_GetVkGetInstanceProcAddr();
    vk_destroy_instance_fn destroy = get ? (vk_destroy_instance_fn)get(v->instance, "vkDestroyInstance") : NULL;
    if (destroy)
        destroy(v->instance, NULL);
    SDL_Vulkan_UnloadLibrary();
    SDL_zerop(v);
}

SDL_PropertiesID vk_window_props(const vk_window *v, int i, SDL_Window *win)
{
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetStringProperty(p, SDL_PROP_RENDERER_CREATE_NAME_STRING, "vulkan");
    SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, win);
    SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_VULKAN_INSTANCE_POINTER, v->instance);
    SDL_SetNumberProperty(p, SDL_PROP_RENDERER_CREATE_VULKAN_SURFACE_NUMBER, (Sint64)v->surface);
    SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_VULKAN_PHYSICAL_DEVICE_POINTER, v->gpu[i].physical);
    SDL_SetNumberProperty(p, SDL_PROP_RENDERER_CREATE_VULKAN_GRAPHICS_QUEUE_FAMILY_INDEX_NUMBER, v->gpu[i].graphics);
    SDL_SetNumberProperty(p, SDL_PROP_RENDERER_CREATE_VULKAN_PRESENT_QUEUE_FAMILY_INDEX_NUMBER, v->gpu[i].present);
    return p;
}

const char *vk_renderer_gpu(SDL_Renderer *r, char *buf, size_t n)
{
    SDL_PropertiesID p = SDL_GetRendererProperties(r);
    void *inst = SDL_GetPointerProperty(p, SDL_PROP_RENDERER_VULKAN_INSTANCE_POINTER, NULL);
    void *dev = SDL_GetPointerProperty(p, SDL_PROP_RENDERER_VULKAN_PHYSICAL_DEVICE_POINTER, NULL);
    vk_get_proc_fn get = inst && dev ? (vk_get_proc_fn)SDL_Vulkan_GetVkGetInstanceProcAddr() : NULL;
    vk_device_props_fn props = get ? (vk_device_props_fn)get(inst, "vkGetPhysicalDeviceProperties") : NULL;
    if (!props)
        return NULL;
    union {
        vk_props_head h;
        Uint64 room[512];
    } d;
    SDL_zero(d);
    props(dev, &d);
    d.h.deviceName[sizeof d.h.deviceName - 1] = 0;
    settings_name_clean(buf, n, d.h.deviceName);
    return buf;
}

/* ---- the displays ---- */

int displays_list(char names[][DISPLAY_NAME_MAX], SDL_DisplayID *ids, int max)
{
    int nd = 0, count = 0;
    SDL_DisplayID *d = SDL_GetDisplays(&nd);
    for (int i = 0; d && i < nd && count < max; i++) {
        char base[DISPLAY_NAME_MAX], fallback[32];
        const char *sdl = SDL_GetDisplayName(d[i]);
        SDL_snprintf(fallback, sizeof fallback, "Display %d", i + 1);
        settings_name_clean(base, sizeof base, sdl && sdl[0] ? sdl : fallback);
        if (!base[0])
            SDL_strlcpy(base, fallback, sizeof base);
        int same = 0;
        for (int k = 0; k < i; k++) {
            const char *other = SDL_GetDisplayName(d[k]);
            char o[DISPLAY_NAME_MAX];
            SDL_snprintf(fallback, sizeof fallback, "Display %d", k + 1);
            settings_name_clean(o, sizeof o, other && other[0] ? other : fallback);
            same += !SDL_strcasecmp(o, base);
        }
        if (same) {
            char tail[16], whole[DISPLAY_NAME_MAX];
            SDL_snprintf(tail, sizeof tail, " (%d)", same + 1);
            SDL_strlcpy(whole, base, sizeof whole);
            settings_name_clean(base, sizeof base - SDL_strlen(tail), whole);     /* room for the tail */
            SDL_strlcat(base, tail, sizeof base);
        }
        SDL_strlcpy(names[count], base, DISPLAY_NAME_MAX);
        if (ids)
            ids[count] = d[i];
        count++;
    }
    SDL_free(d);
    return count;
}

SDL_DisplayID displays_find(const char *name)
{
    char names[DISPLAYS_MAX][DISPLAY_NAME_MAX];
    SDL_DisplayID ids[DISPLAYS_MAX];
    int n = name && name[0] ? displays_list(names, ids, DISPLAYS_MAX) : 0;
    for (int i = 0; i < n; i++)
        if (!SDL_strcasecmp(names[i], name))
            return ids[i];
    return 0;
}

int screen_modes_list(SDL_DisplayID d, char names[][SCREENMODE_MAX], int max)
{
    int count = 0, n = 0;
    if (!d)
        d = SDL_GetPrimaryDisplay();
    SDL_DisplayMode **modes = d ? SDL_GetFullscreenDisplayModes(d, &count) : NULL;
    for (int i = 0; modes && i < count && n < max; i++) {
        char t[SCREENMODE_MAX];
        int seen = 0;
        if (modes[i]->w < 640 || modes[i]->h < 480)
            continue;
        settings_screenmode_text(t, sizeof t, modes[i]->w, modes[i]->h, modes[i]->refresh_rate);
        for (int k = 0; k < n; k++)     /* the same size and rate in another pixel format or density */
            seen |= !SDL_strcmp(names[k], t);
        if (!seen)
            SDL_strlcpy(names[n++], t, SCREENMODE_MAX);
    }
    SDL_free(modes);
    return n;
}

int screen_mode_find(SDL_DisplayID d, const char *text, SDL_DisplayMode *mode)
{
    int w, h;
    float hz;
    const SDL_DisplayMode *desk;
    if (!d)
        d = SDL_GetPrimaryDisplay();
    if (!d)
        return 0;
    if (text && settings_screenmode_parse(text, &w, &h, &hz) &&
        SDL_GetClosestFullscreenDisplayMode(d, w, h, hz, false, mode))
        return 1;
    desk = SDL_GetDesktopDisplayMode(d);
    if (!desk)
        return 0;
    *mode = *desk;
    return 1;
}

/* ---- which GPU a display hangs off (docs/design.md section 162) ----
 * Linux says it in its files: /sys/class/drm has a folder for each card (its PCI ids, and whether
 * it sits behind a link that can be unplugged: Thunderbolt, USB4) and one for each of a card's
 * plugs (connected or not, on or not, the screen's own description, its modes). The Windows game
 * under Wine reads the same files through Wine's Z: drive, which is the Linux PC's root (Wine's
 * own answers to Windows' calls name one card for every screen). Windows itself says which
 * adapter a screen is on (EnumDisplayDevices), not what the adapter is plugged into. */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#define DRM_PLUGS 48
typedef struct drm_card {
    int index;                  /* cardN's N */
    Uint32 vendor, device;
    int external;
} drm_card;
typedef struct drm_plug {
    int card;                   /* cardN's N */
    int on;                     /* connected, and the system uses it */
    int w, h;                   /* its first mode: the screen's own */
    char name[16];              /* the screen's name by its description (EDID), "" when it has none */
    char modes[1024];
} drm_plug;
typedef struct drm_all {
    const char *root;
    drm_card card[GPUS_MAX];
    int ncards;
    drm_plug plug[DRM_PLUGS];
    int nplugs;
} drm_all;

/* a file of the system's, as far as it fits (they are short, and say no true size): its bytes */
static size_t drm_read(const char *root, const char *folder, const char *file, void *buf, size_t n)
{
    char path[512];
#ifdef _WIN32
    SDL_snprintf(path, sizeof path, "%s\\%s\\%s", root, folder, file);
    for (char *p = path; *p; p++)
        if (*p == '/')
            *p = '\\';
#else
    SDL_snprintf(path, sizeof path, "%s/%s/%s", root, folder, file);
#endif
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    size_t got = 0, r;
    if (!io)
        return 0;
    while (got < n && (r = SDL_ReadIO(io, (char *)buf + got, n - got)) > 0)
        got += r;
    SDL_CloseIO(io);
    return got;
}

static int drm_text(const char *root, const char *folder, const char *file, char *buf, size_t n)
{
    size_t got = drm_read(root, folder, file, buf, n - 1);
    buf[got] = 0;
    while (got && (buf[got - 1] == '\n' || buf[got - 1] == '\r' || buf[got - 1] == ' '))
        buf[--got] = 0;
    return got > 0;
}

/* the screen's name in its description: the descriptor of kind 0xFC, one of four of 18 bytes from 54 */
static void edid_name(const Uint8 *e, size_t n, char *out, size_t size)
{
    out[0] = 0;
    for (int d = 54; d + 18 <= 126 && (size_t)d + 18 <= n; d += 18) {
        if (e[d] || e[d + 1] || e[d + 2] || e[d + 3] != 0xFC)
            continue;
        size_t k = 0;
        for (int i = 5; i < 18 && e[d + i] != 0x0A && k + 1 < size; i++)
            out[k++] = e[d + i] >= 0x20 && e[d + i] < 0x7F ? (char)e[d + i] : ' ';
        while (k && out[k - 1] == ' ')
            k--;
        out[k] = 0;
        return;
    }
}

static SDL_EnumerationResult SDLCALL drm_entry(void *userdata, const char *dirname, const char *fname)
{
    drm_all *a = userdata;
    char t[64];
    (void)dirname;
    if (SDL_strncmp(fname, "card", 4) || fname[4] < '0' || fname[4] > '9')
        return SDL_ENUM_CONTINUE;
    const char *dash = SDL_strchr(fname, '-');
    int index = SDL_atoi(fname + 4);
    if (!dash) {
        if (a->ncards >= GPUS_MAX)
            return SDL_ENUM_CONTINUE;
        drm_card *c = &a->card[a->ncards];
        char dev[80];
        SDL_snprintf(dev, sizeof dev, "%s/device", fname);
        if (!drm_text(a->root, dev, "vendor", t, sizeof t))
            return SDL_ENUM_CONTINUE;
        c->vendor = (Uint32)SDL_strtoul(t, NULL, 16);
        if (!drm_text(a->root, dev, "device", t, sizeof t))
            return SDL_ENUM_CONTINUE;
        c->device = (Uint32)SDL_strtoul(t, NULL, 16);
        c->index = index;
        /* "removable" behind such a link, "fixed" on the board; kernels before 5.13 have no such file */
        c->external = !drm_text(a->root, dev, "removable", t, sizeof t) || !SDL_strcmp(t, "unknown") ? -1
                      : !SDL_strcmp(t, "removable");
        a->ncards++;
    } else if (a->nplugs < DRM_PLUGS) {
        drm_plug *p = &a->plug[a->nplugs];
        Uint8 edid[256];
        SDL_zerop(p);
        p->card = index;
        if (!drm_text(a->root, fname, "status", t, sizeof t) || SDL_strcmp(t, "connected"))
            return SDL_ENUM_CONTINUE;
        p->on = drm_text(a->root, fname, "enabled", t, sizeof t) && !SDL_strcmp(t, "enabled");
        if (!p->on)
            return SDL_ENUM_CONTINUE;
        drm_text(a->root, fname, "modes", p->modes, sizeof p->modes);
        SDL_sscanf(p->modes, "%dx%d", &p->w, &p->h);
        edid_name(edid, drm_read(a->root, fname, "edid", edid, sizeof edid), p->name, sizeof p->name);
        a->nplugs++;
    }
    return SDL_ENUM_CONTINUE;
}

/* a mode of that size is among a plug's ("WxH" a line; an interlaced one ends in "i") */
static int plug_has_mode(const drm_plug *p, int w, int h)
{
    char want[32];
    size_t len = (size_t)SDL_snprintf(want, sizeof want, "%dx%d", w, h);
    for (const char *m = p->modes; m && *m; m = SDL_strchr(m, '\n'), m = m ? m + 1 : NULL)
        if (!SDL_strncmp(m, want, len) && (m[len] == '\n' || m[len] == '\r' || !m[len]))
            return 1;
    return 0;
}

static int drm_place(const gpu_info *list, int n, SDL_DisplayID d, gpu_place *out, const char *root)
{
    drm_all *a = SDL_calloc(1, sizeof *a);
    int of_card[GPUS_MAX];          /* the list's GPU a card is, or -1 */
    if (!a)
        return 0;
    a->root = root;
    if (!SDL_EnumerateDirectory(root, drm_entry, a) || !a->ncards) {
        SDL_free(a);
        return 0;
    }
    /* a card is the list's GPU of its PCI ids; two cards of the same ids are not told apart */
    for (int c = 0; c < a->ncards; c++) {
        int twin = 0;
        of_card[c] = -1;
        for (int k = 0; k < a->ncards; k++)
            twin += k != c && a->card[k].vendor == a->card[c].vendor && a->card[k].device == a->card[c].device;
        for (int g = 0; g < n && !twin; g++)
            if (list[g].vendor == a->card[c].vendor && list[g].device == a->card[c].device) {
                of_card[c] = g;
                out->external[g] = a->card[c].external;
                out->screens[g] = 0;
            }
    }
    /* the screens on each, and the one d is: every screen on one card, that card; else the plug
     * whose screen has d's name in it, else the only card with a screen of d's size */
    const SDL_DisplayMode *desk = d ? SDL_GetDesktopDisplayMode(d) : NULL;
    const char *dname = d ? SDL_GetDisplayName(d) : NULL;
    int only = -2, by_name = -2, by_size = -2;      /* a card's place in a->card; -1: more than one */
    int dw = desk ? (int)SDL_lroundf((float)desk->w * desk->pixel_density) : 0;
    int dh = desk ? (int)SDL_lroundf((float)desk->h * desk->pixel_density) : 0;
    for (int i = 0; i < a->nplugs; i++) {
        const drm_plug *p = &a->plug[i];
        int c = 0;
        while (c < a->ncards && a->card[c].index != p->card)
            c++;
        if (c == a->ncards)
            continue;
        if (of_card[c] >= 0)
            out->screens[of_card[c]]++;
        only = only == -2 || only == c ? c : -1;
        if (dname && p->name[0] && SDL_strcasestr(dname, p->name))
            by_name = by_name == -2 || by_name == c ? c : -1;
        if (dw && dh && plug_has_mode(p, dw, dh) && p->w == dw && p->h == dh)
            by_size = by_size == -2 || by_size == c ? c : -1;
    }
    int c = only >= 0 ? only : by_name >= 0 ? by_name : by_size >= 0 ? by_size : -1;
    out->shows = c >= 0 ? of_card[c] : -1;
    out->known = 1;
    SDL_free(a);
    return 1;
}

#ifdef _WIN32
static Uint32 id_after(const WCHAR *id, const WCHAR *key)
{
    const WCHAR *p = wcsstr(id, key);
    return p ? (Uint32)wcstoul(p + wcslen(key), NULL, 16) : 0;
}

/* Windows' own: each display device is an adapter's output, named with the adapter's PCI ids */
static int win_place(const gpu_info *list, int n, SDL_DisplayID d, gpu_place *out)
{
    WCHAR on[32] = L"";
    SDL_Rect r;
    if (d && SDL_GetDisplayBounds(d, &r)) {
        POINT mid = { r.x + r.w / 2, r.y + r.h / 2 };
        MONITORINFOEXW mi;
        SDL_zero(mi);
        mi.cbSize = sizeof mi;
        HMONITOR m = MonitorFromPoint(mid, MONITOR_DEFAULTTONULL);
        if (m && GetMonitorInfoW(m, (MONITORINFO *)&mi))
            wcsncpy(on, mi.szDevice, 31);
    }
    int any = 0;
    for (int g = 0; g < n; g++)
        out->screens[g] = 0;
    for (DWORD i = 0; i < 64; i++) {
        DISPLAY_DEVICEW dd;
        SDL_zero(dd);
        dd.cb = sizeof dd;
        if (!EnumDisplayDevicesW(NULL, i, &dd, 0))
            break;
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
            continue;
        Uint32 vendor = id_after(dd.DeviceID, L"VEN_"), device = id_after(dd.DeviceID, L"DEV_");
        for (int g = 0; g < n; g++)
            if (vendor && list[g].vendor == vendor && list[g].device == device) {
                out->screens[g]++;
                any = 1;
                if (on[0] && !wcscmp(on, dd.DeviceName))
                    out->shows = g;
            }
    }
    if (!any)
        for (int g = 0; g < n; g++)
            out->screens[g] = -1;
    out->known = any;
    return any;
}
#endif

void gpus_place(const gpu_info *list, int n, SDL_DisplayID d, gpu_place *out)
{
    SDL_zerop(out);
    out->shows = -1;
    for (int g = 0; g < GPUS_MAX; g++)
        out->external[g] = out->screens[g] = -1;
    if (n > GPUS_MAX)
        n = GPUS_MAX;
    if (!d)
        d = SDL_GetPrimaryDisplay();
#ifdef _WIN32
    if (settings_wine())
        drm_place(list, n, d, out, "Z:\\sys\\class\\drm");
    else
        win_place(list, n, d, out);
#else
    drm_place(list, n, d, out, "/sys/class/drm");
#endif
}

/* The card a DirectX 12 program gets (docs/design.md section 168): what SDL's Direct3D 12 renderer
 * asks DXGI for is asked here the same way: the first adapter by "high performance", or where
 * the system is too old for that question the first adapter listed. */
#ifdef _WIN32
#define COBJMACROS
#include <dxgi1_6.h>

/* the first adapter by "high performance", or by "minimum power" (lowpower): what SDL's renderer opens
 * with low power preferred or not */
static int dx_first(int lowpower, char *name, size_t n, Uint32 *vendor, Uint32 *device)
{
    IDXGIFactory1 *f1 = NULL;
    IDXGIFactory6 *f6 = NULL;
    IDXGIAdapter1 *a = NULL;
    int ok = 0;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f1)) || !f1)
        return 0;
    if (SUCCEEDED(IDXGIFactory1_QueryInterface(f1, &IID_IDXGIFactory6, (void **)&f6)) && f6) {
        if (FAILED(IDXGIFactory6_EnumAdapterByGpuPreference(f6, 0, lowpower ? DXGI_GPU_PREFERENCE_MINIMUM_POWER
                                                                             : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                            &IID_IDXGIAdapter1, (void **)&a)))
            a = NULL;
        IDXGIFactory6_Release(f6);
    } else if (FAILED(IDXGIFactory1_EnumAdapters1(f1, 0, &a)))
        a = NULL;
    if (a) {
        DXGI_ADAPTER_DESC1 desc;
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(a, &desc))) {
            char *u = SDL_iconv_string("UTF-8", "UTF-16LE", (const char *)desc.Description,
                                       (SDL_wcslen(desc.Description) + 1) * sizeof(WCHAR));
            SDL_strlcpy(name, u ? u : "", n);
            SDL_free(u);
            *vendor = desc.VendorId;
            *device = desc.DeviceId;
            ok = 1;
        }
        IDXGIAdapter1_Release(a);
    }
    IDXGIFactory1_Release(f1);
    return ok;
}

int gpus_directx(char *name, size_t n, Uint32 *vendor, Uint32 *device)
{
    return dx_first(0, name, n, vendor, device);
}

/* Section 180. DXVK_FILTER_DEVICE_NAME is DXVK's own setting, read from the environment when a DXGI
 * factory is made: only the cards whose Vulkan name holds that text are listed. */
static int dx_filtered;

void gpus_directx_filter_off(void)
{
    if (dx_filtered)
        SetEnvironmentVariableA("DXVK_FILTER_DEVICE_NAME", NULL);
    dx_filtered = 0;
}

int gpus_directx_for(const gpu_info *g, int keep, char *name, size_t n)
{
    Uint32 v = 0, d = 0;
    char got[GPU_NAME_MAX];
    if (!g)
        return GPUS_DX_SYSTEM;
    for (int low = 0; low < 2; low++)
        if (dx_first(low, got, sizeof got, &v, &d) && v == g->vendor && d == g->device) {
            SDL_strlcpy(name, got, n);
            return low ? GPUS_DX_LOW : GPUS_DX_HIGH;
        }
    /* under Wine or Proton with somebody's filter in place already, that one stands */
    if (settings_wine() && !GetEnvironmentVariableA("DXVK_FILTER_DEVICE_NAME", got, sizeof got) &&
        GetLastError() == ERROR_ENVVAR_NOT_FOUND) {
        SetEnvironmentVariableA("DXVK_FILTER_DEVICE_NAME", g->name);
        dx_filtered = 1;
        int ok = dx_first(0, got, sizeof got, &v, &d) && v == g->vendor && d == g->device;
        if (ok)
            SDL_strlcpy(name, got, n);
        if (!ok || !keep)
            gpus_directx_filter_off();
        if (ok)
            return GPUS_DX_FILTER;
    }
    if (!dx_first(0, name, n, &v, &d) && n)
        name[0] = 0;
    return GPUS_DX_SYSTEM;
}

int gpus_census(void)
{
    IDXGIFactory1 *f1 = NULL;
    IDXGIAdapter1 *a = NULL;
    int n = 0;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f1)) || !f1)
        return -1;
    while (IDXGIFactory1_EnumAdapters1(f1, (UINT)n, &a) == S_OK && a) {
        IDXGIAdapter1_Release(a);
        a = NULL;
        n++;
    }
    IDXGIFactory1_Release(f1);
    return n;
}
#else
int gpus_directx(char *name, size_t n, Uint32 *vendor, Uint32 *device)
{
    (void)name; (void)n; (void)vendor; (void)device;
    return 0;
}

void gpus_directx_filter_off(void)
{
}

/* a Linux program has no DirectX to ask: the game it starts under Proton asks for itself */
int gpus_directx_for(const gpu_info *g, int keep, char *name, size_t n)
{
    (void)keep;
    if (!g)
        return GPUS_DX_SYSTEM;
    SDL_strlcpy(name, g->name, n);
    return GPUS_DX_LATER;
}

int gpus_census(void)
{
    /* card0, card1, ...: a card each; card0-eDP-1 and the like are their outputs */
    int count = 0, n = 0;
    char **names = SDL_GlobDirectory("/sys/class/drm", "card*", 0, &count);
    if (!names)
        return -1;
    for (int i = 0; i < count; i++)
        if (!SDL_strchr(names[i], '-'))
            n++;
    SDL_free(names);
    return n;
}
#endif
