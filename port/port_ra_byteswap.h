#ifndef PORT_RA_BYTESWAP_H
#define PORT_RA_BYTESWAP_H

/* RetroAchievements reads the GBA's bytes, little-endian. A big-endian host
 * (the Wii U) keeps the game's variables in its own order: this table says which
 * bytes of that memory belong to a 2- or 4-byte scalar, so the read callback
 * takes the byte the GBA would have at an address. */

#include <stdint.h>

typedef struct {
    uint32_t address; /* as RetroAchievements counts: IWRAM from 0, EWRAM from 0x8000 */
    uint8_t width;    /* 2 or 4 */
    uint16_t count;   /* scalars back to back */
} PortRaScalarRun;

#ifdef PORT_ROM_SWAP
/* port/generated/byteswap/ra_layout.c (tools/gen_ra_byteswap.py), sorted by address */
extern const PortRaScalarRun gPortRaScalarRuns[];
extern const unsigned gPortRaScalarRunCount;
#endif

#endif /* PORT_RA_BYTESWAP_H */
