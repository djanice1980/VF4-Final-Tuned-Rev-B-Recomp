/* NVIDIA's upscaler, DLSS Super Resolution, on the renderer's own device (docs/design.md section 121).
 *
 * The Linux game's, and a wish like vkshare.h's: it runs where the pass-through has SDL's device with what
 * the upscaler asks of one (vkshare_dev.upscale), the graphics driver brings NVIDIA's NGX library
 * (libnvidia-ngx.so.1), and a folder holds NVIDIA's model for Super Resolution (libnvidia-ngx-dlss.so.*;
 * NVIDIA's file, never this project's). Anywhere else every call says no and the renderer brings the picture
 * up the plain way.
 *
 * Nothing of NVIDIA's SDK is in here: the library is loaded at run time and the declarations are our own,
 * from the interface's published facts.
 *
 * The Windows game's Vulkan renderer has it too (section 127): there the driver's library is _nvngx.dll,
 * found through the driver's registry entries, and the model nvngx_dlss.dll. */
#ifndef VF4FT_DLSS_H
#define VF4FT_DLSS_H

#include <SDL3/SDL.h>

#include "vkshare.h"

/* Once the device is known (the thread that draws): NGX started on it, with models as the folder its model
 * is looked for in and data as a folder it may write its own files into. 1 when Super Resolution can be had;
 * 0 with why (n bytes) */
int dlss_start(const vkshare_dev *dev, const char *models, const char *data, char *why, size_t n);
/* Section 174, the DirectX 12 renderer's (the Windows game): on SDL's Direct3D 12 device and queue (dxshare.h);
 * dlss_frame's pictures are then dxshare_image's and the rest of the calls mean the same */
int dlss_start_dx(void *device, void *queue, const char *models, const char *data, char *why, size_t n);
int dlss_ready(void);

/* One frame (the thread that draws; SDL's own commands that draw the three pictures have been submitted, and
 * none that reads out has been yet). The images are Vulkan's (vkshare_image), each in the layout "a shader
 * reads it", and are left in it:
 *   color, depth, motion: rw x rh, the picture as drawn (RGBA8), its depth (R32F: 1 at the nearest, 0 far
 *   off) and its vectors (RGBA16F: where the point was less where it is; times mv_x, mv_y they are pixels of
 *   this size);
 *   out: ow x oh, RGBA8, made with the usage "a compute shader writes it": the upscaled picture.
 * level: which of NVIDIA's models, by its own numbers: 0 performance, 1 balanced, 2 quality (the sizes are
 * the caller's; the upscaler is made anew for another level, as for other sizes).
 * jx, jy: how far the scene is shifted on the drawn picture this frame, in its pixels. reset: not 0 at a cut
 * (what was gathered is dropped). The commands go to the device's queue and are not waited for.
 * 1 when out will hold the picture; 0 with why, and from then on dlss_ready says no */
int dlss_frame(Uint64 color, Uint64 depth, Uint64 motion, Uint64 out, Uint32 rw, Uint32 rh, Uint32 ow, Uint32 oh,
               int level, float jx, float jy, float mv_x, float mv_y, int reset, char *why, size_t n);

/* Before any of the images handed to dlss_frame is released, and at the end: what was made for them (their
 * views, the feature) goes, after the queue has finished with it */
void dlss_forget(void);
/* Section 184: before the next frame: the color and the picture written are 16-bit float ones (colors of 0 to 1 still) */
void dlss_float(int on);
void dlss_stop(void);

/* for the log: frames upscaled, and how often the feature was made anew */
void dlss_counts(unsigned *frames, unsigned *made);
/* and what the upscale itself took on the graphics chip, by the chip's own clock, in ms: the mean and the
 * most over the frames timed (0 frames: the chip's clock could not be had) */
void dlss_chip_ms(double *mean, double *most, unsigned *frames);

#endif
