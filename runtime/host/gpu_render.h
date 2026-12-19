/* The GPU renderer (M6, docs/design.md section 6): draws the scenes that
 * runtime/machine/view.c hands over (view.h, view_gpu_frame) with SDL_GPU,
 * at a multiple of the game's 640 x 480, by the software rasterizer's
 * rules. The shaders are SPIR-V (runtime/host/shaders, gpu_shaders.h), so
 * the device must be Vulkan's: natively, or through Proton's winevulkan. */
#ifndef VF4FT_GPU_RENDER_H
#define VF4FT_GPU_RENDER_H

#include <SDL3/SDL.h>

#include "rt.h"

struct view_gpu_frame;

/* after the device is made; scale 1..4. 0, or -1 with a message in the SDL error */
int gpu_render_init(SDL_GPUDevice *dev, int scale);

/* view.c's hook (view_host_gpu), on the machine's thread: the frame is
 * copied, the textures that changed are kept for the next upload */
void gpu_render_submit(const struct view_gpu_frame *f);

/* the same, with when the frame is to be shown by the game's clock (ns;
 * vsync.h's vsync_pick). Two frames can wait to be drawn; a third puts the
 * oldest out */
void gpu_render_submit_at(const struct view_gpu_frame *f, Uint64 pts);

/* any thread: the frames waiting, oldest first: their vertical blanks and
 * times. Returns how many (0 to 2) */
int gpu_render_waiting(unsigned frame[2], Uint64 pts[2]);

/* on the window's thread, before the swapchain is drawn: draws the newest
 * frame waiting whose vertical blank is no more than upto (0: none, this
 * present shows the picture before again; ~0u: the newest), passing over
 * the ones before it. Returns the picture (NULL before the first) with its
 * size in pixels and the game's vertical blank. */
SDL_GPUTexture *gpu_render_frame(SDL_GPUCommandBuffer *cmd, Uint32 *w, Uint32 *h, unsigned *frame, unsigned upto);

/* on the window's thread, at any time (before gpu_render_init too; it stays
 * over a start again): ambient occlusion out of the depth buffer (SSAO,
 * docs/design.md section 73) is multiplied into the 3D scene's solid
 * surfaces; the game's 2D layer and what is translucent are as before. Off
 * (the default), a frame is drawn as ever. A device that cannot draws as
 * with it off. */
void gpu_render_occlusion(int on);
/* Section 190, before gpu_render_init: that call is the driver test. Every shader and graphics pipeline is
 * handed to the driver, a fault inside it caught and told (crashlog_try), the list written to the log, and
 * then done() is called, which must end the program. */
void gpu_render_driver_test(void (*done)(void));
/* Section 132, any thread: flat water. On: a stage's reflection pass is not drawn (nor worked out by the
 * machine's view), and its water is one plain color. With ray tracing the water is a mirror all the same */
void gpu_render_flat_water(int on);

/* on the window's thread, at any time (before gpu_render_init too; it stays over a start again):
 * motion vectors (docs/design.md section 117). 1: each frame's solid 3D scene is drawn once more
 * into a target of floats, each pixel with how far its point of the model has come since the frame
 * before (where it was, less where it is, in the game's pixels): what a temporal upscaler asks for.
 * 2, for a test: that, as a picture (red and green: 128 and 8 steps a pixel of motion; blue: full
 * where a vector was written), handed on by gpu_render_frame in the frame's place. 0 (the default):
 * none, and a frame costs what it did. A device that cannot draws as with 0.
 * gpu_render_motion_stats: the frames that had vectors; over them, the strip records and those found
 * in the frame before; and the frames that had no frame before. */
void gpu_render_motion(int mode);
/* a test's (section 144): every picture's 3D scene drawn where it stood between the frame before (t 0)
 * and this frame (t 1, the default); it needs the vectors (gpu_render_motion). The stats: frames drawn
 * so, frames left alone as cuts, the 3D vertices and those of them that were moved */
void gpu_render_tween(float t);
void gpu_render_tween_stats(unsigned *frames, unsigned *cuts, Uint64 *verts, Uint64 *moved);
/* a test's (section 145), for a screen at twice the game's rate: a frame handed to gpu_render_frame is
 * drawn halfway from the frame before (gpu_render_tween's 0.5), and the next call draws it as it is
 * whatever waits. A cut, and a frame with no 3D scene, is drawn once as it is. It needs the vectors.
 * gpu_render_tween_last: what the last call of gpu_render_frame drew: 0 nothing, 1 a frame halfway,
 * 2 that frame as it is, 3 a frame once. The stats: how many of each of 1, 2 and 3 */
