/* The view: a picture of what the game sends to the graphics hardware,
 * drawn by the harness so that a person can watch a run. The game's state
 * does not depend on it; the one thing it writes into the machine is the
 * picture of a pass the game renders into a texture, in texture memory,
 * which the game never reads. See view.c. */
#ifndef VF4_VIEW_H
#define VF4_VIEW_H

#include "sh4.h"
#include <stdio.h>

extern int view_on;

/* the command line: 0 when the option is not the view's, 1 when it was
 * taken, 2 when it was taken with its value, -1 when the value is bad */
int view_option(const char *option, const char *value);
int view_init(void);
void view_close(void);
void view_stats(FILE *f);
/* the script's "picture FILE": the next frame the game renders goes there */
void view_picture(const char *path);

/* recomp: the game window (runtime/host) draws every frame and takes the
 * newest picture at each vertical blank: *w x VIEW_H, 3 bytes a pixel
 * (red, green, blue), or NULL before the game has rendered one. *w is
 * VIEW_W, or the wide screen's width */
#define VIEW_W 640
#define VIEW_H 480
#define VIEW_W_MAX 1280                 /* the widest wide screen */
void view_host_start(void);
const u8 *view_host_picture(int *w);
/* recomp: the wide screen: the pass to the screen is drawn `width` pixels
 * wide (even, VIEW_W to VIEW_W_MAX), the game's VIEW_W in its middle and
 * what the camera sees past its sides around it. VIEW_W: no wide screen.
 * Any thread; the next pass drawn takes it */
void view_host_wide(int width);
/* recomp: the game window's frame skip (docs/design.md section 71): the
 * screen is drawn for every nth frame the game renders (1: all of them; 2:
 * every second one). The others' lists are not taken, nor those of the
 * passes into textures the game makes for them (section 78). Any thread,
 * at any time. */
void view_host_every(int n);

/* recomp: rollback's re-run frames (docs/design.md section 56) were shown
 * the first time. VIEW_RERUN: a screen's lists are not taken and no screen
 * is drawn; set it as the machine goes back (the textures are looked at
 * again). VIEW_RERUN_LAST: the last re-run frame, whose lists the frame
 * after it shows: they are taken, still no screen drawn. VIEW_LIVE: as
 * ever. A pass into a texture goes as the screen it is made for (section
 * 78): taken when that one's lists are. */
enum { VIEW_LIVE, VIEW_RERUN_LAST, VIEW_RERUN };
void view_rerun(int mode);

/* recomp (M6): the GPU path. With view_host_gpu set, a pass to the screen
 * is not rasterized here: after transform, lighting and the translucent
 * sort, what the rasterizer would draw is handed to submit, on the
 * machine's thread, and the game goes on. The host draws it on the GPU with
 * the rasterizer's rules (runtime/host/gpu_render.c). Everything in the
 * frame is valid only during the call.
 *
 * A pass into a texture (docs/design.md section 78: a stage's reflection
 * in its water) is drawn here, into texture memory, unless
 * view_host_gpu_passes is on: then it is handed to submit as well, before
 * the pass to the screen that uses it, with `target` saying which of the
 * host's VIEW_GPU_TARGETS target pictures it is for. Nothing goes into
 * texture memory then, and a state whose texture is such a pass's says so
 * (its `target`): the host takes its texels from that picture. */
