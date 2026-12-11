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
 * L and R the shoulders, the left stick the d-pad. Until the Vita has the
 * options screen, two combos (not passed to the game): L+R+SELECT switches
 * between the GPU renderer and the software PPU, L+R+START between ORIGINAL
 * and WIDE. The pace is the display's:
 * the display queue waits for the vertical blank (60 Hz; the GBA runs 59.73). */
#include "frontend_pc.h"

#include "types.h" /* before the system headers, as in frontend_sdl.c: it defines the limits */
#include "gba.h"

#include "vita_gxm.h"
#include "port_gpu_vita.h"
#include "port_gpu_renderer.h"

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>

#include <stdio.h>

static bool sOpen;
static SceCtrlData sPad;
static unsigned sComboHeld; /* the combo buttons already acted on, until released */

extern void Port_Config_Cycle3DSAspectRatio(void);

bool Frontend_Open(int scale, int layout) {
    (void)scale;
    (void)layout;
    SDL_SetMainReady();
    if (!VitaGxm_Init()) {
        fprintf(stderr, "[VITA] The GPU did not start\n");
        return false;
    }
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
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
bool Frontend_TakeLayoutChanged(void) { return false; }
bool Frontend_ShowsBottom(void) { return false; }
void Frontend_PumpTouch(void) {}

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
    (void)bottom;
    if (!sOpen) return;
    LogPace(top == NULL);
    if (top) {
        PortGpuVita_DrawSoftFrame(top);
    } else {
        Port_GpuRenderer_DrawFrame(); /* opens the display scene itself */
        if (!VitaGxm_InDisplayScene()) PortGpuVita_DrawSoftFrame(NULL);
    }
    VitaGxm_EndDisplay();
    PortGpuVita_TakeShot();
}