void gpu_render_tween_pace(int on);
/* Section 149: how much of a frame of the game one refresh of the screen is (1/2 as it starts: 120 Hz).
 * With the pace on, each picture has the scene that much further on than the one before: the frame in
 * hand between its two places, as it is, or the next frame. gpu_render_tween_last's 1 is then a frame
 * drawn short of its place, 2 that frame as it is, 3 a frame drawn once as it is */
void gpu_render_tween_step(float step);
/* HDR (section 182): the finished 8-bit picture src (w x h) into the HDR swapchain texture target of format
 * fmt, full white at white nits; pq: HDR10, else scRGB; peak: the most a float picture's light over white comes
 * to, in whites. 0: not drawn */
/* Section 186 (HDR boost): full white's light in whites for the game's 2D layer, the stage, the fighters and
 * the menu (1 or less: as it is); and each picture, whether the menu is shown and the box it leaves bare for
 * the game's picture (the window's pixels; x1 <= x0: none). Any thread's last word counts */
void gpu_render_boost(float hud, float stage, float fighters, float menu);
void gpu_render_boost_menu(int shown, int x0, int y0, int x1, int y1);
int gpu_render_hdr(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *src, SDL_GPUTexture *target, SDL_GPUTextureFormat fmt,
                   Uint32 w, Uint32 h, float white, int pq, float peak);
/* Section 184: before gpu_render_init: the scene's pictures as 16-bit floats, with what the game adds over full
 * white kept (the picture gpu_render_frame hands on is one too). _now: the renderer was made so */
void gpu_render_bright(int on);
int gpu_render_bright_now(void);
/* section 150: the next call of gpu_render_frame has a picture a step on to draw: the frame in hand short of
 * its place or as it is, or a frame that waits (0: the step goes past the frame in hand and none waits yet) */
int gpu_render_tween_ready(void);
float gpu_render_tween_at(void);        /* where the last call of gpu_render_frame drew the scene (1: as it is) */
/* Section 146: a picture between two frames is lit as the scene stood between them (on, as it starts) or
 * by this frame's normals and lights alone (off: section 144's picture, to compare). The frames whose
 * lights were put between, the light sets made for them, the vertices */
void gpu_render_tween_light(int on);
void gpu_render_tween_light_stats(Uint64 *frames, Uint64 *sets, Uint64 *verts);
int gpu_render_tween_last(void);
void gpu_render_tween_pace_stats(unsigned *half, unsigned *full, unsigned *whole, unsigned *mv);
/* Section 151: the shadows (the volumes) and the 2D layer are put between the two frames as the 3D scene is
 * (both on from the start; off: they move with the game's frames, as before, to compare). The pictures drawn
 * between two frames that had volumes, their volumes and those of them moved; the pictures that had a 2D
 * layer with something to move, their 2D triangles, those found in the frame before, those moved */
void gpu_render_tween_parts(int shadows, int layer);
void gpu_render_tween_parts_stats(Uint64 *vol_pics, Uint64 *vols, Uint64 *vols_found, Uint64 *flat_pics, Uint64 *seen,
                                  Uint64 *found, Uint64 *moved);
/* Section 152: ray tracing with pictures between two frames. A frame is traced once, and a picture short of
 * it takes the traced light from where each of its points is in the frame. 1: this device can (it draws
 * the vectors' pass; known once the renderer has started). The pictures that took their frame's traced
 * light again, and of them those short of the frame */
int gpu_render_tween_rays(void);
void gpu_render_tween_rays_stats(Uint64 *again, Uint64 *ahead);
/* section 153: the triangles whose scrolling texture was put between its two frames' */
Uint64 gpu_render_tween_scroll_stats(void);
/* section 153: the states of pictures drawn whose texture was mixed with the one before it; and for a
 * test: 0: not mixed (the new texture as it is) */
Uint64 gpu_render_tween_fade_stats(void);
void gpu_render_tween_fade_test(int on);
/* for a test: 0: a picture short of its frame takes the traced light at each pixel's own place, to compare */
void gpu_render_tween_rays_test(int on);
/* section 156: the pictures short of their frame in which what the water mirrors was read where the mirrored
 * points are in the frame (the camera's move known); and for a test: 0: read where the water's surface is */
