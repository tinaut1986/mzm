/* PC versions of the 3DS services the bottom-screen UI (port/ui/port_bottom_ui.c)
 * calls. The declarations are the 3DS headers in platform/3ds/source.
 *
 * - Settings (Port_Config_*) are kept in memory so the Options tab responds;
 *   the 3DS display ones change nothing here. The PS Vita keeps them in
 *   VITA_DATA_DIR/mzm-vita.ini and the Wii U in WIIU_DATA_DIR/mzm-wiiu.ini
 *   (PortServicesPc_LoadConfig at start, Port_Config_Save after each change);
 *   The PC with the GPU renderer keeps them in mzm-pc.ini next to the binary, but only for a
 *   run someone plays (gPcOptions.settingsPath, main_pc.c): a replay, a trace or a picture run
 *   never reads or writes it, so it never depends on a settings file.
 * - Save states (the Vita, Linux), RetroAchievements and the updater (the Vita, the Wii U's
 *   updater, Linux with PORT_PC_NET) run the 3DS's code or port_updater_console.c; elsewhere,
 *   and FTP and the DSP firmware prompt everywhere, they report "not available" / idle, so the
 *   UI shows them disabled or empty instead of acting.
 * - The gameplay helpers (auto bomb, ...) keep their switch; the 3DS hooks
 *   that use them are not part of this build.
 *
 * A Wii U frontend can start from this file and replace stubs one by one. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "port_ui_platform.h"
#include "platform_pc_options.h"
#include "port_trace_pc.h"
#include "port_save_state.h"
#include "port_updater_3ds.h"
#include "port_retroachievements_3ds.h"
#include "port_dsp_firm_prompt_3ds.h"

#ifndef PC_NO_SDL
#define SDL_MAIN_HANDLED
#include <SDL.h>
#endif

/* ---- port_ui_platform.h ------------------------------------------------------ */

/* A run fed by a replay or writing a trace has to give the same bottom screen
 * on every host and at any hour: its clock, timer and battery come from the
 * frame count (a GBA frame is 280896 cycles of 16.78 MHz), not the machine. */
static bool FrameClock(void) {
    return Trace_HasReplay() || Trace_LogEnabled();
}

static uint64_t FrameMs(void) {
    return (uint64_t)Platform_PC_CurrentFrame() * 280896u * 1000u / 16777216u;
}

#ifdef PC_NO_SDL
/* Builds without SDL (the headless PowerPC one): a monotonic clock, no battery. */
uint64_t PortUi_NowMs(void) {
    struct timespec ts;
    if (FrameClock()) return FrameMs();
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

bool PortUi_PollBattery(PortUiBatteryReading* out) {
    (void)out;
    return false;
}
#else
uint64_t PortUi_NowMs(void) { return FrameClock() ? FrameMs() : SDL_GetTicks64(); }

bool PortUi_PollBattery(PortUiBatteryReading* out) {
    int percent = -1;
    SDL_PowerState state;
    if (FrameClock()) return false;
    state = SDL_GetPowerInfo(NULL, &percent);
    if (state == SDL_POWERSTATE_UNKNOWN || state == SDL_POWERSTATE_NO_BATTERY || percent < 0) return false;
    out->percent = percent > 100 ? 100 : percent;
    out->level = (uint8_t)((out->percent + 10) / 20);
    out->charging = (state == SDL_POWERSTATE_CHARGING);
    out->plugged = (state != SDL_POWERSTATE_ON_BATTERY);
    return true;
}
#endif

int PortUi_WifiStrength(void) { return 3; }
/* The options OPTIONS > DISPLAY offers; the others are left off the page. The PS Vita draws
 * the game itself (port_gpu_vita.c): no GBA colour, grid, vignette, top-border HUD, GBA frame
 * or frame pacing there yet; its SHOW FPS box is frontend_vita.c's. The PC keeps them all, so
 * its bottom screen stays what the 3DS shows. */
bool PortUi_DisplayOptionUsable(int cell) {
#ifdef PORT_PC_GL
    /* A played run (the options overlay, frontend_sdl.c): LANGUAGE, ASPECT, STYLE and HIDE
     * SPOILERS. The GPU renderer draws none of the 3DS's GBA colour, grid, vignette, top-border HUD
     * or GBA frame, and the window's own pace is the display's. The reference runs keep the
     * 3DS's page, so their bottom-screen pictures stay what they were. */
    if (gPcOptions.settingsPath) return cell <= 2 || cell == 5;
#endif
#ifdef __vita__
    /* Not AUTO-HIDE HUD (4): it hides the top screen's HUD while the bottom screen shows the
     * same, and the Vita has one screen (src/hud.c only reads it on the 3DS, so the Vita's HUD
     * is always on). */
    return cell <= 5 && cell != 4;
#else
    (void)cell;
    return true;
#endif
}

#ifdef __vita__
#include <psp2/apputil.h>
#include <psp2/system_param.h>
/* Which of Circle and Cross accepts in menus (OPTIONS > CONTROLS > CONFIRM): -1 until chosen,
 * then the system's own setting (the Vita's enter button) until the player swaps it. */
static int sConfirmCross = -1;
bool PortServicesPc_ConfirmCross(void) {
    if (sConfirmCross < 0) {
        SceAppUtilInitParam init;
        SceAppUtilBootParam boot;
        int enter = SCE_SYSTEM_PARAM_ENTER_BUTTON_CIRCLE;
        memset(&init, 0, sizeof(init));
        memset(&boot, 0, sizeof(boot));
        sceAppUtilInit(&init, &boot); /* may already be done: fine either way */
        if (sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_ENTER_BUTTON, &enter) < 0) enter = SCE_SYSTEM_PARAM_ENTER_BUTTON_CIRCLE;
        sConfirmCross = enter == SCE_SYSTEM_PARAM_ENTER_BUTTON_CROSS ? 1 : 0;
    }
    return sConfirmCross != 0;
}
int PortUi_ConfirmGlyph(void) { return PortServicesPc_ConfirmCross() ? 2 : 1; }
void Port_Config_Save(void); /* below */
void PortUi_ToggleConfirm(void) {
    sConfirmCross = PortServicesPc_ConfirmCross() ? 0 : 1;
    Port_Config_Save();
}
#else
int PortUi_ConfirmGlyph(void) { return 0; }
void PortUi_ToggleConfirm(void) {}
#endif

