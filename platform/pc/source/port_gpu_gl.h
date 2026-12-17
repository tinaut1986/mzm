#ifndef PORT_GPU_GL_H
#define PORT_GPU_GL_H

/* The GPU renderer's backend on the PC (port_gpu_gl.c), seen by the frontend (frontend_sdl.c)
 * and the platform layer (platform_pc.c). */

#include <stdbool.h>
#include <stdint.h>

/* Starts OpenGL and the backend once SDL is up; false (logged) leaves every frame to the PPU. */
bool PortGpuGl_Start(void);

/* After Port_GpuRenderer_DrawFrame: presents the frame it drew (and the bottom screen) through
 * the screens. False when it drew nothing (the caller then presents the PPU's picture). */
bool PortGpuGl_Present(const uint32_t* bottom);

/* Writes the GBA frame of the next frame the GPU draws to `path` (PPM, 240x160), and with WIDE
 * the whole view to `path` minus ".ppm" plus "-wide.ppm". */
void PortGpuGl_RequestShot(const char* path);

/* The average time DrawFrame took (ms, read-back included) since the last call, and over how
 * many frames. */
double PortGpuGl_TakeDrawMs(unsigned* frames);

#endif /* PORT_GPU_GL_H */