Uint64 gpu_render_tween_mirror_stats(void);
void gpu_render_tween_mirror_test(int on);
/* Section 120. With the vectors on, each frame handed to gpu_render_frame is asked whether it is a cut: a
 * frame the picture before says nothing about (no frame before; another scene: under half of its strip
 * records were in the frame before; another camera: over half of the 3D scene's vertices moved more than an
 * eighth of the picture's width). A frame drawn is a cut too when the frame its vectors point back to was
 * never drawn (one was dropped between). An upscaler that gathers frames is to drop what it gathered at one.
 * gpu_render_cut_last: not 0 when the frame drawn last was a cut; cuts and gaps (each may be NULL): how many
 * of the frames drawn so far were cuts, and how many of those only for a frame not drawn.
 * Without the vectors no frame is one. */
int gpu_render_cut_last(unsigned *cuts, unsigned *gaps);
/* Section 118. With the vectors (mode 1) comes a second target: each pixel's depth by a scale that is
 * the same every frame (1 at the nearest the game draws, 0 where the 3D scene is not). Mode 3, for a
 * test: that depth as the picture (red its 256ths, green what is left of one).
 * gpu_render_jitter, on the window's thread at any time: each frame's 3D scene is drawn shifted by
 * part of a pixel of the picture, as a temporal upscaler asks (mode 1: a sequence of 16 places; 2, for
 * a test: by x, y pixels of the picture every frame; 0, the default: not at all). The 2D layer is not
 * shifted; the ray tracing and the ambient occlusion follow the shift. gpu_render_jitter_last: the
 * shift of the frame last drawn, in the picture's pixels. Without an upscaler that takes the shift
 * out again the picture trembles: nothing turns mode 1 on yet. */
void gpu_render_jitter(int mode, float x, float y);
void gpu_render_jitter_last(float *x, float *y);
void gpu_render_motion_stats(unsigned *frames, Uint64 *jobs, Uint64 *found, unsigned *first);
/* Section 119, on the window's thread at any time (before gpu_render_init too; it stays over a start
 * again). On: the picture is drawn at ratio (0.25 to 1) of the width and height it is shown at, brought
 * to that size, and the game's 2D layer over the 3D scene is drawn onto it there, at the shown size:
 * what an upscaler needs around it. The bringing up is a plain one so far (each pixel between the
 * smaller picture's four). The 2D that lies behind or among the 3D stays the scene's. With it on, the
 * shift (gpu_render_jitter) is in pixels of the picture as drawn, and that 2D is shifted with the 3D.
 * Off (the default): one picture at the shown size, as ever. gpu_render_upscale_stats: the frames drawn
 * this way; over those with a 3D scene, the 2D triangles drawn over it afterwards, and the others. */
void gpu_render_upscale(int on, float ratio);
void gpu_render_upscale_stats(unsigned *frames, Uint64 *over, Uint64 *under);
/* the draw size in use as a share of the shown one: gpu_render_upscale's, or the one section 122's upscaler set */
float gpu_render_upscale_ratio(void);
/* Section 121, on the window's thread, before the first frame: NVIDIA's upscaler (DLSS Super Resolution;
 * dlss.h) in the plain one's place, where it can be had: the renderer's Vulkan device shared
 * through the pass-through and made with what the upscaler asks, NVIDIA's NGX library from the graphics
 * driver, and NVIDIA's model in the folder models (data: a folder NGX may write its own files into). It
 * works on what sections 117 to 120 make, so those are to be on: the vectors (gpu_render_motion(1)), the
 * shifts (gpu_render_jitter(1, ...)) and a draw size (gpu_render_upscale). models NULL or empty (the
 * default): none. level (section 125): 2 quality, the scene drawn at two thirds of the shown size each
 * way; 1 balanced, 0.58; 0 performance, half; each with NVIDIA's model for it. Where it cannot be had, or a frame it cannot do, the picture is brought up the plain way
 * and the log says why. gpu_render_dlss_stats: frames it upscaled, frames brought up the plain way while
 * it was wanted, and how often it was made (once, and again for another size). */
void gpu_render_dlss(const char *models, const char *data, int level);
/* Section 128, before gpu_render_dlss: whose upscaler it names: 0 NVIDIA's (the default), 1 AMD's FSR, whose
 * two libraries are then in the folder models (fsr.h). The one named as the first frame comes is the run's */
