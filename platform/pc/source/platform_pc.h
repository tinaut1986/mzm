#ifndef PLATFORM_PC_H
#define PLATFORM_PC_H

#include "types.h"
#include <stdbool.h>
#include <stdint.h>

/* Returns false if a window was asked for and could not be opened. */
bool Platform_PC_Init(bool headless);
void Platform_PC_Cleanup(void);
void Platform_PC_VBlank(void);
void Platform_PC_AfterVBlank(void);
void Platform_PC_ScanlineTick(void);
u16  Platform_PC_PollKeys(void);
uint32_t Platform_PC_CurrentFrame(void);
/* "frame N, mode XX/YY, area A room R": where the game is, for crash and freeze
 * reports. Reads plain globals only, so it is safe from an exception handler. */
void Platform_PC_DescribeState(char* out, unsigned cap);

#endif /* PLATFORM_PC_H */