#define VIEW_GPU_TARGETS 4
typedef struct view_gpu_vertex {
    float x, y, z, u, v;                /* the target's pixels; z = 1/w, larger is nearer; texture coordinates */
    u32 col, ofs;                       /* base and offset colour, 0xAABBGGRR (bytes R, G, B, A in memory) */
    u32 state;                          /* which view_gpu_state */
    /* lighting on the GPU (view_host_gpu_lighting, docs/design.md section 67): lit not 0 says the
     * vertex was not lit here. Its colours are to be made from n, its normal, and l, the point it
     * is lit at (both in the game's view space), by the strip record lit - 1 and that record's
     * light set; col and ofs are 0.
     * A sprite's corner (docs/design.md section 104): lit is 0 and l[1] is 1. n[0], n[1], n[2] and
     * l[0] are then the texture coordinates the sprite's corners span (the lowest u and v, the
     * highest u and v): on a picture larger than the game's a filtered pixel's four texels are
     * held to those. Any other vertex with lit 0 has n and l 0 */
    float n[3], l[3];
    u32 lit;
} view_gpu_vertex;
/* a strip record, VIEW_GPU_LIT_FLOATS floats: the material's base color (r, g, b, a: 0..255), its
 * offset color (r, g, b: the highlight's) and the highlight's power (0: none), the light set's
 * number, 1 when the material takes no lights, 1 when its polygons have an offset color, one
 * spare. A light set, VIEW_GPU_LIGHTSET_FLOATS floats: the ambient color (r, g, b), 1 when light
 * over full goes into the offset color (docs/design.md sections 93 and 98), then 15 lights of 16
 * floats: colour (r, g, b), flags (1 on, 2 point, 4 linear fall);
 * direction (x, y, z), fall a; position (x, y, z), fall b; cone k, cone b, diffuse mode, routing */
#define VIEW_GPU_LIT_FLOATS 12
#define VIEW_GPU_LIGHTSET_FLOATS 244
typedef struct view_gpu_state {
    u32 pcw, isp, tsp, tcw;             /* the chip's control words */
    u32 tex_at, tex_w, tex_h, tex_levels;   /* the texture in the texel arena (tex_w 0: none) */
    s32 clip[4];                        /* x0, y0, x1, y1: the user clip, pixels, inclusive */
    /* section 78: target not 0: the texture is the host's target picture target - 1, not the arena's
     * (tex_w x tex_h its size, one level); texel (x, y) is the picture's pixel (x + target_ox, y), and
     * where u is clamped it may run target_ox texels past each side (the wide screen) */
    u32 target, target_ox;
    /* recomp (a texture changed for another, between two frames: docs/design.md section 153): fade not
     * 0: the texel is a mix of the texture's and of the texture the polygons had before, which is at
     * tex_was in the arena (the same size and levels): fade / 65535 of this one's. As the frame has
     * it, fade is the share at this frame; view_gpu_frame.fade_from has the share at the frame before */
    u32 tex_was, fade;
} view_gpu_state;
typedef struct view_gpu_draw {
    u32 first, count;                   /* vertices: count / 3 triangles */
    u32 list;                           /* 0 opaque, 1 punch-through, 2 translucent */
    u32 depth;                          /* the depth compare: bit 0 less, 1 equal, 2 greater (new against stored) */
    u32 zwrite, src, dst;               /* the blend factors (translucent): the chip's 0..7 */
    u32 shadow;                         /* the polygons take shadows (opaque, punch-through) */
    u32 solid;                          /* a model's strips, the 3D scene (opaque, punch-through); 0: what the game
                                         * sends straight to the chips, its 2D layer (docs/design.md section 73) */
    u32 strip;                          /* recomp (section 118): a model's strips, in any of the three lists (the
                                         * translucent one too): the 3D scene; 0: the 2D layer */
} view_gpu_draw;
typedef struct view_gpu_volume {
    u32 first, count;                   /* in vol_xyz: triangles' corners, 3 floats each */
    int kind;                           /* 1 inside is shadow; 2 inside is not */
    float x0, y0, x1, y1;               /* the pixels it can touch, inclusive */
} view_gpu_volume;
/* recomp (docs/design.md section 151): a triangle of the 2D layer (one sent to the chips already
 * transformed) that was found in the frame before and stood or looked otherwise there: at is its
 * first vertex in v, the rest its three vertices then (the target's pixels, z, texture coordinates,
 * base and offset color as view_gpu_vertex has them) */
typedef struct view_gpu_flat {
    u32 at;
    float x[3], y[3], z[3], u[3], v[3];
    u32 col[3], ofs[3];
} view_gpu_flat;
typedef struct view_gpu_range {
    u32 at, n;                          /* texels of the arena to upload */
} view_gpu_range;
/* recomp (ray tracing, docs/design.md section 74): with view_host_rt on, a frame also carries the
 * scene as the models' strips made it: every triangle, before the near plane, the culling and the
 * screen's edges took any away, with what the lights need. A position is in the vertex matrix's
 * space (the eye at the origin; the game's view space has x and z turned round against it), a
 * normal in the game's view space, as the lights are. */
