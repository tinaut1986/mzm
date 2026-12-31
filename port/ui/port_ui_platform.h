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

/* The battery. `charging` is false when it is full; `plugged` says whether the
 * charger is connected. False when the system has no battery to report (the UI
 * then draws an empty gauge). */
typedef struct {
    uint8_t level; /* 0..5 */
    int percent;   /* 0..100, or -1 when only the level is known */
    bool charging, plugged;
} PortUiBatteryReading;
bool PortUi_PollBattery(PortUiBatteryReading* out);

/* Wi-Fi signal 0..3. */
int PortUi_WifiStrength(void);

/* Local time of `t`, like localtime_r. */
bool PortUi_LocalTime(time_t t, struct tm* out);

/* Whether cell `cell` of OPTIONS > DISPLAY (0 language ... 11 frame pacing, as
 * RenderDisplayModal lays them out) exists here. One that does not is left off
 * the page and the others move up. */
bool PortUi_DisplayOptionUsable(int cell);

/* DEBUG's SYS: this console's name, or NULL for the 3DS's N3DS / O3DS. */
const char* PortUi_SystemName(void);

/* DEBUG > DEBUG TOOLS (debug builds): whether this console has `tool`. One it does not have is
 * left off the grid and the others move up. */
enum { PORT_UI_DEBUG_SCENE_RECORDER, PORT_UI_DEBUG_PERF_RECORDER, PORT_UI_DEBUG_FTP_SERVER };
bool PortUi_DebugToolUsable(int tool);
/* DEBUG TOOLS' status line where the 3DS shows its linear heap: this console's free memory. */
void PortUi_DebugMemoryLine(char* out, int cap);

/* OPTIONS > CONTROLS: the name of remappable slot `slot` (0..9, port/port_input.h; 10 is the
 * C-stick row) on this console's pad, or NULL for the 3DS's names, and whether it has one. A slot
 * without a button reads N/A and ignores taps. */
const char* PortUi_RemapSlotName(int slot);
bool PortUi_RemapSlotUsable(int slot);
/* One screen only (the PS Vita): no choice of screen for the RetroAchievements toast, so
 * ACHIEVEMENTS > SETTINGS turns that row into a plain preview button. */
bool PortUi_SingleScreen(void);
/* OPTIONS > DISPLAY > DISPLAY STYLE: this console's name for style `style`
 * (Port_Config_Get3DSDisplayStyle), or NULL for the 3DS's. The Vita has three pixel-perfect
 * scales (0 X3, 3 X2, 4 1:1) next to SCALED and BLUR. */
const char* PortUi_DisplayStyleName(int style);
/* The symbol drawn for slot `slot` instead of its name: 0 none, 1 circle, 2 cross, 3 triangle,
 * 4 square (the PlayStation face buttons). */
int PortUi_RemapSlotGlyph(int slot);
/* Which button accepts in menus, where the console lets the player choose (the Vita: Circle or
 * Cross), as a symbol: 0 where there is no such choice, 1 circle, 2 cross. ToggleConfirm swaps
 * it and keeps it. */
int PortUi_ConfirmGlyph(void);
void PortUi_ToggleConfirm(void);

/* OPTIONS > WEB GUIDE (docs/web-guide.md): whether this console has it, whether it is on, and what
 * its button says while it is: the address to open (true), or why there is none yet (false). */
bool PortUi_WebGuideUsable(void);
bool PortUi_WebGuideOn(void);
void PortUi_ToggleWebGuide(void);
bool PortUi_WebGuideAddress(char* out, unsigned cap);

#endif /* PORT_UI_PLATFORM_H */
