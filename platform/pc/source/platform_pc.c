/* PC platform layer: display timing, input, rendering, the bottom-screen UI and
 * the per-frame checks (trace, screenshots, dumps). Shared by the Linux and
 * Windows builds and by the headless PowerPC one; the window and devices are
 * behind frontend_pc.h. */
#include "platform_pc.h"
#include "platform_pc_options.h"
#include "port_trace_pc.h"
#include "port_rom.h"
#include "port_rom_info.h"
#include "gba.h"
#include "port_gba_mem.h"
#include "virtuappu.h"
#include "cpu/mode1.h"
#include "structs/game_state.h"
#include "constants/game_state.h"
#include "frontend_pc.h"
#include "port_bottom_ui.h"
#include "port_draw2d.h"
#include "audio_pc.h"
#if defined(__vita__) || defined(__WIIU__)
#include "port_web_guide_server.h"
#endif
#ifdef __vita__
#include "port_gpu_renderer.h"
#include "port_gpu_vita.h"
#include "vita_support.h"
#include <sys/stat.h>

/* VITA_SHOTS_FILE: every N-th GPU frame also from the PPU, both written out. "N" alone, or
 * "N FIRST LAST" for the frames FIRST..LAST only. */
static unsigned sShotFirst, sShotLast = 0xFFFFFFFFu;
/* "door N" in the shots file: every Nth frame of each door transition and of the second after it,
 * whatever the frame number (to catch one met in play, after loading a state). */
static bool sShotDoorOnly;
static unsigned VitaShotInterval(void) {
    static int sInterval = -1;
    if (sInterval < 0) {
        sInterval = 0;
        FILE* f = fopen(VITA_DATA_DIR "/" VITA_SHOTS_FILE, "r");
        if (f) {
            unsigned first, last;
            char word[8] = "";
            if (fscanf(f, " %7[a-z]", word) == 1 && strcmp(word, "door") == 0) sShotDoorOnly = true;
            else rewind(f);
            const int n = fscanf(f, "%d %u %u", &sInterval, &first, &last);
            if (n < 1 || sInterval < 0) sInterval = 0;
            if (n == 3) {
                sShotFirst = first;
                sShotLast = last;
            }
            fclose(f);
            fprintf(stderr, "[Vita] shots every %d frames, %u..%u%s\n", sInterval, sShotFirst, sShotLast,
                    sShotDoorOnly ? ", door transitions only" : "");
            if (sInterval > 0) mkdir(VITA_DATA_DIR "/shots", 0777);
        }
    }
    return (unsigned)sInterval;
}
#endif
#ifdef __WIIU__
#include "port_gpu_renderer.h"
#endif
#ifdef PORT_PC_GL
#include "port_gpu_renderer.h"
#include "port_gpu_gl.h"
#include <sys/stat.h>
extern uint64_t PortGpu_Ticks(void); /* port_gpu_gl.c */
extern double PortGpu_TicksPerMs(void);
/* Time spent collecting GPU frames and drawing PPU ones, for the frontend's log
 * (PlatformPc_TakeRenderMs). */
static uint64_t sCollectTicks, sPpuTicks;
static unsigned sStatFrames, sStatGpuFrames;
void PlatformPc_TakeRenderMs(double* collectMs, double* ppuMs, unsigned* gpuFrames) {
    const double f = sStatFrames ? (double)sStatFrames : 1.0;
    *collectMs = (double)sCollectTicks / PortGpu_TicksPerMs() / f;
    *ppuMs = (double)sPpuTicks / PortGpu_TicksPerMs() / f;
    *gpuFrames = sStatGpuFrames;
    sCollectTicks = sPpuTicks = 0;
    sStatFrames = sStatGpuFrames = 0;
}
#endif
#if defined(__WIIU__) && defined(PORT_WIIU_DEBUG)
#include "structs/connection.h"
#include "structs/samus.h"
#include <sys/stat.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_save_state.h" /* Port_SaveState_IsBusy */

static bool sHeadless = false;
static bool sQuit = false;
volatile int gPlatformPcInterrupted;
static u16 sFrameKeys = 0;     /* keys the game sees this frame */
static uint32_t sFrame = 0;    /* frames finished so far; the current one is sFrame */
static bool sRenderEveryFrame = false;
static uint32_t sFramebuffer[240 * 160];
static uint32_t sBottomFramebuffer[320 * 240];
static bool sBottomValid;
static bool sWindowOpen;

