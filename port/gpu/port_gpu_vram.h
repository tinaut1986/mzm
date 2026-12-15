#ifndef PORT_GPU_VRAM_H
#define PORT_GPU_VRAM_H

/* Reading the game's graphics memory on any host. VRAM, palette RAM, OAM and EWRAM (and the
 * buffers the BIOS decompresses into) hold GBA halfwords by value (port/port_gba_mem.h): on a
 * big-endian host (the Wii U) the GBA's byte at address a is the host's byte a ^ 1, and a
 * halfword is read natively. The I/O registers are the exception: they keep the GBA's byte
 * order everywhere, and are read byte by byte as before. On a little-endian host (the 3DS,
 * the Vita, the PC) these are the plain reads. */

#include <stdint.h>
#include <string.h>

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define PORT_GPU_HALF_BYTE(i) ((i) ^ 1u)
#else
#define PORT_GPU_HALF_BYTE(i) (i)
#endif

/* The GBA byte at offset i from a halfword-aligned base (a tile's first byte). */
static inline uint8_t PortGpu_GbaByte(const uint8_t* base, uint32_t i) { return base[PORT_GPU_HALF_BYTE(i)]; }

/* The GBA halfword at a halfword-aligned address (a tilemap entry). */
static inline uint16_t PortGpu_GbaHalf(const uint8_t* p) {
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

/* A 4bpp tile row (4 bytes from a 4-aligned address) as the GBA's little-endian word: pixel
 * n in bits 4n..4n+3. */
static inline uint32_t PortGpu_GbaTileRow4(const uint8_t* row) {
    return (uint32_t)PortGpu_GbaByte(row, 0) | ((uint32_t)PortGpu_GbaByte(row, 1) << 8) |
           ((uint32_t)PortGpu_GbaByte(row, 2) << 16) | ((uint32_t)PortGpu_GbaByte(row, 3) << 24);
}

#endif /* PORT_GPU_VRAM_H */