void gpu_render_upscaler_kind(int kind);
/* the run's upscaler as the log names it (AMD's with the version its library chose) */
const char *gpu_render_upscaler_name(void);
void gpu_render_dlss_stats(unsigned *frames, unsigned *plain, unsigned *made);
/* what the upscale itself took on the graphics chip, in ms (dlss.h) */
void gpu_render_dlss_chip(double *mean, double *most, unsigned *frames);
/* for a test: the vectors handed to the upscaler times this (1: as they are; -1, 0: to see what wrong ones do) */
void gpu_render_dlss_mv(float times);
/* Section 165: 0 for tests: the upscaler drops what it gathered at every dropped frame, as before; and how
 * many pictures had their vectors stretched over dropped frames */
void gpu_render_dlss_span(int on);
/* Section 166: the translucent list in each pixel's own order, as the chip draws it: up to this many
 * layers from the back, each the pieces farthest at their pixels (two passes of the list a layer),
 * and what is nearer than the last layer in the triangles' order as before. 0: the triangles' order
 * alone. Any thread; the next frame takes it. The default is GPU_RENDER_LAYERS. */
#define GPU_RENDER_LAYERS 8
#define GPU_RENDER_LAYERS_MAX 32
void gpu_render_pixel_sort(int layers);
unsigned gpu_render_pixel_sorted(void);    /* how many frames were drawn by layers */
unsigned gpu_render_dlss_spans(void);

/* on the window's thread, at any time (before gpu_render_init too; it stays over a start again):
 * ray traced light (docs/design.md section 74) by this backend (rt.h), or NULL for none, the
 * default. The backend is started on the renderer's GPU with the next frame; one that cannot
 * start (no ray tracing on the GPU) is said in the log, and the picture is drawn as without.
 * quality (section 76): 0 low, 1 medium, 2 high (settings.h RAYQUALITY_*): how many of the
 * picture's pixels are traced, and by how many rays; a change is taken up with the next frame. */
void gpu_render_raytracing(const rt_backend *backend, int quality);
/* a test's (--no-share): the tracer on a device of its own even where the renderer's could be had (sections 114
 * and 177). Before the tracer starts */
void gpu_render_rt_own_device(int on);

/* frames drawn with traced light and the mean time one took, ms: to trace and bring back, or, with
 * the tracer on the renderer's own device (section 114), the tracer's call and the graphics chip's
 * work on the frame after it; but for the first frame after each start of the ray tracing, whose
 * time is first_ms (the last start's): it holds work done once (a driver may compile shaders of its
 * own then) */
void gpu_render_rt_stats(unsigned *frames, double *ms, double *first_ms);
/* where that time went, as words for the log (docs/design.md section 113): the tracer's call and the
 * copy of its results for the renderer, and inside the call what the backend measured of its steps
 * (rt.h's times); "" with no frame traced */
void gpu_render_rt_times(char *buf, size_t n);
/* what the ray tracing took for the frame traced last, in ms (0: none yet), for the frame rate
 * display (perf.h). With the tracer on the renderer's own device: the call, and the graphics chip's
 * work on the frame before (this frame's is not known yet) */
double gpu_render_rt_last_ms(void);

/* on the window's thread, at any time (before gpu_render_init too): the passes into textures the
 * game makes (docs/design.md section 78: a stage's reflection in its water) are drawn here, on the
 * GPU (on, the default), or by the machine's thread into texture memory as they were before (off:
 * for a test). They are the machine's thread's whatever this says while ray tracing is wanted. */
void gpu_render_passes(int on);

/* passes into textures drawn here, and the frames with a state that took a target picture not
 * drawn for that frame (an older one's, or none), for the log */
void gpu_render_pass_stats(unsigned *passes, unsigned *stale);
/* Traced water (docs/design.md section 81): how ray tracing through Vulkan shows a stage's water.
 * 1: the scene mirrored by rays in the place of the game's reflection picture; 2 (the start's):
 * mirrored over that picture where the eye looks along the water, by over_percent of the share
 * that angle gives a mirror (100: all of it; less for a stage whose water the game shows clear:
 * section 90). Any thread. */
void gpu_render_water(int mode, int over_percent);

/* any thread: the frames the machine handed over, and those of them never
 * drawn (a newer one came first) */
void gpu_render_counts(unsigned *submitted, unsigned *replaced);

/* frames drawn, and the most triangles in one, for the log */
void gpu_render_stats(unsigned *frames, unsigned *max_tris, unsigned *translucent_volume_frames);

void gpu_render_quit(void);

#endif