/* ---- Rendering ------------------------------------------------------------- */

static void SetupPpu(void) {
    VirtuaPPUMode1GbaMemory memory = { gIoMem, gVram, gBgPltt, gObjPltt, gOamMem };
    virtuappu_mode1_bind_gba_memory(&memory);
    virtuappu_mode1_set_output_buffer(sFramebuffer, 240);
}

static void RenderFrame(void);

/* The current picture drawn by the software PPU, 240x160 (R in the low byte, 5 bits a channel
 * shifted up): the save states' screenshot on the Vita (port_state_thumb_soft.c). */
void PlatformPc_CaptureFrame(uint32_t* out) {
    RenderFrame();
    memcpy(out, sFramebuffer, sizeof(sFramebuffer));
}

static void RenderFrame(void) {
    const uint16_t dispcnt = (uint16_t)(gIoMem[0] | (gIoMem[1] << 8));
    const uint8_t gbaMode = (uint8_t)(dispcnt & 7);
    PPUMemory ppu;

    ppu.frame_width = 240;
    ppu.frame_pitch = 240;
    /* virtuappu mode 1 = tiled (GBA mode 0), 2 = affine (GBA modes 1/2). */
    ppu.mode = (gbaMode == 1 || gbaMode == 2) ? 2 : 1;
    ppu.reserved = 0;
    virtuappu_mode1_render_frame(&ppu);
}

/* The bottom-screen UI (port/ui/port_bottom_ui.c) runs when something shows
 * it: a layout with the UI, or a --bottom-shot. Like the 3DS, it ticks every
 * frame and redraws only when it asks to. Off otherwise, so plain trace runs
 * stay what they were (the map view reads game data while drawing). */
static bool BottomActive(void) {
    return Frontend_ShowsBottom() || gPcOptions.bottomShotCount > 0 || gPcOptions.bottomAlways;
}

static void RenderBottom(void) {
    Port_BottomUI_FrameTick();
    if (Port_BottomUI_WantsRedraw() || !sBottomValid) {
        Draw2D_SoftBegin(sBottomFramebuffer, 320, 240, 320, Draw2D_Color32(0, 0, 0, 255));
        Port_BottomUI_Render();
        sBottomValid = true;
    }
}

bool Platform_PC_Init(bool headless) {
    sHeadless = headless;
    SetupPpu();
    sRenderEveryFrame = !sHeadless || Trace_LogEnabled() || gPcOptions.shotCount > 0;
    if (!sHeadless) {
        if (!Frontend_Open(gPcOptions.scale, gPcOptions.layout)) return false;
        sWindowOpen = true;
    }
    Audio_PC_Init(sWindowOpen && !gPcOptions.mute);
    return true;
}

void Platform_PC_Cleanup(void) {
    /* A save still being written (src/sram/sram.c writes it from a thread) reaches mzm.sav. */
    extern void Port_FlushSramWait(void);
#if defined(__vita__) || defined(__WIIU__)
    WebGuide_Shutdown();
#endif
    Port_FlushSramWait();
    Trace_RecordEnd(sFrame);
    Trace_Close();
    Audio_PC_Shutdown();
    Frontend_Close();
    sWindowOpen = false;
}

/* ---- Display timing -------------------------------------------------------
 * The game busy-waits on REG_VCOUNT/REG_DISPSTAT (e.g. SetupSoundTransfer in
 * src/audio_wrappers.c, before the main loop starts). There is no display
 * here, so every read of either register advances one virtual scanline
 * (port_gba_mem.c calls this). Unlike a wall-clock thread this gives the same
 * values on every run, which the replay/trace checks need. */
#define GBA_SCANLINES_PER_FRAME 228
#define GBA_VBLANK_START_LINE 160

static u8 sScanline = GBA_VBLANK_START_LINE;

static void PublishScanline(void) {
    u16 dispstat = (u16)(gIoMem[4] | (gIoMem[5] << 8));
    if (sScanline >= GBA_VBLANK_START_LINE && sScanline != GBA_SCANLINES_PER_FRAME - 1)
        dispstat |= DSTAT_IN_VBLANK;
    else
        dispstat &= ~DSTAT_IN_VBLANK;
    gIoMem[4] = (u8)dispstat;
    gIoMem[5] = (u8)(dispstat >> 8);
    gIoMem[6] = sScanline;
    gIoMem[7] = 0;
}

