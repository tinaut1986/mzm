/* See audio_pc.h. */
#include "audio_pc.h"

#include "types.h"
#include "structs/audio.h"
#include "port_mzm_audio_glue.h"

#ifndef PC_NO_SDL
#define SDL_MAIN_HANDLED
#include <SDL.h>
#endif

#include <stdio.h>
#include <string.h>

#ifndef PC_NO_SDL
static SDL_AudioDeviceID sDevice;
#ifdef __vita__
/* The Vita's audio ports take a few fixed rates, and none is the engine's
 * (the GBA's): the device runs at 48 kHz and this stream resamples to it. */
#define AUDIO_DEVICE_RATE 48000
static SDL_AudioStream* sStream;
#endif
#endif
static unsigned int sOutputRate; /* the device's rate: the engine's, or AUDIO_DEVICE_RATE */
static bool sWantDevice;
static unsigned int sDeviceRate;
static unsigned int sPendingRate;
static FILE* sWav;
static unsigned int sWavRate, sWavFrames;

/* --wav: everything the engine produces, as a 16-bit stereo WAV at the
 * engine's rate (the header is completed on shutdown). */
static void WriteLE32(FILE* f, unsigned int v) {
    unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) };
    fwrite(b, 1, 4, f);
}

static void WriteWavHeader(FILE* f, unsigned int rate, unsigned int frames) {
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f);
    WriteLE32(f, 36 + frames * 4);
    fwrite("WAVEfmt ", 1, 8, f);
    WriteLE32(f, 16);
    WriteLE32(f, 1 | (2u << 16));      /* PCM, 2 channels */
    WriteLE32(f, rate);
    WriteLE32(f, rate * 4);
    WriteLE32(f, 4 | (16u << 16));     /* block align 4, 16 bits */
    fwrite("data", 1, 4, f);
    WriteLE32(f, frames * 4);
}

bool Audio_PC_OpenWav(const char* path) {
    sWav = fopen(path, "wb");
    if (!sWav) return false;
    WriteWavHeader(sWav, 0, 0);
    return true;
}

static void WavAppend(const short* frames, unsigned int count) {
    unsigned int i;
    if (!sWav) return;
    if (!sWavRate) sWavRate = sPendingRate;
    for (i = 0; i < count * 2; ++i) {
        unsigned char b[2] = { (unsigned char)frames[i], (unsigned char)((unsigned short)frames[i] >> 8) };
        fwrite(b, 1, 2, sWav);
    }
    sWavFrames += count;
}

#if defined(__vita__) && !defined(PC_NO_SDL)
/* The Vita runs the engine on its own thread, as the 3DS does (port_mzm_audio_3ds.c): ticked by
 * what the sound card has used up, not by the game's frames, so a room that drops the game to 45
 * fps no longer starves the card (the sound broke up). The music keeps its tempo; the game's own
 * sound triggers still come at the game's pace. The PC keeps the engine on the game thread, once
 * a frame, so its replays and traces stay deterministic.
 *
 * The lock guards the engine's state (gMusicInfo, the tracks) against the game's own code, which
 * starts songs and sounds from everywhere. The game thread holds it all the time except while it
 * presents a frame (Audio_PC_GameUnlock, platform_pc.c), where it mostly waits for the display. */
#define AUDIO_OWN_THREAD 1
/* What the card is kept ahead by, in device frames: 3 game frames at 48 kHz, about 50 ms. */
#define AUDIO_QUEUE_TARGET (AUDIO_DEVICE_RATE * 3 / 60)
static SDL_mutex* sStateLock;
static SDL_Thread* sAudioThread;
static SDL_atomic_t sAudioThreadRun;
static SDL_threadID sGameThreadId;
static int sGameLockDepth; /* the game thread's own hold, for Audio_PC_Shutdown */

