#ifndef PORT_RA_MEMORY_H
#define PORT_RA_MEMORY_H

/* GBA memory as RetroAchievements addresses it (IWRAM from 0, EWRAM from 0x8000), in the GBA's byte
 * order on any host. Apart from the RetroAchievements module so that the PC's headless builds can
 * dump it too (--dump writes ra_N.bin). */

#include <stdint.h>

#define PORT_RA_MEMORY_SIZE 0x48000u

/* Returns the bytes read: fewer than asked for when an address is backed by nothing. */
uint32_t PortRa_ReadMemory(uint32_t address, uint8_t* buffer, uint32_t num_bytes);

#endif /* PORT_RA_MEMORY_H */