/* The Vita's buttons by slot (frontend_vita.c): the 3DS's by position, no ZL / ZR, the right
 * stick for the C-stick. */
const char* PortUi_RemapSlotName(int slot) {
#ifdef __vita__
    static const char* const kNames[11] = { "CIRCLE", "CROSS", "TRIANGLE", "SQUARE", "L", "R",
                                            "(NO ZL)", "(NO ZR)", "START", "SELECT", "RIGHT STICK" };
    if (slot == 0 || slot == 1) return kNames[slot ^ (PortServicesPc_ConfirmCross() ? 1 : 0)];
    return (slot >= 0 && slot < 11) ? kNames[slot] : NULL;
#elif defined(PORT_PC_GL)
    /* A controller's buttons (an Xbox pad's names, a Steam Deck's L1 / R1 / L2 / R2), the
     * keyboard's in brackets (frontend_sdl.c). */
    static const char* const kNames[11] = { "A (Z)", "B (X)", "X (C)", "Y (V)", "L1 (A)", "R1 (S)",
                                            "L2 (Q)", "R2 (W)", "START (ENTER)", "SELECT (BKSP)", "RIGHT STICK" };
    return (slot >= 0 && slot < 11) ? kNames[slot] : NULL;
#else
    (void)slot;
    return NULL;
#endif
}
bool PortUi_SingleScreen(void) {
#ifdef __vita__
    return true;
#else
    return false;
#endif
}

bool PortUi_RemapSlotUsable(int slot) {
#ifdef __vita__
    return slot != 6 && slot != 7;
#else
    (void)slot;
    return true;
#endif
}
int PortUi_RemapSlotGlyph(int slot) {
#ifdef __vita__
    /* Circle, Cross, Triangle, Square; slots A and B are the accept and back buttons */
    if (slot == 0 || slot == 1) return 1 + (slot ^ (PortServicesPc_ConfirmCross() ? 1 : 0));
    return (slot >= 0 && slot < 4) ? slot + 1 : 0;
#else
    (void)slot;
    return 0;
#endif
}

bool PortUi_LocalTime(time_t t, struct tm* out) {
    if (FrameClock()) {
        /* 12:00:00 when the run starts. */
        uint64_t seconds = FrameMs() / 1000u;
        memset(out, 0, sizeof(*out));
        out->tm_sec = (int)(seconds % 60u);
        out->tm_min = (int)(seconds / 60u % 60u);
        out->tm_hour = (int)((12u + seconds / 3600u) % 24u);
        out->tm_mday = 1;
        out->tm_year = 100;
        return true;
    }
#ifdef _WIN32
    return localtime_s(out, &t) == 0;
#else
    return localtime_r(&t, out) != NULL;
#endif
}

/* ---- System / renderer ---------------------------------------------------------- */

bool Platform3DS_IsNew3DS(void) { return true; }
#ifdef __vita__
/* The DEBUG page's FPS and RENDER: the Vita's frames are measured (frontend_vita.c) and all drawn
 * by the GPU renderer. */