void Port_AudioStateLock_Acquire(void) {
    if (!sStateLock) return;
    SDL_LockMutex(sStateLock);
    if (SDL_ThreadID() == sGameThreadId) ++sGameLockDepth;
}
void Port_AudioStateLock_Release(void) {
    if (!sStateLock) return;
    if (SDL_ThreadID() == sGameThreadId) --sGameLockDepth;
    SDL_UnlockMutex(sStateLock);
}
void Audio_PC_GameUnlock(void) { Port_AudioStateLock_Release(); }
void Audio_PC_GameLock(void) { Port_AudioStateLock_Acquire(); }
#else
/* The glue is shared with the 3DS, where the engine runs on its own thread
 * under this lock. Here it runs on the game thread: nothing to lock. */
void Port_AudioStateLock_Acquire(void) {}
void Port_AudioStateLock_Release(void) {}
void Audio_PC_GameUnlock(void) {}
void Audio_PC_GameLock(void) {}
#endif

static void OnEngineRate(unsigned int rate) { sPendingRate = rate; }

#ifdef PC_NO_SDL
/* No sound device in builds without SDL (the headless PowerPC one). */
static void OpenDevice(unsigned int rate) {
    (void)rate;
    sWantDevice = false;
}
#else
static void OpenDevice(unsigned int rate) {
    SDL_AudioSpec want, have;
    if (sDevice) {
        SDL_CloseAudioDevice(sDevice);
        sDevice = 0;
    }
    sOutputRate = rate;
#ifdef AUDIO_DEVICE_RATE
    if (sStream) SDL_FreeAudioStream(sStream);
    sStream = SDL_NewAudioStream(AUDIO_S16SYS, 2, (int)rate, AUDIO_S16SYS, 2, AUDIO_DEVICE_RATE);
    if (!sStream) {
        fprintf(stderr, "[PC] No resampler: %s\n", SDL_GetError());
        sWantDevice = false;
        return;
    }
    sOutputRate = AUDIO_DEVICE_RATE;
#endif
    SDL_zero(want);
    want.freq = (int)sOutputRate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    sDevice = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!sDevice) {
        fprintf(stderr, "[PC] No audio device: %s\n", SDL_GetError());
        sWantDevice = false;
        return;
    }
    sDeviceRate = rate;
    SDL_PauseAudioDevice(sDevice, 0);
    {
        /* The device opened is the system default (NULL above). */
        char* name = NULL;
        SDL_AudioSpec spec;
        const bool known = SDL_GetDefaultAudioInfo(&name, &spec, 0) == 0 && name;
        printf("[PC] Sound: %u Hz on '%s' (%s driver, %u Hz)\n", rate, known ? name : "default device",
               SDL_GetCurrentAudioDriver(), sOutputRate);
        fflush(stdout);
        if (name) SDL_free(name);
    }
}
#endif

static void DrainRing(void);
#ifdef AUDIO_OWN_THREAD
static int AudioThreadMain(void* data);
static bool StingOnlyTick(void);
#endif

void Audio_PC_Init(bool openDevice) {
    sWantDevice = openDevice;
#ifndef PC_NO_SDL
    if (sWantDevice && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[PC] SDL audio: %s\n", SDL_GetError());
        sWantDevice = false;
    }
#endif
    Port_MzmAudio_InitGlue();
    Port_MzmAudio_SetRateHook(OnEngineRate);
#ifdef AUDIO_OWN_THREAD
    /* The game thread (this one) takes the lock before the thread exists, and keeps it. */
    sGameThreadId = SDL_ThreadID();
    sStateLock = SDL_CreateMutex();
    if (sStateLock) {
        Port_AudioStateLock_Acquire();
        SDL_AtomicSet(&sAudioThreadRun, 1);
        sAudioThread = SDL_CreateThread(AudioThreadMain, "mzm-audio", NULL);
        if (!sAudioThread) fprintf(stderr, "[PC] No audio thread: %s\n", SDL_GetError());
    }
#endif
}

void Audio_PC_Shutdown(void) {
#ifdef AUDIO_OWN_THREAD
    if (sAudioThread) {
        SDL_AtomicSet(&sAudioThreadRun, 0);
        while (sGameLockDepth > 0) Port_AudioStateLock_Release(); /* let a waiting tick finish */
        SDL_WaitThread(sAudioThread, NULL);
        sAudioThread = NULL;
    }
#endif
#ifndef PC_NO_SDL
    if (sDevice) SDL_CloseAudioDevice(sDevice);
    sDevice = 0;
#endif
    if (sWav) {
        WriteWavHeader(sWav, sWavRate, sWavFrames);
        fclose(sWav);
        sWav = NULL;
    }
}

