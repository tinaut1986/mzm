#ifndef PLATFORM_PC_OPTIONS_H
#define PLATFORM_PC_OPTIONS_H

#include <stdbool.h>
#include <stdint.h>

#define PC_MAX_SHOTS 32

/* Command-line options shared by main_pc.c and platform_pc.c. */
typedef struct {
    uint32_t maxFrames;   /* 0 = run until quit */
    bool pulseA;          /* --test without a replay: tap A to get through menus */
    bool quiet;           /* no periodic progress lines */
    bool mute;            /* --mute: no sound device (the engine still runs) */
    int scale;            /* window scale */
    int shotCount;
    struct {
        uint32_t frame;
        const char* path;
    } shots[PC_MAX_SHOTS];
    int dumpCount;
    struct {
        uint32_t frame;
        const char* dir;
    } dumps[PC_MAX_SHOTS];
    int layout;           /* ScreensLayout (screens_pc.h) */
    bool bottomAlways;    /* run the bottom-screen UI even with no window (--bottom) */
    int bottomShotCount;
    struct {
        uint32_t frame;
        const char* path;
    } bottomShots[PC_MAX_SHOTS];
    int tapCount;         /* --tap: stylus taps on the bottom screen, for scripted runs */
    struct {
        uint32_t frame;
        int x, y;
    } taps[PC_MAX_SHOTS];
    /* The Wii U debug build's session folder (main_pc.c): the debug snapshot
     * combo writes there. NULL elsewhere. */
    const char* debugSessionDir;
    /* The PC's GPU renderer (port_gpu_gl.c): whether it draws the frames it can (--gpu / --ppu;
     * main_pc.c turns it off for runs that write a trace or shots unless --gpu). */
    bool gpu;
    /* --shot-pairs N DIR [FIRST LAST]: every Nth frame the GPU draws, also the PPU's picture of
     * it: DIR/fNNNNNN-gpu.ppm and -ppu.ppm (and -gpu-wide.ppm with WIDE). */
    uint32_t shotPairEvery, shotPairFirst, shotPairLast;
    const char* shotPairDir;
    /* The PC's settings file (mzm-pc.ini next to the binary) for a run someone plays: the
     * options overlay's settings, the button mapping and the display, kept between runs. NULL
     * for runs that replay, trace or write pictures, which must not depend on it (main_pc.c).
     * The command line's choices win over the file: wideChoice (-1 none, 0 ORIGINAL, 1 WIDE,
     * 2 WIDE + AI), styleChoice (-1 or 0..4), fullscreenChoice, gpuChoice (-1, 0 PPU, 1 GPU),
     * langChoice (--lang given). */
    const char* settingsPath;
    int wideChoice, styleChoice, gpuChoice;
    bool fullscreenChoice, langChoice;
} PcOptions;

extern PcOptions gPcOptions;

uint32_t Platform_PC_CurrentFrame(void);

#endif /* PLATFORM_PC_OPTIONS_H */