double Port_PPU_3DS_CurrentFps(void) {
    extern float Frontend_Vita_Fps(void);
    return (double)Frontend_Vita_Fps();
}
bool Port_PPU_3DS_LastFrameUsedGpu(void) { return true; }
const char* PortUi_SystemName(void) { return "PS VITA"; }
#else
double Port_PPU_3DS_CurrentFps(void) { return 60.0; }
bool Port_PPU_3DS_LastFrameUsedGpu(void) { return false; }
#ifdef __WIIU__
const char* PortUi_SystemName(void) { return "WII U"; }
#else
const char* PortUi_SystemName(void) { return "PC"; }
#endif
#endif
#if defined(__vita__) || defined(__WIIU__)
/* The web guide (docs/web-guide.md): the 3DS's server, over web_guide_pc.c. */
#include "port_web_guide_server.h"
static bool sWebGuide;
void Port_Config_Save(void); /* below */
bool PortUi_WebGuideUsable(void) { return true; }
bool PortUi_WebGuideOn(void) { return sWebGuide; }
void PortUi_ToggleWebGuide(void) {
    sWebGuide = !sWebGuide;
    Port_Config_Save();
}
bool PortUi_WebGuideAddress(char* out, unsigned cap) { return WebGuide_Address(out, cap); }
#else
/* The PC has no web guide: no button. */
bool PortUi_WebGuideUsable(void) { return false; }
bool PortUi_WebGuideOn(void) { return false; }
void PortUi_ToggleWebGuide(void) {}
bool PortUi_WebGuideAddress(char* out, unsigned cap) {
    if (cap > 0) out[0] = '\0';
    return false;
}
#endif
bool PlatformGpu3DS_IsRecording(void) { return false; }
bool PlatformGpu3DS_IsPerfRecording(void) { return false; }
uint32_t PlatformGpu3DS_LastRecTickUs(void) { return 0; }
bool PlatformGpu3DS_RecordingToRam(void) { return false; }

/* ---- Settings ------------------------------------------------------------------- */

static int sFpsPosition, sGbaFxGrade, sGbaFxGrid, sGbaFxVignette, sFramePacing, sCstickMode;
#ifdef __vita__
/* SCALED: the GBA frame at 3.4x fills the Vita's 544 rows (frontend_vita.c). */
static int sAspectRatio = 1, sDisplayStyle = 1;
/* The WIDE art question is asked once, the first time WIDE is on, as on the 3DS
 * (Port_Config_WideAiQuestionDue; frontend_vita.c opens the overlay for it). */
static bool sWideAiAsked = false;
#else
static int sAspectRatio = 1, sDisplayStyle;
static bool sWideAiAsked = true; /* the PC has no one to ask */
#endif
static bool sAutoHideHud, sHideSpoilers, sHudOutside, sGbaBezel, sWideAi;
/* The button mapping (port/port_input.c applies it on the Vita): the 3DS's defaults, by slot. */
#define BUTTON_SLOTS 10
static const int kDefaultButtonMap[BUTTON_SLOTS] = { 4, 3, 1, 2, 6, 7, 6, 7, 8, 5 };
static int sButtonMap[BUTTON_SLOTS] = { 4, 3, 1, 2, 6, 7, 6, 7, 8, 5 };

#if defined(__vita__) || defined(__WIIU__) || defined(PORT_PC_GL)
#include "port_lang.h"
#include "port_bottom_ui.h"
#ifdef PORT_PC_GL
/* NULL for runs that must not depend on a file (main_pc.c): nothing is read or written. */
#define CONFIG_FILE gPcOptions.settingsPath
#define CONFIG_LOG "[PC]"
#define CONFIG_SYSTEM "PC"
#elif defined(__vita__)
#include "vita_support.h"
#define CONFIG_FILE VITA_DATA_DIR "/mzm-vita.ini"
#define CONFIG_LOG "[VITA]"
#define CONFIG_SYSTEM "PS Vita"
#else
#include "wiiu_support.h"
#define CONFIG_FILE WIIU_DATA_DIR "/mzm-wiiu.ini"
#define CONFIG_LOG "[Wii U]"
#define CONFIG_SYSTEM "Wii U"
#endif

#include "port_auto_bomb.h"
#include "port_auto_space_jump.h"
#include "port_charge_pull.h"

static bool sAutoBomb, sAutoSpaceJump, sChargePull; /* copies of the assists' switches, for the file */
#ifdef PORT_PC_GL
/* The window's full screen and the renderer (frontend_sdl.c keeps them; copies for the file). */
static bool sPcFullscreen, sPcGpu = true;
extern bool FrontendSdl_Fullscreen(void);
extern bool FrontendSdl_GpuOn(void);
bool PortServicesPc_SavedFullscreen(void) { return sPcFullscreen; }
bool PortServicesPc_SavedGpu(void) { return sPcGpu; }
#endif
#if defined(__vita__) || defined(PORT_PC_NET)
static bool sRaEnabled, sRaSound = true; /* copies of RetroAchievements' switches, for the file */
#endif

