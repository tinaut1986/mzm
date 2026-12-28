#ifndef PORT_UI_BATTERY_INCLUDED
#define PORT_UI_BATTERY_INCLUDED

#include "port_ui_platform.h"

/* The battery at the right end of the bottom screen's tab bar: its charge in
 * percent inside it and, while it charges, energy that gathers at its tip as
 * the Charge Beam's does at the cannon, and runs in from there to the left.
 * A flash leaves it once when the battery is full and once when the charger
 * is unplugged, never while it charges. */

enum { PORT_UI_BATTERY_X = 287, PORT_UI_BATTERY_Y = 7, PORT_UI_BATTERY_W = 23, PORT_UI_BATTERY_H = 13 };

/* A new reading (known: false when there is none). */
void PortUiBattery_Update(bool known, const PortUiBatteryReading* reading, uint64_t nowMs);
/* `digits`: the ten 5x7 glyphs of 0..9 (rows of 5 bits, bit 4 the leftmost). */
void PortUiBattery_Draw(uint64_t nowMs, const uint8_t* const digits[10]);

#endif /* PORT_UI_BATTERY_INCLUDED */
