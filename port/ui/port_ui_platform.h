#ifndef PORT_UI_PLATFORM_H
#define PORT_UI_PLATFORM_H

/* What the bottom-screen UI (port_bottom_ui.c) asks of the system it runs on,
 * besides drawing (port_draw2d.h). Each platform implements these:
 * platform/3ds/source/port_ui_platform_3ds.c, platform/pc/source/... */

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* Milliseconds from an arbitrary start; only differences are used. */
uint64_t PortUi_NowMs(void);

/* Battery level 0..5 and whether it is charging. False when the system has
 * no battery to report (the UI then draws an empty gauge). */
bool PortUi_PollBattery(uint8_t* level, bool* charging);

/* Wi-Fi signal 0..3. */
int PortUi_WifiStrength(void);

/* Local time of `t`, like localtime_r. */
bool PortUi_LocalTime(time_t t, struct tm* out);

/* Whether cell `cell` of OPTIONS > DISPLAY (0 language ... 11 frame pacing, as
 * RenderDisplayModal lays them out) does anything here. One that does not
 * reads N/A and ignores taps. */
bool PortUi_DisplayOptionUsable(int cell);

/* OPTIONS > CONTROLS: the name of remappable slot `slot` (0..9, port/port_input.h; 10 is the
 * C-stick row) on this console's pad, or NULL for the 3DS's names, and whether it has one. A slot
 * without a button reads N/A and ignores taps. */
const char* PortUi_RemapSlotName(int slot);
bool PortUi_RemapSlotUsable(int slot);
/* The symbol drawn for slot `slot` instead of its name: 0 none, 1 circle, 2 cross, 3 triangle,
 * 4 square (the PlayStation face buttons). */
int PortUi_RemapSlotGlyph(int slot);
/* Which button accepts in menus, where the console lets the player choose (the Vita: Circle or
 * Cross), as a symbol: 0 where there is no such choice, 1 circle, 2 cross. ToggleConfirm swaps
 * it and keeps it. */
int PortUi_ConfirmGlyph(void);
void PortUi_ToggleConfirm(void);

#endif /* PORT_UI_PLATFORM_H */
