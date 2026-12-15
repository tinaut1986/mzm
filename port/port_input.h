#ifndef PORT_INPUT_H
#define PORT_INPUT_H

/* The remappable buttons (port_input.c), shared by the 3DS and the PS Vita. */

#include <stdint.h>

/* The slots, in the order of the mapping (Port_Config_GetButtonMapping) and of the settings
 * files' btn_map_* keys. Named after the 3DS's buttons; the Vita fills them by position (Circle
 * is A, Cross B, Triangle X, Square Y) and has no ZL / ZR. */
enum {
    PORT_INPUT_SLOT_A,
    PORT_INPUT_SLOT_B,
    PORT_INPUT_SLOT_X,
    PORT_INPUT_SLOT_Y,
    PORT_INPUT_SLOT_L,
    PORT_INPUT_SLOT_R,
    PORT_INPUT_SLOT_ZL,
    PORT_INPUT_SLOT_ZR,
    PORT_INPUT_SLOT_START,
    PORT_INPUT_SLOT_SELECT,
    PORT_INPUT_SLOTS
};

/* One frame: gbaKeys holds the directions already read (d-pad, sticks); bit i of heldSlots /
 * downSlots is set when slot i is held / was pressed this frame. Returns the GBA keys to send.
 * Once per game frame: rapid fire and quick morph count frames. The actions a slot can take are
 * 0..8, as Port_Config_GetActionName names them. */
uint16_t PortInput_ApplyMapping(uint16_t gbaKeys, uint32_t heldSlots, uint32_t downSlots);

int Port_Samus_GetPoseClass(void); /* 0 = normal, 1 = crouching, 2 = morphed */
int Port_Samus_CanMorph(void);     /* 0 when suitless or before the Morph Ball */
int Port_Input_RemapMode(void);    /* 0 = buttons as they are, 1 = mapped, 2 = both */
const char* Port_Config_GetActionName(int action, int lang);

#endif
