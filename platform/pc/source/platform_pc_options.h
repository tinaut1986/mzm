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
} PcOptions;

extern PcOptions gPcOptions;

uint32_t Platform_PC_CurrentFrame(void);

#endif /* PLATFORM_PC_OPTIONS_H */
