/* frontend_pc.h on the PS Vita (docs/gpu-renderer-common.md, step 6): the
 * screen through SceGxm (vita_gxm.c), the buttons through sceCtrl. SDL is only
 * the sound here (audio_pc.c).
 *
 * A frame comes either from the software PPU (a 240x160 picture, drawn scaled)
 * or from the GPU renderer (top == NULL in Frontend_PresentAndPace: the frame
 * was collected, port_gpu_vita.c draws it). Both put the GBA frame on the same
 * rectangle (PortGpuVita_FrameRect), so switching between them moves nothing.
 *
 * Buttons: the accept button (Circle or Cross, the system's choice until OPTIONS >
 * CONTROLS > CONFIRM changes it) is A, the other B, the rest through the player's
 * mapping (port/port_input.c); the left stick is the d-pad. Two combos (not passed to
 * the game): L+R+SELECT switches between the GPU renderer and the software PPU,
 * L+R+START between ORIGINAL and WIDE.
 *
 * The options: a tap in the bottom-right corner of the touch screen opens the
 * 3DS's bottom-screen UI (port/ui, 320x240) over the game, twice the size, on
 * its OPTIONS tab the first time; the game waits meanwhile (Frontend_HoldsGame).
 * It works by touch or by buttons (Port_BottomUI_Nav*): the d-pad or the stick
 * moves the focus, the accept button presses, L and R change tab, the other one goes back (the
 * screen's CLOSE / BACK, or closes the overlay), START closes it; on the map,
 * which has no controls, the d-pad scrolls. A tap outside it closes it too.
 * The pace is the display's:
 * the display queue waits for the vertical blank (60 Hz; the GBA runs 59.73). */
#include "frontend_pc.h"

#include "types.h" /* before the system headers, as in frontend_sdl.c: it defines the limits */
#include "gba.h"

#include "vita_gxm.h"
#include "port_input.h"
#include "port_gpu_vita.h"
#include "port_gpu_renderer.h"

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "port_bottom_ui.h"
#include "port_updater_3ds.h"

#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/processmgr.h>

#include <stdio.h>

static bool sOpen;
static SceCtrlData sPad;
static unsigned sComboHeld; /* the combo buttons already acted on, until released */

extern void Port_Config_Cycle3DSAspectRatio(void);
extern int Port_Config_GetCstickMode(void);
extern void Port_Config_Save(void);
extern void PortServicesPc_LoadConfig(void); /* port_services_pc.c */
extern bool PortServicesPc_ConfirmCross(void);  /* Cross accepts, Circle goes back (OPTIONS > CONTROLS) */
#define VITA_ACCEPT (PortServicesPc_ConfirmCross() ? SCE_CTRL_CROSS : SCE_CTRL_CIRCLE)
#define VITA_BACK (PortServicesPc_ConfirmCross() ? SCE_CTRL_CIRCLE : SCE_CTRL_CROSS)

/* The options overlay: the 320x240 UI at twice its size, centred. */
enum {
    OVERLAY_SCALE = 2,
    OVERLAY_W = 320 * OVERLAY_SCALE,
    OVERLAY_H = 240 * OVERLAY_SCALE,
    OVERLAY_X = (VITA_GXM_DISPLAY_W - OVERLAY_W) / 2,
    OVERLAY_Y = (VITA_GXM_DISPLAY_H - OVERLAY_H) / 2,
    CORNER = 96, /* the corner that opens it, in screen pixels */
};
static bool sOverlayOpen, sLayoutChanged;
static bool sTouchDown;          /* a finger on the front panel */
static bool sTouchIgnored;       /* that press opens or closes the overlay: not the UI's */
static bool sTouchNew, sTouchReleased;
static int sTouchX, sTouchY;     /* in the UI's 320x240 */
static unsigned sSwallowed;      /* buttons held when the overlay closed, kept from the game until released */
static unsigned sNavPrev;        /* the buttons of the last poll, while the overlay is open */
static int sNavRepeat;           /* frames until a held direction moves the focus again */
static bool sVirtDown, sVirtNew, sVirtReleased; /* the touch Circle or the map scroll makes */
static float sVirtX, sVirtY;

static void OpenOverlay(void) {
    sOverlayOpen = true;
    sLayoutChanged = true;
}

static void CloseOverlay(unsigned heldButtons) {
    sOverlayOpen = false;
    Port_Config_Save(); /* the tab it was on, and anything the UI did not save itself */
    sSwallowed = heldButtons;
    if (sVirtDown) Port_BottomUI_TouchReleased();
    sVirtDown = sVirtNew = sVirtReleased = false;
}

