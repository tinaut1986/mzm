#ifndef PORT_GPU_VITA_H
#define PORT_GPU_VITA_H

/* The GPU renderer's backend on the PS Vita (port_gpu_vita.c), seen by the
 * frontend (frontend_vita.c). */

#include <stdint.h>

/* Where the 240x160 GBA frame goes on the 960x544 screen: its top-left corner
 * and the scale (the same both ways). */
void PortGpuVita_FrameRect(float* baseX, float* baseY, float* scale);

/* Opens the display scene and draws a software frame (the PPU's 240x160
 * ABGR8888) on the frame rectangle, black around it; NULL draws only black. */
void PortGpuVita_DrawSoftFrame(const uint32_t* pixels);

/* Writes the GBA frame of the next frame the GPU draws to `path` (PPM, 240x160),
 * once the GPU has drawn it; the frontend calls PortGpuVita_TakeShot after each
 * frame. */
void PortGpuVita_RequestShot(const char* path);
void PortGpuVita_TakeShot(void);

#endif /* PORT_GPU_VITA_H */
