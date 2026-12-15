#ifndef PORT_GPU_WIIU_H
#define PORT_GPU_WIIU_H

/* The GPU renderer's backend on the Wii U (port_gpu_wiiu.c), seen by the frontend
 * (frontend_sdl.c) and the screens (screens_pc.c). */

#include <stdbool.h>
#include <stdint.h>

/* Starts the backend once SDL's renderer is up; false (logged) leaves every frame to the PPU. */
bool PortGpuWiiu_Start(void);

/* Where the 240x160 GBA frame goes on the 1280x720 TV with the display style of this frame:
 * its top-left corner and the scale (the same both ways); `smooth` for BLUR. Soft frames
 * (the PPU's) are drawn on the same rectangle, so switching between the two moves nothing. */
void PortGpuWiiu_FrameRect(float* baseX, float* baseY, float* scale, bool* smooth);

/* After Port_GpuRenderer_DrawFrame: presents the frame it drew (and the bottom screen) through
 * the screens. False when it drew nothing (the caller then shows black). */
bool PortGpuWiiu_Present(const uint32_t* bottom);

/* Writes the GBA frame of the next frame the GPU draws to `path` (PPM, 240x160) once the GPU
 * has drawn it; the frontend calls PortGpuWiiu_TakeShot after each present. */
void PortGpuWiiu_RequestShot(const char* path);
void PortGpuWiiu_TakeShot(void);

#endif /* PORT_GPU_WIIU_H */