/* The overlay's buttons (see the top of the file). */
static void NavButtons(unsigned buttons) {
    unsigned dir = buttons & (SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT);
    if (sPad.lx < 128 - 64) dir |= SCE_CTRL_LEFT;
    if (sPad.lx > 128 + 64) dir |= SCE_CTRL_RIGHT;
    if (sPad.ly < 128 - 64) dir |= SCE_CTRL_UP;
    if (sPad.ly > 128 + 64) dir |= SCE_CTRL_DOWN;
    const unsigned fresh = buttons & ~sNavPrev;
    sNavPrev = buttons;
    int fx, fy;
    const bool haveControls = Port_BottomUI_NavFocus(&fx, &fy);

    if (fresh & SCE_CTRL_START) {
        CloseOverlay(buttons);
        return;
    }
    if (fresh & VITA_BACK) {
        if (!Port_BottomUI_NavBack()) CloseOverlay(buttons);
        return;
    }
    if (fresh & SCE_CTRL_LTRIGGER) Port_BottomUI_NavTab(-1);
    if (fresh & SCE_CTRL_RTRIGGER) Port_BottomUI_NavTab(+1);

    if (!haveControls && Port_BottomUI_GetTab() == BOTTOM_TAB_MAP) {
        /* The map: a held direction drags it, as a finger would the other way. */
        if (dir) {
            if (!sVirtDown) {
                sVirtDown = sVirtNew = true;
                sVirtX = 160.0f;
                sVirtY = 130.0f;
            }
            sVirtX -= (dir & SCE_CTRL_RIGHT) ? 3.0f : (dir & SCE_CTRL_LEFT) ? -3.0f : 0.0f;
            sVirtY -= (dir & SCE_CTRL_DOWN) ? 3.0f : (dir & SCE_CTRL_UP) ? -3.0f : 0.0f;
        } else if (sVirtDown) {
            sVirtDown = false;
            sVirtReleased = true;
        }
        return;
    }

    if (dir) {
        if (sNavRepeat <= 0) {
            Port_BottomUI_NavMove((dir & SCE_CTRL_RIGHT) ? 1 : (dir & SCE_CTRL_LEFT) ? -1 : 0,
                                  (dir & SCE_CTRL_DOWN) ? 1 : (dir & SCE_CTRL_UP) ? -1 : 0);
            sNavRepeat = (sNavRepeat < 0) ? 6 : 18; /* a first step, then a pause, then steady */
        } else {
            --sNavRepeat;
            if (sNavRepeat == 0) sNavRepeat = -1;
        }
    } else {
        sNavRepeat = 0;
    }

    /* The accept button: a finger on the focused control while it is held. */
    if ((buttons & VITA_ACCEPT) && haveControls) {
        if (!sVirtDown) {
            sVirtDown = sVirtNew = true;
            sVirtX = (float)fx;
            sVirtY = (float)fy;
        }
    } else if (sVirtDown) {
        sVirtDown = false;
        sVirtReleased = true;
    }
}

/* The front panel: 1920x1088 for the 960x544 screen. */
static void PollTouch(unsigned buttons) {
    SceTouchData t;
    const bool down = sceTouchPeek(SCE_TOUCH_PORT_FRONT, &t, 1) >= 0 && t.reportNum > 0;
    const int x = down ? t.report[0].x / 2 : 0, y = down ? t.report[0].y / 2 : 0;
    const bool inOverlay = x >= OVERLAY_X && x < OVERLAY_X + OVERLAY_W && y >= OVERLAY_Y && y < OVERLAY_Y + OVERLAY_H;
    if (down && !sTouchDown) { /* a new press */
        sTouchIgnored = false;
        if (!sOverlayOpen) {
            sTouchIgnored = true;
            if (x >= VITA_GXM_DISPLAY_W - CORNER && y >= VITA_GXM_DISPLAY_H - CORNER) OpenOverlay();
        } else if (!inOverlay) {
        Port_BottomUI_NavHide();
            sTouchIgnored = true;
            CloseOverlay(buttons);
        } else {
            sTouchNew = true;
            Port_BottomUI_NavHide();
        }
    }
    if (down && !sTouchIgnored && sOverlayOpen) {
        sTouchX = (x - OVERLAY_X) / OVERLAY_SCALE;
        sTouchY = (y - OVERLAY_Y) / OVERLAY_SCALE;
        if (sTouchX < 0) sTouchX = 0;
        if (sTouchX > 319) sTouchX = 319;
        if (sTouchY < 0) sTouchY = 0;
        if (sTouchY > 239) sTouchY = 239;
    }
    if (!down && sTouchDown && !sTouchIgnored) sTouchReleased = true;
    sTouchDown = down;
}

