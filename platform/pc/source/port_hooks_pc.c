/* Neutral versions of the 3DS port hooks that guarded code in src/ calls.
 *
 * The Linux build defines MZM_3DS so it runs the same port paths as the 3DS,
 * but it has none of the 3DS-only features behind these hooks (Wide view,
 * bottom-screen UI, save states, overlay text). Each stub here is what the
 * 3DS build does with that feature switched off, so game logic behaves the
 * same as a 3DS with default settings. */
#include <stdbool.h>

/* The WIDE view's margins and OAM tags (Port_WideMarginSubPixelX, Port_Wide_NoteSlots...) and
 * the overlay text's (Port_OverlayText_NoteEscapeOam) come from port/gpu, as on the 3DS: with
 * no GPU renderer drawing the frame the margins stay 0 and the tags change nothing. */

/* The debug "force effect" toggles (PortPpuMzm_DebugGetForceEffect) are port/port_debug_cheats.c's:
 * none is set unless a debug build's DEBUG tab sets one. */

/* No save states on this platform (the Vita, the Wii U and Linux have them: port_save_state.c). */
#ifndef PORT_PC_STATES
void Port_SaveState_ServicePending(void) {}
#endif

/* The bottom-screen messages (Port_SaveFile_ShowFailed, ...) come from the
 * shared UI, port/ui/port_bottom_ui.c. */
