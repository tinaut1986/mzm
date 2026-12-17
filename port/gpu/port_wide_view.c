#include "port_wide_view.h"

#include <stdint.h>

extern int Port_Config_Get3DSAspectRatio(void);
extern int Port_Config_Get3DSDisplayStyle(void);
extern bool Port_Config_GetWideAi(void);
extern bool PortScenePic_StageHasPictures(int gameMode); /* port_scene_pictures.h, kept out of here */

/* Kept as a hand-written extern, like the renderer does: this file stays out
 * of the game headers. GM_INGAME == 4, GM_DEMO == 11
 * (include/constants/game_state.h). */
extern short gMainGameMode;

enum { ASPECT_WIDE = 3, STYLE_PIXEL_PERFECT = 0 };
enum {
    GM_INTRO = 1, GM_TITLE = 2, GM_FILE_SELECT = 3, GM_INGAME = 4, GM_CHOZODIA_ESCAPE = 7, GM_CREDITS = 8,
    GM_TOURIAN_ESCAPE = 9, GM_CUTSCENE = 10, GM_DEMO = 11,
};

#if defined(__vita__)
/* The PS Vita's 960x544 (platform/pc/source/port_gpu_vita.c): SCALED draws at
 * 544 / 160 = 3.4x, so the screen holds 960 / 3.4 = 282.4 GBA px, 21.2 more on
 * each side: 22, the last column cut by the screen's edge. The PIXEL PERFECT
 * styles draw at 3x (style 0: 320x181 GBA px), 2x (style 3: 480x272) and 1x
 * (style 4: the whole 960x544). */
