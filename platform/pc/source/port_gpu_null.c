/* The GPU renderer's backend for a build that has none yet (docs/gpu-renderer-common.md):
 * what port/gpu/port_gpu_internal.h and port_gpu_platform.h ask of a backend, enough to link
 * the common half. Nothing calls the renderer here; the frames come from the software PPU. */
#include "port_gpu_internal.h"
#include "port_gpu_platform.h"

#include <stdlib.h>

bool sHazeRtReady;
bool sAffineBg2TexReady;
bool sHazeRippleReady;
bool sLmReady[4];

uint64_t PortGpu_Ticks(void) { return 0; }
uint32_t PortGpu_TicksToUs(uint64_t ticks) { return (uint32_t)ticks; }
double PortGpu_TicksPerMs(void) { return 1000.0; }
void PortGpu_PerfPhaseAdd(PerfPhase phase, uint64_t ticks) { (void)phase; (void)ticks; }
void PortGpu_PerfCountAdd(PerfCounter counter, unsigned count) { (void)counter; (void)count; }

const PortGpuTex* PortGpu_PaintTexCreate(int width, int height, uint16_t** outTexels) {
    (void)width; (void)height;
    *outTexels = NULL;
    return NULL;
}
void PortGpu_PaintTexUpdate(const PortGpuTex* tex, uint32_t firstTexel, uint32_t lastTexel) {
    (void)tex; (void)firstTexel; (void)lastTexel;
}
void PortGpu_PaintTexDelete(const PortGpuTex* tex) { (void)tex; }

#include "port_gpu_renderer.h"

void Port_GpuRenderer_DrawFrame(void) {}