bool Frontend_Open(int scale, int layout) {
    (void)scale;
    (void)layout;
    SDL_SetMainReady();
    if (!VitaGxm_Init()) {
        fprintf(stderr, "[VITA] The GPU did not start\n");
        return false;
    }
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    Port_BottomUI_SetTab(BOTTOM_TAB_OPTIONS); /* the first time; mzm-vita.ini keeps the last one */
    PortServicesPc_LoadConfig();
    {
        /* states/, update/, debug/ under ux0:data/mzm (port/port_paths.h). */
        extern int Port_Paths_Ensure(void);
        Port_Paths_Ensure();
    }
    /* The GPU renderer: frames it can draw go through it, the rest through the PPU. */
    if (Port_GpuRenderer_Init()) Port_GpuRenderer_SetActive(true);
    else fprintf(stderr, "[VITA] The GPU renderer did not start; every frame comes from the PPU\n");
    sOpen = true;
    return true;
}

void Frontend_Close(void) {
    if (!sOpen) return;
    Port_GpuRenderer_Shutdown();
    VitaGxm_Shutdown();
    sOpen = false;
}

uint16_t Frontend_Poll(bool* quit) {
    /* The remappable buttons by slot (port/port_input.h): the 3DS's, by position, except that A
     * and B are the accept and back buttons the player chose (Circle and Cross either way). */
    const unsigned kSlotButtons[PORT_INPUT_SLOTS] = {
        VITA_ACCEPT, VITA_BACK, SCE_CTRL_TRIANGLE, SCE_CTRL_SQUARE, SCE_CTRL_LTRIGGER,
        SCE_CTRL_RTRIGGER, 0, 0, SCE_CTRL_START, SCE_CTRL_SELECT,
    };
    static uint32_t sPrevSlots;
    const int kDeadZone = 48; /* of 128 */
    uint16_t keys = 0;
    (void)quit;
    if (!sOpen) return 0;
    if (sceCtrlPeekBufferPositive(0, &sPad, 1) < 0) return 0;
    unsigned buttons = sPad.buttons;
    {
        /* The updater's questions (a new version, restart now?) are drawn in the overlay:
         * it opens by itself when one comes up. Once: closing it leaves the question there. */
        static UpdaterPrompt sPrevPrompt = UPDATER_PROMPT_NONE;
        const UpdaterPrompt prompt = Port_Updater_GetPrompt();
        if (prompt != sPrevPrompt && prompt != UPDATER_PROMPT_NONE && !sOverlayOpen) OpenOverlay();
        sPrevPrompt = prompt;
        /* The same for the one-time question about the WIDE view's generated art (WIDE or
         * WIDE + AI), the first time WIDE is on. */
        extern bool Port_Config_WideAiQuestionDue(void);
        static bool sPrevWideAiDue;
        const bool wideAiDue = Port_Config_WideAiQuestionDue();
        if (wideAiDue && !sPrevWideAiDue && !sOverlayOpen) OpenOverlay();
        sPrevWideAiDue = wideAiDue;
    }
    PollTouch(buttons);
    if (sOverlayOpen) NavButtons(buttons);
    else sNavPrev = buttons;
    sSwallowed &= buttons;
    if (sOverlayOpen) return 0;
    buttons &= ~sSwallowed;
    if ((buttons & SCE_CTRL_LTRIGGER) && (buttons & SCE_CTRL_RTRIGGER)) {
        const unsigned fresh = buttons & ~sComboHeld;
        if (fresh & SCE_CTRL_SELECT) {
            Port_GpuRenderer_SetActive(!Port_GpuRenderer_IsActive());
            fprintf(stderr, "[VITA] GPU renderer %s\n", Port_GpuRenderer_IsActive() ? "on" : "off");
        }
        if (fresh & SCE_CTRL_START) {
            Port_Config_Cycle3DSAspectRatio();
            Port_Config_Save();
            fprintf(stderr, "[VITA] aspect cycled\n");
        }
        sComboHeld |= buttons & (SCE_CTRL_SELECT | SCE_CTRL_START);
        buttons &= ~(unsigned)(SCE_CTRL_SELECT | SCE_CTRL_START);
    }
    sComboHeld &= sPad.buttons;

    /* The directions: the d-pad and the left stick, always movement. */
    if (buttons & SCE_CTRL_RIGHT) keys |= KEY_RIGHT;
    if (buttons & SCE_CTRL_LEFT) keys |= KEY_LEFT;
    if (buttons & SCE_CTRL_UP) keys |= KEY_UP;
    if (buttons & SCE_CTRL_DOWN) keys |= KEY_DOWN;
    if ((int)sPad.lx < 128 - kDeadZone) keys |= KEY_LEFT;
    if ((int)sPad.lx > 128 + kDeadZone) keys |= KEY_RIGHT;
    if ((int)sPad.ly < 128 - kDeadZone) keys |= KEY_UP;
    if ((int)sPad.ly > 128 + kDeadZone) keys |= KEY_DOWN;
    /* The right stick, as the 3DS's C-stick (OPTIONS > CONTROLS): 1 aims (up / down), 2 moves
     * (left / right), 3 does both. */
    {
        const int mode = Port_Config_GetCstickMode();
        if (mode & 2) {
            if ((int)sPad.rx < 128 - kDeadZone) keys |= KEY_LEFT;
            if ((int)sPad.rx > 128 + kDeadZone) keys |= KEY_RIGHT;
        }
        if (mode & 1) {
            if ((int)sPad.ry < 128 - kDeadZone) keys |= KEY_UP;
            if ((int)sPad.ry > 128 + kDeadZone) keys |= KEY_DOWN;
        }
    }
    /* The rest through the player's mapping and the assists (port/port_input.c). */
    uint32_t slots = 0;
    for (int i = 0; i < PORT_INPUT_SLOTS; ++i)
        if (kSlotButtons[i] && (buttons & kSlotButtons[i])) slots |= 1u << i;
    keys = PortInput_ApplyMapping(keys, slots, slots & ~sPrevSlots);
    sPrevSlots = slots;
    return keys;
}