typedef struct view_rt_vertex {
    float p[3], n[3], uv[2];
    u32 col, ofs;                       /* colours of its own, 0xAARRGGBB (col 0: none, the material's) */
} view_rt_vertex;
typedef struct view_rt_tri {
    u32 strip;                          /* which view_rt_strip */
    view_rt_vertex v[3];
} view_rt_tri;
#define VIEW_RT_UNLIT 0x001u            /* the material takes no lights */
#define VIEW_RT_ENV 0x002u              /* its texture coordinates come from the normals */
#define VIEW_RT_BUMPED 0x008u
#define VIEW_RT_LIST(flags) ((flags) >> 4 & 3u)     /* 0 opaque, 1 punch-through, 2 translucent */
#define VIEW_RT_OFFSET 0x080u           /* its polygons take the offset (specular) colour */
#define VIEW_RT_ONE_SIDED 0x100u        /* only the triangles that turn one way on the screen are drawn */
#define VIEW_RT_BACK 0x800u             /* one-sided: the way that is kept is the other one */
typedef struct view_rt_strip {
    float base[4], spec[4];             /* the material: base colour (r, g, b, a: 0..255), specular colour and power */
    u32 lights, state;                  /* its light set and its view_gpu_state */
    u32 flags, pad;                     /* VIEW_RT_* */
} view_rt_strip;
/* recomp (docs/design.md section 116): the scene is handed over as the game sent it, not as
 * triangles turned to the eye: a strip record's vertices, as the game's bytes, and the matrices
 * they go through. The triangles are made from them where they are wanted (view_rt_job_tris). */
