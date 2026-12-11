/* frontend_pc.h on the PS Vita (docs/gpu-renderer-common.md, step 6): the
 * screen through SceGxm (vita_gxm.c), the buttons through sceCtrl. SDL is only
 * the sound here (audio_pc.c).
 *
 * A frame comes either from the software PPU (a 240x160 picture, drawn scaled)
 * or from the GPU renderer (top == NULL in Frontend_PresentAndPace: the frame
 * was collected, port_gpu_vita.c draws it). Both put the GBA frame on the same
 * rectangle (PortGpuVita_FrameRect), so switching between them moves nothing.
 *
 * Buttons by position, as on the GBA: Circle (right) is A, Cross (below) is B,
 * L and R the shoulders, the left stick the d-pad. Two combos (not passed to
 * the game): L+R+SELECT switches between the GPU renderer and the software PPU,
 * L+R+START between ORIGINAL and WIDE.
 *
 * The options: a tap in the bottom-right corner of the touch screen opens the
 * 3DS's bottom-screen UI (port/ui, 320x240) over the game, twice the size, on
 * its OPTIONS tab the first time; the game waits meanwhile (Frontend_HoldsGame).
 * A tap outside it, or Cross, closes it. The pace is the display's:
 * the display queue waits for the vertical blank (60 Hz; the GBA runs 59.73). */
#include "frontend_pc.h"

#include "types.h" /* before the system headers, as in frontend_sdl.c: it defines the limits */
#include "gba.h"

#include "vita_gxm.h"
#include "port_gpu_vita.h"
#include "port_gpu_renderer.h"

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "port_bottom_ui.h"

#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/kernel/processmgr.h>

#include <stdio.h>

static bool sOpen;
static SceCtrlData sPad;
static unsigned sComboHeld; /* the combo buttons already acted on, until released */

extern void Port_Config_Cycle3DSAspectRatio(void);

/* The options overlay: the 320x240 UI at twice its size, centred. */
enum {
    OVERLAY_SCALE = 2,
    OVERLAY_W = 320 * OVERLAY_SCALE,
    OVERLAY_H = 240 * OVERLAY_SCALE,
    OVERLAY_X = (VITA_GXM_DISPLAY_W - OVERLAY_W) / 2,
    OVERLAY_Y = (VITA_GXM_DISPLAY_H - OVERLAY_H) / 2,
    CORNER = 96, /* the corner that opens it, in screen pixels */
};
static bool sOverlayOpen, sOverlayOpened, sLayoutChanged;
static bool sTouchDown;          /* a finger on the front panel */
static bool sTouchIgnored;       /* that press opens or closes the overlay: not the UI's */
static bool sTouchNew, sTouchReleased;
static int sTouchX, sTouchY;     /* in the UI's 320x240 */
static unsigned sSwallowed;      /* buttons held when the overlay closed, kept from the game until released */

static void OpenOverlay(void) {
    if (!sOverlayOpened) Port_BottomUI_SetTab(BOTTOM_TAB_OPTIONS);
    sOverlayOpened = true;
    sOverlayOpen = true;
    sLayoutChanged = true;
}

static void CloseOverlay(unsigned heldButtons) {
    sOverlayOpen = false;
    sSwallowed = heldButtons;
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
            sTouchIgnored = true;
            CloseOverlay(buttons);
        } else {
            sTouchNew = true;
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
    static const struct { unsigned button; uint16_t key; } kMap[] = {
        { SCE_CTRL_CIRCLE, KEY_A },   { SCE_CTRL_CROSS, KEY_B },     { SCE_CTRL_SELECT, KEY_SELECT },
        { SCE_CTRL_START, KEY_START }, { SCE_CTRL_RIGHT, KEY_RIGHT }, { SCE_CTRL_LEFT, KEY_LEFT },
        { SCE_CTRL_UP, KEY_UP },       { SCE_CTRL_DOWN, KEY_DOWN },   { SCE_CTRL_RTRIGGER, KEY_R },
        { SCE_CTRL_LTRIGGER, KEY_L },
    };
    const int kDeadZone = 48; /* of 128 */
    uint16_t keys = 0;
    (void)quit;
    if (!sOpen) return 0;
    if (sceCtrlPeekBufferPositive(0, &sPad, 1) < 0) return 0;
    unsigned buttons = sPad.buttons;
    PollTouch(buttons);
    if (sOverlayOpen && (buttons & SCE_CTRL_CROSS)) CloseOverlay(buttons);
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
            fprintf(stderr, "[VITA] aspect cycled\n");
        }
        sComboHeld |= buttons & (SCE_CTRL_SELECT | SCE_CTRL_START);
        buttons &= ~(unsigned)(SCE_CTRL_SELECT | SCE_CTRL_START);
    }
    sComboHeld &= sPad.buttons;
    for (size_t i = 0; i < sizeof(kMap) / sizeof(kMap[0]); ++i)
        if (buttons & kMap[i].button) keys |= kMap[i].key;
    if ((int)sPad.lx < 128 - kDeadZone) keys |= KEY_LEFT;
    if ((int)sPad.lx > 128 + kDeadZone) keys |= KEY_RIGHT;
    if ((int)sPad.ly < 128 - kDeadZone) keys |= KEY_UP;
    if ((int)sPad.ly > 128 + kDeadZone) keys |= KEY_DOWN;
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
    }
    sTouchReleased = false;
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