bool Frontend_DebugComboHeld(void) { return false; }
bool Frontend_TakeLayoutChanged(void) {
    const bool changed = sLayoutChanged;
    sLayoutChanged = false;
    return changed;
}

bool Frontend_ShowsBottom(void) { return sOverlayOpen; }
bool Frontend_HoldsGame(void) { return sOverlayOpen; }

void Frontend_PumpTouch(void) {
    if (!sOverlayOpen) {
        sTouchNew = sTouchReleased = false;
        return;
    }
    if (sTouchDown && !sTouchIgnored) {
        Port_BottomUI_HandleTouchDrag(sTouchX, sTouchY, sTouchNew);
        sTouchNew = false;
    } else if (sTouchReleased) {
        Port_BottomUI_TouchReleased();
    } else if (sVirtDown) {
        Port_BottomUI_HandleTouchDrag((int)sVirtX, (int)sVirtY, sVirtNew);
        sVirtNew = false;
    } else if (sVirtReleased) {
        Port_BottomUI_TouchReleased();
    }
    sTouchReleased = sVirtReleased = false;
}

/* Every 300 frames, to the log: how long they took and how many the GPU drew. */
static void LogPace(bool gpu) {
    static unsigned sFrames, sGpuFrames;
    static SceUInt64 sStart;
    const SceUInt64 now = sceKernelGetProcessTimeWide();
    if (sFrames == 0) sStart = now;
    ++sFrames;
    if (gpu) ++sGpuFrames;
    if (sFrames == 301) {
        const double ms = (double)(now - sStart) / 1000.0;
        fprintf(stderr, "[VITA] 300 frames in %.0f ms (%.1f fps), %u by the GPU\n", ms, 300000.0 / ms, sGpuFrames);
        sFrames = 0;
        sGpuFrames = 0;
    }
}

void Frontend_PresentAndPace(const uint32_t* top, const uint32_t* bottom) {
    if (!sOpen) return;
    LogPace(top == NULL);
    if (top) {
        PortGpuVita_DrawSoftFrame(top);
    } else {
        Port_GpuRenderer_DrawFrame(); /* opens the display scene itself */
        if (!VitaGxm_InDisplayScene()) PortGpuVita_DrawSoftFrame(NULL);
    }
    if (bottom) {
        static const float kDim[4] = { 0.0f, 0.0f, 0.0f, 0.6f };
        VitaGxm_ClipNone();
        VitaGxm_FillRect(0.0f, 0.0f, (float)VITA_GXM_DISPLAY_W, (float)VITA_GXM_DISPLAY_H, kDim);
        VitaGxm_DrawSoftFrame(bottom, 320, 240, (float)OVERLAY_X, (float)OVERLAY_Y, (float)OVERLAY_W, (float)OVERLAY_H);
    }
    VitaGxm_EndDisplay();
    PortGpuVita_TakeShot();
}