typedef struct view_rt_job {
    u32 voff, count;                    /* its vertices: where in the frame's rt_verts, and how many */
    u16 size, format;                   /* a vertex's bytes, and the strips' format word */
    u32 xf;                             /* which view_rt_xf */
    u64 name;                           /* a fingerprint of its vertices' bytes, their count and the format:
                                         * two records with the same one have the same triangles in the
                                         * model's own space (the same number 1 time in 2^64 otherwise) */
} view_rt_job;
typedef struct view_rt_xf {
    float m[12], n[9];                  /* the vertex matrix (by columns of the game's matrix) and the normal matrix */
} view_rt_xf;
typedef struct view_gpu_frame {
    unsigned frame;                     /* the vertical blank */
    int w, h;                           /* the target, pixels */
    /* section 78: 0: the pass to the screen. 1 + n: a pass into a texture, for the host's target
     * picture n, w x h pixels: the texture's own width in its middle and target_ox columns drawn
     * beyond each side (the wide screen). It comes before the pass to the screen that uses it. */
    int target, target_ox;
    float zmax;                         /* the largest z of anything drawn */
    /* the 3D scene's projection, its first strip's (section 73): a point (X, Y, Z) before the eye is
     * at x = proj[1] + proj[0] X / Z, y = proj[3] + proj[2] Y / Z, and its z is 1 / Z. proj[0] 0: no strip */
    float proj[4];
    u32 alpha_ref;
    int fog_on;
    float fog_density;
    u32 fog_tab[129], fog_col, fog_col_vert;
    int shadow_scale;                   /* 256: no shadows */
    /* the background plane: colour = c0 + ga (x - x0) + gb (y - y0), then fog_amount (0..256) of the fog colour */
    float bg_c0[3], bg_ga[3], bg_gb[3], bg_x0, bg_y0;
    int bg_fog;
    const view_gpu_vertex *v;
    u32 nv;
    const view_gpu_state *st;
    u32 nst;
    const view_gpu_draw *draws;
    u32 ndraws;
    const float *vol_xyz;
    u32 nvol_xyz;                       /* corners */
    const view_gpu_volume *vols;
    u32 nvols;
    u32 translucent_volumes;            /* volumes of the translucent list, not drawn by the GPU path */
    const float *lit;                   /* the strip records and the light sets (lighting on the GPU) */
    u32 nlit;                           /* floats */
    const float *lights;
    u32 nlights;                        /* floats */
    /* ray tracing (section 74): the scene's strips, and the near plane's distance; with them the
     * light sets above are there whatever lights the vertices. recomp (section 116): each strip
     * record's vertices and matrices (rt_jobs: nrt_strips of them, a strip record's own; rt_verts:
     * the vertices' bytes as the game sent them). With view_host_rt(1) the triangles made of them
     * are there too (rt_tris); with view_host_rt(2) rt_tris is NULL and nrt_tris 0, and whoever
     * wants triangles makes them (view_rt_job_tris) and may put them here in a copy of the frame */
    const view_rt_tri *rt_tris;
    u32 nrt_tris;
    const view_rt_strip *rt_strips;
    u32 nrt_strips;
    const view_rt_job *rt_jobs;
    const u8 *rt_verts;
    u32 nrt_verts;                      /* bytes */
    const view_rt_xf *rt_xf;
    u32 nrt_xf;
    float rt_near;
    /* recomp (traced water): rt_mirror not 0: the frame has states with a target, the water. 1: no
     * pass was drawn for them; the ray tracing mirrors the scene there in the pass's place
     * (view_host_rt_mirror). 2: the pass was handed to the host as ever. rt_mirror_bg: what that
     * pass had behind everything (0..1, its background plane with its fog), for a mirror's ray
     * that leaves the scene */
    int rt_mirror;
    float rt_mirror_bg[3];
    /* the water's plane by its strips' own matrix (section 159), in the vertices' space: the way up (a
     * unit vector) and, [3], up . a point of it; rt_mirror_plane_ok 0: none known */
    float rt_mirror_plane[4];
    int rt_mirror_plane_ok;
    /* not 0: where in lights (a float's index) that pass's fog begins: the 129 steps of its table
     * (0..255), its color (r, g, b: 0..255), its density, and 1 when the fog is on */
    u32 rt_fog_at;
#define VIEW_RT_FOG_FLOATS 134
    /* recomp (motion vectors, docs/design.md section 117): with view_host_motion on, where each of v's
     * vertices was in the frame before: mv has three floats a vertex, (x w, y w, w) with x and y that
     * frame's pixels of this target and w that frame's depth before the eye (its Z). They are whole
     * numbers' worth of a place in the model, so they go across a triangle as its texture coordinates
     * do, and x w / w, y w / w is where a point of it was. A vertex with nothing known of the frame
     * before (a polygon of the 2D layer, a strip record that was not in that frame) has its own place
     * of this frame. mv_from: the vertical blank of the frame they point back to (0: there was none
     * and every vertex has its own place); mv_jobs: the strip records, mv_found: those of them that
     * were found in that frame */
    const float *mv;
    u32 nmv;                            /* vertices: nv, or 0 */
    /* recomp (the water's mirror between two frames, docs/design.md section 156; a camera's cut, section
     * 157): with mv given, how the stage stood before the eye in the frame before: a point at P of this
     * frame (in the vertex matrix's space, where a pixel is cx + sx X / Z) was at
     * (P.x m[0] + P.y m[3] + P.z m[6] + m[9], ..m[1] m[4] m[7] m[10], ..m[2] m[5] m[8] m[11]) then: a strip
     * record's matrix of then times the inverse of its matrix of now, of the records that stand still in
     * the stage (the move most vertices' records agree on). This is the camera's move, and what the water
     * mirrors moves by it too. cam_was_ok 0: not known (no record was in the frame before with the same
     * projection, or too few records share a move for it to be a stage's) */
    float cam_was[12];
    int cam_was_ok;
    /* recomp (the picture between two frames, docs/design.md section 144): with view_host_tween on
     * (and mv given), a triangle of v that the board draws only when it turns one way on the screen is
     * here when it turned that way in this frame or in the one before, and face says which way: the
     * sign of (x1 - x0)(y2 - y0) - (x2 - x0)(y1 - y0) of its three vertices when it is to be drawn.
     * The host is to leave it out by the places it draws it at (this frame's: the board's own choice).
     * 0: drawn whichever way it turns. One for every three vertices */
    const signed char *face;
    u32 nface;                          /* nv / 3, or 0 */
    /* recomp (a texture that scrolls, between two frames: docs/design.md section 153): with
     * view_host_tween on (and mv given), what the game has added to the texture coordinates of each of
     * v's triangles since the frame before: two floats (u, v) for every three vertices, in v's own
     * coordinates. A picture a part t of the way from that frame to this one takes (1 - t) of it off
     * each of the triangle's vertices. NULL when nothing of the scene has scrolled */
    const float *scroll;
    u32 nscroll;                        /* nv / 3, or 0 */
    /* recomp (section 153): for each state, the share of its texture at the frame before, where its
     * fade is not 0 (0..1; view_gpu_state.fade has the share at this frame). A picture a part t of the
     * way from that frame to this one has the share that far between. NULL when no state has a fade */
    const float *fade_from;
    u32 nfade_from;                     /* nst, or 0 */
    /* recomp (the picture between two frames, lit: docs/design.md section 146): with view_host_tween on
     * and the lights the host's (view_host_gpu_lighting), what lit the frame before, so that the host can
     * light a picture between the two as the scene stood then.
     * mn: each of v's vertices' normal in that frame (three floats, length 1, the game's view space);
     * 0, 0, 0: not known (the vertex is not lit by the host, or its strip record was not in that frame).
     * lit_was: for each strip record of lit, VIEW_GPU_WAS_FLOATS floats: 1 when the record was found in
     * that frame and the host lights it; that frame's projection for it (sx, cx, sy, cy: a pixel is
     * cx + sx X / Z, cy + sy Y / Z, so with mv the point it was lit at is X = (mv[0] - cx mv[2]) / sx,
     * Y = (mv[1] - cy mv[2]) / sy, Z = mv[2]); its light set's number in lights_was; 1 when its texture
     * coordinates come from the normal, and what was added to them then (u, v: a coordinate was
     * (n + 1) / 2 plus that); three spare.
     * lights_was: that frame's light sets, as lights has this frame's */
    const float *mn;
    u32 nmn;                            /* vertices: nv, or 0 */
    const float *lit_was;
    u32 nlit_was;                       /* floats */
    const float *lights_was;
    u32 nlights_was;                    /* floats */
#define VIEW_GPU_WAS_FLOATS 12
    unsigned mv_from;
    u32 mv_jobs, mv_found;
    /* recomp (the shadows and the 2D layer between two frames, docs/design.md section 151): with
     * view_host_tween on (and mv given).
     * vol_mv: where each corner of vol_xyz was in the frame before, as mv has a vertex: (x w, y w, w).
     * A volume is given them whole or not at all: one made of models' strips that were all found in
     * that frame, with every corner before the near plane then; any other volume's corners have their
     * own places of this frame. A volume that is given them has x0..y1 wide enough for both frames
     * (a corner between the two is on the line between its two places). vol_found: those volumes.
     * flat: the 2D layer's triangles that were found in the frame before and differ from what they
     * were there; flat_seen: the 2D layer's triangles, flat_found: those found in that frame (the
     * ones that did not change too) */
    const float *vol_mv;
    u32 nvol_mv;                        /* corners: nvol_xyz, or 0 */
    u32 vol_found;
    const view_gpu_flat *flat;
    u32 nflat;
    u32 flat_seen, flat_found;
    /* recomp (section 118): the host's own, 0 as the frame comes: how far the host shifts the 3D
     * scene on the target for this frame, in the target's pixels (a temporal upscaler's jitter).
     * Whoever goes from a pixel back to a place before the eye by proj adds it to proj[1] and
     * proj[3]; v's own pixels, and the volumes', are without it */
    float jitter[2];
    /* the texel arena (0xAARRGGBB): the ranges that changed since the last frame; reset: drop everything */
    const u32 *arena;
    u32 arena_texels;
    const view_gpu_range *dirty;
    u32 ndirty;
    int arena_reset;
} view_gpu_frame;
#define VIEW_GPU_ARENA (16u << 20)      /* texels */
void view_program_changed(void);   /* recomp (test mode): look the program's tables up again */
void view_host_gpu(void (*submit)(const view_gpu_frame *f));
/* recomp (section 78): the passes into textures go to submit too (on), or are drawn here into
 * texture memory as ever (off, the default). Any thread; the next pass takes it */
