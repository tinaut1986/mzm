#ifndef PORT_UI_CLASSIC_H
#define PORT_UI_CLASSIC_H

/* The bottom screen's CLASSIC theme (OPTIONS > THEME): the look of the game's own pause screens.
 *
 * Nothing of the game's art is stored here: the panels, the grid, the steel frame and Samus's
 * wireframe are read from the player's ROM (the pause screen's graphics and tilemaps) and laid out
 * again for 320x240 in one picture, made only when something in it changes. The numbers, the map and
 * the rest of the UI are drawn on top as in the MODERN theme, with the colours below. */

#include <stdbool.h>
#include <stdint.h>

/* True while the CLASSIC theme is on. */
extern bool gUiClassic;

/* A colour of the MODERN theme as the CLASSIC one shows it: its blues become the pause screen's
 * (navy panels, teal lines, bright blue rows, mint text); the colours that mean something (green,
 * red, gold...) stay. Always inlined, so with literal arguments both results are constants. */
#define UI_RAW32(r, g, b, a) \
    ((uint32_t)(uint8_t)(r) | ((uint32_t)(uint8_t)(g) << 8) | ((uint32_t)(uint8_t)(b) << 16) | \
     ((uint32_t)(uint8_t)(a) << 24))

static inline __attribute__((always_inline)) uint32_t UiClassic_Map(int r, int g, int b, int a) {
    if (b <= r || b + 8 < g) return UI_RAW32(r, g, b, a);          /* not a blue: keeps its meaning */
    if (r > 200) return UI_RAW32(r, g, b, a);                      /* white */
    if (r * 5 > b * 3 && g < 140 && b - g > 40) return UI_RAW32(r, g, b, a); /* purples */
    if (b >= 200 && g >= 175) return UI_RAW32(120, 240, 180, a);   /* light blue text: mint */
    if (r == 40 && g == 70 && b == 120) return UI_RAW32(2, 14, 21, a); /* the windows' second layer */
    if (b < 100) return UI_RAW32(b / 10, b * 6 / 10, b * 9 / 10, a); /* panels: navy */
    if (r * 4 < b) return b > 200 ? UI_RAW32(49, 165, 255, a) : UI_RAW32(0, b * 7 / 8, b > 163 ? 255 : b * 25 / 16, a); /* bright blue */
    if (r * 2 < b) return UI_RAW32(b / 7, b * 7 / 8, b * 7 / 8, a); /* borders: teal */
    return UI_RAW32(r * 11 / 10, b > 231 ? 255 : b * 11 / 10, b, a); /* greys: greenish steel */
}

/* The pause screen's own colours, for what the theme draws itself. */
#define UIC_BLACK   UI_RAW32(0, 0, 0, 255)
#define UIC_PANEL   UI_RAW32(0, 14, 24, 255)
#define UIC_NAVY    UI_RAW32(8, 49, 74, 255)
#define UIC_MINT    UI_RAW32(107, 231, 165, 255)
#define UIC_TEAL    UI_RAW32(24, 173, 173, 255)
#define UIC_WHITE   UI_RAW32(239, 255, 247, 255)
#define UIC_PALE    UI_RAW32(181, 222, 255, 255)
#define UIC_YELLOW  UI_RAW32(255, 239, 90, 255)
#define UIC_MAGENTA UI_RAW32(206, 33, 214, 255)
#define UIC_PINK    UI_RAW32(255, 123, 255, 255)
#define UIC_STEEL   UI_RAW32(66, 82, 74, 255)
#define UIC_STEEL_L UI_RAW32(156, 173, 156, 255)

/* The equipment the STATUS page shows (struct Equipment, port_bottom_ui.c). */
typedef struct {
    int lang;                    /* 0-7, as Port_BottomUI_Language */
    bool suitless, fullyPowered;
    bool showAll;                /* debug builds: a row for every item, so it can be tapped */
    uint8_t beamBombs, beamBombsActivation, suitMisc, suitMiscActivation;
    unsigned energy, maxEnergy, missiles, maxMissiles, supers, maxSupers, powerBombs, maxPowerBombs;
    int ammoSelected;            /* 0 missiles, 1 super missiles */
    int danger;                  /* low energy: 1 under 60, 2 under 30 */
} UiClassicStatus;

enum { UIC_PAGE_PLAIN, UIC_PAGE_MAP, UIC_PAGE_STATUS };

/* Brings the picture up to date for `page` and draws it (UIC_PAGE_MAP: only what goes under the map).
 * UiClassic_DrawRows draws the picture's rows y0..y1 again at `depth`. Without the ROM's art, or without memory, a flat background in its place. */
void UiClassic_DrawPage(int page, const UiClassicStatus* st);
void UiClassic_DrawRows(int y0, int y1, float depth);

/* STATUS: what changes often (the numbers, the selected ammo), on top of the picture. */
void UiClassic_DrawStatusNumbers(const UiClassicStatus* st);
/* The ammo cell at (x, y): 0 missiles, 1 super missiles, -1 none. */
int UiClassic_AmmoAt(const UiClassicStatus* st, int x, int y);
/* The item row at (x, y): fills its bit of beamBombs (*misc false) or suitMisc (true). */
bool UiClassic_ItemAt(const UiClassicStatus* st, int x, int y, bool* misc, uint8_t* flag);
/* The other way round: where that item's row is, inside the panel's sides (it is 8 pixels high). */
bool UiClassic_ItemRect(const UiClassicStatus* st, bool misc, uint8_t flag, int* x, int* y, int* w);

/* The map's background grid (the pause map's empty tile), over (x, y, w, h), lined up with the map
 * whose top-left corner is at (originX, originY). */
void UiClassic_DrawMapGrid(float x, float y, float w, float h, float originX, float originY, float tileSize,
                           float depth);

#endif /* PORT_UI_CLASSIC_H */
