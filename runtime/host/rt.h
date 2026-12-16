/* Ray traced light (docs/design.md section 74). The GPU renderer draws the game's picture as
 * ever; with ray tracing on, a second device of the same GPU traces the frame's scene (handed
 * over by runtime/machine/view.c, view_host_rt) and gives back two pictures the renderer puts
 * into its own after the solid lists: the light's ratio and the glass's reflections.
 *
 * rt_scene.c packs a frame's scene as the tracing shader reads it, whatever the API; a backend
 * (rt_vk.c: Vulkan; rt_dx12.c: DirectX 12) owns the acceleration structures and the shader. */
#ifndef VF4FT_RT_H
#define VF4FT_RT_H

#include <SDL3/SDL.h>

struct view_gpu_frame;
struct view_rt_tri;
struct vkshare_dev;

/* a triangle as the shader has it (its Tri): corners and normals in the game's view space */
typedef struct rt_tri {
    float p0[4], p1[4], p2[4], n0[4], n1[4], n2[4];
    float uv01[4], uv2[2];
    Uint32 strip;               /* its view_rt_strip */
    Uint32 flags;               /* RT_TRI_* */
    Uint32 col[4];              /* its corners' own colors (0: the material's) */
} rt_tri;
#define RT_TRI_BLEND 3u         /* 0 opaque, 1 by its alpha (the translucent list), 2 punch-through */
#define RT_TRI_BAKED 4u         /* colors of its own, or a material that takes no lights */
#define RT_TRI_FIGHTER 8u       /* lit, and not marked to take the game's shadows */
#define RT_TRI_ONE_SIDED 16u
#define RT_TRI_BACK 32u         /* one-sided: its front is the other way */
#define RT_TRI_MIRROR 64u       /* water: the game gives it its reflection picture; the rays mirror the scene there */

/* the shader's constants (its P) */
typedef struct rt_consts {
    float proj[4];              /* sx, cx, sy, cy */
    float misc[4];              /* near z, picture pixels a game pixel, alpha reference, the game's shadow scale (of 1) */
    float shadow_dir[4];        /* the way the game's shadow light travels; w 1: known */
    Sint32 size[4];             /* picture w, h; ambient rays; shadow rays a light */
    Sint32 base[4];             /* the first triangle of each group */
    float dist[4];              /* ambient rays' reach, shadow rays' reach, the sun's radius, a bulb's radius */
    float tune[4];              /* eps, baked surfaces' share of the occlusion, the most a pixel is brightened, the glass's gain */
    Sint32 opt[4];              /* reflection rays, bounce on, point lights' shadows on, seed */
    float tune2[4];             /* the glass's roughness */
    Sint32 counts[4];           /* texels; the filter's neighborhood, in traced pixels each way */
    float mirror[4];            /* the water's plane: its normal towards the eye (view space); w: 0 no water, 1 the
                                 * mirror in the place of the game's picture, 2 over it by the angle's share */
    float mirror_bg[4];         /* what a mirror's ray that leaves the scene shows (0..1); w: the plane's place (normal . point) */
    float mirror_fog[4];        /* x: where the fog of the water's picture begins in the lights' floats (0: none) */
} rt_consts;

/* The triangles in four groups, each an acceleration structure of its own: 0 the fighters' solid
 * ones, 1 the fighters' by-alpha ones, 2 the stage's solid ones, 3 the stage's by-alpha ones. A
 * group's instance carries its number, and mask 1 (fighters) or 2 (stage). */
typedef struct rt_scene {
    Uint32 ntri, count[4], base[4];
    rt_consts consts;
} rt_scene;

/* how much of a frame is traced (the Ray tracing quality setting, section 76; the levels are
 * gpu_render.c's) */
typedef struct rt_quality {
    int ambient, shadow, reflection;    /* rays a traced pixel: for the light around, towards each light, in a mirror */
    int bounce;                 /* an ambient ray brings the light of what it meets (1), or only its shade (0) */
    int div;                    /* the traced picture is the renderer's over this each way (1: every pixel) */
    int smooth;                 /* the filter takes the traced pixels this far around each way (1 to 3) */
} rt_quality;

/* first: the frame's triangles sorted into the groups (s->ntri, count, base); the triangles
 * rt_scene_fill will write are counted here, so the caller can make room */