void view_host_gpu_passes(int on);
/* recomp (section 67): the GPU path's lights are worked out by the host's vertex shader (on) or
 * here as ever (off, the default). Any thread; the next pass to the screen takes it */
void view_host_gpu_lighting(int on);
/* recomp (section 74): the GPU path's frames carry the scene for ray tracing (on) or not (off, the
 * default). recomp (section 116): on 1: the strip records and the triangles made of them here, for
 * a host that traces the triangles as they come; 2: the strip records alone, for one that keeps
 * meshes and makes what triangles it needs itself. Any thread; the next pass to the screen takes it */
void view_host_rt(int on);
/* recomp (section 116): the triangles of strip record job of a frame f that carries the scene, in the
 * strip's own order (a strip's triangles turn alternately, and the odd ones are handed over turned
 * back, so that one strip turns one way), each with job as its strip. model 0: through the job's
 * matrices, as the eye sees them (corners in view space, normals of length 1 in the game's view
 * space). model 1: as the model has them: the corners as the game's bytes give them, a normal's
 * three numbers as the game's bytes give them (-128..127 each, not of length 1). Writes at most
 * the job's count of them to out, and returns how many. Any thread: it reads f alone */
u32 view_rt_job_tris(const view_gpu_frame *f, u32 job, int model, view_rt_tri *out);
/* recomp (section 117): the GPU path's frames to the screen say where each vertex was in the frame
 * before (on), or do not (off, the default). Any thread; the next pass to the screen takes it */
