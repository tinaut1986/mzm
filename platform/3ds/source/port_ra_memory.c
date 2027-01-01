/* GBA memory as RetroAchievements sees it (port_ra_memory.h). */
#include "port_ra_memory.h"
#include "port_ra_iwram_map.h"
#include "port_ra_byteswap.h"

#include <stddef.h>

/* RA's flat view of GBA memory: IWRAM first, then EWRAM from 0x8000. */
#define RA_EWRAM_BASE 0x8000
#define RA_EWRAM_SIZE 0x40000

extern uint8_t gEwram[0x40000];
/* At its GBA address inside gEwram on the 3DS (ewram_symbols.ld), a variable of its own in the
 * platform/pc builds. */
extern uint32_t gEventsTriggered[8];
#define RA_EVENTS_OFFSET 0x37E00

/* EWRAM needs no translation: ewram_symbols.ld already places the decomp's
 * EWRAM globals at their real offsets inside gEwram.  IWRAM does, and the
 * generated table is what makes an IWRAM address mean anything at all --
 * see port_ra_iwram_map.h. */
static const PortRaIwramEntry* FindIwramEntry(uint32_t address) {
    unsigned int low = 0;
    unsigned int high = gPortRaIwramMapCount;

    while (low < high) {
        unsigned int mid = low + (high - low) / 2;
        const PortRaIwramEntry* entry = &gPortRaIwramMap[mid];
        if (address < entry->address) {
            high = mid;
        } else if (address >= (uint32_t)entry->address + entry->size) {
            low = mid + 1;
        } else {
            return entry;
        }
    }
    return NULL;
}

/* Where the byte the GBA has at an address is in this host's memory. On a little-endian host, there;
 * on a big-endian one, at the other end of the 2- or 4-byte scalar it belongs to. */
static uint32_t HostAddress(uint32_t address) {
#ifdef PORT_ROM_SWAP
    const uint16_t one = 1;
    unsigned int low = 0;
    unsigned int high = gPortRaScalarRunCount;

    if (*(const uint8_t*)&one == 1) {
        return address;
    }
    while (low < high) {
        unsigned int mid = low + (high - low) / 2;
        const PortRaScalarRun* run = &gPortRaScalarRuns[mid];
        if (address < run->address) {
            high = mid;
        } else if (address - run->address >= (uint32_t)run->width * run->count) {
            low = mid + 1;
        } else {
            uint32_t at = address - run->address;
            return run->address + (at ^ (run->width - 1u));
        }
    }
#endif
    return address;
}

/* Reads are byte at a time on purpose: an rcheevos read can straddle two
 * variables, and a variable the decomp does not model leaves a hole in the
 * middle of one.  Stopping at the first byte that is not backed by anything
 * is what rcheevos expects -- a short read tells it the address is invalid,
 * which is the honest answer. */
uint32_t PortRa_ReadMemory(uint32_t address, uint8_t* buffer, uint32_t num_bytes) {
    uint32_t done = 0;

    while (done < num_bytes) {
        uint32_t at = HostAddress(address + done);

        if (at >= RA_EWRAM_BASE) {
            uint32_t offset = at - RA_EWRAM_BASE;
            if (offset >= RA_EWRAM_SIZE) {
                break;
            }
            if (offset - RA_EVENTS_OFFSET < sizeof(gEventsTriggered)) {
                buffer[done++] = ((const uint8_t*)gEventsTriggered)[offset - RA_EVENTS_OFFSET];
            } else {
                buffer[done++] = gEwram[offset];
            }
            continue;
        }

        const PortRaIwramEntry* entry = FindIwramEntry(at);
        if (!entry) {
            break;
        }
        buffer[done++] = ((const uint8_t*)entry->storage)[at - entry->address];
    }

    return done;
}
