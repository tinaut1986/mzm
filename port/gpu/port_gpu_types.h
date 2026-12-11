#ifndef PORT_GPU_TYPES_H
#define PORT_GPU_TYPES_H

/*
 * The types the GPU renderer's common half hands to a backend
 * (docs/gpu-renderer-common.md). No graphics API in here: a backend turns
 * them into its own objects (citro2d's C2D_Image on the 3DS).
 */

#include <stdint.h>

/* A backend texture: the atlas, a layer map, a scene picture... Only the
 * backend looks inside; the common half passes the pointer along. On the 3DS
 * it is a C3D_Tex. */
typedef struct PortGpuTex PortGpuTex;

/* The part of a texture a quad samples, in normalised texture coordinates
 * with v = 0 on the texture's TOP row (a backend whose origin is the bottom
 * row, like the 3DS, flips it). width/height are the rect's size in texels. */
typedef struct PortGpuSubtex {
    uint16_t width, height;
    float u0, v0; /* top-left */
    float u1, v1; /* bottom-right */
} PortGpuSubtex;

typedef struct PortGpuImage {
    const PortGpuTex* tex;
    const PortGpuSubtex* subtex;
} PortGpuImage;

#endif /* PORT_GPU_TYPES_H */