void rt_scene_count(const struct view_gpu_frame *f, rt_scene *s);
/* then: the triangles (s->ntri of them) and their corners (9 floats each) in group order, and the
 * constants for a picture w x h pixels (texels: the arena's size). more, nmore: corners (3 floats
 * each, as the eye sees them) of fighters' triangles that are not among the frame's (kept meshes',
 * section 116): they count for the fighters' box as the frame's own do (NULL, 0: none) */
void rt_scene_fill(const struct view_gpu_frame *f, rt_scene *s, rt_tri *tris, float *pos, int w, int h, Uint32 texels,
                   const rt_quality *q, const float *more, Uint32 nmore);
/* what a triangle of the frame's strip record strip is to the rays, by the record and its state:
 * its group (0 to 3), with its RT_TRI_* in *flags; -1: nothing (a blend that only adds light).
 * cols: one of its corners has a color of its own */
int rt_scene_class(const struct view_gpu_frame *f, Uint32 strip, int cols, Uint32 *flags);

/* Meshes kept on the card (docs/design.md section 116). A strip record whose vertices are, byte for
 * byte, what a record of a frame shortly before had is kept from then on: its triangles as the
 * model has them go to the card once, into pools. A frame then needs of it only the matrices its
 * corners and normals go through, its strip record and what it is to the rays; the four groups'
 * structures are built each frame as ever, on the card, a kept record's part from the pools through
 * its matrix. Every other record's triangles go the old way (turned to the eye by the processor,
 * and sent). rt_keep.c plans a frame so, whatever the graphics API; a backend that has keeps not
 * 0 carries the plan out. */
#define RT_KEEP_TRIS (1u << 18)         /* the pools' room, in triangles (a triangle's number in a record has 18 bits) */
#define RT_KEEP_RECS 4000u              /* kept records a frame at most (the rest of its records go the old way) */
/* One part of a group's structure as the shader has it (its Inst): 112 bytes. A group's parts are its
 * triangles of the old way (if it has any), then its kept records, each with a number of its own */
typedef struct rt_inst {
    float m[3][4];              /* kept: a corner as the model has it to the game's view space (rows); the
                                 * structure's build takes its corners through the same */
    float n[3][4];              /* kept: the same for a normal (rows; the fourth 0) */
    Uint32 base;                /* its first triangle: among the frame's records (kind 0), in the pools (kind 1) */
    Uint32 job, flags;          /* kept: its strip record, and its triangles' RT_TRI_* */
    Uint32 kind;                /* 0: a group's triangles of the old way; 1: a kept record */
} rt_inst;
/* a kept record's triangle as the shader has it (its MTri), beside its nine floats of corners: 52 bytes */
typedef struct rt_mtri {
    Uint32 n[3];                /* each corner's normal as the game's bytes: x, y, z from the lowest byte */
    Uint32 col[3], ofs;         /* the corners' own colors (0: the material's), and the first corner's offset color */
    float uv[6];
} rt_mtri;
typedef struct rt_keep_use { Uint32 ntri; Uint8 group; } rt_keep_use;
typedef struct rt_plan {
    int flush;                          /* everything kept before this frame is gone: the pools begin anew */
    const struct view_rt_tri *flat;     /* the triangles of the records that are not kept, as the eye sees them */
    Uint32 nflat;
    const rt_inst *insts;               /* this frame's kept records, and for each how many triangles it has */
    const rt_keep_use *uses;            /* and its group (0 to 3) */
    Uint32 ninst;
    Uint32 new_first, new_ntri;         /* triangles kept from this frame on: in the pools from new_first, and
                                         * the card does not have them yet */
    const float *kpos;                  /* the pools: nine floats a triangle, and its rt_mtri */
    const rt_mtri *ktri;
    const float *pts;                   /* the kept fighters' corners as the eye sees them (rt_scene_fill's more) */
    Uint32 npts;
} rt_plan;
/* the wish: off as the program starts; the game turns it on (a test's switch leaves it off), and the
 * renderer turns it off when a frame with kept meshes fails. Any thread */
void rt_keep_set(int on);
int rt_keep_on(void);
/* for a test: the plan of that number (1: the first) fails, as a fault of the card's would */
void rt_keep_fail_at(unsigned plan);
/* a frame's plan (f carries the strip records, and no triangles): 0, or -1 without memory. What
 * *pl points at is good until the next call. The thread that traces */