/* Every saved setting: its key and where it lives. */
static int sLanguage = -1, sBottomTab = -1;
static int sBottomTheme; /* 0 MODERN, 1 CLASSIC */
static const struct { const char* key; int* value; } kIntKeys[] = {
    { "language", &sLanguage },          { "aspect_ratio", &sAspectRatio }, { "display_style", &sDisplayStyle },
    { "fps_position", &sFpsPosition },   { "bottom_tab", &sBottomTab },     { "cstick_mode", &sCstickMode },
    { "bottom_theme", &sBottomTheme },
    { "btn_map_a", &sButtonMap[0] },     { "btn_map_b", &sButtonMap[1] },   { "btn_map_x", &sButtonMap[2] },
    { "btn_map_y", &sButtonMap[3] },     { "btn_map_l", &sButtonMap[4] },   { "btn_map_r", &sButtonMap[5] },
    { "btn_map_start", &sButtonMap[8] }, { "btn_map_select", &sButtonMap[9] },
#ifdef __vita__
    { "confirm_cross", &sConfirmCross },
#endif
#ifdef PORT_PC_GL
    { "btn_map_zl", &sButtonMap[6] },    { "btn_map_zr", &sButtonMap[7] },
#endif
};
static const struct { const char* key; bool* value; } kBoolKeys[] = {
    { "auto_hide_hud", &sAutoHideHud }, { "hide_spoilers", &sHideSpoilers },  { "wide_ai", &sWideAi },
    { "wide_ai_asked", &sWideAiAsked }, { "auto_bomb_jump", &sAutoBomb },     { "auto_space_jump", &sAutoSpaceJump },
    { "charge_pull", &sChargePull },
#if defined(__vita__) || defined(__WIIU__)
    { "web_guide", &sWebGuide },
#endif
#if defined(__vita__) || defined(PORT_PC_NET)
    { "ra_enabled", &sRaEnabled },      { "ra_sound", &sRaSound },
#endif
#ifdef PORT_PC_GL
    { "fullscreen", &sPcFullscreen },   { "gpu_renderer", &sPcGpu },
#endif
};

#define CONFIG_KEY_COUNT (sizeof(kIntKeys) / sizeof(kIntKeys[0]) + sizeof(kBoolKeys) / sizeof(kBoolKeys[0]))

/* Every saved value as the file would hold it, the copies refreshed first. */
static void ConfigSnapshot(int* out) {
    size_t n = 0;
    sLanguage = (int)Port_Lang_Get();
    sBottomTab = (int)Port_BottomUI_GetTab();
    sBottomTheme = Port_BottomUI_GetTheme();
    sAutoBomb = Port_AutoBomb_Enabled();
    sAutoSpaceJump = Port_AutoSpaceJump_Enabled();
    sChargePull = Port_ChargePull_Enabled();
#ifdef PORT_PC_GL
    sPcFullscreen = FrontendSdl_Fullscreen();
    sPcGpu = FrontendSdl_GpuOn();
#endif
#if defined(__vita__) || defined(PORT_PC_NET)
    sRaEnabled = Port_RA_IsEnabled();
    sRaSound = Port_RA_GetNotificationSound();
#endif
    for (size_t i = 0; i < sizeof(kIntKeys) / sizeof(kIntKeys[0]); ++i) out[n++] = *kIntKeys[i].value;
    for (size_t i = 0; i < sizeof(kBoolKeys) / sizeof(kBoolKeys[0]); ++i) out[n++] = *kBoolKeys[i].value ? 1 : 0;
}

static int sSavedConfig[CONFIG_KEY_COUNT];
void PortServicesPc_SaveConfigIfChanged(void);
void Port_Config_Save(void);

/* The Wii U's GamePad UI is always open, so no moment like the Vita's overlay closing says
 * "save now": the frontend calls this now and then, and it writes the file when a value
 * moved since the last write. */
void PortServicesPc_SaveConfigIfChanged(void) {
    if (!CONFIG_FILE) return;
    int now[CONFIG_KEY_COUNT];
    ConfigSnapshot(now);
    if (memcmp(now, sSavedConfig, sizeof(now)) != 0) Port_Config_Save();
}

void Port_Config_Save(void) {
    if (!CONFIG_FILE) return;
    ConfigSnapshot(sSavedConfig);
    FILE* f = fopen(CONFIG_FILE, "w");
    if (!f) {
        fprintf(stderr, CONFIG_LOG " cannot write %s\n", CONFIG_FILE);
        return;
    }
    fprintf(f, "# Metroid Zero Mission (" CONFIG_SYSTEM ") settings, written by the game\n");
    for (size_t i = 0; i < sizeof(kIntKeys) / sizeof(kIntKeys[0]); ++i) fprintf(f, "%s=%d\n", kIntKeys[i].key, *kIntKeys[i].value);
    for (size_t i = 0; i < sizeof(kBoolKeys) / sizeof(kBoolKeys[0]); ++i)
        fprintf(f, "%s=%d\n", kBoolKeys[i].key, *kBoolKeys[i].value ? 1 : 0);
#if defined(__vita__) || defined(PORT_PC_NET)
    /* The account: the name and the session token RetroAchievements gave at the login (never
     * the password). */
    fprintf(f, "ra_username=%s\nra_token=%s\n", Port_RA_GetUsername(), Port_RA_GetToken());
#endif
    fclose(f);
}

