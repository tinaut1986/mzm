#ifndef PORT_SCENE_PICTURES_H
#define PORT_SCENE_PICTURES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port_gpu_types.h"

/*
 * WIDE scene pictures: the part of a scene's background the game does not have, drawn by an
 * image AI around the game's own picture (docs/3ds-wide-scene-extension-plan.md, tools in
 * tools/scene-extend/). The renderer draws one behind the scene's background BG; the game's
 * own BG still draws over it wherever it has the picture.
 *
 * Stored as BG palette entries (port_scene_pictures_data.c, made by to_console.py), so it is
 * painted with whatever palette the game has on that frame and fades with it.
 */

typedef struct PortScenePictureDef {
    const char* name;
    int gameMode;        /* gMainGameMode it belongs to */
    int sceneKey;        /* which scene of that mode (PortScenePic_SceneKey) */
    int bg;              /* the background BG it extends */
    int canvasX, canvasY; /* the canvas's top-left, in that BG's pixels */
    int width, height;
    int pictureX0, pictureY0, pictureX1, pictureY1; /* the game's own picture, BG px */
    int texWidth, texHeight;
    const uint8_t* packed; /* LZ4, palette entries in texture order */
    size_t packedSize;
    /* The BGs whose picture this one continues (they scroll together, drawn into it as one);
     * 0 = only `bg`. A cutscene's picture is drawn just behind `bg`'s tiles, the back one. */
    int bgMask;
} PortScenePictureDef;

extern const PortScenePictureDef gPortScenePictures[];
extern const int gPortScenePictureCount;

/* The picture for this game mode and background BG, or NULL. Without WIDE + AI
 * (Port_Config_GetWideAi) only pictures that hold the game's own art are used, and then
 * without their generated parts: plain WIDE shows nothing an AI drew. */
const PortScenePictureDef* PortScenePic_Find(int gameMode, int bg);

/* The intro's fuzz (the TV noise before the title), which is not a picture: the game draws it
 * with 17 sprites whose palette changes every few frames. For WIDE this is a texture of the
 * same sprites repeated over the whole canvas (the middle is left to the game's own sprites),
 * painted with the OBJ palette. NULL when that scene is not showing. */
const PortScenePictureDef* PortScenePic_FindFuzz(int gameMode);

/* Every picture of this game mode's current scene (PortScenePic_SceneKey), at most `max`;
 * none without WIDE + AI. For cutscenes, which extend several layers at once. */
int PortScenePic_FindAll(int gameMode, const PortScenePictureDef** out, int max);

/* Whether the current scene of `gameMode` has a picture (WIDE + AI) or a background that
 * repeats on its own: the cutscenes that widen only that way stay ORIGINAL in their other
 * stages (port_wide_view.c). */
bool PortScenePic_StageHasPictures(int gameMode);

/* The BGs `def` continues (PortScenePictureDef.bgMask, or just its `bg`). */
int PortScenePic_BgMask(const PortScenePictureDef* def);

/* The BGs of this game mode's current scene that repeat on their own across the wide view
 * (a starfield that wraps seamlessly needs no picture). In port_scene_game_art.c. */
int PortScenePic_RepeatBgs(int gameMode);

/* Whether `def` is painted with the OBJ palette (gObjPltt) instead of the BG one. */
bool PortScenePic_UsesObjPalette(const PortScenePictureDef* def);

/* Which scene of `gameMode` is showing, for modes that play several scenes on the same BG
 * (the intro: its stage; a cutscene: gCurrentCutscene * 16 + its stage); 0 for the others.
 * In port_scene_game_art.c. */
int PortScenePic_SceneKey(int gameMode);

/* The texture of `def` painted with `bgPalette` (the GBA's 256 BG colours, BGR555). Loaded
 * on first use (up to four at once); repainted only when a colour it uses changed. NULL if it
 * could not be made. */
const PortGpuTex* PortScenePic_Texture(const PortScenePictureDef* def, const uint16_t* bgPalette);

/* Unpacks a standard LZ4 block of exactly dstLen bytes (the pictures' and the scene sprites'
 * data). */
bool PortScenePic_Lz4Decompress(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstLen);

/* Frees every loaded picture. */
void PortScenePic_Release(void);

/* Frees the pictures no PortScenePic_Texture asked for since the last call: once a frame,
 * after the frame's pictures were asked for (a scene over, a stage changed). */
void PortScenePic_ReleaseUnused(void);

/* Whether the loaded `def` also holds the game's own picture, built from the game's memory
 * when it was loaded (PortScenePic_FillGameArt): then the renderer draws the BG only inside
 * the GBA frame, where VRAM is sure to hold it, and the texture gives the rest. */
bool PortScenePic_HasGameArt(const PortScenePictureDef* def);

/* Writes the game's own picture of `def` into `codes` (texture order, the same codes as the
 * generated parts) from the game's memory, for scenes whose VRAM does not hold all of it at
 * once (the title streams its pan). False if the scene has no such source. In
 * port_scene_game_art.c, next to the game's data. */
bool PortScenePic_FillGameArt(const PortScenePictureDef* def, uint8_t* codes);

/* Whether PortScenePic_FillGameArt has a source for `def` (same file). */
bool PortScenePic_HasGameArtSource(const PortScenePictureDef* def);

#endif