void Audio_PC_BeginFrame(void) {
#ifdef AUDIO_OWN_THREAD
    /* The audio thread ticks the engine; without one, a tick a frame here (agbmain no longer
     * calls UpdateAudio on the Vita). */
    if (!sAudioThread) Port_MzmAudio_ProduceTick();
    return;
#endif
    /* The GBA's sound DMA moves its read position once per frame; the engine
     * mixes from there (Port_MzmAudio_ProduceTick does the same on the 3DS). */
    if (gMusicInfo.unk_E != 0) {
        gMusicInfo.unk_10 += gMusicInfo.unk_C;
        if (gMusicInfo.unk_10 >= gMusicInfo.unk_E) gMusicInfo.unk_10 -= gMusicInfo.unk_E;
    }
    Port_MzmAudio_InstallSoundCodeCHook();
}

void Audio_PC_EndFrame(void) {
#ifdef AUDIO_OWN_THREAD
    if (sAudioThread) return;
#endif
    if (sWantDevice && sPendingRate && sPendingRate != sDeviceRate) OpenDevice(sPendingRate);
    DrainRing();
}

#ifdef AUDIO_OWN_THREAD
/* Ticks the engine whenever the card's queue falls under AUDIO_QUEUE_TARGET (without a device, 60
 * times a second, so the game still finds the engine running). */
static int AudioThreadMain(void* data) {
    (void)data;
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    const Uint64 freq = SDL_GetPerformanceFrequency();
    Uint64 nextTick = SDL_GetPerformanceCounter();
    /* In the log every 10 s: engine ticks, and how often the card had nothing left (a gap). */
    Uint64 nextReport = nextTick + freq * 10;
    unsigned ticks = 0, empty = 0;
    while (SDL_AtomicGet(&sAudioThreadRun)) {
        if (sWantDevice && sPendingRate && sPendingRate != sDeviceRate) OpenDevice(sPendingRate);
        bool due;
        if (sDevice) {
            const Uint32 queued = SDL_GetQueuedAudioSize(sDevice) / 4;
            due = queued < AUDIO_QUEUE_TARGET;
            if (queued == 0 && ticks > 0) ++empty;
            if (SDL_GetPerformanceCounter() >= nextReport) {
                fprintf(stderr, "[AUDIO] 10 s: %u engine ticks, queue ran dry %u times\n", ticks, empty);
                nextReport += freq * 10;
                ticks = empty = 0;
            }
        } else {
            const Uint64 now = SDL_GetPerformanceCounter();
            due = now >= nextTick;
            if (due) nextTick = (now - nextTick > freq / 4 ? now : nextTick) + freq / 60;
        }
        if (!due) {
            SDL_Delay(2);
            continue;
        }
        /* The options overlay holds the game, and with it the engine's lock: no tick until it
         * closes. Only the RetroAchievements sting (its TEST NOTIFICATION) plays meanwhile. */
        extern bool Frontend_HoldsGame(void);
        if (Frontend_HoldsGame()) {
            if (!StingOnlyTick()) SDL_Delay(2);
            continue;
        }
        Port_MzmAudio_ProduceTick(); /* takes the lock: waits while the game runs its logic */
        ++ticks;
        DrainRing();
    }
    return 0;
}
#endif

#if defined(__vita__) || defined(PORT_PC_NET)
/* The RetroAchievements unlock sting (port_ra_unlock_sound_data.c, as on the 3DS, where it plays on
 * its own NDSP channel): added on top of the engine's frames on their way to the card, so the
 * game's own jingles never duck it. The position is in source frames, 24.8 fixed point; -1 is
 * silence. Started from the game thread, mixed on the audio thread: one 32-bit int, written whole. */
extern const int16_t gRaUnlockSoundPcm[];
extern const uint32_t gRaUnlockSoundFrames;
extern const uint32_t gRaUnlockSoundRate;
static volatile int32_t sRaStingPos = -1;