#define PORT_WIDE_PLAY_STYLES 1
enum {
    MARGIN_X_SCALED = 22,
    MARGIN_Y_SCALED = 0,
    MARGIN_X_PIXEL_PERFECT = 40,
    MARGIN_Y_PIXEL_PERFECT = 10,
    STYLE_PIXEL_PERFECT_SMALLER = 3,
    MARGIN_X_PIXEL_PERFECT_SMALLER = 120,
    MARGIN_Y_PIXEL_PERFECT_SMALLER = 56,
    STYLE_PIXEL_PERFECT_SMALLEST = 4,
    MARGIN_X_PIXEL_PERFECT_SMALLEST = 360,
    MARGIN_Y_PIXEL_PERFECT_SMALLEST = 192,
#elif defined(__WIIU__)
/* The Wii U's TV, 1280x720 (platform/pc/source/port_gpu_wiiu.c): SCALED draws at
 * 720 / 160 = 4.5x, so the TV holds 1280 / 4.5 = 284.4 GBA px, 22.2 more on each
 * side: 23. The PIXEL PERFECT styles draw at 4x (style 0: 320x180 GBA px), 3x
 * (style 3: 426x240, the 1280 px rounded down) and 2x (style 4: 640x360). */
#define PORT_WIDE_PLAY_STYLES 1
enum {
    MARGIN_X_SCALED = 23,
    MARGIN_Y_SCALED = 0,
    MARGIN_X_PIXEL_PERFECT = 40,
    MARGIN_Y_PIXEL_PERFECT = 10,
    STYLE_PIXEL_PERFECT_SMALLER = 3,
    MARGIN_X_PIXEL_PERFECT_SMALLER = 93,
    MARGIN_Y_PIXEL_PERFECT_SMALLER = 40,
    STYLE_PIXEL_PERFECT_SMALLEST = 4,
    MARGIN_X_PIXEL_PERFECT_SMALLEST = 200,
    MARGIN_Y_PIXEL_PERFECT_SMALLEST = 100,
#elif defined(PORT_PC_GL)
/* The PC's window (platform/pc/source/screens_pc.c, PortPc_WideMargins): whatever its size, the
 * margins are what it holds past the GBA frame at the style's scale. PIXEL PERFECT is the
 * largest whole scale that fits (style 0), one less (3) or two less (4); SCALED and BLUR fill the
 * window. A Steam Deck's 1280x800 shows 8 GBA px more a side at 5x, 40 and 20 at 4x (X3: 93 and
 * 53); a 1920x1080 screen 40 and 0 at 6x. */
#define PORT_WIDE_PLAY_STYLES 1
#define PORT_WIDE_DYNAMIC 1
extern void PortPc_WideMargins(int style, int* mx, int* my);
extern bool Port_GpuRenderer_IsActive(void);
enum {
    STYLE_PIXEL_PERFECT_SMALLER = 3,
    STYLE_PIXEL_PERFECT_SMALLEST = 4,
#else
/* SCALED draws at 1.5x, so the 400px screen holds 400 / 1.5 = 266.7 GBA px:
 * 13.3 more on each side, rounded up. PIXEL PERFECT holds 400x240 outright. */
enum {
    MARGIN_X_SCALED = 14,
    MARGIN_Y_SCALED = 0,
    MARGIN_X_PIXEL_PERFECT = 80,
    MARGIN_Y_PIXEL_PERFECT = 40,
#endif
    SUB_PIXELS_PER_PIXEL = 4, /* SUB_PIXEL_RATIO in include/types.h */
};

static bool sFrameDrawn;

bool PortWide_Selected(void) {
    return Port_Config_Get3DSAspectRatio() == ASPECT_WIDE;
}

/* The title screen's demos run the same InGameHandler as play, under GM_DEMO. */
bool PortWide_GameActive(void) {
    return PortWide_Selected() && (gMainGameMode == GM_INGAME || gMainGameMode == GM_DEMO);
}

/* gCurrentCutscene (include/constants/cutscene.h), valid in GM_CUTSCENE. */
extern signed char gCurrentCutscene;
enum { CUTSCENE_RIDLEY_IN_SPACE = 7, CUTSCENE_ENTER_TOURIAN = 10, CUTSCENE_BEFORE_RUINS_TEST = 11 };

bool PortWide_SceneActive(void) {
    if (!PortWide_Selected()) return false;
    switch (gMainGameMode) {
        case GM_INTRO:
        case GM_TITLE:
        case GM_FILE_SELECT:
        case GM_CHOZODIA_ESCAPE:
        case GM_CREDITS:
        case GM_TOURIAN_ESCAPE:
            return true;
        case GM_CUTSCENE:
            /* These three widen only with their generated pictures (WIDE + AI; CutscenePictures
             * in port_gpu_renderer.c). With their own data alone they were a patchwork (seen on
             * the 2DS, 2026-10-16): Ridley in space stacks BGs whose pictures differ in size, so
             * the view jumped from layer to layer, and the Tourian entrance pans layers that
             * hold less than the wide view, so its extent grew while it played. Plain WIDE keeps
             * them ORIGINAL, and so does a stage of theirs with no picture yet. */
            if (gCurrentCutscene == CUTSCENE_RIDLEY_IN_SPACE || gCurrentCutscene == CUTSCENE_ENTER_TOURIAN ||
                gCurrentCutscene == CUTSCENE_BEFORE_RUINS_TEST)
                return Port_Config_GetWideAi() && PortScenePic_StageHasPictures(GM_CUTSCENE);
            return true;
        default:
            return false;
    }
}

static bool ViewActive(void) { return PortWide_GameActive() || PortWide_SceneActive(); }

#ifdef PORT_WIDE_PLAY_STYLES
/* The two smaller PIXEL PERFECT steps (the Vita's X2 and 1:1, the Wii U's X3 and X2) apply to
 * play only (GM_INGAME and the title screen's demos, which run the same handler). Everything
 * else -- the intro, title, file select, the map and pause screens, game over, cutscenes,
 * escapes, credits -- is drawn at the largest step: those are made for the GBA's frame, and
 * smaller they sit small in the middle of the screen. */
int PortWide_DisplayStyle(void) {
    const int style = Port_Config_Get3DSDisplayStyle();
    /* 3 and up: the smaller steps (the PC goes on to 5 and 6, down to X1). */
    if (style < STYLE_PIXEL_PERFECT_SMALLER) return style;
    return gMainGameMode == GM_INGAME || gMainGameMode == GM_DEMO ? style : STYLE_PIXEL_PERFECT;
}
#endif

int PortWide_MarginX(void) {
    if (!ViewActive()) return 0;
#ifdef PORT_WIDE_DYNAMIC
    /* None while the PPU draws (--ppu, F5): it has no margins to show them in. */
    if (!Port_GpuRenderer_IsActive()) return 0;
    int mx, my;
    PortPc_WideMargins(PortWide_DisplayStyle(), &mx, &my);
    return mx;
#elif defined(PORT_WIDE_PLAY_STYLES)
    const int style = PortWide_DisplayStyle();
    if (style == STYLE_PIXEL_PERFECT_SMALLER) return MARGIN_X_PIXEL_PERFECT_SMALLER;
    if (style == STYLE_PIXEL_PERFECT_SMALLEST) return MARGIN_X_PIXEL_PERFECT_SMALLEST;
#else
    const int style = Port_Config_Get3DSDisplayStyle();
#endif
#ifndef PORT_WIDE_DYNAMIC
    return style == STYLE_PIXEL_PERFECT ? MARGIN_X_PIXEL_PERFECT : MARGIN_X_SCALED;
#endif
}

int PortWide_MarginY(void) {
    if (!ViewActive()) return 0;
#ifdef PORT_WIDE_DYNAMIC
    /* None while the PPU draws (--ppu, F5): it has no margins to show them in. */
    if (!Port_GpuRenderer_IsActive()) return 0;
    int mx, my;
    PortPc_WideMargins(PortWide_DisplayStyle(), &mx, &my);
    return my;
#elif defined(PORT_WIDE_PLAY_STYLES)
    const int style = PortWide_DisplayStyle();
    if (style == STYLE_PIXEL_PERFECT_SMALLER) return MARGIN_Y_PIXEL_PERFECT_SMALLER;
    if (style == STYLE_PIXEL_PERFECT_SMALLEST) return MARGIN_Y_PIXEL_PERFECT_SMALLEST;
#else
    const int style = Port_Config_Get3DSDisplayStyle();
#endif
#ifndef PORT_WIDE_DYNAMIC
    return style == STYLE_PIXEL_PERFECT ? MARGIN_Y_PIXEL_PERFECT : MARGIN_Y_SCALED;
#endif
}

void PortWide_SetFrameDrawn(bool drawn) { sFrameDrawn = drawn; }
bool PortWide_FrameDrawn(void) { return sFrameDrawn; }

/* Gated on the last frame really having been widened, not just on the setting:
 * the renderer leaves some frames plain (haze, windows, the CPU fallback), and
 * a sprite kept alive out in a margin nobody draws would land in the wrong
 * place -- OAM Y/X wrap, so a far-out sprite reads as one on the other side. */
/* Twice the margin: the view slides inside the room, so on the side it slides
 * toward it can reach the margin plus the slide, up to twice the margin. */
/* Only in play. Not in a demo: a projectile kept alive out there can hit what
 * the GBA's would not have, and the recorded inputs would then play out a
 * different run. */
static bool KeepAliveInMargins(void) { return sFrameDrawn && gMainGameMode == GM_INGAME; }
int Port_WideMarginSubPixelX(void) { return KeepAliveInMargins() ? 2 * PortWide_MarginX() * SUB_PIXELS_PER_PIXEL : 0; }
int Port_WideMarginSubPixelY(void) { return KeepAliveInMargins() ? 2 * PortWide_MarginY() * SUB_PIXELS_PER_PIXEL : 0; }

/* ---- OAM position tags ---------------------------------------------------
 * The game's sprite drawers tag each OAM span they emit with the sprite's true
 * screen position (see the callers in src/). Cleared once per frame by
 * SpriteDrawAll_HighPriority, like the other per-slot tags. */
enum { OAM_SLOTS = 128 };
static int16_t sOriginY[OAM_SLOTS], sOriginX[OAM_SLOTS];
static bool sTagged[OAM_SLOTS];

void Port_Wide_BeginFrame(void) {
    for (int i = 0; i < OAM_SLOTS; ++i) sTagged[i] = false;
}

void Port_Wide_NoteSlots(int firstSlot, int endSlot, int originY, int originX) {
    if (firstSlot < 0) firstSlot = 0;
    if (endSlot > OAM_SLOTS) endSlot = OAM_SLOTS;
    for (int s = firstSlot; s < endSlot; ++s) {
        sOriginY[s] = (int16_t)originY;
        sOriginX[s] = (int16_t)originX;
        sTagged[s] = true;
    }
}

/* The renderer draws a merged OAM (port/port_bios.c, Port_Bios_OamMergeTick):
 * each slot is either this frame's entry or one kept from a skipped frame.
 * These are the tags that go with the merged OAM, slot for slot. */
static int16_t sMergedY[OAM_SLOTS], sMergedX[OAM_SLOTS];
static bool sMergedTagged[OAM_SLOTS];

void Port_Wide_MergeTags(const bool* tookLive) {
    for (int s = 0; s < OAM_SLOTS; ++s) {
        if (!tookLive[s]) continue;
        sMergedY[s] = sOriginY[s];
        sMergedX[s] = sOriginX[s];
        sMergedTagged[s] = sTagged[s];
    }
}

bool PortWide_SlotOrigin(int oamIndex, int* outY, int* outX) {
    if (oamIndex < 0 || oamIndex >= OAM_SLOTS || !sMergedTagged[oamIndex]) return false;
    *outY = sMergedY[oamIndex];
    *outX = sMergedX[oamIndex];
    return true;
}