void PortServicesPc_LoadConfig(void) {
    if (!CONFIG_FILE) return;
    FILE* f = fopen(CONFIG_FILE, "r");
    char line[160];
    sAutoBomb = Port_AutoBomb_Enabled();
    sAutoSpaceJump = Port_AutoSpaceJump_Enabled();
    sChargePull = Port_ChargePull_Enabled();
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char* eq = strchr(line, '=');
        if (line[0] == '#' || !eq) continue;
        *eq = '\0';
#if defined(__vita__) || defined(PORT_PC_NET)
        if (!strcmp(line, "ra_username") || !strcmp(line, "ra_token")) {
            char* value = eq + 1;
            value[strcspn(value, "\r\n")] = '\0';
            if (line[3] == 'u') Port_RA_SetUsername(value);
            else Port_RA_SetToken(value);
            continue;
        }
#endif
        const int v = atoi(eq + 1);
        for (size_t i = 0; i < sizeof(kIntKeys) / sizeof(kIntKeys[0]); ++i)
            if (!strcmp(line, kIntKeys[i].key)) *kIntKeys[i].value = v;
        for (size_t i = 0; i < sizeof(kBoolKeys) / sizeof(kBoolKeys[0]); ++i)
            if (!strcmp(line, kBoolKeys[i].key)) *kBoolKeys[i].value = v != 0;
    }
    fclose(f);
    if (sAspectRatio != 1 && sAspectRatio != 3) sAspectRatio = 1;
#ifdef __vita__
    if (sDisplayStyle < 0 || sDisplayStyle > 4) sDisplayStyle = 1; /* 3, 4: PIXEL PERFECT X2, 1:1 */
#elif defined(PORT_PC_GL)
    if (sDisplayStyle < 0 || sDisplayStyle > 6) sDisplayStyle = 0; /* 3-6: PIXEL PERFECT, 1-4 steps less */
#else
    if (sDisplayStyle < 0 || sDisplayStyle > 4) sDisplayStyle = 0; /* 3, 4: PIXEL PERFECT X3, X2 */
#endif
#if defined(__vita__) || defined(PORT_PC_GL)
    if (sFpsPosition < 0 || sFpsPosition > 4) sFpsPosition = 0;
    if (sCstickMode < 0 || sCstickMode > 3) sCstickMode = 0;
#endif
#ifdef __vita__
    if (sConfirmCross > 1) sConfirmCross = -1;
#endif
    for (int i = 0; i < BUTTON_SLOTS; ++i)
        if (sButtonMap[i] < 0 || sButtonMap[i] > 8) sButtonMap[i] = kDefaultButtonMap[i];
    Port_AutoBomb_SetEnabled(sAutoBomb);
    Port_AutoSpaceJump_SetEnabled(sAutoSpaceJump);
    Port_ChargePull_SetEnabled(sChargePull);
#if defined(__vita__) || defined(PORT_PC_NET)
    /* Port_RA_Init (frontend_vita.c, main_pc.c on the PC; after this) logs in with the saved token when it is on. */
    Port_RA_SetNotificationSound(sRaSound);
    Port_RA_SetEnabled(sRaEnabled);
#endif
#ifdef PORT_PC_GL
    if (gPcOptions.langChoice) sLanguage = -1; /* --text-language wins */
#endif
    if (sLanguage >= 0) Port_Lang_Set((PortTextLanguage)sLanguage);
    if (sBottomTab >= 0 && sBottomTab < BOTTOM_TAB_COUNT) Port_BottomUI_SetTab((PortBottomTab)sBottomTab);
    Port_BottomUI_SetTheme(sBottomTheme);
#ifdef PORT_PC_GL
    {
        /* The window is not open yet: the snapshot would take its full screen and renderer for
         * the file's, which frontend_sdl.c reads next (PortServicesPc_SavedGpu ...). */
        const bool fullscreen = sPcFullscreen, gpu = sPcGpu;
        ConfigSnapshot(sSavedConfig);
        sPcFullscreen = fullscreen;
        sPcGpu = gpu;
    }
#else
    ConfigSnapshot(sSavedConfig);
#endif
}
#else
void Port_Config_Save(void) {}
#endif
bool Port_Config_GetShowFps(void) { return sFpsPosition != 0; }
int Port_Config_GetFpsPosition(void) { return sFpsPosition; }
void Port_Config_CycleFpsPosition(void) { sFpsPosition = (sFpsPosition + 1) % 5; }
bool Port_Config_GetAutoHideHud(void) { return sAutoHideHud; }
void Port_Config_SetAutoHideHud(bool on) { sAutoHideHud = on; }
bool Port_Config_GetHideSpoilers(void) { return sHideSpoilers; }
void Port_Config_SetHideSpoilers(bool on) { sHideSpoilers = on; }
bool Port_Config_GetHudOutside(void) { return sHudOutside; }
void Port_Config_ToggleHudOutside(void) { sHudOutside = !sHudOutside; }
bool Port_Config_GetGbaBezel(void) { return sGbaBezel; }
void Port_Config_ToggleGbaBezel(void) { sGbaBezel = !sGbaBezel; }
int Port_Config_GetGbaFxGrade(void) { return sGbaFxGrade; }
void Port_Config_SetGbaFxGrade(int level) { if (level >= 0 && level < 4) sGbaFxGrade = level; }
int Port_Config_GetGbaFxGrid(void) { return sGbaFxGrid; }
void Port_Config_SetGbaFxGrid(int level) { if (level >= 0 && level < 4) sGbaFxGrid = level; }
int Port_Config_GetGbaFxVignette(void) { return sGbaFxVignette; }
void Port_Config_SetGbaFxVignette(int level) { if (level >= 0 && level < 4) sGbaFxVignette = level; }
int Port_Config_GetFramePacing(void) { return sFramePacing; }
void Port_Config_SetFramePacing(int mode) { if (mode >= 0 && mode < 2) sFramePacing = mode; }
int Port_Config_GetCstickMode(void) { return sCstickMode; }
void Port_Config_SetCstickMode(int mode) {
    if (mode >= 0 && mode < 4) sCstickMode = mode;
    Port_Config_Save(); /* the Vita keeps it at once, as the 3DS; nothing elsewhere */
}
int Port_Config_Get3DSAspectRatio(void) { return sAspectRatio; }
/* ORIGINAL -> WIDE -> WIDE + AI (sWideAi) -> ORIGINAL, as the 3DS (port_ppu_mzm.c). The
 * generated scene art is compiled in (port_scene_pictures_data.c). */