int rt_keep_plan(const struct view_gpu_frame *f, rt_plan *pl);
/* the backend has lost its pools (it stopped): nothing is kept any more, and the next plan says flush */
void rt_keep_drop(void);
/* for the log: frames planned, and of all their triangles how many were kept records' (a share,
 * the frames' mean); records kept in all, and how often everything was dropped */
void rt_keep_stats(unsigned *frames, double *kept_share, unsigned *records, unsigned *drops);
/* traced water over the game's own picture of it (docs/design.md sections 81 and 90): the mirror
 * takes percent of the share the eye's angle gives it (100: all of it, the start's; 0: none: the
 * game's water as it is). Any thread; rt_scene_fill takes it up with the next frame */
void rt_scene_water_over(int percent);

typedef struct rt_backend {
    const char *name;
    /* not 0: its trace and trace_into take a frame with the strip records alone (rt_tris NULL) and keep
     * meshes on the card (rt_keep_plan); 0: they want the frame's triangles made (section 116) */
    int keeps;
    /* a device on the GPU of that name with ray queries; 0, or -1 with the reason as SDL's error */
    int (*start)(const char *gpu_name);
    void (*stop)(void);
    /* texels of the arena that changed (view.c's, as the GPU renderer uploads them) */
    void (*texels)(Uint32 at, Uint32 n, const Uint32 *data);
    /* traces the frame for a picture w x h; the results, w * h words each (rt_light.comp's two
     * outputs), stay good until the next call. reach, when not NULL: how far each pixel's eye
     * ray went as well (two floats a pixel: that, 0 when it met nothing, and where the pixel shows
     * the water's mirror how far the mirrored point lies along the same ray, else 0: docs/design.md
     * section 156), which the renderer needs to fill a traced picture smaller than its own in, and
     * for a picture between two frames. 0; 1 when the frame holds nothing for the rays
     * (no results: the frame is drawn without traced light and the tracer goes on; docs/design.md
     * section 108); -1 for a fault, with SDL's error */
    int (*trace)(const struct view_gpu_frame *f, int w, int h, const rt_quality *q, const Uint32 **light, const Uint32 **refl,
                 const float **reach);
    /* for the log: where a traced frame's time went, on average over the frames traced since the
     * program began (the first after each start left out), as words in buf; "" with none traced.
     * NULL in a backend that does not measure it. It may be called after stop (docs/design.md
     * section 113) */
    void (*times)(char *buf, size_t n);
    /* The renderer's own device in the place of one of the tracer's (docs/design.md sections 114 and 177;
     * NULL in a backend that cannot):
     * start_on starts the tracer on the device vkshare.h found behind SDL's, which
     * was made with ray queries on; stop leaves that device alone. 0, or -1 with SDL's error. All calls
     * are then the thread's that draws: the device's queue is SDL's. (The Direct3D 12 one is given
     * dxshare.h's device and queue in *on's two fields of those names, looks at nothing else of it,
     * and asks the device itself whether it traces.) */
    int (*start_on)(const struct vkshare_dev *on);
    /* trace, with the results written into three images of the renderer's (vkshare.h's textures, or
     * dxshare.h's: their resources; reach 0:
     * not wanted) instead of handed back: light's as rt_light.comp's first output's words (a picture of
     * 10 bits a color), refl's as its second's (8 bits), reach's as two floats a pixel. The call does not wait for
     * the graphics chip: the images hold the results for commands sent to the device's queue after it.
     * *chip_ms: how long the chip worked on the frame traced before this one, by its own clock, which is
     * not in this call's time (0: not known). After start_on only. Returns as trace does */
    int (*trace_into)(const struct view_gpu_frame *f, int w, int h, const rt_quality *q, Uint64 light, Uint64 refl, Uint64 reach,
                      double *chip_ms);
    /* after start_on: waits until the frame trace_into sent last has run on the graphics chip, which
     * reads what texels and the next trace overwrite. Both wait for it themselves; the renderer calls
     * this before it takes its lock, so that the wait is not under it */
    void (*settle)(void);
} rt_backend;

extern const rt_backend rt_vulkan;      /* rt_vk.c */
#ifdef _WIN32
extern const rt_backend rt_directx;     /* rt_dx12.c: DirectX 12, in the Windows game only (section 75) */
#endif

#endif