void view_host_motion(int on);
/* recomp (section 144): view_gpu_frame.face is given (on) or not (off, the default); it needs
 * view_host_motion on. Any thread; the next pass to the screen takes it */
void view_host_tween(int on);
/* recomp (docs/design.md section 166): the translucent list blended in each pixel's own order from
 * the back (1, as the chip does, the default) or in the triangles' order (0, as before) */
void view_pixel_sort(int on);
/* recomp (traced water): while it is on and view_host_gpu_passes is off, a pass into a texture of
 * the kind the host could draw is neither drawn here nor handed on: the states that use its
 * picture are marked as with a pass the host draws (their target), and the frame says so
 * (rt_mirror). For a host whose ray tracing mirrors the scene on those polygons. Any thread; the
 * next pass takes it */
void view_host_rt_mirror(int on);

/* recomp: --light-census (docs/design.md section 92): from now on (on 1) the light commands
 * the game sends are counted by kind. view_light_census_line writes the i-th kind and its
 * count into buf (n bytes) and returns 1; 0 when there is no i-th */
void view_light_census(int on);
int view_light_census_line(int i, char *buf, int n);
/* recomp: --state-census (docs/design.md section 99): from now on (on 1) the values of the fields of
 * every polygon's control words are counted by list, for models' strips and for polygons sent
 * already transformed. view_state_census_line writes the i-th count as "models|polygons | list |
 * field | value (hex) | count" into buf (n bytes) and returns 1; 0 when there is no i-th */
void view_state_census(int on);
int view_state_census_line(int i, char *buf, int n);

/* called from hw_gfx.c, only while view_on is set */
void view_list_segment(sh4 *c, u32 addr, u32 len);       /* a display list segment the ELAN is told to run */
void view_reg_write(sh4 *c, int chip, u32 off, u32 v);   /* a write to a rendering chip's core register */
void view_frame(sh4 *c);                                 /* once per vertical blank */
/* a rendering chip's core register as it stands (hw_gfx.c) */
u32 view_core_reg(int chip, u32 off);

#endif