void Port_Config_Cycle3DSAspectRatio(void) {
    if (sAspectRatio == 3 && !sWideAi) {
        sWideAi = true;
    } else if (sAspectRatio == 3) {
        sAspectRatio = 1;
        sWideAi = false;
    } else {
        sAspectRatio = 3;
        sWideAi = false;
    }
}
int Port_Config_Get3DSDisplayStyle(void) { return sDisplayStyle; }
#if defined(__vita__) || defined(__WIIU__) || defined(PORT_PC_GL)
/* The three PIXEL PERFECT steps (0, 3, 4), SCALED (1), BLUR (2), and round: on the Vita X3, X2
 * and 1:1, on the Wii U's TV X4, X3 and X2, on the PC the window's largest whole scale and the
 * two below it (port/gpu/port_wide_view.c). */
void Port_Config_Cycle3DSDisplayStyle(void) {
#ifdef PORT_PC_GL
    /* The PC goes on down to X1 (5, 6: three and four steps less), skipping a step the window
     * has no room for (the same scale as the one before it). */
    extern int PortPc_PixelPerfectScale(int style);
    static const int kNext[7] = { 3, 2, 0, 4, 5, 6, 1 };
    int next = kNext[sDisplayStyle >= 0 && sDisplayStyle < 7 ? sDisplayStyle : 0];
    while ((next == 5 || next == 6) && PortPc_PixelPerfectScale(next) > 0 &&
           PortPc_PixelPerfectScale(next) >= PortPc_PixelPerfectScale(next - 1))
        next = kNext[next];
    sDisplayStyle = next;
#else
    static const int kNext[5] = { 3, 2, 0, 4, 1 };
    sDisplayStyle = kNext[sDisplayStyle];
#endif
}
#ifdef PORT_PC_GL
/* --style (main_pc.c). */
void PortServicesPc_SetDisplayStyle(int style) {
    if (style >= 0 && style <= 6) sDisplayStyle = style;
}
/* --original / --wide / --wide-ai and --style, over whatever mzm-pc.ini said (main_pc.c after the
 * command line, frontend_sdl.c again after reading the file). */
void PortServicesPc_ApplyCommandLine(void) {
    if (gPcOptions.wideChoice == 0) {
        sAspectRatio = 1;
        sWideAi = false;
    } else if (gPcOptions.wideChoice > 0) {
        sAspectRatio = 3;
        sWideAi = gPcOptions.wideChoice == 2;
    }
    if (gPcOptions.styleChoice >= 0) PortServicesPc_SetDisplayStyle(gPcOptions.styleChoice);
}
#endif
const char* PortUi_DisplayStyleName(int style) {
#ifdef PORT_PC_GL
    /* The scale depends on the window (screens_pc.c); stacked and side by side fix it. */
    extern int PortPc_PixelPerfectScale(int style);
    static char sNames[7][32];
    if (style == 0 || (style >= 3 && style <= 6)) {
        const int n = PortPc_PixelPerfectScale(style);
        if (n <= 0) return NULL;
        snprintf(sNames[style], sizeof(sNames[style]), "PIXEL PERFECT X%d", n);
        return sNames[style];
    }
    return NULL;
#endif
    switch (style) {
#ifdef __vita__
        case 0: return "PIXEL PERFECT X3";
        case 3: return "PIXEL PERFECT X2";
        case 4: return "PIXEL PERFECT 1:1";
#else
        case 0: return "PIXEL PERFECT X4";
        case 3: return "PIXEL PERFECT X3";
        case 4: return "PIXEL PERFECT X2";
#endif
        default: return NULL;
    }
}
#else
void Port_Config_Cycle3DSDisplayStyle(void) { sDisplayStyle = (sDisplayStyle + 1) % 3; }
const char* PortUi_DisplayStyleName(int style) {
    (void)style;
    return NULL;
}
#endif
bool Port_Config_GetWideAi(void) { return sAspectRatio == 3 && sWideAi; }
bool Port_Config_WideAiQuestionDue(void) { return sAspectRatio == 3 && !sWideAiAsked; }
void Port_Config_AnswerWideAi(bool yes) {
    sWideAi = yes;
    sWideAiAsked = true;
    Port_Config_Save(); /* the Vita keeps the answer at once, as the 3DS */
}