void Platform_PC_ScanlineTick(void) {
    if (++sScanline >= GBA_SCANLINES_PER_FRAME) sScanline = 0;
    PublishScanline();
}

/* ---- Input ------------------------------------------------------------------- */

u16 Platform_PC_PollKeys(void) {
    const u16 liveKeys = Frontend_Poll(&sQuit);
    if (gPlatformPcInterrupted) sQuit = true;
    if (Frontend_TakeLayoutChanged()) sBottomValid = false;
    Frontend_PumpTouch();
    if (BottomActive()) {
        /* --tap: the stylus down for three frames, then lifted. */
        int t;
        for (t = 0; t < gPcOptions.tapCount; ++t) {
            const uint32_t start = gPcOptions.taps[t].frame;
            if (sFrame >= start && sFrame < start + 3)
                Port_BottomUI_HandleTouchDrag(gPcOptions.taps[t].x, gPcOptions.taps[t].y, sFrame == start);
            else if (sFrame == start + 3)
                Port_BottomUI_TouchReleased();
        }
    }
    if (Trace_HasReplay()) {
        sFrameKeys = Trace_ReplayKeys(sFrame);
    } else if (gPcOptions.pulseA) {
        /* --test without a replay: tap A every 40 frames to get through menus. */
        sFrameKeys = (sFrame % 40) < 4 ? KEY_A : 0;
    } else {
        sFrameKeys = liveKeys;
    }
    Trace_RecordKeys(sFrame, sFrameKeys);
    /* REG_KEY_INPUT is active low */
    gba_write16(REG_KEY_INPUT, (u16)((~sFrameKeys) & 0x03FF));
    return sFrameKeys;
}

/* ---- Frame ------------------------------------------------------------------ */

void Platform_PC_VBlank(void) {
    /* The game waited for VBlank: the display is at its first VBlank line. */
    sScanline = GBA_VBLANK_START_LINE;
    PublishScanline();
    Platform_PC_PollKeys();
}

static void ExitRun(void) {
    Platform_PC_Cleanup();
    exit(0);
}

#ifdef __WIIU__
/* A line of CRC32s in the log every 300 frames and whenever the game mode
 * changes: the game's memories and the picture the PPU made. The same replay
 * on a real Wii U and on Cemu (both big-endian, so the same bytes) gives the
 * same lines until something differs; the first line that does says on which
 * frame and where -- the game's state, or only the picture. */
static void LogStateCrcs(void) {
    static int sLastMode = -1;
    const int mode = (uint8_t)gMainGameMode;
    if (sFrame % 300 != 0 && mode == sLastMode) return;
    sLastMode = mode;
    printf("[CRC] frame %u mode %02X/%02X ewram %08X iwram %08X vram %08X pal %08X %08X oam %08X io %08X pic %08X\n",
           (unsigned)sFrame, (unsigned)mode, (unsigned)(uint8_t)gSubGameMode1,
           (unsigned)Port_Crc32(gEwram, sizeof(gEwram)), (unsigned)Port_Crc32(gIwram, sizeof(gIwram)),
           (unsigned)Port_Crc32(gVram, sizeof(gVram)), (unsigned)Port_Crc32((const uint8_t*)gBgPltt, sizeof(gBgPltt)),
           (unsigned)Port_Crc32((const uint8_t*)gObjPltt, sizeof(gObjPltt)),
           (unsigned)Port_Crc32((const uint8_t*)gOamMem, sizeof(gOamMem)), (unsigned)Port_Crc32(gIoMem, sizeof(gIoMem)),
           (unsigned)Port_Crc32((const uint8_t*)sFramebuffer, sizeof(sFramebuffer)));
    fflush(stdout);
}
#endif

#if defined(__WIIU__) && defined(PORT_WIIU_DEBUG)
/* The debug session (main_pc.c): its recording and trace reach the SD card
 * every 600 frames, and the debug combo (ZL+ZR) saves a snapshot into the
 * session folder -- the picture the PPU made, the GamePad's screen and the
 * game's memories (the same files as --dump on the PC, for gba_dump) -- with
 * a line in the log and a comment in the recording at that frame. */
