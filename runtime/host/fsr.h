/* AMD's upscaler, FSR, on the renderer's own device (docs/design.md section 128).
 *
 * The Windows game's Vulkan renderer's, and a wish like dlss.h's: it runs where the pass-through has SDL's
 * device and a folder holds AMD's two libraries (amd_fidelityfx_loader_vk.dll and
 * amd_fidelityfx_upscaler_vk.dll; AMD's files, never this project's). AMD's library chooses the upscaler
 * for the graphics chip itself: the one that works by a trained model (FSR 4) on the chips AMD names for
 * it, the worked-out one (FSR 3.1) on every other, whoever made it. Anywhere else every call says no and
 * the renderer brings the picture up the plain way.
 *
 * Nothing of AMD's SDK is in here: the library is loaded at run time and the declarations are our own,
 * from the interface's published facts.
 *
 * The calls are dlss.h's, one for one (gpu_render.c picks between the two), and mean the same. The
 * Linux game has none of it: AMD has no such library for Linux. */
#ifndef VF4FT_FSR_H
#define VF4FT_FSR_H

#include <SDL3/SDL.h>

#include "vkshare.h"

/* libs: the folder with AMD's two libraries. data is not used (AMD's library writes no files of its own) */
int fsr_start(const vkshare_dev *dev, const char *libs, const char *data, char *why, size_t n);
/* Section 173, the DirectX 12 renderer's: on SDL's Direct3D 12 device and queue (dxshare.h), with AMD's two
 * libraries for DirectX 12 from the same folder (amd_fidelityfx_loader_dx12.dll and
 * amd_fidelityfx_upscaler_dx12.dll). One of the two starts in a run; fsr_frame's pictures are then
 * dxshare_image's and the rest of the calls mean the same */
int fsr_start_dx(void *device, void *queue, const char *libs, char *why, size_t n);
int fsr_ready(void);

/* dlss.h's dlss_frame: the same pictures in the same layouts, the same numbers. level: 2 quality, 1
 * balanced, 0 performance: the sizes are the caller's, and AMD's library is told nothing of it */
int fsr_frame(Uint64 color, Uint64 depth, Uint64 motion, Uint64 out, Uint32 rw, Uint32 rh, Uint32 ow, Uint32 oh,
              int level, float jx, float jy, float mv_x, float mv_y, int reset, char *why, size_t n);
void fsr_forget(void);
/* Section 184: before the next frame: the color and the picture written are 16-bit float ones (colors of 0 to 1 still) */
void fsr_float(int on);
void fsr_stop(void);
void fsr_counts(unsigned *frames, unsigned *made);
void fsr_chip_ms(double *mean, double *most, unsigned *frames);
/* which upscaler AMD's library chose, as it names it ("" before the first frame) */
const char *fsr_which(void);

#endif