int Port_Config_GetButtonMapping(int buttonIndex) {
    return (buttonIndex >= 0 && buttonIndex < BUTTON_SLOTS) ? sButtonMap[buttonIndex] : 0;
}
void Port_Config_SetButtonMapping(int buttonIndex, int action) {
    if (buttonIndex >= 0 && buttonIndex < BUTTON_SLOTS) sButtonMap[buttonIndex] = action;
    Port_Config_Save();
}
void Port_Config_ResetButtonMappingDefault(void) {
    memcpy(sButtonMap, kDefaultButtonMap, sizeof(sButtonMap));
    sCstickMode = 0;
    Port_Config_Save();
}
/* Port_Config_GetActionName: port/port_input.c. */

/* ---- Gameplay helpers -------------------------------------------------------------- */

/* The assists' switches: port/port_auto_bomb.c, port_auto_space_jump.c, port_charge_pull.c. */

/* ---- Save states: the PS Vita, the Wii U and Linux have them (platform/3ds/source/port_save_state.c) ---- */

#ifndef PORT_PC_STATES
bool Port_SaveState_Available(void) { return false; }
void Port_SaveState_RequestScan(void) {}
void Port_SaveState_RequestSaveNew(void) {}
void Port_SaveState_RequestOverwrite(uint32_t id) { (void)id; }
void Port_SaveState_RequestLoad(uint32_t id) { (void)id; }
void Port_SaveState_RequestDelete(uint32_t id) { (void)id; }
void Port_SaveState_RequestThumb(uint32_t id) { (void)id; }
PortSaveStateJob Port_SaveState_CurrentJob(void) { return PORT_SS_JOB_NONE; }
bool Port_SaveState_IsBusy(void) { return false; }
bool Port_SaveState_Scanned(void) { return true; }
int Port_SaveState_Count(void) { return 0; }
bool Port_SaveState_GetInfoAt(int index, PortSaveStateInfo* out) { (void)index; (void)out; return false; }
const char* Port_SaveState_AreaName(unsigned area) { (void)area; return ""; }
const char* Port_SaveState_LastMessage(void) { return ""; }
bool Port_SaveState_LastFailed(void) { return false; }
int Port_SaveState_MessageTtl(void) { return 0; }
const uint16_t* Port_SaveState_TakeThumb(uint32_t* outId) { (void)outId; return NULL; }
bool PortStateThumb_HasImage(void) { return false; }
void PortStateThumb_Set(const uint16_t* pixels) { (void)pixels; }
void PortStateThumb_Draw(float x, float y, float w, float h, float depth) {
    (void)x; (void)y; (void)w; (void)h; (void)depth;
}
#endif

/* ---- RetroAchievements: disabled (the Vita and Linux run the 3DS's, port_retroachievements_3ds.c) */

#if !defined(__vita__) && !defined(PORT_PC_NET)

static RetroAchievementSort sRaSort = RA_SORT_DEFAULT;
static bool sRaDescending, sRaSound = true, sRaOnTop = true;
static uint32_t sRaSubset;

bool Port_RA_IsEnabled(void) { return false; }
void Port_RA_SetEnabled(bool enabled) { (void)enabled; }
bool Port_RA_IsHardcore(void) { return false; }
void Port_RA_SetHardcore(bool hardcore) { (void)hardcore; }
RetroAchievementsStatus Port_RA_GetStatus(void) { return RA_STATUS_DISABLED; }
const char* Port_RA_GetStatusString(int lang) {
    (void)lang;
#ifdef __vita__
    return "NOT AVAILABLE ON VITA";
#else
    return "NOT AVAILABLE ON PC";
#endif
}
const char* Port_RA_GetUsername(void) { return ""; }
const char* Port_RA_GetLastDebugLog(void) { return ""; }
void Port_RA_PromptLogin(void) {}
void Port_RA_Update(void) {}
void Port_RA_RenderToastOverlay(void) {}
void Port_RA_ShowPreviewToast(void) {}
uint32_t Port_RA_GetAchievementCount(void) { return 0; }
uint32_t Port_RA_GetUnlockedCount(void) { return 0; }
uint32_t Port_RA_GetHardcoreUnlockedCount(void) { return 0; }
uint32_t Port_RA_GetViewCount(void) { return 0; }
const RetroAchievementItem* Port_RA_GetViewAchievement(uint32_t index) { (void)index; return NULL; }
uint32_t Port_RA_GetSubsetCount(void) { return 0; }
const RetroAchievementSubset* Port_RA_GetSubset(uint32_t index) { (void)index; return NULL; }
const uint32_t* Port_RA_GetBadgePixels(const char* badgeName) { (void)badgeName; return NULL; }
RetroAchievementSort Port_RA_GetListSort(void) { return sRaSort; }
void Port_RA_SetListSort(RetroAchievementSort sort) { sRaSort = sort; }
bool Port_RA_GetListDescending(void) { return sRaDescending; }
void Port_RA_SetListDescending(bool descending) { sRaDescending = descending; }
uint32_t Port_RA_GetListSubset(void) { return sRaSubset; }
void Port_RA_SetListSubset(uint32_t subset) { sRaSubset = subset; }
bool Port_RA_GetNotificationSound(void) { return sRaSound; }
void Port_RA_SetNotificationSound(bool sound) { sRaSound = sound; }
bool Port_RA_GetNotifyOnTopScreen(void) { return sRaOnTop; }
void Port_RA_SetNotifyOnTopScreen(bool onTop) { sRaOnTop = onTop; }
#endif /* !__vita__ && !PORT_PC_NET */