void Port_MzmAudio_PlayRaUnlockSound(void) { sRaStingPos = 0; }
void Port_MzmAudio_StopRaUnlockSound(void) { sRaStingPos = -1; }
bool Port_MzmAudio_IsRaUnlockSoundPlaying(void) { return sRaStingPos >= 0; }

static void MixRaSting(int16_t* frames, unsigned int count, unsigned int rate) {
    int32_t pos = sRaStingPos;
    if (pos < 0 || rate == 0) return;
    const int32_t step = (int32_t)((gRaUnlockSoundRate << 8) / rate);
    for (unsigned int i = 0; i < count; ++i, pos += step) {
        const uint32_t at = (uint32_t)pos >> 8;
        if (at >= gRaUnlockSoundFrames) {
            pos = -1;
            break;
        }
        const int add = gRaUnlockSoundPcm[at] * 9 / 10;
        for (int c = 0; c < 2; ++c) {
            int v = frames[i * 2 + c] + add;
            frames[i * 2 + c] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    }
    /* A new sting started meanwhile keeps its own position. */
    if (sRaStingPos >= 0) sRaStingPos = pos;
}
#endif

#ifdef AUDIO_OWN_THREAD
/* A frame's worth of the sting alone, straight to the card at its rate, while the engine is held.
 * False when there is no sting to play. */
static bool StingOnlyTick(void) {
    static int16_t sFrames[AUDIO_DEVICE_RATE / 60 * 2];
    if (sRaStingPos < 0 || !sDevice) return false;
    memset(sFrames, 0, sizeof(sFrames));
    MixRaSting(sFrames, AUDIO_DEVICE_RATE / 60, AUDIO_DEVICE_RATE);
    SDL_QueueAudio(sDevice, sFrames, (Uint32)sizeof(sFrames));
    return true;
}
#endif

/* What the engine produced, to the WAV and the card. */
static void DrainRing(void) {
    const unsigned int write = Port_MzmAudio_RingWriteIndex();
    unsigned int read = Port_MzmAudio_RingReadIndex();

    if (sWav) {
        unsigned int r = read;
        while (r != write) {
            const unsigned int index = r % MZM_AUDIO_RING_FRAMES;
            unsigned int run = write - r;
            if (run > MZM_AUDIO_RING_FRAMES - index) run = MZM_AUDIO_RING_FRAMES - index;
            WavAppend(&gMzmAudioRing[index * 2], run);
            r += run;
        }
    }

#ifndef PC_NO_SDL
    if (sDevice) {
        /* Keep the device about 3 frames behind the game; past ~10, drop the
         * oldest instead of letting the delay grow (the game is paced by the
         * frame timer, not by the sound card). */
        const Uint32 bytesPerFrame = 4;
        const Uint32 queued = SDL_GetQueuedAudioSize(sDevice) / bytesPerFrame;
        const bool overfull = queued > sOutputRate / 6;
        while (read != write) {
            const unsigned int index = read % MZM_AUDIO_RING_FRAMES;
            unsigned int run = write - read;
            if (run > MZM_AUDIO_RING_FRAMES - index) run = MZM_AUDIO_RING_FRAMES - index;
#if defined(__vita__) || defined(PORT_PC_NET)
            MixRaSting((int16_t*)&gMzmAudioRing[index * 2], run, sDeviceRate);
#endif
#ifdef AUDIO_DEVICE_RATE
            if (!overfull) SDL_AudioStreamPut(sStream, &gMzmAudioRing[index * 2], (int)(run * bytesPerFrame));
#else
            if (!overfull) SDL_QueueAudio(sDevice, &gMzmAudioRing[index * 2], run * bytesPerFrame);
#endif
            read += run;
        }
#ifdef AUDIO_DEVICE_RATE
        {
            static short sOut[4096];
            int got;
            while ((got = SDL_AudioStreamGet(sStream, sOut, (int)sizeof(sOut))) > 0)
                SDL_QueueAudio(sDevice, sOut, (Uint32)got);
        }
#endif
    }
#endif
    Port_MzmAudio_AdvanceReadIndex(write);
}