static void DebugSessionFrame(void) {
    static bool sComboWasHeld;
    static unsigned sSnapshots;
    bool held;

    if (!gPcOptions.debugSessionDir) return;
    if (sFrame % 600 == 0) {
        Trace_RecordEnd(sFrame);
        Trace_Flush();
    }
    held = Frontend_DebugComboHeld();
    if (held && !sComboWasHeld) {
        char dir[320], path[360], note[96];
        bool ok;
        sSnapshots++;
        snprintf(dir, sizeof(dir), "%s/snap-%02u-frame-%u", gPcOptions.debugSessionDir, sSnapshots, (unsigned)sFrame);
        mkdir(dir, 0777);
        snprintf(path, sizeof(path), "%s/top.ppm", dir);
        ok = Trace_WritePpm(path, sFramebuffer);
        if (BottomActive()) {
            snprintf(path, sizeof(path), "%s/bottom.ppm", dir);
            ok = Trace_WritePpmSized(path, sBottomFramebuffer, 320, 240) && ok;
        }
        ok = Trace_DumpMemory(dir, sFrame) && ok;
        snprintf(note, sizeof(note), "snapshot %u at frame %u", sSnapshots, (unsigned)sFrame);
        Trace_RecordComment(note);
        Trace_RecordEnd(sFrame);
        Trace_Flush();
        printf("[Debug] Snapshot %u at frame %u: mode %02X/%02X area %u room %u x %u y %u energy %u -> %s%s\n",
               sSnapshots, (unsigned)sFrame, (unsigned)(uint8_t)gMainGameMode, (unsigned)(uint8_t)gSubGameMode1,
               (unsigned)gCurrentArea, (unsigned)gCurrentRoom, (unsigned)gSamusData.xPosition,
               (unsigned)gSamusData.yPosition, (unsigned)gEquipment.currentEnergy, dir,
               ok ? "" : " (some files could not be written)");
        fflush(stdout);
        snprintf(note, sizeof(note), "%u SAVED ON THE SD CARD.", sSnapshots);
        Port_BottomUI_ShowNotice(ok ? "DEBUG SNAPSHOT" : "SNAPSHOT FAILED", ok ? note : "CHECK THE SD CARD.");
    }
    sComboWasHeld = held;
}
#endif

