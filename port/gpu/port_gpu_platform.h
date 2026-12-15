#ifndef PORT_GPU_PLATFORM_H
#define PORT_GPU_PLATFORM_H

/*
 * What the GPU renderer's common half (port_gpu_collect.c) needs from the
 * platform besides the backend proper: a clock and the perf recorder
 * (docs/gpu-renderer-common.md). The 3DS implements it in
 * platform/3ds/source/port_gpu_renderer.c.
 */

#include <stdint.h>

#include "port_gpu_types.h"

/* Per-phase CPU time for the perf recorder (mzm-perf-NN.bin, 'MZP6'): each
 * phase accumulates over one presented frame -- game logic over every logic
 * tick since the last one, so a frame-skipped pair counts both. Ticks come
 * from svcGetSystemTick. Cheap enough to leave on; only the recorder reads it. */
typedef enum {
    PERF_PHASE_LOGIC = 0,     /* game code between two Port_Bios_Halt calls */
    PERF_PHASE_VRAM_DIFF,     /* renderer: VRAM change-stamp pass */
    PERF_PHASE_SPRITES,       /* renderer: OAM walk */
    PERF_PHASE_BG,            /* renderer: BG layers (and the haze BG3) */
    PERF_PHASE_COLLECT_REST,  /* renderer: sort, diagnostics, atlas flush */
    PERF_PHASE_BOTTOM_UI,     /* bottom screen tick + (throttled) redraw */
    PERF_PHASE_FRAME_END,     /* screen FX + C3D_FrameEnd submission */
    PERF_PHASE_VSYNC,         /* C3D_FrameSync: waiting for the display */
    /* Slots 8-9 held the 32x32 / 16x16 block passes (a breakdown of
     * PERF_PHASE_BG) until those were removed; now a breakdown of the draw
     * submission (cpuDrawX100), not of any phase above: */
    PERF_PHASE_DRAW_ITEMS,    /* the eyes' item loops (quads + state changes) */
    PERF_PHASE_DRAW_MAPS,     /* redrawing stale layer-map cells */
    PERF_PHASE_BG_TILES,      /* the per-tile pass (a breakdown of PERF_PHASE_BG) */
    PERF_PHASE_COUNT
} PerfPhase;

/* Work counts over the same frame, 'MZP7'. */
typedef enum {
    /* Slots 0-3 counted the block passes until they were removed. */
    PERF_COUNT_LM_WALK_US = 0, /* layer maps: finding and re-checking the cells
                                * whose tile pixels or palette changed, us */
    PERF_COUNT_LM_US,          /* layer maps: everything (the above included), us */
    PERF_COUNT_BG_LAYERS_US,   /* CollectBgLayer, all layers (the above included), us */
    PERF_COUNT_HAZE_US,        /* the haze BG3 collection, us */
    PERF_COUNT_TILE_LOOKUPS, PERF_COUNT_TILE_DECODES,
    PERF_COUNT_TILE_POSITIONS, /* positions the per-tile pass examined */
    PERF_COUNT_WIDE_REBUILT,   /* tilemap entries rebuilt from the room's block map */
    PERF_COUNT_COUNT
} PerfCounter;

/* A monotonic tick count, and its rate. */
uint64_t PortGpu_Ticks(void);
uint32_t PortGpu_TicksToUs(uint64_t ticks);
double PortGpu_TicksPerMs(void);

/* A texture the CPU paints and the GPU samples: RGBA5551 texels (see
 * Bgr555ToRgba5551) in "PICA order", the 3DS's own layout: 8x8 blocks, row by
 * row from the top, the texels of a block in Morton order. That is the order
 * the generated scene pictures are stored in (tools/scene-extend), so on the
 * 3DS the texels are the texture itself; another backend reorders what
 * PortGpu_PaintTexUpdate says changed as it uploads it. Width and height are
 * powers of two, 8 or more. Nearest sampling, clamped at the edges. Create
 * gives the texels zeroed, or NULL when out of memory. */
const PortGpuTex* PortGpu_PaintTexCreate(int width, int height, uint16_t** outTexels);
/* Texels firstTexel..lastTexel (PICA order, inclusive) changed. */
void PortGpu_PaintTexUpdate(const PortGpuTex* tex, uint32_t firstTexel, uint32_t lastTexel);
void PortGpu_PaintTexDelete(const PortGpuTex* tex);

/* Adds to the perf recorder's current frame. */
void PortGpu_PerfPhaseAdd(PerfPhase phase, uint64_t ticks);
void PortGpu_PerfCountAdd(PerfCounter counter, unsigned count);

#endif /* PORT_GPU_PLATFORM_H */