/* ---- Updater: idle (the Wii U, the Vita and Linux have their own, port_updater_console.c) - */

#if !defined(__WIIU__) && !defined(__vita__) && !defined(PORT_PC_NET)

UpdaterPrompt Port_Updater_GetPrompt(void) { return UPDATER_PROMPT_NONE; }
bool Port_Updater_KeptCia(void) { return false; }
void Port_Updater_AnswerPrompt(bool yes) { (void)yes; }
void Port_Updater_CheckNow(void) {}
void Port_Updater_Install(void) {}
void Port_Updater_Restart(void) {}
UpdaterState Port_Updater_GetState(void) { return UPDATER_IDLE; }
int Port_Updater_GetProgress(void) { return 0; }
const char* Port_Updater_GetRemoteTag(void) { return ""; }
const char* Port_Updater_GetMessage(void) { return "NOT AVAILABLE ON PC"; }
size_t Port_Updater_CopyNotes(char* out, size_t cap) {
    if (cap) out[0] = '\0';
    return 0;
}
bool Port_Updater_GetAuto(void) { return false; }
void Port_Updater_SetAuto(bool enabled) { (void)enabled; }
bool Port_Updater_GetBeta(void) { return false; }
void Port_Updater_SetBeta(bool enabled) { (void)enabled; }
#endif /* !__WIIU__ && !__vita__ && !PORT_PC_NET */

/* ---- FTP install server and DSP firmware prompt: not on PC ----------------------------- */

bool FtpServer_InstallOnly(void) { return false; }
void FtpServer_Address(char* out, unsigned cap) { if (cap) out[0] = '\0'; }
void FtpServer_Cancel(void) {}
const char* FtpServer_Notice(void) { return NULL; } /* NULL: no standing notice */
int FtpServer_Progress(unsigned long long* done, unsigned long long* total) {
    if (done) *done = 0;
    if (total) *total = 0;
    return 0;
}

/* ---- DEBUG > DEBUG TOOLS (the Vita's debug build) -------------------------------------
 * The 3DS's scene and perf recorders and its FTP server have no counterpart here: those cells
 * are left off (PortUi_DebugToolUsable). SCREEN DUMP writes the GPU's picture of the next frame. */
bool PortUi_DebugToolUsable(int tool) {
    (void)tool;
    return false; /* the scene recorder, the perf recorder and the FTP server are the 3DS's */
}

#ifdef __vita__
#include <psp2/kernel/sysmem.h>
#endif
void PortUi_DebugMemoryLine(char* out, int cap) {
    if (cap <= 0) return;
#ifdef __vita__
    SceKernelFreeMemorySizeInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetFreeMemorySize(&info) >= 0) {
        snprintf(out, (size_t)cap, "RAM %u.%u / CDRAM %u.%u MB FREE", (unsigned)(info.size_user >> 20),
                 (unsigned)((info.size_user & 0xFFFFF) * 10u >> 20), (unsigned)(info.size_cdram >> 20),
                 (unsigned)((info.size_cdram & 0xFFFFF) * 10u >> 20));
        return;
    }
#endif
    out[0] = '\0';
}

#ifdef PORT_DEBUG_TOOLS
#include "platform_gpu_3ds.h"
#include "port_paths.h"
void PlatformGpu3DS_ToggleRecording(void) {}
void PlatformGpu3DS_TogglePerfRecording(void) {}
unsigned PlatformGpu3DS_CycleRecordPreset(void) { return 0; }
const char* PlatformGpu3DS_RecordPresetLabel(void) { return ""; }
const char* PlatformGpu3DS_RecordLastFile(void) { return ""; }
void PlatformGpu3DS_GetStats(PlatformGpu3DSStats* stats) { memset(stats, 0, sizeof(*stats)); }
void PlatformGpu3DS_DumpScreens(void) {
#ifdef __vita__
    extern void PortGpuVita_RequestShot(const char* path);
    PortGpuVita_RequestShot(PORT_DEBUG_DIR "/mzm-screen-gpu.ppm");
#endif
}
bool FtpServer_Start(void) { return false; }
void FtpServer_Stop(void) {}
bool FtpServer_Running(void) { return false; }
void FtpServer_Stats(unsigned* sent, unsigned* received, bool* connected) {
    *sent = *received = 0;
    *connected = false;
}
bool Port_Config_DebugFtpOn(void) { return false; }
void Port_Config_SetDebugFtpOn(bool on) { (void)on; }
#endif

int Port_DspFirm_State(void) { return DSPFIRM_PROMPT_NONE; }
bool Port_DspFirm_Missing(void) { return false; }
const char* Port_DspFirm_Failure(void) { return ""; }
void Port_DspFirm_Answer(bool yes) { (void)yes; }
void Port_DspFirm_Pump(void) {}