void Platform_PC_AfterVBlank(void) {
    int i;

    /* The sound the engine mixed this frame, then the next frame's DMA step. */
    Audio_PC_EndFrame();
    Audio_PC_BeginFrame();
    /* From here to the overlay's hold nothing touches the sound engine's state (collecting and
     * drawing the frame, shots, waiting for the display): the Vita's audio thread may tick the
     * engine meanwhile (audio_pc.c). */
    Audio_PC_GameUnlock();

    /* The Vita and the Wii U draw the frames the GPU renderer can take with it (frontend_vita.c,
     * frontend_sdl.c, docs/gpu-renderer-common.md): collected here, drawn when presented. */
    bool gpuFrame = false;
#if defined(__vita__) || defined(__WIIU__) || defined(PORT_PC_GL)
#ifdef PORT_PC_GL
    const uint64_t collectStart = PortGpu_Ticks();
#endif
#ifdef __vita__
    extern void Frontend_Vita_LogicEnd(void);
    extern void Frontend_Vita_AddDrawUs(unsigned long long us);
    extern uint64_t PortGpu_Ticks(void);
    Frontend_Vita_LogicEnd(); /* SHOW FPS: the game's logic for this frame ends here */
    const uint64_t collectStart = PortGpu_Ticks();
#endif
    if (sWindowOpen && Port_GpuRenderer_IsActive() && Port_GpuRenderer_CanRenderFrame()) {
        /* The WIDE view reads each OAM slot's true position from the tags that go with the OAM
         * it draws (port_wide_view.c). The 3DS merges skipped frames' OAM and their tags
         * (Port_Bios_OamMergeTick); here every frame is drawn from the live OAM, so the live
         * tags all go through. Without this every sprite looked untagged and far-out parts
         * wrapped to the wrong side (the ship's wing, enemies off their floors at 1:1). */
        {
            extern void Port_Wide_MergeTags(const bool* tookLive);
            static bool sAllLive[128];
            if (!sAllLive[0])
                for (int i = 0; i < 128; ++i) sAllLive[i] = true;
            Port_Wide_MergeTags(sAllLive);
        }
        Port_GpuRenderer_CollectFrame();
        gpuFrame = true;
    }
#ifdef __vita__
    Frontend_Vita_AddDrawUs(PortGpu_Ticks() - collectStart);
#endif
#ifdef PORT_PC_GL
    if (gpuFrame) sCollectTicks += PortGpu_Ticks() - collectStart;
    ++sStatFrames;
    if (gpuFrame) ++sStatGpuFrames;
#endif
#endif
#ifdef PORT_PC_GL
    /* --shot-pairs: the PPU's picture of a frame the GPU draws, both written out. */
    if (gpuFrame && gPcOptions.shotPairEvery > 0 && sFrame % gPcOptions.shotPairEvery == 0 &&
        sFrame >= gPcOptions.shotPairFirst && sFrame <= gPcOptions.shotPairLast) {
        char path[512];
        RenderFrame();
        snprintf(path, sizeof(path), "%s/f%06u-ppu.ppm", gPcOptions.shotPairDir, (unsigned)sFrame);
        Trace_WritePpm(path, sFramebuffer);
        snprintf(path, sizeof(path), "%s/f%06u-gpu.ppm", gPcOptions.shotPairDir, (unsigned)sFrame);
        PortGpuGl_RequestShot(path);
    }
    if (!gpuFrame) {
        /* The PPU's frame has no WIDE margins: nothing is kept alive out there (port_wide_view.c). */
        extern void PortWide_SetFrameDrawn(bool drawn);
        PortWide_SetFrameDrawn(false);
    }
    if (sRenderEveryFrame && !gpuFrame) {
        const uint64_t ppuStart = PortGpu_Ticks();
        RenderFrame();
        sPpuTicks += PortGpu_Ticks() - ppuStart;
    }
#else
#ifdef __vita__
    /* Door shots: from the frame play turns into a door transition (other in-game scenes use
     * that sub mode too, the ship's landing for one), for a second and a half. */
    static unsigned sDoorShotUntil;
    static unsigned sPlayingFrames; /* in play for this long: a file's start is not a door */
    if (sShotDoorOnly && gMainGameMode == GM_INGAME && sPlayingFrames >= 60 &&
        ((u16)gSubGameMode1 == SUB_GAME_MODE_DOOR_TRANSITION || (u16)gSubGameMode1 == SUB_GAME_MODE_LOADING_ROOM))
        sDoorShotUntil = sFrame + 90;
    sPlayingFrames = (gMainGameMode == GM_INGAME && (u16)gSubGameMode1 == SUB_GAME_MODE_PLAYING) ? sPlayingFrames + 1 : 0;
    if (!gpuFrame && sShotDoorOnly && VitaShotInterval() > 0 && sFrame < sDoorShotUntil) {
        /* A transition frame the GPU renderer refused: the PPU's picture is what is shown. */
        char path[96];
        RenderFrame();
        snprintf(path, sizeof(path), VITA_DATA_DIR "/shots/f%06u-ppuonly.ppm", (unsigned)sFrame);
        Trace_WritePpm(path, sFramebuffer);
    }
    if (gpuFrame && VitaShotInterval() > 0 && sFrame % VitaShotInterval() == 0 && sFrame >= sShotFirst &&
        sFrame <= sShotLast && (!sShotDoorOnly || sFrame < sDoorShotUntil)) {
        char path[96];
        RenderFrame(); /* the PPU's picture of the same frame */
        snprintf(path, sizeof(path), VITA_DATA_DIR "/shots/f%06u-ppu.ppm", (unsigned)sFrame);
        Trace_WritePpm(path, sFramebuffer);
        snprintf(path, sizeof(path), VITA_DATA_DIR "/shots/f%06u-gpu.ppm", (unsigned)sFrame);
        PortGpuVita_RequestShot(path);
    }
#endif
    if (sRenderEveryFrame && !gpuFrame) RenderFrame();
#endif
#if defined(__vita__) || defined(PORT_PC_NET)
    /* RetroAchievements (port_retroachievements_3ds.c), once per game frame as agbmain does on the
     * 3DS; its session pump runs in the UI's tick while the overlay is open. */
    {
        extern void Port_RA_EvaluateTriggers(void);
        extern void Port_RA_Update(void);
        Port_RA_EvaluateTriggers();
        if (!BottomActive()) Port_RA_Update();
    }
#endif
#if defined(__vita__) || defined(__WIIU__)
    if (!Trace_HasReplay()) WebGuide_Tick(); /* a replay stays offline */
#endif
    if (BottomActive()) RenderBottom();
    Trace_LogFrame(sFrame, sFrameKeys, (sRenderEveryFrame && !gpuFrame) ? sFramebuffer : NULL,
                   BottomActive() ? sBottomFramebuffer : NULL);
#ifdef __WIIU__
    LogStateCrcs();
#endif
#if defined(__WIIU__) && defined(PORT_WIIU_DEBUG)
    DebugSessionFrame();
#endif

    for (i = 0; i < gPcOptions.shotCount; ++i) {
        if (gPcOptions.shots[i].frame == sFrame) {
            if (Trace_WritePpm(gPcOptions.shots[i].path, sFramebuffer))
                fprintf(stderr, "[PC] Frame %u written to %s\n", (unsigned)sFrame, gPcOptions.shots[i].path);
            else
                fprintf(stderr, "[PC] Cannot write %s\n", gPcOptions.shots[i].path);
        }
    }

    for (i = 0; i < gPcOptions.bottomShotCount; ++i) {
        if (gPcOptions.bottomShots[i].frame == sFrame) {
            if (Trace_WritePpmSized(gPcOptions.bottomShots[i].path, sBottomFramebuffer, 320, 240))
                fprintf(stderr, "[PC] Bottom screen of frame %u written to %s\n", (unsigned)sFrame,
                        gPcOptions.bottomShots[i].path);
            else
                fprintf(stderr, "[PC] Cannot write %s\n", gPcOptions.bottomShots[i].path);
        }
    }

    for (i = 0; i < gPcOptions.dumpCount; ++i) {
        if (gPcOptions.dumps[i].frame == sFrame && !Trace_DumpMemory(gPcOptions.dumps[i].dir, sFrame))
            fprintf(stderr, "[PC] Cannot dump frame %u into %s\n", (unsigned)sFrame, gPcOptions.dumps[i].dir);
    }

    if (!gPcOptions.quiet && (sFrame % 600 == 0)) {
        printf("[PC] Frame %6u | MainGameMode: 0x%02X | SubMode1: 0x%02X\n",
               (unsigned)sFrame, (unsigned)gMainGameMode, (unsigned)(u16)gSubGameMode1);
        fflush(stdout);
    }

    sFrame++;
    if (gPcOptions.maxFrames > 0 && sFrame >= gPcOptions.maxFrames) {
        fprintf(stderr, "[PC] Ran %u frames.\n", (unsigned)sFrame);
        ExitRun();
    }
    if (sQuit) ExitRun();

    if (sWindowOpen)
        Frontend_PresentAndPace(gpuFrame ? NULL : sFramebuffer, Frontend_ShowsBottom() ? sBottomFramebuffer : NULL);

    /* The frontend's overlay stops the game (the Vita's options): the same
     * frame again, under the bottom-screen UI, until it closes. */
    /* A save state job (save, load) runs at the top of the game's loop (agbmain.c): the game is let
     * go while one is pending, the overlay still up. */
    /* The overlay's UI can play sounds: the game thread holds the engine from here on. */
    Audio_PC_GameLock();
    while (sWindowOpen && Frontend_HoldsGame() && !Port_SaveState_IsBusy() && !sQuit) {
        (void)Frontend_Poll(&sQuit);
        if (gPlatformPcInterrupted) sQuit = true;
        if (Frontend_TakeLayoutChanged()) sBottomValid = false;
        Frontend_PumpTouch();
#ifdef __vita__
        if (!Trace_HasReplay()) WebGuide_Tick(); /* its button is pressed here, with the game held */
#endif
        if (Frontend_ShowsBottom()) RenderBottom();
        Frontend_PresentAndPace(gpuFrame ? NULL : sFramebuffer, Frontend_ShowsBottom() ? sBottomFramebuffer : NULL);
    }
}

uint32_t Platform_PC_CurrentFrame(void) { return sFrame; }
